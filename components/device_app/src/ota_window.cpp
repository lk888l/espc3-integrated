#include <cstdio>

#include "c3/network.hpp"
#include "c3/ota_window.hpp"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

namespace c3::device::ota_window
{
namespace
{
MaintenanceWindow window;
portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
}
Ticket open()
{
    network::set_enabled(true);
    std::array<char, 7> digits{};
    std::snprintf(digits.data(), digits.size(), "%06u", unsigned(esp_random() % 1000000));
    portENTER_CRITICAL(&lock);
    const auto ticket = window.open(digits, esp_timer_get_time());
    portEXIT_CRITICAL(&lock);
    return ticket;
}
void close()
{
    portENTER_CRITICAL(&lock);
    window.close();
    portEXIT_CRITICAL(&lock);
}
Ticket current()
{
    portENTER_CRITICAL(&lock);
    const auto ticket = window.current(esp_timer_get_time());
    portEXIT_CRITICAL(&lock);
    return ticket;
}
bool claim(const char* code, uint32_t* generation)
{
    const std::string_view supplied(code ? code : "");
    portENTER_CRITICAL(&lock);
    const bool ok = window.claim(supplied, esp_timer_get_time(), generation);
    portEXIT_CRITICAL(&lock);
    return ok;
}
uint32_t generation()
{
    portENTER_CRITICAL(&lock);
    const auto result = window.generation();
    portEXIT_CRITICAL(&lock);
    return result;
}
}  // namespace c3::device::ota_window
