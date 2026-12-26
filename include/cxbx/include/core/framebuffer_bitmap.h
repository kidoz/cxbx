// SPDX-License-Identifier: MIT
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>

namespace cxbx::display
{
enum class RowOrder
{
    TopDown,
    BottomUp
};

// Source pixels are tightly packed top-down BGRA. Encode both BMP headers
// explicitly to avoid host struct padding and byte order.
inline bool WriteBitmap(const std::filesystem::path& path, std::span<const unsigned char> pixels,
                        std::uint32_t width, std::uint32_t height, RowOrder order)
{
    if(!width || !height || pixels.size() > UINT32_MAX - 54 ||
       std::uint64_t(width) * height != pixels.size() / 4 || pixels.size() % 4)
    {
        return false;
    }
    std::array<char, 54> header{ 'B', 'M' };
    const auto put = [&](unsigned offset, std::uint32_t value)
    {
        for(unsigned i = 0; i < 4; ++i)
        {
            header[offset + i] = static_cast<char>(value >> (8 * i));
        }
    };
    put(2, static_cast<std::uint32_t>(header.size() + pixels.size()));
    put(10, header.size());
    put(14, 40);
    put(18, width);
    put(22, order == RowOrder::TopDown ? 0u - height : height);
    header[26] = 1;
    header[28] = 32;

    std::ofstream output(path, std::ios::binary);
    output.write(header.data(), header.size());
    const auto* data = reinterpret_cast<const char*>(pixels.data());
    for(unsigned row = 0; output && row < height; ++row)
    {
        const auto index = order == RowOrder::TopDown ? row : height - 1 - row;
        output.write(data + index * width * 4, width * 4);
    }
    output.close();
    return output.good();
}
} // namespace cxbx::display
