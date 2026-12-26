// SPDX-License-Identifier: MIT
#include "core/ac97.h"
#include <thread>

int main()
{
    using Codec = cxbx::audio::Ac97;
    using namespace std::chrono_literals;
    const auto start = Codec::Time{} + 1s;
    std::array<unsigned, 4> descriptors{};
    Codec codec([](void* data, unsigned descriptor) noexcept
                {
        auto& seen = *static_cast<decltype(descriptors)*>(data);
        ++seen.at((descriptor - 0x2000) / 8); }, &descriptors);
    codec.Write(0x134, 4, 1, start);
    if(codec.Read(0x134, start) != 1 || codec.Read(0x134, start) != 0)
    {
        return 1;
    }
    codec.Write(0x110, 4, 0x2000, start);
    codec.Write(0x115, 1, 2, start);
    codec.Write(0x11b, 1, 0x11, start);
    if(codec.Advance(start + 4ms) || codec.Read(0x114, start + 5ms) != 0x80201)
    {
        return 2;
    }
    const auto now = start + 20ms;
    std::jthread reader([&]
                        { codec.Read(0x114, now); });
    const auto count = codec.Advance(now);
    reader.join();
    if(count != 3 || codec.Advance(now) || codec.Read(0x114, now) != 0xf0202 ||
       codec.Read(0x130, now) != 0x140 || descriptors != std::array{ 1u, 1u, 1u, 0u })
    {
        return 3;
    }
    codec.Write(0x130, 4, 0x140, now);
    codec.Write(0x116, 2, 8, now);
    if(codec.Read(0x130, now) != 0x100 || codec.Read(0x114, now) != 0x70202)
    {
        return 4;
    }
    codec.Write(0x115, 1, 3, now);
    if(codec.Advance(now + 10ms) != 1 || descriptors != std::array{ 1u, 1u, 1u, 1u } || codec.Read(0x114, now + 10ms) != 0xf0303)
    {
        return 5;
    }
    codec.Write(0x11b, 1, 2, now + 10ms);
    return (codec.Read(0x118, now + 10ms) >> 24) == 0 ? 0 : 6;
}
