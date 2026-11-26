#include <cassert>
#include <cstring>
#include <string>

#include "c3/wifi_scan.hpp"

using namespace c3::network;

int main()
{
    for (auto ssid : {"", "\xc0\xaf", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xe2\x82", "\x80"})
        assert(!utf8_ssid(ssid));
    for (auto ssid : {"a", "\xc2\x80", "\xe0\xa0\x80", "\xf0\x90\x80\x80", "\xf4\x8f\xbf\xbf"})
        assert(utf8_ssid(ssid));
    assert(utf8_ssid(std::string(32, 'a').c_str()));
    assert(!utf8_ssid(std::string(33, 'a').c_str()));

    ScanResult result;
    result.consider("office", -90, Security::psk);
    result.consider("office", -70, Security::open);
    result.consider("office", -50, Security::psk);
    result.consider("campus", -60, Security::unsupported);
    result.consider("office", -55, Security::psk);
    result.consider("", -5, Security::open);
    result.consider("\xff", -5, Security::open);
    assert(result.count == 3);
    assert(result.aps[0].rssi == -50 && result.aps[0].security == Security::psk);
    assert(result.aps[1].security == Security::unsupported);
    assert(result.aps[2].security == Security::open);

    for (int i = 0; i < 30; ++i)
        result.consider(("ap" + std::to_string(i)).c_str(), int8_t(-61 - i), Security::open);
    result.consider("near", -10, Security::psk);
    assert(result.count == 12);
    assert(std::strcmp(result.aps[0].ssid, "near") == 0);
    assert(result.aps[11].rssi == -69);
    for (unsigned i = 1; i < result.count; ++i)
        assert(result.aps[i - 1].rssi >= result.aps[i].rssi);
}
