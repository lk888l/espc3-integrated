#include "c3/ble_transport.hpp"
#include "c3/ble_ota.hpp"

#include <atomic>
#include <cstdio>
#include <cstring>

#include "esp_log.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "sdkconfig.h"

#if !CONFIG_BT_NIMBLE_NVS_PERSIST || !CONFIG_BT_NIMBLE_SM_SC_ONLY || CONFIG_BT_NIMBLE_SM_LEGACY || \
    CONFIG_BT_NIMBLE_SM_SC_DEBUG_KEYS || CONFIG_BT_NIMBLE_SM_LVL != 4
#error "GameBox BLE requires persistent authenticated Secure Connections; see sdkconfig.defaults"
#endif
static_assert(CONFIG_BT_NIMBLE_MAX_CONNECTIONS == 1, "GameBox BLE owns one active connection");

extern "C"
{
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
    void ble_store_config_init(void);
}

namespace c3::ble
{
namespace
{
constexpr char tag[] = "ble";
constexpr uint32_t no_passkey = UINT32_MAX;
constexpr int64_t pairing_timeout_us = 60'000'000;
constexpr int64_t fragment_timeout_us = 5'000'000;
constexpr int64_t send_timeout_us = 10'000'000;

constexpr ble_uuid128_t uuid(uint8_t characteristic)
{
    return BLE_UUID128_INIT(0x00, 0xc3, 0x40, 0xc3, 0xd1, 0x7b, 0x37, 0x9e, 0x63, 0x4c, 0x15, 0x1b,
                            characteristic, 0x00, 0x51, 0x7f);
}
constexpr auto service_uuid = uuid(1), rx_uuid = uuid(2), tx_uuid = uuid(3);

// The host is the only producer of requests and the only caller of GAP/GATT at runtime.
// The worker exchanges bounded messages through this mailbox. Its session number changes
// whenever a connection or subscription is lost, including controller resets.
enum class Phase
{
    idle,
    assembling,
    ready,
    handling,
    sending
};
struct Mailbox
{
    Phase phase = Phase::idle;
    uint32_t session = 0;
    uint8_t id = 0;
    wire::Decoder decoder;
    ReplyBuffer output{};
    size_t output_len = 0, sent = 0;
    int64_t deadline = 0;
} mailbox;
portMUX_TYPE mailbox_mux = portMUX_INITIALIZER_UNLOCKED;
class MailboxLock
{
   public:
    MailboxLock() { portENTER_CRITICAL(&mailbox_mux); }
    ~MailboxLock() { portEXIT_CRITICAL(&mailbox_mux); }
};

// Called while holding mailbox_mux.
void clear_message()
{
    // A disconnected worker can still be formatting an old response. The host owns the
    // buffer only after a successful publish, including when a session is invalidated.
    if (mailbox.phase == Phase::sending)
        std::memset(mailbox.output.data(), 0, mailbox.output_len);
    mailbox.phase = Phase::idle;
    mailbox.decoder.reset();
    mailbox.id = 0;
    mailbox.output_len = mailbox.sent = 0;
}

std::atomic<uint32_t> passkey{no_passkey};
std::atomic<bool> stopping{true};
enum class Forget
{
    idle,
    requested,
    running,
    success,
    failed
};
std::atomic<Forget> forget{Forget::idle};
SemaphoreHandle_t request_ready = nullptr, startup = nullptr, host_exited = nullptr;
StaticSemaphore_t request_storage{}, startup_storage{}, exit_storage{};
bool port_initialized = false, timer_initialized = false, host_started = false;
bool host_stop_requested = false;
std::atomic<bool> advertised_on_start{false};
ble_npl_callout timer{};
uint8_t address_type = 0;
char device_name[20]{};
uint16_t tx_handle = 0, connection = BLE_HS_CONN_HANDLE_NONE;
bool subscribed = false, authenticated = false, synced = false;
int64_t pairing_deadline = 0;
constexpr uint8_t gatt_layout = 2;  // management service followed by BLE OTA v1
bool announce_layout = false;

bool needs_layout_notice()
{
    nvs_handle_t nvs;
    if (nvs_open("c3_ble", NVS_READONLY, &nvs) != ESP_OK) return true;
    uint8_t value = 0;
    const auto rc = nvs_get_u8(nvs, "gatt_layout", &value);
    nvs_close(nvs);
    return rc != ESP_OK || value != gatt_layout;
}

void remember_layout()
{
    nvs_handle_t nvs;
    auto rc = nvs_open("c3_ble", NVS_READWRITE, &nvs);
    if (rc == ESP_OK)
    {
        rc = nvs_set_u8(nvs, "gatt_layout", gatt_layout);
        if (rc == ESP_OK) rc = nvs_commit(nvs);
        nvs_close(nvs);
    }
    if (rc != ESP_OK) ESP_LOGW(tag, "Will repeat GATT layout announcement on next boot");
}

void invalidate_requests()
{
    MailboxLock lock;
    clear_message();
    if (++mailbox.session == 0) ++mailbox.session;
}

void reset_link()
{
    connection = BLE_HS_CONN_HANDLE_NONE;
    subscribed = authenticated = false;
    pairing_deadline = 0;
    passkey = no_passkey;
    invalidate_requests();
}

int accept_frame(const uint8_t* frame, size_t size, bool& completed)
{
    MailboxLock lock;
    if (mailbox.phase != Phase::idle && mailbox.phase != Phase::assembling)
        return BLE_ATT_ERR_INSUFFICIENT_RES;
    const auto result = mailbox.decoder.append(frame, size);
    if (result == wire::Result::invalid_frame || result == wire::Result::invalid_size)
    {
        clear_message();
        return result == wire::Result::invalid_size ? BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN
                                                    : BLE_ATT_ERR_VALUE_NOT_ALLOWED;
    }
    completed = result == wire::Result::complete;
    mailbox.phase = completed ? Phase::ready : Phase::assembling;
    mailbox.deadline = esp_timer_get_time() + fragment_timeout_us;
    return 0;
}

int access_characteristic(uint16_t handle, uint16_t, ble_gatt_access_ctxt* ctxt, void*)
{
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) return BLE_ATT_ERR_READ_NOT_PERMITTED;
    if (handle != connection || !authenticated || stopping) return BLE_ATT_ERR_INSUFFICIENT_AUTHEN;
    if (!subscribed) return BLE_ATT_ERR_UNLIKELY;
    uint8_t frame[wire::frame_bytes]{};
    const size_t size = OS_MBUF_PKTLEN(ctxt->om);
    if (size <= sizeof(frame) && os_mbuf_copydata(ctxt->om, 0, size, frame))
        return BLE_ATT_ERR_UNLIKELY;
    bool completed = false;
    const int rc = accept_frame(frame, size, completed);
    if (completed) xSemaphoreGive(request_ready);
    return rc;
}

const ble_gatt_chr_def characteristics[] = {
    {.uuid = &rx_uuid.u,
     .access_cb = access_characteristic,
     .arg = nullptr,
     .descriptors = nullptr,
     .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_ENC | BLE_GATT_CHR_F_WRITE_AUTHEN,
     .min_key_size = 16,
     .val_handle = nullptr,
     .cpfd = nullptr},
    {.uuid = &tx_uuid.u,
     .access_cb = access_characteristic,
     .arg = nullptr,
     .descriptors = nullptr,
     .flags = BLE_GATT_CHR_F_NOTIFY,
     .min_key_size = 0,
     .val_handle = &tx_handle,
     .cpfd = nullptr},
    {}};
const ble_gatt_svc_def services[] = {{.type = BLE_GATT_SVC_TYPE_PRIMARY,
                                      .uuid = &service_uuid.u,
                                      .includes = nullptr,
                                      .characteristics = characteristics},
                                     {}};

int gap_event(ble_gap_event*, void*);

int advertise()
{
    if (stopping || !synced || connection != BLE_HS_CONN_HANDLE_NONE || ble_gap_adv_active())
        return 0;
    ble_hs_adv_fields adv{};
    adv.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    adv.uuids128 = &service_uuid;
    adv.num_uuids128 = 1;  // management UUID identifies GameBox; discover OTA after connecting
    adv.uuids128_is_complete = 0;
    int rc = ble_gap_adv_set_fields(&adv);
    ble_hs_adv_fields scan{};
    scan.name = reinterpret_cast<const uint8_t*>(device_name);
    scan.name_len = std::strlen(device_name);
    scan.name_is_complete = 1;
    if (!rc) rc = ble_gap_adv_rsp_set_fields(&scan);
    ble_gap_adv_params params{};
    params.conn_mode = BLE_GAP_CONN_MODE_UND;
    params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    if (!rc)
        rc = ble_gap_adv_start(address_type, nullptr, BLE_HS_FOREVER, &params, gap_event, nullptr);
    if (rc) ESP_LOGW(tag, "advertising failed (%d)", rc);
    return rc;
}

void disconnect_link()
{
    ble_ota::reset_link();
    passkey = no_passkey;
    authenticated = false;
    invalidate_requests();
    if (connection != BLE_HS_CONN_HANDLE_NONE)
        ble_gap_terminate(connection, BLE_ERR_REM_USER_CONN_TERM);
}

int gap_event(ble_gap_event* event, void*)
{
    ble_ota::on_gap_event(*event);
    switch (event->type)
    {
        case BLE_GAP_EVENT_CONNECT:
        {
            if (event->connect.status) break;
            reset_link();
            connection = event->connect.conn_handle;
            pairing_deadline = esp_timer_get_time() + pairing_timeout_us;
            const int rc = ble_gap_security_initiate(connection);
            if (rc && rc != BLE_HS_EALREADY) disconnect_link();
            break;
        }
        case BLE_GAP_EVENT_REPEAT_PAIRING:
        {
            const auto& attempt = event->repeat_pairing;
            ble_gap_conn_desc desc{};
            if (attempt.conn_handle != connection || !attempt.new_sc ||
                !attempt.new_authenticated || !attempt.new_bonding || attempt.new_key_size != 16 ||
                ble_gap_conn_find(connection, &desc) ||
                ble_store_util_delete_peer(&desc.peer_id_addr))
                return BLE_GAP_REPEAT_PAIRING_IGNORE;
            // A phone which lost its own keys must prove physical access again.
            authenticated = false;
            invalidate_requests();
            pairing_deadline = esp_timer_get_time() + pairing_timeout_us;
            return BLE_GAP_REPEAT_PAIRING_RETRY;
        }
        case BLE_GAP_EVENT_PASSKEY_ACTION:
        {
            if (connection != event->passkey.conn_handle) break;
            if (event->passkey.params.action != BLE_SM_IOACT_DISP)
            {
                disconnect_link();
                break;
            }
            ble_sm_io io{};
            io.action = BLE_SM_IOACT_DISP;
            io.passkey = esp_random() % 1'000'000;
            passkey = io.passkey;
            if (ble_sm_inject_io(connection, &io)) disconnect_link();
            break;
        }
        case BLE_GAP_EVENT_ENC_CHANGE:
        {
            if (connection != event->enc_change.conn_handle) break;
            ble_gap_conn_desc desc{};
            passkey = no_passkey;
            authenticated = !event->enc_change.status && !ble_gap_conn_find(connection, &desc) &&
                            desc.sec_state.encrypted && desc.sec_state.authenticated &&
                            desc.sec_state.key_size == 16;
            if (!authenticated) disconnect_link();
            break;
        }
        case BLE_GAP_EVENT_SUBSCRIBE:
            if (event->subscribe.conn_handle == connection &&
                event->subscribe.attr_handle == tx_handle)
            {
                subscribed = event->subscribe.cur_notify;
                if (!subscribed) invalidate_requests();
            }
            break;
        case BLE_GAP_EVENT_DISCONNECT:
            reset_link();
            break;
        default:
            break;
    }
    return 0;
}

// One packet per invocation keeps the NimBLE host responsive. Pace retries when controller
// buffers are full and fail the connection if a partially transmitted reply cannot progress.
bool send_fragment()
{
    uint8_t frame[wire::frame_bytes]{};
    size_t packet_size;
    {
        MailboxLock lock;
        if (mailbox.phase != Phase::sending) return false;
        packet_size =
            wire::encode(frame, mailbox.id, {mailbox.output.data(), mailbox.output_len}, mailbox.sent);
    }
    if (!packet_size)
    {
        disconnect_link();
        return false;
    }
    auto* packet = ble_hs_mbuf_from_flat(frame, packet_size);
    const int rc = packet ? ble_gatts_notify_custom(connection, tx_handle, packet) : BLE_HS_ENOMEM;
    if (rc && rc != BLE_HS_ENOMEM && rc != BLE_HS_EBUSY && rc != BLE_HS_EAGAIN)
    {
        disconnect_link();
        return false;
    }
    if (!rc)
    {
        MailboxLock lock;
        mailbox.sent += packet_size - wire::header_bytes;
        mailbox.deadline = esp_timer_get_time() + send_timeout_us;
        if (mailbox.sent == mailbox.output_len) clear_message();
    }
    return true;
}

void maintain(ble_npl_event*)
{
    if (stopping || !synced) return;
    Forget pending = Forget::requested;
    if (forget.compare_exchange_strong(pending, Forget::running))
    {
        ble_addr_t peers[CONFIG_BT_NIMBLE_MAX_BONDS]{};
        int count = 0;
        bool ok = connection == BLE_HS_CONN_HANDLE_NONE &&
                  !ble_store_util_bonded_peers(peers, &count, CONFIG_BT_NIMBLE_MAX_BONDS);
        for (int i = 0; ok && i < count; ++i) ok = !ble_gap_unpair(&peers[i]);
        forget = ok ? Forget::success : Forget::failed;
    }
    uint32_t delay_ms = 100;
    if (connection == BLE_HS_CONN_HANDLE_NONE)
    {
        advertise();
        delay_ms = 500;
    }
    else
    {
        const auto now = esp_timer_get_time();
        bool expired = !authenticated && now >= pairing_deadline;
        {
            MailboxLock lock;
            if (mailbox.phase == Phase::assembling && now >= mailbox.deadline) clear_message();
            if (mailbox.phase == Phase::sending && now >= mailbox.deadline) expired = true;
        }
        if (expired)
            disconnect_link();
        else if (authenticated && subscribed && send_fragment())
            delay_ms = 8;
    }
    ble_npl_callout_reset(&timer, ble_npl_time_ms_to_ticks32(delay_ms));
}

void on_sync()
{
    const int addr_rc = ble_hs_util_ensure_addr(0);
    synced = !addr_rc && !ble_hs_id_infer_auto(0, &address_type);
    if (synced && announce_layout) ble_svc_gatt_changed(1, UINT16_MAX);
    advertised_on_start = synced && !advertise();
    if (synced) ble_npl_callout_reset(&timer, ble_npl_time_ms_to_ticks32(100));
    xSemaphoreGive(startup);
}

void on_reset(int reason)
{
    ble_ota::reset_link();
    synced = false;
    reset_link();
    ESP_LOGW(tag, "host reset (%d)", reason);
}

void host_main(void*)
{
    nimble_port_run();
    xSemaphoreGive(host_exited);
    vTaskDelete(nullptr);
}
}  // namespace

esp_err_t initialize()
{
    if (port_initialized) return ESP_ERR_INVALID_STATE;
    announce_layout = needs_layout_notice() || ota::pending_boot();
    request_ready = xSemaphoreCreateBinaryStatic(&request_storage);
    startup = xSemaphoreCreateBinaryStatic(&startup_storage);
    host_exited = xSemaphoreCreateBinaryStatic(&exit_storage);
    uint8_t address[6]{};
    esp_err_t rc = esp_read_mac(address, ESP_MAC_BT);
    if (rc != ESP_OK) return rc;
    std::snprintf(device_name, sizeof(device_name), "C3-GameBox-%02X%02X", address[4], address[5]);
    rc = nimble_port_init();
    if (rc != ESP_OK) return rc;
    port_initialized = true;
    reset_link();
    synced = advertised_on_start = false;
    stopping = false;
    ble_hs_cfg.reset_cb = on_reset;
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_DISP_ONLY;
    ble_hs_cfg.sm_mitm = ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    ble_store_config_init();
    ble_svc_gap_init();
    ble_svc_gatt_init();
    if (ble_svc_gap_device_name_set(device_name) || ble_gatts_count_cfg(services) ||
        ble_gatts_add_svcs(services))
        return ESP_FAIL;
    rc = ble_ota::register_service();
    if (rc != ESP_OK) return rc;
    if (ble_npl_callout_init(&timer, nimble_port_get_dflt_eventq(), maintain, nullptr) != 0)
        return ESP_ERR_NO_MEM;
    timer_initialized = true;
    if (xTaskCreate(host_main, "nimble_host", CONFIG_BT_NIMBLE_HOST_TASK_STACK_SIZE, nullptr,
                    configMAX_PRIORITIES - 4, nullptr) != pdPASS)
        return ESP_ERR_NO_MEM;
    host_started = true;
    if (xSemaphoreTake(startup, pdMS_TO_TICKS(5000)) != pdTRUE) return ESP_ERR_TIMEOUT;
    if (!advertised_on_start) return ESP_FAIL;
    if (announce_layout) remember_layout();
    ESP_LOGI(tag, "advertising %s", device_name);
    return ESP_OK;
}

bool deinitialize()
{
    stopping = true;
    passkey = no_passkey;
    if (host_started)
    {
        if (!host_stop_requested)
        {
            if (nimble_port_stop()) return false;
            host_stop_requested = true;
        }
        if (xSemaphoreTake(host_exited, pdMS_TO_TICKS(2000)) != pdTRUE) return false;
        host_started = host_stop_requested = false;
    }
    if (timer_initialized)
    {
        ble_npl_callout_stop(&timer);
        ble_npl_callout_deinit(&timer);
        timer_initialized = false;
    }
    ble_ota::shutdown();
    if (port_initialized && nimble_port_deinit() != ESP_OK) return false;
    port_initialized = false;
    reset_link();
    return true;
}

ReplyBuffer* receive(Request& request, uint32_t timeout_ms)
{
    if (stopping || xSemaphoreTake(request_ready, pdMS_TO_TICKS(timeout_ms)) != pdTRUE)
        return nullptr;
    MailboxLock lock;
    if (mailbox.phase != Phase::ready) return nullptr;
    request = mailbox.decoder.message;
    request.session = mailbox.session;
    mailbox.id = request.id;
    mailbox.decoder.reset();
    mailbox.phase = Phase::handling;
    return &mailbox.output;
}

bool publish_reply(uint32_t session, uint8_t id, std::size_t payload_bytes)
{
    if (!payload_bytes || payload_bytes > max_reply_bytes || stopping) return false;
    MailboxLock lock;
    if (mailbox.phase != Phase::handling || mailbox.session != session || mailbox.id != id)
        return false;
    mailbox.output_len = payload_bytes;
    mailbox.sent = 0;
    mailbox.deadline = esp_timer_get_time() + send_timeout_us;
    mailbox.phase = Phase::sending;
    return true;
}

bool pairing_code(uint32_t& code)
{
    const auto value = passkey.load();
    if (value == no_passkey) return false;
    code = value;
    return true;
}

bool forget_peers()
{
    Forget idle = Forget::idle;
    if (stopping || !forget.compare_exchange_strong(idle, Forget::requested)) return false;
    const auto deadline = esp_timer_get_time() + 2'000'000;
    for (;;)
    {
        const auto state = forget.load();
        if (state == Forget::success || state == Forget::failed)
        {
            forget = Forget::idle;
            return state == Forget::success;
        }
        // Cancel a request which the host has not started. Once it starts deleting keys,
        // return its actual result so callers can safely report completion or retry.
        if (stopping || esp_timer_get_time() >= deadline)
        {
            Forget pending = Forget::requested;
            if (forget.compare_exchange_strong(pending, Forget::idle)) return false;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
}  // namespace c3::ble
