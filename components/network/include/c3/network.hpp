#pragma once
#include "c3/core.hpp"
#include "c3/wifi_scan.hpp"
#include "esp_err.h"
namespace c3::network
{
enum class JoinState
{
    idle,
    connecting,
    succeeded,
    failed
};
struct JoinStatus
{
    uint32_t id{};
    JoinState state{};
    const char* error = "";
    char ssid[33]{};
};
struct StationStatus
{
    bool enabled{}, connected{};
    char ssid[33]{}, ip[16] = "0.0.0.0";
};

esp_err_t initialize();
bool deinitialize();
void set_enabled(bool enabled);
bool enabled_requested();
bool radio_running();
bool set_credentials(const char* ssid, const char* password);
enum class SubmitResult { queued, invalid, busy, unconfigured };
SubmitResult try_credentials(const char* ssid, const char* password);
SubmitResult reconnect();
// Task context only. Both operations enable Wi-Fi and reject overlapping requests.
// scan waits at most 12 seconds. begin_join returns immediately with a boot-scoped ID.
esp_err_t scan(ScanResult& result);
esp_err_t begin_join(const char* ssid, const char* password, uint32_t& id);
JoinStatus join_status();
StationStatus station_status();
void sync_time();
Telemetry snapshot();
}  // namespace c3::network
