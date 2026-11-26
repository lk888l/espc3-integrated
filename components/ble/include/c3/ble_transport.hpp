#pragma once

#include <array>

#include "c3/ble_frames.hpp"
#include "esp_err.h"

namespace c3::ble
{
// The owner initializes NVS first and stops its request worker before deinitializing.
esp_err_t initialize();
bool deinitialize();

using ReplyBuffer = std::array<char, max_reply_bytes + 1>;  // includes space for the JSON terminator

// One consumer, one outstanding request. Returns nullptr on timeout. Otherwise the worker
// exclusively owns the returned buffer until publish_reply(), even if the peer disconnects.
// A received request can contain credentials. Clear the caller's copy after dispatch.
ReplyBuffer* receive(Request& request, uint32_t timeout_ms);

// Hand the first payload_bytes to the host for asynchronous delivery. The worker must stop
// accessing the buffer on this call and obtain it again via receive(). Stale sessions fail.
bool publish_reply(uint32_t session, uint8_t id, std::size_t payload_bytes);

// Available only during pairing. The local display must zero-pad to six digits.
bool pairing_code(uint32_t& code);

// A local (USB) administrator can remove all trusted phones while disconnected.
// Returns after NimBLE finishes updating the persistent bond store.
bool forget_peers();
}  // namespace c3::ble
