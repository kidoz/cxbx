// SPDX-License-Identifier: MIT
#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

namespace cxbx::portable
{
// A flat guest image contains Xbox virtual bytes, never host addresses.
struct GuestImage
{
    static constexpr std::uint32_t Base = 0x10000;
    struct Section
    {
        std::uint32_t header, address, size, head, tail, references;
        std::uint32_t codeBytes{};
    };
    struct Library
    {
        char name[8];
        std::uint16_t major, minor, build;
    };
    std::vector<Library> libraries;
    std::vector<Section> sections;
    std::vector<std::uint8_t> bytes;
    std::uint32_t entry{};
    std::uint32_t title{};
    std::uint32_t version{};
    std::uint32_t thunks{};
    std::vector<std::uint32_t> imports;
    static constexpr std::uint32_t MaxTls = 512 * 1024;
    std::uint32_t tlsIndex{};
    std::vector<std::uint32_t> tlsCallbacks;
    std::vector<std::uint8_t> tls;
};

GuestImage LoadGuestImage(const std::filesystem::path& file);
} // namespace cxbx::portable
