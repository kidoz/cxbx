// SPDX-License-Identifier: MIT
#include "guest_image.h"
#include "core/xbe.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <utility>

namespace cxbx::portable
{
static_assert(std::endian::native == std::endian::little);
static_assert(sizeof(Xbe::Header) == 0x178 && sizeof(Xbe::Certificate) == 0x1d0);
static_assert(sizeof(Xbe::SectionHeader) == 56 && sizeof(Xbe::TLS) == 24);

namespace
{
constexpr auto Base = GuestImage::Base;
constexpr auto Limit = 64u * 1024 * 1024;

bool Contains(std::uint32_t base, std::uint32_t size, std::uint32_t address, std::size_t length)
{
    return address >= base && length <= size && address - base <= size - length;
}

template <class T>
T Read(const GuestImage& image, std::uint32_t address)
{
    T result{};
    std::memcpy(&result, image.bytes.data() + (address - Base), sizeof(result));
    return result;
}
} // namespace

GuestImage LoadGuestImage(const std::filesystem::path& file)
{
    std::ifstream input(file, std::ios::binary);
    Xbe::Header header{};
    if(!input.read(reinterpret_cast<char*>(&header), sizeof(header)) || header.dwMagic != 0x48454258 ||
       header.dwBaseAddr != Base || header.dwSizeofHeaders < sizeof(header) ||
       header.dwSizeofHeaders > header.dwSizeofImage || header.dwSizeofImage > Limit - Base ||
       !header.dwSections || header.dwSections > 1024 ||
       !Contains(Base, header.dwSizeofHeaders, header.dwSectionHeadersAddr, header.dwSections * sizeof(Xbe::SectionHeader)) ||
       !Contains(Base, header.dwSizeofHeaders, header.dwCertificateAddr, sizeof(Xbe::Certificate)))
    {
        throw std::runtime_error("Invalid or unsupported XBE header");
    }
    if(header.dwNonKernelImportDirAddr)
    {
        throw std::runtime_error("Non-kernel imports are unsupported");
    }

    GuestImage image;
    image.bytes.resize(header.dwSizeofImage);
    input.seekg(0);
    if(!input.read(reinterpret_cast<char*>(image.bytes.data()), header.dwSizeofHeaders))
    {
        throw std::runtime_error("Truncated XBE header");
    }
    const auto certificate = Read<Xbe::Certificate>(image, header.dwCertificateAddr);
    image.title = certificate.dwTitleId;
    image.version = certificate.dwVersion;

    if(header.dwLibraryVersions)
    {
        if(header.dwLibraryVersions > header.dwSizeofHeaders / sizeof(Xbe::LibraryVersion) ||
           !Contains(Base, header.dwSizeofHeaders, header.dwLibraryVersionsAddr, header.dwLibraryVersions * sizeof(Xbe::LibraryVersion)))
        {
            throw std::runtime_error("Invalid XBE library table");
        }
        for(std::uint32_t i = 0; i < header.dwLibraryVersions; ++i)
        {
            image.libraries.push_back(Read<GuestImage::Library>(image, header.dwLibraryVersionsAddr + i * sizeof(Xbe::LibraryVersion)));
        }
    }

    const auto retailEntry = header.dwEntryAddr ^ XOR_EP_RETAIL;
    const bool retail = Contains(Base, header.dwSizeofImage, retailEntry, 1);
    image.entry = retail ? retailEntry : header.dwEntryAddr ^ XOR_EP_DEBUG;
    image.thunks = header.dwKernelImageThunkAddr ^ (retail ? XOR_KT_RETAIL : XOR_KT_DEBUG);
    bool executable = false;
    std::uint32_t thunkEnd = 0;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> ranges;
    for(std::uint32_t i = 0; i < header.dwSections; ++i)
    {
        const auto section = Read<Xbe::SectionHeader>(image, header.dwSectionHeadersAddr + i * sizeof(Xbe::SectionHeader));
        const auto address = section.dwVirtualAddr;
        const auto size = section.dwVirtualSize;
        if(!Contains(Base, header.dwSizeofImage, address, size) || address < Base + header.dwSizeofHeaders ||
           std::any_of(ranges.begin(), ranges.end(), [&](const auto& range)
                       { return address < range.second && range.first < address + size; }))
        {
            throw std::runtime_error("Invalid or overlapping XBE section");
        }
        ranges.emplace_back(address, address + size);
        for(auto counter : { section.dwHeadSharedRefCountAddr, section.dwTailSharedRefCountAddr })
        {
            if(counter && ((counter & 1u) || !Contains(Base, header.dwSizeofHeaders, counter, 2)))
            {
                throw std::runtime_error("Invalid XBE section reference counter");
            }
        }
        image.sections.push_back({ header.dwSectionHeadersAddr + i * static_cast<std::uint32_t>(sizeof(section)),
                                   address, size, section.dwHeadSharedRefCountAddr, section.dwTailSharedRefCountAddr,
                                   section.dwFlags.bPreload });
        const auto raw = std::min(size, section.dwSizeofRaw);
        if(raw)
        {
            input.seekg(section.dwRawAddr);
            if(!input.read(reinterpret_cast<char*>(image.bytes.data() + (address - Base)), raw))
            {
                throw std::runtime_error("Truncated XBE section");
            }
        }
        image.sections.back().codeBytes = section.dwFlags.bExecutable ? raw : 0;
        if(section.dwFlags.bExecutable && Contains(address, raw, image.entry, 1))
        {
            executable = true;
        }
        if(Contains(address, raw, image.thunks, 4))
        {
            thunkEnd = address + raw;
        }
    }
    if(!executable || !thunkEnd)
    {
        throw std::runtime_error("XBE entry or kernel imports are outside loaded sections");
    }
    if(header.dwTLSAddr)
    {
        const auto inside = [&](std::uint32_t address, std::size_t length)
        {
            return Contains(Base, header.dwSizeofImage, address, length);
        };
        if(!inside(header.dwTLSAddr, sizeof(Xbe::TLS)))
        {
            throw std::runtime_error("Guest TLS directory is outside the image");
        }
        const auto tls = Read<Xbe::TLS>(image, header.dwTLSAddr);
        const auto size = tls.dwDataEndAddr - tls.dwDataStartAddr;
        // XDK images with only zero-filled TLS have no raw data pointer.
        const bool zeroOnly = !tls.dwDataStartAddr && !size && tls.dwSizeofZeroFill;
        if((!zeroOnly && !inside(tls.dwDataStartAddr, size)) || size > GuestImage::MaxTls ||
           tls.dwSizeofZeroFill > GuestImage::MaxTls - size ||
           (tls.dwTLSIndexAddr && !inside(tls.dwTLSIndexAddr, 4)))
        {
            throw std::runtime_error("Guest TLS range is invalid");
        }
        for(auto address = tls.dwTLSCallbackAddr; address; address += 4)
        {
            if(!inside(address, 4))
            {
                throw std::runtime_error("Guest TLS callback list is outside the image");
            }
            const auto callback = Read<std::uint32_t>(image, address);
            if(!callback)
            {
                break;
            }
            if(image.tlsCallbacks.size() >= 256 || !inside(callback, 1))
            {
                throw std::runtime_error("Invalid guest TLS callback");
            }
            image.tlsCallbacks.push_back(callback);
        }
        image.tlsIndex = tls.dwTLSIndexAddr;
        image.tls.resize(size + tls.dwSizeofZeroFill);
        if(size)
        {
            std::copy_n(image.bytes.data() + (tls.dwDataStartAddr - Base), size, image.tls.begin());
        }
    }
    for(auto at = image.thunks; at <= thunkEnd - 4; at += 4)
    {
        const auto item = Read<std::uint32_t>(image, at);
        if(!item)
        {
            return image;
        }
        if(!(item & 0x80000000u) || image.imports.size() >= 366)
        {
            throw std::runtime_error("Invalid kernel import table");
        }
        image.imports.push_back(item & 0x7fffffffu);
    }
    throw std::runtime_error("Unterminated kernel import table");
}
} // namespace cxbx::portable
