// SPDX-License-Identifier: MIT
#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <span>

namespace cxbx::audio
{
// Version 11, one sound and one track with a single volume mapping.
// Keep the curve and the interpolation cursor independent of guest memory.
struct XactVolumeCurve
{
    std::array<char, 17> name{};
    std::array<std::uint16_t, 4> x{};
    std::array<std::int16_t, 4> y{};
    std::uint32_t wave = 0;
    unsigned count = 0;

    static XactVolumeCurve Parse(std::span<const std::uint8_t> data)
    {
        if(data.size() < 0x60)
            return {};
        auto word = [&](std::size_t offset)
        {
            return static_cast<std::uint16_t>(data[offset] | (data[offset + 1] << 8));
        };
        auto dword = [&](std::size_t offset)
        {
            return word(offset) | (static_cast<std::uint32_t>(word(offset + 2)) << 16);
        };
        if(word(0x1C) != 1 || word(0x1E) != 1 || word(0x20) != 1 ||
           word(0x3A) != 0 || data[0x54] != 1 || (data[0x57] & 0x18))
            return {};
        const auto track = dword(0x4C);
        const auto control = dword(0x14);
        if(track < 0x60 || track > data.size() - 16 || control < track + 16 ||
           control > data.size() - 24 || (dword(track) & 255) != 1 ||
           (dword(track) >> 8) != track + 4 || dword(track + 4) != 0 ||
           dword(track + 8) != 4 || dword(control) != 0x01000000)
            return {};
        const auto mapping = dword(control + 4);
        if(mapping < control + 24 || mapping > data.size() - 24 || dword(mapping) != 0)
            return {};
        XactVolumeCurve curve;
        curve.wave = dword(track + 12);
        std::memcpy(curve.name.data(), data.data() + control + 8, 16);
        if(!curve.name[0])
            return {};
        for(unsigned i = 0; i < curve.x.size(); ++i)
        {
            curve.x[i] = word(mapping + 4 + i * 4);
            curve.y[i] = static_cast<std::int16_t>(word(mapping + 6 + i * 4));
            if((i == 0 ? curve.x[i] != 0 : curve.x[i] <= curve.x[i - 1]) ||
               curve.y[i] < -10000 || curve.y[i] > 0)
                return {};
            if(curve.x[i] == 65535)
            {
                curve.count = i + 1;
                return curve;
            }
        }
        return {};
    }

    int Volume(float value) const
    {
        const auto position = value * 65535.0f;
        for(unsigned i = 1; i < count; ++i)
        {
            if(position <= x[i])
            {
                const auto t = (position - x[i - 1]) / (x[i] - x[i - 1]);
                return static_cast<int>(y[i - 1] + t * (y[i] - y[i - 1]));
            }
        }
        return count ? y[count - 1] : 0;
    }
};

struct XactParameter
{
    float start{};
    float step{};
    unsigned index{};
    unsigned remaining{};
    int volume{};

    bool Advance(const XactVolumeCurve& curve)
    {
        if(!remaining)
            return false;
        volume = curve.Volume(start + step * index++);
        --remaining;
        return true;
    }

    void Set(const XactVolumeCurve& curve, float value, float delta, unsigned steps, bool immediate)
    {
        start = value;
        step = delta;
        index = 0;
        remaining = steps + 1;
        if(immediate)
            Advance(curve);
    }
};
} // namespace cxbx::audio
