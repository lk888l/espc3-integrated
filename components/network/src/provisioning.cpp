#include "provisioning.hpp"

#include <atomic>

#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace c3::network
{
namespace
{
portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
bool available = false;
uint32_t next_id{};
enum class ScanPhase
{
    idle,
    requested,
    running,
    abandoned,
    done
};
ScanPhase phase = ScanPhase::idle;
ScanResult results;
esp_err_t scan_error{};
uint32_t scan_id{};

// The radio and scan list belong to the network worker. ESP's event task only signals completion.
enum class DriverScan { idle, running, draining };
DriverScan driver = DriverScan::idle;
uint32_t working_id{};
int64_t scan_deadline{}, retry_at{};
std::atomic<int> completion{-1};

uint32_t allocate_id()
{
    if (++next_id == 0) ++next_id;
    return next_id;
}

Security security(wifi_auth_mode_t mode)
{
    switch (mode)
    {
        case WIFI_AUTH_OPEN:
            return Security::open;
        case WIFI_AUTH_WPA2_PSK:
        case WIFI_AUTH_WPA_WPA2_PSK:
        case WIFI_AUTH_WPA3_PSK:
        case WIFI_AUTH_WPA2_WPA3_PSK:
            return Security::psk;
        default:
            return Security::unsupported;
    }
}

esp_err_t collect(ScanResult& list)
{
    uint16_t count{};
    auto error = esp_wifi_scan_get_ap_num(&count);
    wifi_ap_record_t record{};
    for (uint16_t i = 0; i < count && error == ESP_OK; ++i)
    {
        error = esp_wifi_scan_get_ap_record(&record);
        if (error == ESP_OK)
            list.consider(reinterpret_cast<const char*>(record.ssid), record.rssi,
                          security(record.authmode));
    }
    return error;
}

void complete_scan(esp_err_t error, const ScanResult& result)
{
    portENTER_CRITICAL(&lock);
    if (phase == ScanPhase::running && working_id == scan_id)
    {
        results = result;
        scan_error = error;
        phase = ScanPhase::done;
    }
    else if (phase == ScanPhase::abandoned && working_id == scan_id)
        phase = ScanPhase::idle;
    detail::release_radio();
    portEXIT_CRITICAL(&lock);
    working_id = 0;
}

void discard_scan(esp_err_t error)
{
    if (driver == DriverScan::running)
    {
        // A successful nonblocking start produces one SCAN_DONE, even on stop. It may
        // already be queued. Do not start another scan or clear its list until it arrives.
        driver = DriverScan::draining;
        if (completion.load() < 0) esp_wifi_scan_stop();
    }
    complete_scan(error, {});
}
}  // namespace

namespace detail
{
void open_provisioning()
{
    uint32_t seed = esp_random();
    driver = DriverScan::idle;
    completion = -1;
    portENTER_CRITICAL(&lock);
    next_id = seed;
    scan_id = 0;
    phase = ScanPhase::idle;
    available = true;
    portEXIT_CRITICAL(&lock);
}

void close_provisioning()
{
    portENTER_CRITICAL(&lock);
    available = false;
    if (phase == ScanPhase::requested) release_radio();
    phase = ScanPhase::idle;
    portEXIT_CRITICAL(&lock);
}

void scan_event(uint32_t status) { completion = int(status); }

void service_scan(bool enabled, bool connecting)
{
    const auto now = esp_timer_get_time();
    if (driver == DriverScan::draining && completion.exchange(-1) >= 0)
    {
        esp_wifi_clear_ap_list();
        driver = DriverScan::idle;
    }
    bool claimed = false;
    portENTER_CRITICAL(&lock);
    if (!working_id && phase == ScanPhase::requested)
    {
        working_id = scan_id;
        phase = ScanPhase::running;
        claimed = true;
    }
    portEXIT_CRITICAL(&lock);
    if (!working_id) return;
    if (claimed)
    {
        scan_deadline = now + 8000000;
        retry_at = now;
    }
    // A request can arrive between the worker's radio and provisioning ticks.
    if (!enabled && enabled_requested() && now < scan_deadline) return;
    if (!enabled || now >= scan_deadline)
    {
        discard_scan(enabled ? ESP_ERR_TIMEOUT : ESP_ERR_INVALID_STATE);
        return;
    }
    if (driver == DriverScan::idle && !connecting && now >= retry_at)
    {
        wifi_scan_config_t config{};
        config.scan_time.active.max = 120;
        completion = -1;
        const auto error = esp_wifi_scan_start(&config, false);
        if (error == ESP_ERR_WIFI_STATE)
        {
            retry_at = now + 150000;
            return;
        }
        if (error != ESP_OK)
        {
            complete_scan(error, {});
            return;
        }
        driver = DriverScan::running;
    }
    if (driver == DriverScan::running && completion.load() >= 0)
    {
        ScanResult list;
        const int status = completion.exchange(-1);
        const auto error = status == 0 ? collect(list) : ESP_FAIL;
        esp_wifi_clear_ap_list();
        driver = DriverScan::idle;
        complete_scan(error, list);
    }
}

void preempt_active_scan()
{
    if (driver == DriverScan::running) discard_scan(ESP_ERR_INVALID_STATE);
}

void cancel_scan()
{
    if (working_id) discard_scan(ESP_ERR_INVALID_STATE);
}
}  // namespace detail

esp_err_t scan(ScanResult& result)
{
    result = {};
    uint32_t id = 0;
    portENTER_CRITICAL(&lock);
    if (available && phase == ScanPhase::idle && detail::reserve_radio())
    {
        id = scan_id = allocate_id();
        set_enabled(true);
        phase = ScanPhase::requested;
    }
    portEXIT_CRITICAL(&lock);
    if (!id) return ESP_ERR_INVALID_STATE;
    const auto deadline = esp_timer_get_time() + 12000000;
    while (true)
    {
        esp_err_t error = ESP_OK;
        bool done = true;
        const bool expired = esp_timer_get_time() >= deadline;
        portENTER_CRITICAL(&lock);
        if (!available || scan_id != id)
            error = ESP_ERR_INVALID_STATE;
        else if (phase == ScanPhase::done)
        {
            result = results;
            error = scan_error;
            phase = ScanPhase::idle;
        }
        else if (expired)
        {
            error = ESP_ERR_TIMEOUT;
            if (phase == ScanPhase::requested) detail::release_radio();
            phase = phase == ScanPhase::running ? ScanPhase::abandoned : ScanPhase::idle;
        }
        else
            done = false;
        portEXIT_CRITICAL(&lock);
        if (done) return error;
        vTaskDelay(pdMS_TO_TICKS(25));
    }
}

}  // namespace c3::network
