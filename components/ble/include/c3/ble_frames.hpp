#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace c3::ble
{
inline constexpr std::size_t max_request_bytes = 512;
inline constexpr std::size_t max_reply_bytes = 3072;

struct Request
{
    uint32_t session = 0;
    uint8_t id = 0;
    std::size_t size = 0;
    char data[max_request_bytes + 1]{};
};

namespace wire
{
inline constexpr std::size_t header_bytes = 3, frame_bytes = 20;
inline constexpr std::size_t chunk_bytes = frame_bytes - header_bytes;
inline constexpr uint8_t start = 1, end = 2;
static_assert(max_reply_bytes <= 256 * chunk_bytes);

enum class Result
{
    partial,
    complete,
    invalid_frame,
    invalid_size
};

class Decoder
{
   public:
    Request message;

    void reset()
    {
        std::memset(message.data, 0, message.size);
        message.size = 0;
        message.id = 0;
        next_seq_ = 0;
    }

    Result append(const uint8_t* frame, std::size_t size)
    {
        if (!frame || size <= header_bytes || size > frame_bytes)
            return reject(Result::invalid_size);
        const uint8_t flags = frame[0], id = frame[1], seq = frame[2];
        if ((flags & ~(start | end)) || !id) return reject(Result::invalid_frame);
        if (flags & start)
        {
            reset();
            message.id = id;
        }
        if (id != message.id || seq != next_seq_ || (seq == UINT8_MAX && !(flags & end)))
            return reject(Result::invalid_frame);
        const auto length = size - header_bytes;
        if (length > max_request_bytes - message.size) return reject(Result::invalid_size);
        std::memcpy(message.data + message.size, frame + header_bytes, length);
        message.size += length;
        message.data[message.size] = 0;
        ++next_seq_;
        if (!(flags & end)) return Result::partial;
        next_seq_ = 256;  // A complete message requires a new START.
        return Result::complete;
    }

   private:
    uint16_t next_seq_ = 0;

    Result reject(Result error)
    {
        reset();
        return error;
    }
};

inline std::size_t encode(uint8_t (&frame)[frame_bytes], uint8_t id, std::string_view payload,
                          std::size_t offset)
{
    if (!id || payload.size() > max_reply_bytes || offset >= payload.size() || offset % chunk_bytes)
        return 0;
    const auto length = std::min(chunk_bytes, payload.size() - offset);
    frame[0] = (offset == 0 ? start : 0) | (offset + length == payload.size() ? end : 0);
    frame[1] = id;
    frame[2] = offset / chunk_bytes;
    std::memcpy(frame + header_bytes, payload.data() + offset, length);
    return header_bytes + length;
}
}  // namespace wire
}  // namespace c3::ble
