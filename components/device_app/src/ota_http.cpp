#include "ota_http.hpp"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string_view>

#include "c3/ota.hpp"
#include "c3/ota_window.hpp"
#include "cJSON.h"
#include "esp_random.h"
#include "esp_timer.h"

namespace c3::device
{
namespace
{
// The HTTP server serializes requests. Its owner clears this only after httpd_stop().
struct Upload
{
    char bearer[40]{};
    uint32_t job{}, generation{};
    int64_t expires{};
};
Upload upload;
constexpr int64_t idle_timeout = 120LL * 1000000;

esp_err_t reply(httpd_req_t* req, const char* json)
{
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, json);
}
esp_err_t reject(httpd_req_t* req, const char* status, const char* reason)
{
    char body[100];
    std::snprintf(body, sizeof body, "{\"error\":\"%s\"}", reason);
    httpd_resp_set_status(req, status);
    httpd_resp_set_hdr(req, "Connection", "close");
    reply(req, body);
    return ESP_FAIL;
}
esp_err_t snapshot(httpd_req_t* req)
{
    const auto s = ota::status();
    char body[512];
    // Version fields are constrained to release semver by the installer. Labels are internal constants.
    std::snprintf(body, sizeof body,
        "{\"job\":%lu,\"state\":\"%s\",\"error\":\"%s\",\"received\":%lu,\"size\":%lu,"
        "\"version\":\"%s\",\"running\":\"%s\",\"slot\":\"%s\",\"busy\":%s,"
        "\"https_configured\":%s,\"available\":\"%s\",\"available_size\":%lu}",
        (unsigned long)s.job, s.state, s.error, (unsigned long)s.received, (unsigned long)s.size,
        s.version, s.running, s.slot, s.busy ? "true" : "false", s.https_configured ? "true" : "false",
        s.available_version, (unsigned long)s.available_size);
    return reply(req, body);
}
bool query_uint(httpd_req_t* req, const char* key, uint32_t& value)
{
    char query[64], field[16];
    if (httpd_req_get_url_query_str(req, query, sizeof query) != ESP_OK ||
        httpd_query_key_value(query, key, field, sizeof field) != ESP_OK) return false;
    const char* end = field + std::strlen(field);
    const auto parsed = std::from_chars(static_cast<const char*>(field), end, value);
    return parsed.ec == std::errc{} && parsed.ptr == end;
}
bool mime(httpd_req_t* req, std::string_view expected)
{
    char header[80];
    if (httpd_req_get_hdr_value_str(req, "Content-Type", header, sizeof header) != ESP_OK) return false;
    std::string_view v(header);
    return v.substr(0, v.find(';')) == expected;
}
using Json = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;
Json read_json(httpd_req_t* req)
{
    char buf[320];
    Json result(nullptr, cJSON_Delete);
    if (!mime(req, "application/json") || !req->content_len || req->content_len >= sizeof buf) return result;
    const int64_t deadline = esp_timer_get_time() + 4000000;
    for (size_t used = 0; used < req->content_len;)
    {
        int n = httpd_req_recv(req, buf + used, req->content_len - used);
        if (n <= 0 || esp_timer_get_time() > deadline) return result;
        used += n;
    }
    // Both request types are flat objects. Bound parser stack use before calling cJSON.
    bool quoted = false, escaped = false;
    unsigned depth = 0;
    for (size_t i = 0; i < req->content_len; ++i)
    {
        char ch = buf[i];
        if (!ch) return result;
        if (escaped) { escaped = false; continue; }
        if (quoted && ch == '\\') { escaped = true; continue; }
        if (ch == '"') quoted = !quoted;
        else if (!quoted && (ch == '[' || (ch == '{' && ++depth > 1))) return result;
        else if (!quoted && ch == '}' && depth) --depth;
    }
    buf[req->content_len] = 0;
    result.reset(cJSON_ParseWithOpts(buf, nullptr, true));
    if (!cJSON_IsObject(result.get())) result.reset();
    return result;
}
esp_err_t session(httpd_req_t* req)
{
    if (ota::status().busy) return reject(req, "409 Conflict", "ota_busy");
    auto data = read_json(req);
    const char* code = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(data.get(), "code"));
    uint32_t generation;
    if (!code || std::strlen(code) != 6 || !ota_window::claim(code, &generation))
        return reject(req, "401 Unauthorized", "invalid_code");
    upload = {};
    uint8_t random[16];
    esp_fill_random(random, sizeof random);
    std::memcpy(upload.bearer, "Bearer ", 7);
    for (size_t i = 0; i < sizeof random; ++i)
        std::snprintf(upload.bearer + 7 + i * 2, 3, "%02x", random[i]);
    upload.generation = generation;
    upload.expires = esp_timer_get_time() + idle_timeout;
    char body[64];
    std::snprintf(body, sizeof body, "{\"token\":\"%s\"}", upload.bearer + 7);
    return reply(req, body);
}
esp_err_t rejected_job(httpd_req_t* req)
{
    auto state = ota::status();
    return reject(req, "409 Conflict", *state.error ? state.error : "job_conflict");
}
esp_err_t begin(httpd_req_t* req)
{
    if (upload.job || ota_window::generation() != upload.generation)
        return reject(req, "409 Conflict", "open_new_window");
    auto data = read_json(req);
    const auto* size = cJSON_GetObjectItemCaseSensitive(data.get(), "size");
    const char* sha = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(data.get(), "sha256"));
    const char* version = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(data.get(), "version"));
    if (!cJSON_IsNumber(size) || size->valuedouble <= 0 || size->valuedouble > 0x1f0000 ||
        size->valuedouble != size->valueint || !sha || !version)
        return reject(req, "400 Bad Request", "invalid_manifest");
    uint32_t job{};
    if (!ota::begin(ota::Source::local, size->valueint, sha, version, job)) return rejected_job(req);
    upload.job = job;
    char body[48];
    std::snprintf(body, sizeof body, "{\"job\":%lu}", (unsigned long)job);
    return reply(req, body);
}
esp_err_t chunk(httpd_req_t* req, uint32_t job)
{
    uint32_t offset;
    if (!query_uint(req, "offset", offset) || !mime(req, "application/octet-stream") ||
        !req->content_len || req->content_len > 32768)
        return reject(req, "400 Bad Request", "invalid_chunk");
    const auto s = ota::status();
    if (s.job != job || !s.busy || offset != s.received || offset > s.size || req->content_len > s.size - offset)
        return reject(req, "409 Conflict", "wrong_offset");
    uint8_t buffer[1024];
    const int64_t deadline = esp_timer_get_time() + 30000000;
    for (size_t left = req->content_len; left;)
    {
        int count = httpd_req_recv(req, reinterpret_cast<char*>(buffer), std::min(left, sizeof buffer));
        if (count <= 0 || esp_timer_get_time() >= deadline)
        {
            ota::cancel(job);
            upload = {};
            return reject(req, "408 Request Timeout", "incomplete_chunk");
        }
        if (!ota::write(job, offset, buffer, count)) return rejected_job(req);
        offset += count;
        left -= count;
    }
    char body[48];
    std::snprintf(body, sizeof body, "{\"received\":%lu}", (unsigned long)offset);
    return reply(req, body);
}
}

void ota_http_stopped()
{
    if (upload.job) ota::cancel(upload.job);
    upload = {};
}

esp_err_t ota_http_request(httpd_req_t* req)
{
    std::string_view path(req->uri);
    path = path.substr(0, path.find('?'));
    if (upload.expires && esp_timer_get_time() >= upload.expires) ota_http_stopped();
    if (path == "/api/v1/ota/status") return snapshot(req);
    if (path == "/api/v1/ota/session") return session(req);
    char auth[sizeof upload.bearer];
    if (!upload.expires || httpd_req_get_hdr_value_str(req, "Authorization", auth, sizeof auth) != ESP_OK ||
        std::strcmp(upload.bearer, auth) != 0) return reject(req, "401 Unauthorized", "ota_session_required");
    upload.expires = esp_timer_get_time() + idle_timeout;
    if (path == "/api/v1/ota/begin") return begin(req);
    uint32_t job;
    if (!query_uint(req, "job", job) || !job || job != upload.job)
        return reject(req, "409 Conflict", "wrong_job");
    if (path == "/api/v1/ota/chunk") return chunk(req, job);
    if (req->content_len) return reject(req, "400 Bad Request", "unexpected_body");
    bool finishing = path == "/api/v1/ota/finish";
    if (!(finishing ? ota::finish(job) : ota::cancel(job))) return rejected_job(req);
    upload = {};
    return reply(req, "{\"accepted\":true}");
}
}
