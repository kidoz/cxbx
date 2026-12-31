#include "core/xbox_adpcm_decoder.h"
#include "core/apu_mixer.h"

#include <array>
#include <cstdint>

namespace
{
void WriteHeader(std::uint8_t* destination, std::int16_t predictor, std::uint8_t index)
{
    destination[0] = static_cast<std::uint8_t>(predictor);
    destination[1] = static_cast<std::uint8_t>(static_cast<std::uint16_t>(predictor) >> 8);
    destination[2] = index;
    destination[3] = 0;
}
} // namespace

int main()
{
    std::array<std::uint8_t, 36> mono{};
    WriteHeader(mono.data(), 1234, 0);
    std::array<std::int16_t, 64> monoPcm{};
    if(cxbx::audio::XboxAdpcmDecodedBytes(mono.size(), 1) !=
           monoPcm.size() * sizeof(std::int16_t) ||
       !cxbx::audio::DecodeXboxAdpcm(
           mono.data(), mono.size(), 1,
           reinterpret_cast<std::uint8_t*>(monoPcm.data()), sizeof(monoPcm)))
    {
        return 1;
    }
    for(const std::int16_t sample : monoPcm)
    {
        if(sample != 1234)
        {
            return 2;
        }
    }

    std::array<std::uint8_t, 72> stereo{};
    WriteHeader(stereo.data(), 1000, 0);
    WriteHeader(stereo.data() + 4, -1000, 0);
    std::array<std::int16_t, 128> stereoPcm{};
    if(!cxbx::audio::DecodeXboxAdpcm(
           stereo.data(), stereo.size(), 2,
           reinterpret_cast<std::uint8_t*>(stereoPcm.data()), sizeof(stereoPcm)))
    {
        return 3;
    }
    for(std::size_t frame = 0; frame < 64; ++frame)
    {
        if(stereoPcm[frame * 2] != 1000 ||
           stereoPcm[frame * 2 + 1] != -1000)
        {
            return 4;
        }
    }

    std::array<std::uint8_t, 72> twoBlocks{};
    WriteHeader(twoBlocks.data(), 10, 0);
    WriteHeader(twoBlocks.data() + mono.size(), 20, 0);
    std::array<std::int16_t, 128> twoBlockPcm{};
    if(!cxbx::audio::DecodeXboxAdpcm(
           twoBlocks.data(), twoBlocks.size(), 1,
           reinterpret_cast<std::uint8_t*>(twoBlockPcm.data()), sizeof(twoBlockPcm)) ||
       twoBlockPcm[0] != 10 || twoBlockPcm[63] != 10 ||
       twoBlockPcm[64] != 20 || twoBlockPcm[127] != 20)
    {
        return 5;
    }

    mono[2] = 0;
    // The high nibble is padding. Only the low nibble advances the predictor.
    mono[35] = 0x77;
    if(!cxbx::audio::DecodeXboxAdpcm(
           mono.data(), mono.size(), 1,
           reinterpret_cast<std::uint8_t*>(monoPcm.data()), sizeof(monoPcm)) ||
       monoPcm[62] != 1234 || monoPcm[63] != 1245)
    {
        return 6;
    }

    if(cxbx::audio::XboxAdpcmEncodedBlockBytes(2) != 72 ||
       cxbx::audio::XboxAdpcmDecodedBlockBytes(2) != 256 ||
       cxbx::audio::XboxAdpcmDecodedBytes(0x1ffe0, 2) != 0x71c00 ||
       cxbx::audio::XboxAdpcmGuestToPcmBytes(72 * 7 + 71, 2) != 256 * 7 ||
       cxbx::audio::XboxAdpcmPcmToGuestBytes(256 * 7 + 255, 2) != 72 * 7)
    {
        return 7;
    }

    using namespace cxbx::audio;
    VoicePages pages{};
    pages[0] = 0x3000;
    pages[1] = 0x1000;
    std::array<std::uint8_t, 0x4000> ram{};
    const auto read = [&](unsigned address, std::span<std::uint8_t> bytes)
    {
        return ReadVoiceBytes(pages, address, bytes,
            [&](unsigned physical, std::span<std::uint8_t> part)
            {
                if(physical + part.size() > ram.size())
                    return false;
                std::copy_n(ram.data() + physical, part.size(), part.data());
                return true;
            });
    };
    // Interleaved 16-bit samples cross two nonadjacent pages. Half speed
    // interpolates between stereo frames, then loops at the second frame.
    ram[0x3ffc] = 1;
    ram[0x3ffe] = 2;
    ram[0x1000] = 3;
    ram[0x1002] = 4;
    VoiceBuffer voice{ 0x5a01e0e6, 4092, 1, 1, 0x20, 0, -4096 };
    double cursor = 0;
    std::array<StereoSample, 5> output{};
    if(!MixVoice(voice, cursor, output, read) || output[0].left != 1 ||
       output[1].right != 3 || output[2].left != 3 || output[4].right != 4)
        return 9;
    voice = { 0xa000e0a4, 0, 0, 63, 0x20, 0xfff00000, 0 };
    std::copy(mono.begin(), mono.end(), ram.begin() + 0x3000);
    cursor = 0;
    if(!MixVoice(voice, cursor, output, read) || output[0].left != 1235 ||
       output[0].right != 2 || cursor != 5)
        return 10;
    cursor = 63;
    if(MixVoice(voice, cursor, output, read) || cursor != 64)
        return 11;
    cursor = 0;
    voice.base = 8192;
    if(MixVoice(voice, cursor, output, read) || cursor != 0 ||
       ReadVoiceBytes(pages, 0x1000000, mono, [](auto, auto) { return true; }))
        return 12;

    std::copy(twoBlocks.begin(), twoBlocks.end(), ram.begin() + 0x3000);
    voice = { 0xa000e0a4 | VoiceLoop, 0, 0, 64, 0x20, 0, -4096 };
    cursor = 63;
    output = {};
    if(!MixVoice(voice, cursor, output, read) || output[0].left != 10 ||
       output[1].right != 15 || output[2].left != 20 || output[3].left != 15 ||
       output[4].right != 10 || cursor != 0.5)
        return 13;

    voice = { 0x5a01e0e6, 4092, 1, 1, 0x1, 0xfff00000, 0 };
    ram[0x3ffc] = 1;
    ram[0x3ffe] = 2;
    output = {};
    cursor = 0;
    if(!MixVoice(voice, cursor, output, read) || output[0].left != 0 ||
       output[0].right != 1 || output[1].right != 3)
    {
        return 15;
    }

    mono[2] = 89;
    if(cxbx::audio::DecodeXboxAdpcm(
           mono.data(), mono.size(), 1,
           reinterpret_cast<std::uint8_t*>(monoPcm.data()), sizeof(monoPcm)) ||
       cxbx::audio::XboxAdpcmDecodedBytes(35, 1) != 0 ||
       cxbx::audio::XboxAdpcmDecodedBytes(36, 3) != 0)
    {
        return 8;
    }

    // A bad block must not shift the next block or mask size errors.
    twoBlocks[2] = 89;
    const auto silence = cxbx::audio::InvalidAdpcmBlock::Silence;
    auto* samples = reinterpret_cast<std::uint8_t*>(twoBlockPcm.data());
    if(!cxbx::audio::DecodeXboxAdpcm(twoBlocks.data(), twoBlocks.size(), 1, samples, sizeof(twoBlockPcm), silence) ||
       twoBlockPcm.front() != 0 || twoBlockPcm[63] != 0 || twoBlockPcm[64] != 20 || twoBlockPcm.back() != 20 ||
       cxbx::audio::DecodeXboxAdpcm(twoBlocks.data(), twoBlocks.size(), 1, samples, sizeof(twoBlockPcm) - 1, silence))
        return 16;
    return 0;
}
