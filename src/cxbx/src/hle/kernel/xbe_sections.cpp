#include "emulation_runtime.h"
#include "xbe_sections.h"

#include <cstring>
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
    uint32 references;
    std::vector<uint08> initialized;
};

std::mutex sectionMutex;
std::vector<Section> sections;

// HLE patching can split a section into several protection regions.
uint32 ImageSpan(uint08* address, uint32 remaining)
{
    MEMORY_BASIC_INFORMATION memory{};
    if(!VirtualQuery(address, &memory, sizeof(memory)) || memory.State != MEM_COMMIT ||
       memory.AllocationBase != GetModuleHandle(nullptr) ||
       (memory.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
    {
        return 0;
    }
    const auto available = memory.RegionSize - (address - static_cast<uint08*>(memory.BaseAddress));
    return remaining < available ? remaining : available;
}

// The converted image shares pages between adjacent sections. Keep the
// mapping and restore each region's protection after updating its bytes.
bool SetContents(const Section& section, bool load)
{
    const auto bytes = load ? section.initialized.size() : 0;
    for(uint32 offset = 0; offset < section.size;)
    {
        auto* address = section.address + offset;
        const auto size = ImageSpan(address, section.size - offset);
        DWORD oldProtection;
        if(!size || !VirtualProtect(address, size, PAGE_EXECUTE_READWRITE, &oldProtection))
        {
            return false;
        }
        const auto remaining = bytes > offset ? bytes - offset : 0;
        const auto copy = remaining < size ? remaining : size;
        if(copy)
        {
            std::memcpy(address, section.initialized.data() + offset, copy);
        }
        std::memset(address + copy, 0, size - copy);
        DWORD unused;
        if(!VirtualProtect(address, size, oldProtection, &unused))
        {
            return false;
        }
        offset += size;
    }
    FlushInstructionCache(GetCurrentProcess(), section.address, section.size);
    return true;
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
    const auto validCounter = [=](uint32 address) {
        const auto offset = address - reinterpret_cast<uint32>(shadow);
        return !(address & 1) && offset <= shadowSize - sizeof(WORD);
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
            printf("Emu: invalid XBE section %u at %08X size %X, counters %08X/%08X.\n",
                   i, h.dwVirtualAddr, h.dwVirtualSize, h.dwHeadSharedRefCountAddr, h.dwTailSharedRefCountAddr);
            return false;
        }
        auto* address = reinterpret_cast<uint08*>(h.dwVirtualAddr);
        for(uint32 pos = 0; pos < h.dwVirtualSize;)
        {
            const auto span = ImageSpan(address + pos, h.dwVirtualSize - pos);
            if(!span)
            {
                return false;
            }
            pos += span;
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
        auto& count = section.references;
        if(load ? count == UINT32_MAX : count == 0)
        {
            return false;
        }
        if(load ? count == 0 : count == 1)
        {
            if(!SetContents(section, load))
            {
                return false;
            }
            CountEdges(section, load ? 1 : -1);
        }
        section.header->dwSectionRefCount = load ? ++count : --count;
        return true;
    }
    return false;
}
