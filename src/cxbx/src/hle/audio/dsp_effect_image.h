#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace cxbx::audio
{
class DspEffectImage
{
public:
    static std::shared_ptr<DspEffectImage> Parse(const std::uint8_t* data, std::size_t size);
    void* Descriptor();
    bool ReadEffectData(std::uint32_t index, std::size_t offset, void* output, std::size_t size) const;
    bool WriteEffectData(std::uint32_t index, std::size_t offset, const void* input, std::size_t size);

private:
    std::vector<std::uint8_t> image_;
    std::vector<std::uint8_t> descriptor_;
    std::vector<std::vector<std::uint8_t>> scratch_;
};
} // namespace cxbx::audio
