#include "c3/wifi_scan.hpp"

#include <algorithm>
#include <cstring>
#include <iterator>

namespace c3::network
{
bool utf8_ssid(const char* ssid)
{
    if (!ssid) return false;
    const auto length = strnlen(ssid, 33);
    if (length == 0 || length > 32) return false;
    const auto* p = reinterpret_cast<const uint8_t*>(ssid);
    for (const auto* end = p + length; p != end;)
    {
        const auto lead = *p++;
        if (lead < 0x80) continue;
        if (lead < 0xc2 || lead > 0xf4) return false;
        const int n = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
        if (end - p < n || (lead == 0xe0 && *p < 0xa0) || (lead == 0xed && *p >= 0xa0) ||
            (lead == 0xf0 && *p < 0x90) || (lead == 0xf4 && *p >= 0x90))
            return false;
        for (int i = 0; i < n; ++i)
            if ((*p++ & 0xc0) != 0x80) return false;
    }
    return true;
}

// Keep the strongest BSSID for each SSID/security pair, then the strongest 12 choices.
void ScanResult::consider(const char* ssid, int8_t rssi, Security security)
{
    if (!utf8_ssid(ssid)) return;
    auto first = std::begin(aps), last = first + count;
    auto ap =
        std::find_if(first, last, [&](const AccessPoint& item)
                     { return security == item.security && std::strcmp(item.ssid, ssid) == 0; });
    if (ap != last && ap->rssi >= rssi) return;
    if (ap == last)
    {
        if (count < std::size(aps))
            ++count;
        else if ((--ap)->rssi >= rssi)
            return;
    }
    std::strcpy(ap->ssid, ssid);
    ap->rssi = rssi;
    ap->security = security;
    while (ap != first && ap[-1].rssi < ap->rssi)
    {
        std::iter_swap(ap - 1, ap);
        --ap;
    }
}
}  // namespace c3::network
