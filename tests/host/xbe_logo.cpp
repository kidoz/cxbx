#include "xbe_logo.h"

#include <array>
#include <cstdio>

int main()
{
    using namespace cxbx::core;
    std::array<std::uint8_t, LogoPixels> pixels{}, encoded{}, decoded{};
    for(const unsigned length : { 1u, 7u, 8u, 1023u, 1024u, 1699u })
    {
        for(unsigned i = 1; i < pixels.size(); ++i)
        {
            pixels[i] = static_cast<std::uint8_t>((1 + (i - 1) / length) << 4u);
        }
        const auto size = EncodeLogo(pixels, encoded);
        DecodeLogo(std::span(encoded).first(size), decoded);
        if(decoded != pixels || size > pixels.size())
        {
            std::fprintf(stderr, "Logo round trip failed for runs of %u pixels\n", length);
            return 1;
        }
    }

    // One short run followed by an incomplete two-byte run.
    constexpr std::uint8_t truncated[]{ 0xf3, 0x02 };
    DecodeLogo(truncated, decoded);
    return decoded[0] == 0 && decoded[1] == 0xf0 && decoded[2] == 0 ? 0 : 1;
}
