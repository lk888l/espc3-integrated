#include <algorithm>
#include <array>
#include <cstdio>
#include <new>

#include "app_task.hpp"
#include "c3/ble_transport.hpp"
#include "c3/board.hpp"
#include "c3/device_app.hpp"
#include "c3/network.hpp"
#include "c3/ota.hpp"
#include "c3/ota_https.hpp"
#include "c3/ota_window.hpp"
#include "c3/pairing.hpp"
#include "c3/oled.hpp"
#include "c3/probe.hpp"
#include "c3/pc_monitor_service.hpp"
#include "c3/piano_audio.hpp"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "soc/gpio_struct.h"

namespace c3::device
{
namespace
{
constexpr char tag[] = "device";
uint32_t now_ms() { return uint32_t(esp_timer_get_time() / 1000); }
void pace(TickType_t& next, TickType_t period, std::atomic<uint32_t>* late = nullptr)
{
    const auto current = xTaskGetTickCount();
    if (int32_t(current - next) >= int32_t(period))
    {
        if (late) late->fetch_add(1);
        next = current;  // discard missed periods, keep other tasks runnable
    }
    vTaskDelayUntil(&next, period);
}
class StorageTask final : public AppTask
{
   public:
    explicit StorageTask(Runtime& r) : AppTask("settings", 3072, 1, 0), runtime_(r) {}

   private:
    Runtime& runtime_;
    bool pending_ = false;
    Settings latest_{};
    uint32_t changed_ = 0;
    uint8_t saved_pet_style_ = 0;
    bool pet_pending_ = false;
    uint32_t pet_changed_ = 0;
    void save_pet_style()
    {
        if (!pet_pending_) return;
        nvs_handle_t handle;
        auto result = nvs_open("pet", NVS_READWRITE, &handle);
        if (result == ESP_OK)
        {
            result = nvs_set_u8(handle, "style", saved_pet_style_);
            if (result == ESP_OK) result = nvs_commit(handle);
            nvs_close(handle);
        }
        if (result == ESP_OK) pet_pending_ = false;
        else
        {
            ESP_LOGW(tag, "pet style save failed: %s", esp_err_to_name(result));
            pet_changed_ = now_ms();
        }
    }
    void flush()
    {
        if (!pending_) return;
        const uint8_t record[] = {1, uint8_t(latest_.motion), latest_.brightness,
                                  uint8_t(latest_.header)};
        nvs_handle_t handle;
        auto result = nvs_open("display", NVS_READWRITE, &handle);
        if (result == ESP_OK)
        {
            result = nvs_set_blob(handle, "settings", record, sizeof(record));
            if (result == ESP_OK) result = nvs_commit(handle);
            nvs_close(handle);
        }
        if (result != ESP_OK)
        {
            ESP_LOGE(tag, "settings save failed: %s; retrying", esp_err_to_name(result));
            changed_ = now_ms();
        }
        else
            pending_ = false;
    }
    void accept(const SettingsWrite& write)
    {
        if (!write.value.valid()) return;
        latest_ = write.value;
        pending_ = true;
        changed_ = now_ms();
        if (write.ticket)
        {
            flush();
            const SettingsResult result{write.ticket, !pending_};
            xQueueOverwrite(runtime_.settings_results, &result);
        }
    }
    void main() override
    {
        saved_pet_style_ = runtime_.pet_style.load();
        while (!should_exit())
        {
            SettingsWrite next;
            if (xQueueReceive(runtime_.settings, &next, pdMS_TO_TICKS(25)) == pdTRUE)
                accept(next);
            if (pending_ && now_ms() - changed_ >= 750) flush();
            const auto style = runtime_.pet_style.load();
            if (style != saved_pet_style_)
            {
                saved_pet_style_ = style;
                pet_pending_ = true;
                pet_changed_ = now_ms();
            }
            if (pet_pending_ && now_ms() - pet_changed_ >= 750) save_pet_style();
            runtime_.passed_boot_check(Runtime::storage_check);
        }
        SettingsWrite next;
        while (xQueueReceive(runtime_.settings, &next, 0) == pdTRUE) accept(next);
        flush();
        save_pet_style();
    }
};
class StorageModule final : public AppModule
{
   public:
    explicit StorageModule(Runtime& r) : runtime_(r), task_(r) {}
    std::string_view name() const override { return "storage"; }

   private:
    Runtime& runtime_;
    StorageTask task_;
    bool on_initialize() override
    {
        const auto result = nvs_flash_init();
        if (result != ESP_OK)
        {
            ESP_LOGE(tag, "NVS initialization failed: %s", esp_err_to_name(result));
            return false;
        }
        runtime_.settings = xQueueCreate(4, sizeof(SettingsWrite));
        runtime_.settings_results = xQueueCreate(1, sizeof(SettingsResult));
        if (!runtime_.settings || !runtime_.settings_results)
            return false;
        nvs_handle_t handle;
        if (nvs_open("display", NVS_READONLY, &handle) == ESP_OK)
        {
            uint8_t record[4]{};
            std::size_t size = sizeof(record);
            const auto read = nvs_get_blob(handle, "settings", record, &size);
            nvs_close(handle);
            Settings loaded{record[0], Motion(record[1]), record[2], Header(record[3])};
            if (read == ESP_OK && size == sizeof(record) && loaded.valid())
                runtime_.initial_settings = loaded;
        }
        if (nvs_open("pet", NVS_READONLY, &handle) == ESP_OK)
        {
            uint8_t style = 0;
            if (nvs_get_u8(handle, "style", &style) == ESP_OK && style <= 4)
                runtime_.pet_style = style;
            std::size_t size = 0;
            if (nvs_get_blob(handle, "pack", nullptr, &size) == ESP_OK &&
                size >= 64 && size <= PetPack::max_bytes)
            {
                auto bytes = std::unique_ptr<uint8_t[]>(new (std::nothrow) uint8_t[size]);
                auto pack = std::unique_ptr<PetPack>(new (std::nothrow) PetPack);
                if (bytes && pack && nvs_get_blob(handle, "pack", bytes.get(), &size) == ESP_OK &&
                    pack->decode(std::span<const uint8_t>(bytes.get(), size)))
                    runtime_.pet_pack = std::move(pack);
                else
                    ESP_LOGW(tag, "invalid or unreadable custom pet; using built-in style");
            }
            nvs_close(handle);
        }
        if (runtime_.pet_style == 4 && !runtime_.pet_pack) runtime_.pet_style = 0;
        return task_.start();
    }
    bool on_deinitialize() override
    {
        if (!task_.stop()) return false;
        for (auto* queue : {&runtime_.settings, &runtime_.settings_results})
        {
            if (*queue) vQueueDelete(*queue);
            *queue = nullptr;
        }
        return true;
    }
};
class NetworkModule final : public AppModule
{
   public:
    std::string_view name() const override { return "network"; }

   private:
    bool on_initialize() override { return network::initialize() == ESP_OK; }
    bool on_deinitialize() override { return network::deinitialize(); }
};
class ProbeModule final : public AppModule
{
   public:
    std::string_view name() const override { return "wifi_dap"; }

   private:
    bool on_initialize() override { return dap::initialize() == ESP_OK; }
    bool on_deinitialize() override { return dap::deinitialize(); }
};
class OtaModule final : public AppModule
{
   public:
    std::string_view name() const override { return "ota"; }

   private:
    bool on_initialize() override { return ota::initialize_with_https(); }
    bool on_deinitialize() override
    {
        ota_window::close();
        ota::deinitialize();
        return true;
    }
};
class PcMonitorModule final : public AppModule
{
   public:
    std::string_view name() const override { return "pc_monitor"; }

   private:
    bool on_initialize() override { return pc::initialize() == ESP_OK; }
    bool on_deinitialize() override { return pc::deinitialize(); }
};
class InputTask final : public AppTask
{
   public:
    explicit InputTask(Runtime& r) : AppTask("buttons", 3072, 6, 0), runtime_(r) {}

   private:
    Runtime& runtime_;
    void main() override
    {
        ButtonBank bank;
        std::array<KeyEvent, 32> events{};
        TickType_t next = xTaskGetTickCount();
        while (!should_exit())
        {
            // Read all physical levels in one C3 register access.
            const uint32_t levels = GPIO.in.data;
            uint8_t pressed = 0;
            for (unsigned i = 0; i < board::keys.size(); ++i)
                if (board::keys[i] >= 0 && !(levels & (1U << unsigned(board::keys[i]))))
                    pressed |= uint8_t(1U << i);
            const uint16_t enter_window = runtime_.ui_snapshot().view == View::tetris
                                              ? tetris_double_click_ms : 0;
            const auto count = bank.sample(pressed, now_ms(), events, enter_window);
            runtime_.stable_keys = bank.stable_mask();
            runtime_.passed_boot_check(Runtime::input_check);
            runtime_.key_events.fetch_add(count);
            for (unsigned i = 0; i < count; ++i)
            {
                const auto gesture = events[i].gesture;
                const bool optional = gesture == Gesture::repeat || gesture == Gesture::click ||
                                      gesture == Gesture::double_click;
                if ((optional && uxQueueSpacesAvailable(runtime_.keys) <= 8) ||
                    xQueueSend(runtime_.keys, &events[i], 0) != pdTRUE)
                    runtime_.key_drops.fetch_add(1);
            }
            pace(next, pdMS_TO_TICKS(CONFIG_C3_INPUT_PERIOD_MS), &runtime_.input_late);
        }
    }
};
class InputModule final : public AppModule
{
   public:
    explicit InputModule(Runtime& r) : runtime_(r), task_(r) {}
    std::string_view name() const override { return "input"; }

   private:
    Runtime& runtime_;
    InputTask task_;
    bool on_initialize() override
    {
        runtime_.keys = xQueueCreate(64, sizeof(KeyEvent));
        if (!runtime_.keys) return false;
        uint64_t bits = 0;
        for (const auto pin : board::keys)
            if (pin >= 0) bits |= 1ULL << unsigned(pin);
        if (bits)
        {
            gpio_config_t pins{};
            pins.pin_bit_mask = bits;
            pins.mode = GPIO_MODE_INPUT;
            pins.pull_up_en = GPIO_PULLUP_ENABLE;
            if (gpio_config(&pins) != ESP_OK) return false;
        }
        return task_.start();
    }
    bool on_deinitialize() override
    {
        if (!task_.stop()) return false;
        for (const auto pin : board::keys)
            if (pin >= 0) gpio_reset_pin(gpio_num_t(pin));
        if (runtime_.keys)
        {
            vQueueDelete(runtime_.keys);
            runtime_.keys = nullptr;
        }
        return true;
    }
};
class UiTask final : public AppTask
{
   public:
    UiTask(Runtime& r, Oled& oled, PianoAudio& audio)
        : AppTask("oled_ui", 8192, 4, 0), runtime_(r), oled_(oled), audio_(audio) {}

   private:
    Runtime& runtime_;
    Oled& oled_;
    PianoAudio& audio_;
    Frame frame_{};
    bool settings_dirty_ = false;
    bool effects(Model& model, uint32_t save_ticket = 0)
    {
        const auto flags = model.take_effects();
        if (flags & stop_probe) dap::enable(false);
        if (flags & toggle_wifi)
        {
            const bool enabled = !network::enabled_requested();
            if (!enabled)
            {
                dap::enable(false);
                model.probe_stopped();
                ota_window::close();
            }
            network::set_enabled(enabled);
        }
        if (flags & sync_time) network::sync_time();
        if ((flags & pair_client) && network::enabled_requested()) pairing::open();
        if (flags & revoke_clients) pairing::revoke_all();
        if (flags & toggle_ota_window)
        {
            if (ota_window::current().ok) ota_window::close();
            else ota_window::open();
        }
        uint32_t job;
        if (flags & check_ota) ota::check_https(job);
        if (flags & install_ota) ota::start_https(job);
        if (flags & set_probe_clock) dap::set_clock_limit(model.probe_clock());
        if (flags & start_probe)
        {
            network::set_enabled(true);
            dap::set_clock_limit(model.probe_clock());
            dap::enable(true);
        }
        if ((flags & save_settings) || save_ticket) settings_dirty_ = true;
        if (settings_dirty_)
        {
            const SettingsWrite write{model.settings(), save_ticket};
            settings_dirty_ = xQueueSend(runtime_.settings, &write, 0) != pdTRUE;
        }
        return !settings_dirty_;
    }
    void main() override
    {
        Model model(runtime_.initial_settings);
        model.pet().set_custom(runtime_.pet_pack.get());
        model.pet().select(runtime_.pet_style.load(), now_ms());
        TickType_t next = xTaskGetTickCount();
        uint32_t network_at = now_ms() - 250, recover_at = 0, backoff = 100;
        bool broken = false;
        Telemetry telemetry;
        while (!should_exit())
        {
            const uint32_t now = now_ms();
            std::array<UiReply, 4> replies{};
            unsigned reply_count = 0;
            for (; reply_count < replies.size(); ++reply_count)
            {
                UiRequest request;
                if (xQueueReceive(runtime_.ui_requests, &request, 0) != pdTRUE) break;
                bool ok = true;
                switch (request.operation)
                {
                    case UiOperation::open_pet:
                        ok = model.pet().select(request.value, now);
                        if (ok)
                        {
                            model.open(View::pet);
                            if (request.action != PetAction::count) model.pet().act(request.action, now);
                        }
                        break;
                    case UiOperation::pet_action:
                        ok = model.view() == View::pet && request.value < unsigned(PetAction::count);
                        if (ok) model.pet().act(PetAction(request.value), now);
                        break;
                    case UiOperation::close_pet:
                        if (model.view() == View::pet) model.open(View::home, false);
                        break;
                    case UiOperation::install_pet:
                        ok = request.pack != nullptr;
                        if (ok)
                        {
                            runtime_.pet_pack.reset(request.pack);
                            model.pet().set_custom(runtime_.pet_pack.get());
                            model.pet().select(4, now);
                            model.open(View::pet);
                        }
                        break;
                    case UiOperation::settings:
                    {
                        Settings next = model.settings();
                        const auto& patch = request.display;
                        if (patch.motion >= 0) next.motion = Motion(patch.motion);
                        if (patch.brightness >= 0) next.brightness = uint8_t(patch.brightness);
                        if (patch.header >= 0) next.header = Header(patch.header);
                        ok = next.valid() && (!request.confirm_save || uxQueueSpacesAvailable(runtime_.settings));
                        if (ok)
                        {
                            model.set_settings(next);
                            // The UI is the only writer. Enqueue this exact snapshot before
                            // processing subsequent HTTP requests or physical key events.
                            if (request.confirm_save) ok = effects(model, request.id);
                        }
                        break;
                    }
                }
                replies[reply_count] = {request.id, ok};
            }
            for (unsigned i = 0; i < 64; ++i)
            {
                KeyEvent event;
                if (xQueueReceive(runtime_.keys, &event, 0) != pdTRUE) break;
                model.handle(event);
            }
            model.tick(now);
            audio_.update(model.view() == View::piano && model.game_status() == GameStatus::playing,
                          model.game().note(), model.game().note_sequence(), now);
            effects(model);
            if (!network::enabled_requested())
            {
                dap::enable(false);
                model.probe_stopped();
            }
            if (now - network_at >= 250)
            {
                telemetry = network::snapshot();
                telemetry.pairing_code = pairing::visible_code();
                telemetry.pc = pc::snapshot();
                if (model.view() == View::firmware_update || model.view() == View::about)
                {
                    const auto ticket = ota_window::current();
                    const auto status = ota::status();
                    auto& update = telemetry.ota;
                    std::snprintf(update.code, sizeof(update.code), "%s", ticket.code);
                    std::snprintf(update.state, sizeof(update.state), "%s", status.state);
                    std::snprintf(update.error, sizeof(update.error), "%s", status.error);
                    std::snprintf(update.running, sizeof(update.running), "%s", status.running);
                    std::snprintf(update.available, sizeof(update.available), "%s", status.available_version);
                    update.seconds = ticket.remaining_seconds;
                    update.percent = status.size ? uint32_t(uint64_t(status.received) * 100 / status.size) : 0;
                    update.configured = status.https_configured;
                    update.busy = status.busy;
                }
                network_at = now;
            }
            telemetry.free_heap = esp_get_free_heap_size();
            telemetry.min_heap = esp_get_minimum_free_heap_size();
            telemetry.key_events = runtime_.key_events;
            telemetry.key_drops = runtime_.key_drops;
            telemetry.input_late = runtime_.input_late;
            telemetry.stable_keys = runtime_.stable_keys;
            telemetry.frames = oled_.frames;
            telemetry.skipped_frames = oled_.skipped;
            telemetry.display_errors = oled_.errors;
            telemetry.frame_us = oled_.last_us;
            const auto probe = dap::snapshot();
            telemetry.probe_ready = probe.ready;
            telemetry.probe_connected = probe.connected;
            telemetry.probe_swd = probe.swd;
            telemetry.probe_packets = probe.packets;
            telemetry.probe_errors = probe.errors;
            telemetry.probe_hz = probe.configured_hz;
            telemetry.probe_requested_hz = probe.requested_hz;
            telemetry.probe_limit_hz = probe.limit_hz;
            telemetry.probe_ack = probe.last_ack;
            telemetry.probe_error = probe.error;
            telemetry.swd_clk = CONFIG_C3_SWD_CLK;
            telemetry.swd_io = CONFIG_C3_SWD_IO;
            telemetry.swd_reset = CONFIG_C3_SWD_RESET;
            uint32_t pin = 0;
            const bool pairing_on_screen = ble::pairing_code(pin);
            if (pairing_on_screen)
            {
                Canvas canvas(frame_);
                canvas.clear();
                canvas.text(7, 5, "BLUETOOTH PAIRING");
                char digits[7];
                std::snprintf(digits, sizeof(digits), "%06u", unsigned(pin % 1000000));
                canvas.text(28, 23, digits, false, 2);
                canvas.text(13, 50, "ENTER ON PHONE");
            }
            else
                render(frame_, model, telemetry, now);
            if (broken && int32_t(now - recover_at) >= 0)
            {
                broken = oled_.recover(model.settings().contrast()) != ESP_OK;
                recover_at = now + backoff;
                backoff = std::min<uint32_t>(backoff * 2, 5000);
            }
            if (!broken)
            {
                const auto result = oled_.present(frame_, model.settings().contrast());
                if (result != ESP_OK)
                {
                    ESP_LOGW(tag, "OLED transfer failed: %s", esp_err_to_name(result));
                    broken = true;
                    recover_at = now + backoff;
                }
                else
                {
                    backoff = 100;
                    runtime_.passed_boot_check(Runtime::ui_check);
                }
            }
            runtime_.publish_ui({model.view(), model.selected(model.view()), model.settings(),
                                 model.motion().active(), model.event_count(), model.stopwatch_ms(),
                                 model.countdown_seconds(), model.stopwatch_running(),
                                 model.countdown_running(), model.game_index(),
                                 uint8_t(model.game_status()), model.game_lives(), model.game().note(),
                                 model.game_score(), model.game_steps(), model.game().note_sequence(),
                                 uint32_t(uxTaskGetStackHighWaterMark(nullptr)),
                                 model.game().tetris_rotation(), model.game().tetris_piece(),
                                 model.pet().style(), uint8_t(model.pet().action()),
                                 model.pet().sequence(),
                                 uint32_t(runtime_.pet_pack ? runtime_.pet_pack->size() : 0)},
                                model.view() == View::pet && !broken && !pairing_on_screen ? &frame_ : nullptr);
            runtime_.pet_style = model.pet().style();
            for (unsigned i = 0; i < reply_count; ++i)
                xQueueSend(runtime_.ui_replies, &replies[i], 0);
            runtime_.frames = oled_.frames;
            runtime_.skipped = oled_.skipped;
            runtime_.display_errors = oled_.errors;
            runtime_.frame_us = oled_.last_us;
            pace(next, pdMS_TO_TICKS(CONFIG_C3_UI_PERIOD_MS));
        }
        if (settings_dirty_)
        {
            // Storage outlives the UI during reverse-order shutdown.
            const SettingsWrite write{model.settings(), 0};
            xQueueSend(runtime_.settings, &write, portMAX_DELAY);
        }
        dap::enable(false);
        audio_.stop();
    }
};
class UiModule final : public AppModule
{
   public:
    explicit UiModule(Runtime& r) : runtime_(r), task_(r, oled_, audio_) {}
    std::string_view name() const override { return "ui"; }

   private:
    Runtime& runtime_;
    Oled oled_;
    PianoAudio audio_;
    UiTask task_;
    bool on_initialize() override
    {
        runtime_.ui_requests = xQueueCreate(4, sizeof(UiRequest));
        runtime_.ui_replies = xQueueCreate(4, sizeof(UiReply));
        runtime_.ui_sender = xSemaphoreCreateMutex();
        if (!runtime_.ui_requests || !runtime_.ui_replies || !runtime_.ui_sender) return false;
        return oled_.initialize(runtime_.initial_settings.contrast()) == ESP_OK &&
               audio_.initialize() && task_.start();
    }
    bool on_deinitialize() override
    {
        if (!task_.stop()) return false;
        if (runtime_.ui_requests)
        {
            UiRequest request;
            while (xQueueReceive(runtime_.ui_requests, &request, 0) == pdTRUE)
                delete request.pack;
            vQueueDelete(runtime_.ui_requests);
            runtime_.ui_requests = nullptr;
        }
        if (runtime_.ui_replies)
        {
            vQueueDelete(runtime_.ui_replies);
            runtime_.ui_replies = nullptr;
        }
        if (runtime_.ui_sender)
        {
            vSemaphoreDelete(runtime_.ui_sender);
            runtime_.ui_sender = nullptr;
        }
        audio_.deinitialize();
        return oled_.deinitialize();
    }
};
}  // namespace
std::unique_ptr<AppModule> create_storage(Runtime& r) { return std::make_unique<StorageModule>(r); }
std::unique_ptr<AppModule> create_network() { return std::make_unique<NetworkModule>(); }
std::unique_ptr<AppModule> create_ota() { return std::make_unique<OtaModule>(); }
std::unique_ptr<AppModule> create_probe() { return std::make_unique<ProbeModule>(); }
std::unique_ptr<AppModule> create_pc_monitor() { return std::make_unique<PcMonitorModule>(); }
std::unique_ptr<AppModule> create_input(Runtime& r) { return std::make_unique<InputModule>(r); }
std::unique_ptr<AppModule> create_ui(Runtime& r) { return std::make_unique<UiModule>(r); }
}  // namespace c3::device
