#pragma once
#include "c3/ota.hpp"

namespace c3::ota::detail
{
struct Release
{
    uint32_t size{};
    char version[32]{}, sha256[65]{}, url[320]{};
};
bool validate_release(const Release& release);
bool begin_download(uint32_t job, const Release& release);
void checked(uint32_t job, const Release& release);
void failed(uint32_t job, const char* reason);
bool launch_https(uint32_t job, const Release* release);
bool https_active();
}  // namespace c3::ota::detail
