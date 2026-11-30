#pragma once
#include "c3/maintenance_window.hpp"

namespace c3::device::ota_window
{
using Ticket = MaintenanceTicket;
Ticket open();
void close();
Ticket current();
bool claim(const char* code, uint32_t* generation = nullptr);
uint32_t generation();
}  // namespace c3::device::ota_window
