#pragma once
#include <cstddef>
#include <cstdint>

namespace c3::ota::detail
{
enum class Operation { begin_local, begin_https, append, finish, cancel, fail, stop };
struct Command
{
    Operation operation;
    uint32_t job{}, offset{}, size{};
    char version[32]{}, sha256[65]{}, error[40]{};
    const uint8_t* data{};
    size_t length{};
};
constexpr size_t writer_block = 1536;
// submit copies the command and payload before queueing. The writer may
// complete after a caller timeout; neither side ever borrows the other's stack.
bool submit(Command& command);
bool execute(Command& command);
bool writer_tick();
}
