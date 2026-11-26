#include <cassert>
#include <cstring>
#include <string>

#include "c3/ble_frames.hpp"

using namespace c3::ble;

int main()
{
    wire::Decoder decoder;
    uint8_t frame[wire::frame_bytes]{};
    const std::string texts[] = {"x", std::string(17, 'a'), std::string(16, 'a') + "猫",
                                 std::string(max_request_bytes, 'z')};
    for (const auto& text : texts)
    {
        for (std::size_t offset = 0; offset < text.size(); offset += wire::chunk_bytes)
        {
            const auto size = wire::encode(frame, 201, text, offset);
            const bool last = offset + wire::chunk_bytes >= text.size();
            assert(frame[0] == ((offset ? 0 : wire::start) | (last ? wire::end : 0)));
            assert(frame[1] == 201 && frame[2] == offset / wire::chunk_bytes);
            assert(decoder.append(frame, size) ==
                   (last ? wire::Result::complete : wire::Result::partial));
        }
        assert(decoder.message.size == text.size() && decoder.message.id == 201);
        assert(std::memcmp(decoder.message.data, text.data(), text.size()) == 0);
        assert(decoder.message.data[text.size()] == 0);
        const uint8_t extra[] = {wire::end, 201, 1, 'x'};
        assert(decoder.append(extra, sizeof(extra)) == wire::Result::invalid_frame);
        assert(decoder.message.size == 0 && decoder.message.data[0] == 0);
    }
    const uint8_t first[] = {wire::start, 1, 0, 'x'};
    const uint8_t skipped[] = {wire::end, 1, 2, 'y'};
    const uint8_t wrong_id[] = {wire::end, 2, 1, 'y'};
    const uint8_t wrong_flag[] = {4, 1, 1, 'y'};
    const uint8_t replacement[] = {wire::start | wire::end, 2, 0, 'z'};
    for (auto invalid : {skipped, wrong_id, wrong_flag})
    {
        assert(decoder.append(first, sizeof(first)) == wire::Result::partial);
        assert(decoder.append(invalid, 4) == wire::Result::invalid_frame);
    }
    assert(decoder.append(first, sizeof(first)) == wire::Result::partial);
    assert(decoder.append(replacement, sizeof(replacement)) == wire::Result::complete);
    assert(decoder.message.size == 1 && decoder.message.data[0] == 'z');
    assert(decoder.append(nullptr, 0) == wire::Result::invalid_size);
    assert(decoder.append(nullptr, wire::frame_bytes + 1) == wire::Result::invalid_size);
    const std::string oversized(max_request_bytes + 1, 's');
    for (size_t offset = 0; offset < oversized.size(); offset += wire::chunk_bytes)
    {
        const auto size = wire::encode(frame, 1, oversized, offset);
        const auto expected = offset + wire::chunk_bytes >= oversized.size()
                                  ? wire::Result::invalid_size
                                  : wire::Result::partial;
        assert(decoder.append(frame, size) == expected);
    }
    assert(decoder.message.size == 0);
    const std::string reply(max_reply_bytes, 'r');
    const auto last = (reply.size() - 1) / wire::chunk_bytes * wire::chunk_bytes;
    assert(wire::encode(frame, 255, reply, last) == wire::header_bytes + reply.size() - last);
    assert(frame[0] == wire::end && frame[2] == last / wire::chunk_bytes);
    assert(!wire::encode(frame, 0, reply, 0));
    assert(!wire::encode(frame, 1, reply, 3));
    assert(!wire::encode(frame, 1, reply + "!", 0));
}
