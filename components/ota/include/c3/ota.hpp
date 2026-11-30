#pragma once
#include <cstddef>
#include <cstdint>

namespace c3::ota
{
enum class Source { local, https };
struct Status
{
    uint32_t job{}, received{}, size{}, available_size{};
    char state[24] = "idle", error[40]{}, version[32]{}, running[32]{}, slot[8]{}, available_version[32]{};
    bool busy{}, https_configured{};
};

bool initialize();
void deinitialize();
bool pending_boot();
bool confirm_boot(bool healthy);
Status status();

bool begin(Source source, uint32_t size, const char* sha256, const char* version, uint32_t& job);
bool write(uint32_t job, uint32_t offset, const uint8_t* bytes, size_t length);
// On success the boot slot is committed and the device restarts after the response can be sent.
bool finish(uint32_t job);
bool cancel(uint32_t job);
bool check_https(uint32_t& job);
bool start_https(uint32_t& job);
}  // namespace c3::ota
