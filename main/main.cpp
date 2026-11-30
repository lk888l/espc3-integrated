#include <memory>
#include <utility>

#include "app_manager.hpp"
#include "c3/board.hpp"
#include "c3/device_app.hpp"
#include "c3/network.hpp"
#include "c3/ota.hpp"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

namespace
{
constexpr char tag[] = "main";
constexpr int64_t trial_timeout_us = 30'000'000;

// A reset while PENDING_VERIFY makes the bootloader select the last valid
// image. Arm this before module startup, which may itself block.
esp_timer_handle_t arm_trial_timeout()
{
    esp_timer_create_args_t args{};
    args.name = "boot_trial";
    // This timer is created only for a pending image. It must remain able to
    // reset the chip even when another task is stuck while accessing flash.
    args.callback = [](void*) { esp_restart(); };
    esp_timer_handle_t timer = nullptr;
    if (esp_timer_create(&args, &timer) != ESP_OK) return nullptr;
    if (esp_timer_start_once(timer, trial_timeout_us) == ESP_OK) return timer;
    esp_timer_delete(timer);
    return nullptr;
}
void finish_trial(esp_timer_handle_t timer, bool healthy)
{
    if (!healthy) ESP_LOGE(tag, "New firmware failed its local startup checks. Rolling back.");
    if (!c3::ota::confirm_boot(healthy))
    {
        ESP_LOGE(tag, "OTA boot confirmation or rollback failed; inspect partition and NVS state via USB.");
        if (healthy && c3::ota::pending_boot()) c3::ota::confirm_boot(false);
    }
    if (timer)
    {
        esp_timer_stop(timer);
        esp_timer_delete(timer);
    }
}
bool check_local_health(c3::device::Runtime& runtime, app::AppManager& manager)
{
    nvs_stats_t stats{};
    if (nvs_get_stats(nullptr, &stats) != ESP_OK) return false;
    using Runtime = c3::device::Runtime;
    uint32_t required = Runtime::input_check | Runtime::ui_check | Runtime::storage_check;
    if (c3::network::enabled_requested()) required |= Runtime::http_check;
    runtime.boot_checks = required;
    const auto until = esp_timer_get_time() + 8'000'000;
    while (runtime.boot_checks.load() && esp_timer_get_time() < until)
    {
        manager.process_all();
        if (!c3::network::enabled_requested()) runtime.passed_boot_check(Runtime::http_check);
        vTaskDelay(pdMS_TO_TICKS(25));
    }
#if CONFIG_C3_OTA_TEST_FAIL_SELFTEST
    ESP_LOGW(tag, "Fault injection: refusing trial firmware");
    return false;
#else
    return manager.is_running() && !runtime.boot_checks.load();
#endif
}
}
extern "C" void app_main()
{
    const bool trial = c3::ota::pending_boot();
    auto* timer = trial ? arm_trial_timeout() : nullptr;
    if (trial && !timer)
    {
        finish_trial(nullptr, false);
        return;
    }
    c3::device::Runtime runtime;
    app::AppManager manager;
    const auto add = [&](std::unique_ptr<AppModule> module)
    {
        const auto result = manager.register_module(std::move(module));
        if (!result) ESP_LOGE(tag, "module registration failed (%u)", unsigned(result.status));
        return bool(result);
    };
    if (!add(c3::device::create_storage(runtime)) || !add(c3::device::create_network()) ||
        !add(c3::device::create_ota()) ||
        !add(c3::device::create_probe()) || !add(c3::device::create_pc_monitor()) ||
        !add(c3::device::create_input(runtime)) ||
        !add(c3::device::create_ui(runtime)) || !add(c3::device::create_ble_management(runtime)) ||
        !add(c3::device::create_console(runtime)) ||
        !add(c3::device::create_local_api(runtime)))
    {
        if (trial) finish_trial(timer, false);
        return;
    }
    const auto result = manager.initialize_all();
    if (!result)
    {
        if (trial) finish_trial(timer, false);
        ESP_LOGE(tag, "initialization failed at %.*s (%u)", int(result.module_name.size()),
                 result.module_name.data(), unsigned(result.status));
        if (!manager.has_cleanup_failure()) return;
        ESP_LOGE(tag, "cleanup incomplete: retaining modules and task-owned resources");
    }
    else
    {
        if (trial) finish_trial(timer, check_local_health(runtime, manager));
        ESP_LOGI(tag, "C3 GameBox started; SPI2 SCK=%d MOSI=%d CS=%d; SWD CLK=%d IO=%d",
                 CONFIG_C3_OLED_SCLK, CONFIG_C3_OLED_MOSI, CONFIG_C3_OLED_CS, CONFIG_C3_SWD_CLK,
                 CONFIG_C3_SWD_IO);
    }
    while (true)
    {
        manager.process_all();
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}
