#pragma once

#include <vector>

namespace cxbx::nv2a
{
// A bound texture prepared for sampling. Decoded texels remain cached until the
// texture memory descriptor changes or the guest finishes the frame.
struct Sampler
{
    unsigned long* Pixels;
    unsigned char* Source;
    unsigned long Size, Width, Height, SourcePitch, Bpp, Kind, LogW, LogH;
    unsigned long DxtFormat, BlockBytes, Levels;
    unsigned long Palette[256];
    unsigned long Address;
    unsigned long Control0;
    bool Swizzled;
    bool Bilinear; // mag filter == LINEAR
    bool OwnsSource;
    bool UsesLinearStorage;
};

// Keep capacity across rebinds. Pixels either point into linearPixels
// or own a decoded allocation. Source may instead alias guest memory.
struct SamplerSlot
{
    Sampler value{};
    bool valid = false;
    std::vector<unsigned long> linearPixels;
    // Smaller swizzled levels use the same lifetime as the decoded base.
    std::vector<unsigned long> mipPixels;

    SamplerSlot() = default;
    SamplerSlot(const SamplerSlot&) = delete;
    SamplerSlot& operator=(const SamplerSlot&) = delete;
    ~SamplerSlot() { Invalidate(); }

    void Invalidate()
    {
        if(!value.UsesLinearStorage)
            delete[] value.Pixels;
        if(value.OwnsSource)
            delete[] value.Source;
        value = {};
        valid = false;
    }
};
} // namespace cxbx::nv2a
