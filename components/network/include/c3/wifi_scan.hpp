#pragma once

#include <cstdint>

namespace c3::network
{
enum class Security
{
    open,
    psk,
    unsupported
};
struct AccessPoint
{
    char ssid[33]{};
    int8_t rssi{};
    Security security{};
};
struct ScanResult
{
    AccessPoint aps[12]{};
    uint8_t count{};
    void consider(const char* ssid, int8_t rssi, Security security);
};
bool utf8_ssid(const char* ssid);
}  // namespace c3::network
