#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <string_view>

namespace c3
{
struct MaintenanceTicket
{
    char code[7]{};
    bool ok = false;
    uint32_t remaining_seconds = 0;
    uint32_t generation = 0;
};

// The platform supplies a random six-digit code and serializes access.
class MaintenanceWindow
{
   public:
    MaintenanceTicket open(std::array<char, 7> digits, int64_t now_us)
    {
        close();
        code_ = digits;
        expires_ = now_us + 120'000'000;
        attempts_ = 5;
        return current(now_us);
    }
    void close()
    {
        attempts_ = 0;
        code_.fill(0);
        ++generation_;
    }
    MaintenanceTicket current(int64_t now_us) const
    {
        MaintenanceTicket ticket{};
        ticket.generation = generation_;
        if (!attempts_ || now_us >= expires_) return ticket;
        ticket.ok = true;
        std::copy(code_.begin(), code_.end(), ticket.code);
        ticket.remaining_seconds = uint32_t((expires_ - now_us + 999'999) / 1'000'000);
        return ticket;
    }
    bool claim(std::string_view supplied, int64_t now_us, uint32_t* generation)
    {
        if (!attempts_ || now_us >= expires_) return false;
        --attempts_;
        if (supplied != std::string_view(code_.data(), 6)) return false;
        attempts_ = 0;
        code_.fill(0);
        if (generation) *generation = generation_;
        return true;
    }
    uint32_t generation() const { return generation_; }

   private:
    std::array<char, 7> code_{};
    unsigned attempts_ = 0;
    int64_t expires_ = 0;
    uint32_t generation_ = 0;
};
}  // namespace c3
