#include "c3/ota_https.hpp"
#include "c3/ota_release_source.hpp"
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>
#include <new>
#include <string_view>
#include "c3/network.hpp"
#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/x509.h"

namespace c3::ota::detail
{
namespace
{
constexpr std::string_view endpoint = CONFIG_C3_OTA_MANIFEST_URL;
constexpr int max_manifest = 1536;
std::atomic<bool> active{};
struct Work
{
    uint32_t job;
    bool install;
    Release release;
};

std::string_view origin(std::string_view url)
{
    constexpr std::string_view scheme = "https://";
    if (!url.starts_with(scheme) || url.size() >= sizeof(Release::url)) return {};
    for (const unsigned char c : url)
        if (c <= ' ' || c >= 127 || c == '\\' || c == '#' || c == '@') return {};
    const auto end = url.find('/', scheme.size());
    if (end == std::string_view::npos || end == scheme.size() ||
        url.substr(scheme.size(), end - scheme.size()).find('?') != std::string_view::npos) return {};
    return url.substr(0, end);
}
bool read_manifest(char* body, size_t size, Release& result)
{
    // Reject embedded string terminators, including the JSON escape accepted by cJSON.
    if (memchr(body, 0, size) || strstr(body, "\\u0000")) return false;
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> json(cJSON_ParseWithLengthOpts(body, size + 1, nullptr, true), cJSON_Delete);
    if (!json || !cJSON_IsObject(json.get())) return false;
    auto field = [&](const char* key) { return cJSON_GetObjectItemCaseSensitive(json.get(), key); };
    auto string = [&](const char* key) { return cJSON_GetStringValue(field(key)); };
    const char* product = string("product"), *chip = string("target");
    const char* version = string("version"), *sha = string("sha256"), *url = string("url");
    if (!product || strcmp(product, "espc3_integrated") || !chip || strcmp(chip, "esp32c3") ||
        !version || strlen(version) >= sizeof(result.version) || !sha || strlen(sha) != 64 || !url) return false;
    const auto* size_field = field("size");
    const double bytes = cJSON_GetNumberValue(size_field);
    if (!cJSON_IsNumber(size_field) || !std::isfinite(bytes) || bytes <= 0 || bytes > UINT32_MAX ||
        double(uint32_t(bytes)) != bytes) return false;
    // Relative firmware.bin supports relocatable immutable release directories.
    if (strcmp(url, "firmware.bin") == 0)
    {
        const auto prefix = endpoint.substr(0, endpoint.rfind('/') + 1);
        if (prefix.size() + strlen(url) >= sizeof(result.url)) return false;
        std::snprintf(result.url, sizeof(result.url), "%.*s%s", int(prefix.size()), prefix.data(), url);
    }
    else
    {
        const auto host = origin(url);
        if (host.empty() || host != origin(endpoint)) return false;
        std::snprintf(result.url, sizeof(result.url), "%s", url);
    }
    std::snprintf(result.version, sizeof(result.version), "%s", version);
    std::snprintf(result.sha256, sizeof(result.sha256), "%s", sha);
    result.size = uint32_t(bytes);
    return validate_release(result);
}
struct Connection
{
    esp_http_client_handle_t handle{};
    ~Connection() { close(); }
    void close()
    {
        if (handle) esp_http_client_cleanup(handle);
        handle = nullptr;
    }
    const char* connect(const char* url, int64_t& length)
    {
        esp_http_client_config_t config{};
        config.url = url;
        config.timeout_ms = 7000;
        config.crt_bundle_attach = esp_crt_bundle_attach;
        config.disable_auto_redirect = true;
        config.buffer_size = 1024;
        config.buffer_size_tx = 512;
        handle = esp_http_client_init(&config);
        if (!handle) return "no_memory";
        if (esp_http_client_open(handle, 0) != ESP_OK)
        {
            int flags{};
            esp_http_client_get_and_clear_last_tls_error(handle, nullptr, &flags);
            if (flags & (MBEDTLS_X509_BADCERT_EXPIRED | MBEDTLS_X509_BADCERT_FUTURE)) return "certificate_date";
            if (flags & MBEDTLS_X509_BADCERT_CN_MISMATCH) return "certificate_hostname";
            if (flags) return "certificate_untrusted";
            return "https_connection";
        }
        length = esp_http_client_fetch_headers(handle);
        if (length < 0) return "https_headers";
        return esp_http_client_get_status_code(handle) == 200 ? nullptr : "https_status";
    }
};
const char* fetch(Work& work)
{
    if (!network::station_status().connected) return "station_offline";
    if (time(nullptr) < 1704067200) { network::sync_time(); return "clock_not_synced"; }
    if (origin(endpoint).empty()) return "invalid_endpoint";
    Connection http;
    int64_t length{};
    if (const auto* reason = http.connect(work.install ? work.release.url : endpoint.data(), length)) return reason;
    const size_t limit = work.install ? work.release.size : max_manifest;
    if ((length > 0 && uint64_t(length) > limit) || (work.install && length > 0 && uint64_t(length) != limit)) return "response_size";
    if (work.install && !begin_download(work.job, work.release)) return "download_rejected";
    char body[max_manifest + 1];
    size_t received = 0;
    const auto deadline = esp_timer_get_time() + (work.install ? 300000000LL : 20000000LL);
    while (esp_timer_get_time() < deadline)
    {
        const auto current = status();
        if (!current.busy || current.job != work.job) return "canceled";
        const size_t want = work.install ? sizeof(body) - 1 : sizeof(body) - 1 - received;
        char* output = work.install ? body : body + received;
        // At the exact manifest limit consume only HTTP framing, rejecting any extra data.
        const int n = esp_http_client_read(http.handle, want ? output : body + max_manifest, want ? int(want) : 1);
        if (n == 0 && esp_http_client_is_complete_data_received(http.handle)) break;
        if (n <= 0 || size_t(n) > limit - received) return "incomplete_response";
        if (work.install && !write(work.job, received, reinterpret_cast<uint8_t*>(body), n)) return "flash_write";
        received += n;
    }
    if (!esp_http_client_is_complete_data_received(http.handle)) return "https_timeout";
    http.close(); // Release TLS buffers before the image signature check.
    if (work.install)
        return received == work.release.size && finish(work.job) ? nullptr : "incomplete_image";
    body[received] = 0;
    if (!read_manifest(body, received, work.release)) return "invalid_manifest";
    return nullptr;
}
void run(void* arg)
{
    {
        std::unique_ptr<Work> work(static_cast<Work*>(arg));
        const auto* reason = fetch(*work);
        active = false;
        if (reason) failed(work->job, reason);
        else if (!work->install) checked(work->job, work->release);
    }
    vTaskDelete(nullptr);
}
}
bool launch_https(uint32_t job, const Release* release)
{
    auto* work = new(std::nothrow) Work{job, release != nullptr, {}};
    if (!work) return false;
    if (release) work->release = *release;
    active = true;
    if (xTaskCreate(run, "ota_https", 8192, work, 3, nullptr) == pdPASS) return true;
    active = false;
    delete work;
    return false;
}
bool https_active() { return active.load(); }
} // namespace c3::ota::detail

namespace c3::ota
{
bool initialize_with_https()
{
    if (!CONFIG_C3_OTA_MANIFEST_URL[0]) return initialize();
    return detail::initialize_with_source({detail::https_active, detail::launch_https});
}
}
