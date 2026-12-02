#include <cstring>
#include "c3/ble_ota.hpp"
#include "c3/ota.hpp"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs_flash.h"

extern "C" {
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
void ble_store_config_init(void);
}

namespace
{
constexpr char name[] = "C3-BLE-OTA";
constexpr char tag[] = "ota_demo";
StaticSemaphore_t startup_storage;
SemaphoreHandle_t advertising_started;
uint8_t address_type;

int gap_event(ble_gap_event* event, void*);

int advertise()
{
    ble_uuid128_t service{};
    service.u.type = BLE_UUID_TYPE_128;
    std::memcpy(service.value, c3::ble_ota::service_uuid_le, sizeof service.value);
    ble_hs_adv_fields fields{};
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.uuids128 = &service;
    fields.num_uuids128 = fields.uuids128_is_complete = 1;
    int rc = ble_gap_adv_set_fields(&fields);
    if (rc) return rc;
    ble_hs_adv_fields scan{};
    scan.name = reinterpret_cast<const uint8_t*>(name);
    scan.name_len = sizeof(name) - 1;
    scan.name_is_complete = 1;
    rc = ble_gap_adv_rsp_set_fields(&scan);
    if (rc) return rc;
    ble_gap_adv_params params{};
    params.conn_mode = BLE_GAP_CONN_MODE_UND;
    params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    return ble_gap_adv_start(address_type, nullptr, BLE_HS_FOREVER, &params, gap_event, nullptr);
}

void restart_advertising()
{
    const int rc = advertise();
    if (rc) ESP_LOGE(tag, "Advertising failed (%d)", rc);
    else xSemaphoreGive(advertising_started);
}

int gap_event(ble_gap_event* event, void*)
{
    c3::ble_ota::on_gap_event(*event);
    switch (event->type)
    {
        case BLE_GAP_EVENT_CONNECT:
            if (event->connect.status) restart_advertising();
            else
            {
                const int rc = ble_gap_security_initiate(event->connect.conn_handle);
                if (rc && rc != BLE_HS_EALREADY)
                    ble_gap_terminate(event->connect.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
            }
            break;
        case BLE_GAP_EVENT_PASSKEY_ACTION:
        {
            const auto conn = event->passkey.conn_handle;
            ble_sm_io io{};
            io.action = BLE_SM_IOACT_DISP;
            io.passkey = esp_random() % 1000000;
            if (event->passkey.params.action != io.action || ble_sm_inject_io(conn, &io))
                ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
            else ESP_LOGI(tag, "Pairing PIN: %06lu", static_cast<unsigned long>(io.passkey));
            break;
        }
        case BLE_GAP_EVENT_ENC_CHANGE:
            if (event->enc_change.status)
                ble_gap_terminate(event->enc_change.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
            break;
        case BLE_GAP_EVENT_REPEAT_PAIRING:
            // An existing bond may only be replaced through a fresh authenticated pairing.
        {
            const auto& attempt = event->repeat_pairing;
            ble_gap_conn_desc desc{};
            if (!attempt.new_sc || !attempt.new_authenticated || !attempt.new_bonding || attempt.new_key_size != 16 ||
                ble_gap_conn_find(attempt.conn_handle, &desc) || ble_store_util_delete_peer(&desc.peer_id_addr))
                return BLE_GAP_REPEAT_PAIRING_IGNORE;
            return BLE_GAP_REPEAT_PAIRING_RETRY;
        }
        case BLE_GAP_EVENT_DISCONNECT:
            restart_advertising();
            break;
    }
    return 0;
}

void on_sync()
{
    if (ble_hs_util_ensure_addr(0) || ble_hs_id_infer_auto(0, &address_type)) return;
    restart_advertising();
}

bool start()
{
    if (nvs_flash_init() != ESP_OK || !c3::ota::initialize() || nimble_port_init() != ESP_OK) return false;
    advertising_started = xSemaphoreCreateBinaryStatic(&startup_storage);
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = [](int) { c3::ble_ota::reset_link(); };
    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_DISP_ONLY;
    ble_hs_cfg.sm_sc = ble_hs_cfg.sm_mitm = ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_our_key_dist = ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    ble_store_config_init();
    ble_svc_gap_init();
    ble_svc_gatt_init();
    if (ble_svc_gap_device_name_set(name) || c3::ble_ota::register_service() != ESP_OK) return false;
    nimble_port_freertos_init([](void*) { nimble_port_run(); nimble_port_freertos_deinit(); });
    return xSemaphoreTake(advertising_started, pdMS_TO_TICKS(5000)) == pdTRUE;
}
}

extern "C" void app_main()
{
    // A reset before confirmation also rolls back a trial image whose self-test hangs.
    const bool trial = c3::ota::pending_boot();
    esp_timer_handle_t deadline{};
    if (trial)
    {
        esp_timer_create_args_t args{};
        args.callback = [](void*) { esp_restart(); };
        args.name = "ota_trial";
        ESP_ERROR_CHECK(esp_timer_create(&args, &deadline));
        ESP_ERROR_CHECK(esp_timer_start_once(deadline, 30000000));
    }
    const bool healthy = start();
    if (trial) ESP_ERROR_CHECK(c3::ota::confirm_boot(healthy) ? ESP_OK : ESP_FAIL);
    if (deadline)
    {
        ESP_ERROR_CHECK(esp_timer_stop(deadline));
        ESP_ERROR_CHECK(esp_timer_delete(deadline));
    }
    if (!healthy) ESP_LOGE(tag, "Startup failed; check NVS, BLE and the partition table");
    else ESP_LOGI(tag, "%s ready, running %s", name, c3::ota::status().running);
}
