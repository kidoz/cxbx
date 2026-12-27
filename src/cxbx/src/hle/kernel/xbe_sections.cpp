#include "xbe_sections.h"

#include "image_section.h"
#include "core/section_reference.h"
#include <windows.h>
#include <cstdio>
#include <mutex>
#include <vector>

namespace
{
struct Section
{
    Xbe::SectionHeader* header;
    uint08* address;
    uint32 size;
    WORD* head;
    WORD* tail;
    std::uint32_t references;
    std::vector<uint08> initialized;
};

std::mutex sectionMutex;
std::vector<Section> sections;

cxbx::kernel::NativeImage nativeImage{};

bool SetContents(const Section& section, bool load)
{
    const std::span<const std::uint8_t> snapshot(section.initialized);
    return nativeImage.Restore({ section.address, section.size }, load ? snapshot : snapshot.first(0));
}

void CountEdges(const Section& section, int delta)
{
    // Both endpoints count, including sections entirely within one page.
    *section.head += delta;
    *section.tail += delta;
}
} // namespace

bool EmuInitializeXbeSections(const Xbe::Header& image, uint08* shadow, uint32 shadowSize,
                              Xbe::SectionHeader* headers)
{
    nativeImage = { reinterpret_cast<std::uintptr_t>(GetModuleHandle(nullptr)), image.dwSizeofImage };
    if(nativeImage.base != image.dwBaseAddr || shadowSize < sizeof(WORD))
    {
        return false;
    }
    const auto validCounter = [=](uint32 address) {
        const auto offset = address - reinterpret_cast<uint32>(shadow);
        return !(address & 1u) && offset <= shadowSize - sizeof(WORD);
    };
    sections.reserve(image.dwSections);
    for(uint32 i = 0; i < image.dwSections; ++i)
    {
        auto& h = headers[i];
        const uint32 offset = h.dwVirtualAddr - image.dwBaseAddr;
        if(!h.dwVirtualSize || offset < shadowSize || offset >= image.dwSizeofImage ||
           h.dwVirtualSize > image.dwSizeofImage - offset ||
           !validCounter(h.dwHeadSharedRefCountAddr) || !validCounter(h.dwTailSharedRefCountAddr))
        {
            printf("Emu: invalid XBE section %lu at %08lX size %lX, counters %08lX/%08lX.\n",
                   i, h.dwVirtualAddr, h.dwVirtualSize, h.dwHeadSharedRefCountAddr, h.dwTailSharedRefCountAddr);
            return false;
        }
        auto* address = reinterpret_cast<uint08*>(h.dwVirtualAddr);
        if(!nativeImage.Contains(address, h.dwVirtualSize))
        {
            return false;
        }
        // Snapshot after thunk relocation and HLE patching so a reload keeps
        // the converted entry points. Never take write addresses from the
        // guest-editable header once the title has started.
        const uint32 bytes = h.dwSizeofRaw < h.dwVirtualSize ? h.dwSizeofRaw : h.dwVirtualSize;
        sections.push_back({ &h, address, h.dwVirtualSize,
                             reinterpret_cast<WORD*>(h.dwHeadSharedRefCountAddr),
                             reinterpret_cast<WORD*>(h.dwTailSharedRefCountAddr),
                             h.dwFlags.bPreload, {address, address + bytes} });
    }
    for(const auto& section : sections)
    {
        *section.head = *section.tail = 0;
    }
    for(const auto& section : sections)
    {
        section.header->dwSectionRefCount = section.references;
        if(section.references)
        {
            CountEdges(section, 1);
        }
        else if(!SetContents(section, false))
        {
            return false;
        }
    }
    return true;
}

bool EmuChangeSectionReference(void* header, bool load)
{
    const std::lock_guard lock(sectionMutex);
    for(auto& section : sections)
    {
        if(section.header != header)
        {
            continue;
        }
        const auto update = [&]
        {
            if(!SetContents(section, load))
            {
                return false;
            }
            CountEdges(section, load ? 1 : -1);
            return true;
        };
        if(!cxbx::kernel::ChangeSectionReference(section.references, load, update))
        {
            return false;
        }
        section.header->dwSectionRefCount = section.references;
        return true;
    }
    return false;
}
