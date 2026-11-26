#include "c3/device_app.hpp"

namespace c3::device
{
namespace
{
ApplyResult wait_for_commit(Runtime& runtime, uint32_t id)
{
    auto left = pdMS_TO_TICKS(2500);
    TimeOut_t started;
    vTaskSetTimeOutState(&started);
    SettingsResult saved{};
    while (xQueueReceive(runtime.settings_results, &saved, left) == pdTRUE)
    {
        if (saved.ticket == id) return saved.saved ? ApplyResult::applied : ApplyResult::storage_error;
        if (xTaskCheckForTimeOut(&started, &left) == pdTRUE) break;
    }
    return ApplyResult::timeout;
}
}  // namespace

ApplyResult apply_ui(Runtime& runtime, UiRequest request, std::unique_ptr<PetPack> pack)
{
    if (!runtime.ui_sender || xSemaphoreTake(runtime.ui_sender, pdMS_TO_TICKS(100)) != pdTRUE)
        return ApplyResult::busy;
    // USB, HTTP and BLE share one reply mailbox. A late reply after a timeout can only
    // be consumed by a later request, which checks the ID before accepting it.
    UiReply reply;
    while (xQueueReceive(runtime.ui_replies, &reply, 0) == pdTRUE) {}
    if (++runtime.request_id == 0) ++runtime.request_id;  // zero means a deferred storage write
    request.id = runtime.request_id;
    request.pack = pack.get();
    ApplyResult result = ApplyResult::busy;
    if (xQueueSend(runtime.ui_requests, &request, 0) == pdTRUE)
    {
        pack.release();
        result = ApplyResult::timeout;
        auto left = pdMS_TO_TICKS(1500);
        TimeOut_t started;
        vTaskSetTimeOutState(&started);
        while (xQueueReceive(runtime.ui_replies, &reply, left) == pdTRUE)
        {
            if (reply.id == request.id)
            {
                result = reply.ok ? ApplyResult::applied : ApplyResult::unavailable;
                break;
            }
            if (xTaskCheckForTimeOut(&started, &left) == pdTRUE) break;
        }
    }
    if (result == ApplyResult::applied && request.confirm_save)
        result = wait_for_commit(runtime, request.id);
    xSemaphoreGive(runtime.ui_sender);
    return result;
}
}  // namespace c3::device
