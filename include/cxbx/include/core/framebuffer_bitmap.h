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

// Encode BMP rows incrementally so a converted texture needs only one
// scratch row. BI_RGB permits a zero image size. Texture dumps historically
// include the size while reference framebuffer captures omit it.
template <typename Row>
bool WriteBitmapRows(const std::filesystem::path& path, std::uint32_t width, std::uint32_t height,
                     RowOrder order, Row source, bool includeImageSize)
{
    if(!width || !height || std::uint64_t(width) * height > (UINT32_MAX - 54) / 4)
    {
        return false;
    }
    const auto imageBytes = width * height * 4;
    std::array<char, 54> header{ 'B', 'M' };
    const auto put = [&](unsigned offset, std::uint32_t value)
    {
        for(unsigned i = 0; i < 4; ++i)
        {
            header[offset + i] = static_cast<char>(value >> (8 * i));
        }
    };
    put(2, static_cast<std::uint32_t>(header.size() + imageBytes));
    put(10, header.size());
    put(14, 40);
    put(18, width);
    put(22, order == RowOrder::TopDown ? 0u - height : height);
    put(34, includeImageSize ? imageBytes : 0);
    header[26] = 1;
    header[28] = 32;

    std::ofstream output(path, std::ios::binary);
    output.write(header.data(), header.size());
    for(unsigned row = 0; output && row < height; ++row)
    {
        const auto index = order == RowOrder::TopDown ? row : height - 1 - row;
        const auto bytes = source(index);
        if(bytes.size_bytes() != width * 4)
        {
            return false;
        }
        output.write(reinterpret_cast<const char*>(bytes.data()), width * 4);
    }
    output.close();
    return output.good();
}

// Source pixels are tightly packed top-down BGRA.
inline bool WriteBitmap(const std::filesystem::path& path, std::span<const unsigned char> pixels,
                        std::uint32_t width, std::uint32_t height, RowOrder order)
{
    if(std::uint64_t(width) * height != pixels.size() / 4 || pixels.size() % 4)
    {
        return false;
    }
    return WriteBitmapRows(path, width, height, order, [&](std::uint32_t row)
                           { return pixels.subspan(row * width * 4, width * 4); }, false);
}
} // namespace cxbx::display
