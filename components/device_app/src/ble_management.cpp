#include <cstdio>
#include <cstring>
#include <memory>
#include <string_view>

#include "app_task.hpp"
#include "c3/ble_transport.hpp"
#include "c3/device_app.hpp"
#include "c3/network.hpp"
#include "c3/ota.hpp"
#include "c3/ota_window.hpp"
#include "cJSON.h"
#include "esp_log.h"

namespace c3::device
{
namespace
{
using Json = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;
constexpr char internal_error[] = "internal_error";

// v1 requests are flat objects. Bound parser recursion and reject embedded C-string
// terminators before handing strings to the Wi-Fi and NVS APIs.
bool flat_request(std::string_view wire)
{
    unsigned objects = 0;
    bool quoted = false;
    for (size_t i = 0; i < wire.size(); ++i)
    {
        const char c = wire[i];
        if (!c || (quoted && static_cast<unsigned char>(c) < 32)) return false;
        if (quoted && c == '\\')
        {
            if (++i == wire.size() || wire.substr(i, 5) == "u0000") return false;
        }
        else if (c == '"')
            quoted = !quoted;
        else if (!quoted && (c == '[' || (c == '{' && ++objects > 1)))
            return false;
    }
    return !quoted && objects == 1;
}
bool byte_field(const cJSON* object, const char* key, uint8_t max, uint8_t& out)
{
    const auto* field = cJSON_GetObjectItemCaseSensitive(object, key);
    if (!cJSON_IsNumber(field) || field->valueint < 0 || field->valueint > max ||
        field->valueint != field->valuedouble)
        return false;
    out = uint8_t(field->valueint);
    return true;
}
char* text_field(const cJSON* object, const char* key)
{
    return cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(object, key));
}
void wipe(char* value, size_t size)
{
    volatile char* bytes = value;
    while (size--) *bytes++ = 0;
}
const char* network_error(esp_err_t err)
{
    switch (err)
    {
        case ESP_ERR_INVALID_ARG:
            return "invalid_arguments";
        case ESP_ERR_INVALID_STATE:
            return "busy";
        case ESP_ERR_TIMEOUT:
            return "timeout";
        default:
            return "wifi_error";
    }
}
const char* encode_settings(cJSON* out, const Settings& settings)
{
    return cJSON_AddNumberToObject(out, "brightness", settings.brightness) &&
                   cJSON_AddNumberToObject(out, "motion", unsigned(settings.motion)) &&
                   cJSON_AddNumberToObject(out, "header", unsigned(settings.header))
               ? nullptr
               : internal_error;
}
const char* scan(cJSON* out)
{
    network::ScanResult scan{};
    const auto err = network::scan(scan);
    if (err != ESP_OK) return network_error(err);
    auto* list = cJSON_AddArrayToObject(out, "networks");
    if (!list) return internal_error;
    for (unsigned i = 0; i < scan.count; ++i)
    {
        const auto& ap = scan.aps[i];
        const char* mode = ap.security == network::Security::open  ? "open"
                           : ap.security == network::Security::psk ? "psk"
                                                                   : "unsupported";
        auto* item = cJSON_CreateObject();
        if (!item) return internal_error;
        cJSON_AddItemToArray(list, item);
        if (!cJSON_AddStringToObject(item, "ssid", ap.ssid) ||
            !cJSON_AddNumberToObject(item, "rssi", ap.rssi) ||
            !cJSON_AddStringToObject(item, "security", mode))
            return internal_error;
    }
    return nullptr;
}
const char* status(cJSON* out)
{
    using network::JoinState;
    const auto join = network::join_status();
    const auto sta = network::station_status();
    const char* state = sta.connected ? "connected" : "idle";
    if (join.state == JoinState::connecting) state = "joining";
    if (join.state == JoinState::failed) state = "failed";
    if (join.state == JoinState::succeeded) state = "connected";
    auto* station = cJSON_AddObjectToObject(out, "station");
    return station && cJSON_AddBoolToObject(station, "enabled", sta.enabled) &&
                   cJSON_AddBoolToObject(station, "connected", sta.connected) &&
                   cJSON_AddStringToObject(station, "ssid", sta.ssid) &&
                   cJSON_AddStringToObject(station, "ip", sta.ip) &&
                   cJSON_AddNumberToObject(out, "job", join.id) &&
                   cJSON_AddStringToObject(out, "state", state) &&
                   cJSON_AddStringToObject(out, "reason", join.error) &&
                   cJSON_AddStringToObject(out, "ssid", join.id ? join.ssid : sta.ssid) &&
                   cJSON_AddStringToObject(out, "ip", sta.ip)
               ? nullptr
               : internal_error;
}
const char* ota_status(cJSON* out)
{
    const auto s = ota::status();
    return cJSON_AddStringToObject(out, "state", s.state) && cJSON_AddStringToObject(out, "error", s.error) &&
           cJSON_AddStringToObject(out, "version", s.version) && cJSON_AddStringToObject(out, "running", s.running) &&
           cJSON_AddStringToObject(out, "slot", s.slot) && cJSON_AddStringToObject(out, "available", s.available_version) &&
           cJSON_AddNumberToObject(out, "job", s.job) && cJSON_AddNumberToObject(out, "received", s.received) &&
           cJSON_AddNumberToObject(out, "size", s.size) && cJSON_AddNumberToObject(out, "available_size", s.available_size) &&
           cJSON_AddBoolToObject(out, "busy", s.busy) && cJSON_AddBoolToObject(out, "https_configured", s.https_configured)
               ? nullptr : internal_error;
}
const char* ota_command(std::string_view op, cJSON* out)
{
    if (op == "ota.status") return ota_status(out);
    if (op == "ota.open")
    {
        const auto ticket = ota_window::open();
        const auto net = network::snapshot();
        return cJSON_AddStringToObject(out, "code", ticket.code) &&
               cJSON_AddStringToObject(out, "ap_ip", net.ap_ip) &&
               cJSON_AddStringToObject(out, "sta_ip", net.sta_ip) &&
               cJSON_AddNumberToObject(out, "expires_in", ticket.remaining_seconds) ? nullptr : internal_error;
    }
    if (op == "ota.close")
    {
        ota_window::close();
        return nullptr;
    }
    if (op != "ota.check" && op != "ota.install") return "unknown_operation";
    uint32_t job = 0;
    const bool accepted = op == "ota.check" ? ota::check_https(job) : ota::start_https(job);
    if (accepted) return cJSON_AddNumberToObject(out, "job", job) ? nullptr : internal_error;
    const auto status = ota::status();
    if (!status.https_configured) return "https_unconfigured";
    if (status.busy) return "busy";
    return op == "ota.install" && std::string_view(status.state) != "available" ? "no_update" : "ota_error";
}
class ManagementTask final : public AppTask
{
   public:
    explicit ManagementTask(Runtime& runtime)
        : AppTask("ble_commands", 6144, 3, 0), runtime_(runtime)
    {
    }

   private:
    Runtime& runtime_;
    const char* write_settings(const cJSON* input, cJSON* out)
    {
        uint8_t brightness, motion, header;
        if (!byte_field(input, "brightness", 3, brightness) ||
            !byte_field(input, "motion", 2, motion) || !byte_field(input, "header", 3, header))
            return "invalid_arguments";
        UiRequest command;
        command.operation = UiOperation::settings;
        command.display = {int8_t(motion), int8_t(brightness), int8_t(header)};
        command.confirm_save = true;
        switch (apply_ui(runtime_, command))
        {
            case ApplyResult::applied:
                return encode_settings(out, {1, Motion(motion), brightness, Header(header)});
            case ApplyResult::busy:
            case ApplyResult::unavailable:
                return "busy";
            case ApplyResult::timeout:
                return "timeout";
            case ApplyResult::storage_error:
                return "storage_error";
        }
        return internal_error;
    }
    const char* dispatch(const cJSON* input, cJSON* out)
    {
        uint8_t version;
        const char* name = text_field(input, "op");
        if (!name || !byte_field(input, "v", 255, version)) return "invalid_request";
        if (version != 1) return "unsupported_version";
        const std::string_view op(name);
        if (op.starts_with("ota.")) return ota_command(op, out);
        if (op == "settings.get") return encode_settings(out, runtime_.ui_snapshot().settings);
        if (op == "settings.set") return write_settings(input, out);
        if (op == "wifi.status") return status(out);
        if (op == "wifi.scan") return scan(out);
        if (op == "wifi.join")
        {
            const char* ssid = text_field(input, "ssid");
            const char* password = text_field(input, "password");
            if (!ssid || !password) return "invalid_arguments";
            uint32_t id;
            const auto err = network::begin_join(ssid, password, id);
            if (err != ESP_OK) return network_error(err);
            return cJSON_AddNumberToObject(out, "job", id) ? nullptr : internal_error;
        }
        return "unknown_operation";
    }
    const char* process(ble::Request& request, ble::ReplyBuffer& response)
    {
        if (!flat_request({request.data, request.size})) return "invalid_request";
        Json in(cJSON_ParseWithLengthOpts(request.data, request.size + 1, nullptr, true),
                cJSON_Delete);
        if (!cJSON_IsObject(in.get())) return "invalid_request";
        // Reject duplicate keys to keep credentials and command selection unambiguous.
        for (auto* field = in->child; field; field = field->next)
            if (field != cJSON_GetObjectItemCaseSensitive(in.get(), field->string))
                return "invalid_request";
        Json envelope(cJSON_CreateObject(), cJSON_Delete);
        auto* out = cJSON_AddObjectToObject(envelope.get(), "data");
        if (!out || !cJSON_AddNumberToObject(envelope.get(), "v", 1) ||
            !cJSON_AddTrueToObject(envelope.get(), "ok"))
            return internal_error;
        const char* err = dispatch(in.get(), out);
        if (auto* password = text_field(in.get(), "password"))
            wipe(password, std::strlen(password));
        if (err) return err;
        return cJSON_PrintPreallocated(envelope.get(), response.data(), response.size(), false)
                   ? nullptr
                   : internal_error;
    }
    void main() override
    {
        ble::Request request;
        while (!should_exit())
        {
            auto* response = ble::receive(request, 100);
            if (!response) continue;
            const char* error = process(request, *response);
            wipe(request.data, request.size);
            if (error)
                std::snprintf(response->data(), response->size(),
                              "{\"v\":1,\"ok\":false,\"error\":\"%s\"}", error);
            ble::publish_reply(request.session, request.id, std::strlen(response->data()));
        }
    }
};
class ManagementModule final : public AppModule
{
   public:
    explicit ManagementModule(Runtime& runtime) : task_(runtime) {}
    std::string_view name() const override { return "ble_management"; }

   private:
    ManagementTask task_;
    bool on_initialize() override
    {
        const auto err = ble::initialize();
        if (err != ESP_OK)
            ESP_LOGE("ble_management", "BLE initialization failed: %s", esp_err_to_name(err));
        return err == ESP_OK && task_.start();
    }
    bool on_deinitialize() override
    {
        return task_.stop(pdMS_TO_TICKS(15000)) && ble::deinitialize();
    }
};
}  // namespace
std::unique_ptr<AppModule> create_ble_management(Runtime& runtime)
{
    return std::make_unique<ManagementModule>(runtime);
}
}  // namespace c3::device
