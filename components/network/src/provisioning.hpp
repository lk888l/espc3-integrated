#pragma once

#include "c3/network.hpp"

namespace c3::network::detail
{
// Scanning and profile updates share the network worker and a single reservation.
bool reserve_radio();
void release_radio();
void open_provisioning();
void close_provisioning();
void scan_event(uint32_t status);
// Called exclusively by the network worker, after servicing its normal STA deadlines.
void service_scan(bool enabled, bool connecting);
void preempt_active_scan();
void cancel_scan();
}  // namespace c3::network::detail
