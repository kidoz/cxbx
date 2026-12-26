// SPDX-License-Identifier: MIT
#include "guest_memory.h"
#include "core/nvnet.h"
#include "../hle/runtime/usb_memory.h"
#include "../hle/runtime/usb_ohci.h"
#include "../hle/runtime/contiguous_alias.h"

#include <algorithm>
#include <array>
#include <bit>
#include <vector>

namespace
{
using namespace cxbx::portable;
constexpr Word Cached = cxbx::runtime::alias::MapBase;
constexpr Word Shadow = 0xf0000000;
constexpr Word Ac97 = 0xfec00000;
constexpr Word Nvnet = 0xfef00000;
constexpr Word Usb = 0xfed00000;
constexpr Word Gpu = 0xfd000000;
constexpr Word Page = 4096;
constexpr Word Ram = 64 * 1024 * 1024;
constexpr Word VirtualBase = 0x10000000;
constexpr Word VirtualLimit = VirtualBase + Ram;

// The shared OHCI transfer engine calls back synchronously on the CPU thread.
thread_local GuestMemory* memory = nullptr;

Word Align(Word value, Word alignment)
{
    return (value + alignment - 1) & ~(alignment - 1);
}

int Permissions(Word protection)
{
    switch(protection & 0xff)
    {
        case 1: return UC_PROT_NONE;
        case 2: return UC_PROT_READ;
        case 4: return UC_PROT_READ | UC_PROT_WRITE;
        case 16: return UC_PROT_EXEC;
        case 32: return UC_PROT_READ | UC_PROT_EXEC;
        case 64: return UC_PROT_ALL;
        default: return -1;
    }
}

Word Extract(Word value, Word offset, unsigned size)
{
    const Word mask = size == 1 ? 0xffu : size == 2 ? 0xffffu
                                                    : UINT32_MAX;
    return (value >> ((offset & 3) * 8)) & mask;
}

Word Merge(Word previous, Word value, Word offset, unsigned size)
{
    const Word shift = (offset & 3) * 8;
    const Word mask = Extract(UINT32_MAX, 0, size) << shift;
    return (previous & ~mask) | ((value << shift) & mask);
}

std::uint64_t ReadUsb(uc_engine*, std::uint64_t offset, unsigned size, void*)
{
    const auto value = EmuUsb0ReadRegister32(Usb + (static_cast<Word>(offset) & ~3u));
    return Extract(value, static_cast<Word>(offset), size);
}

void WriteUsb(uc_engine*, std::uint64_t offset, unsigned size, std::uint64_t value, void*)
{
    const Word address = Usb + (static_cast<Word>(offset) & ~3u);
    const Word old = size == 4 ? 0 : EmuUsb0ReadRegister32(address);
    EmuUsb0WriteRegister32(address, Merge(old, static_cast<Word>(value), static_cast<Word>(offset), size));
}
} // namespace

std::FILE* UsbTraceStream()
{
    return stderr;
}

std::uint32_t UsbThreadId()
{
    return 0;
}

Word EmuUsb0HostFromPhysical(Word physical)
{
    return physical & 0x07ffffff;
}

bool EmuUsb0ReadGuest(Word physical, void* dest, Word bytes)
{
    return memory && memory->Transfer(EmuUsb0HostFromPhysical(physical), dest, nullptr, bytes);
}

bool EmuUsb0WriteGuest(Word physical, const void* source, Word bytes)
{
    return memory && memory->Transfer(EmuUsb0HostFromPhysical(physical), nullptr, source, bytes);
}

namespace cxbx::portable
{
GuestMemory::GuestMemory(uc_engine* engine, GuestAudio& output)
    : GuestCpu{ engine }, audioOutput(output), codec(Pcm, this)
{
    using Device = nv2a::DeviceState;
    Check(uc_mem_map(cpu, Gpu, Page, UC_PROT_READ));
    Write(Gpu, Word{ 0x02a000a1 }); // NV_PMC_BOOT_0
    Check(uc_mem_map_ptr(cpu, Gpu + Device::RaminBase, Device::RaminSize, UC_PROT_READ | UC_PROT_WRITE,
                         gpu->RaminData()));
    Check(uc_mmio_map(cpu, Usb, Page, ReadUsb, nullptr, WriteUsb, nullptr));
    Check(uc_mmio_map(cpu, Ac97, Page, [](uc_engine*, std::uint64_t offset, unsigned size, void* context) -> std::uint64_t
                      {
            const Word address = static_cast<Word>(offset);
            return Extract(static_cast<GuestMemory*>(context)->codec.Read(address), address, size); }, this, [](uc_engine*, std::uint64_t offset, unsigned size, std::uint64_t value, void* context)
                      { static_cast<GuestMemory*>(context)->codec.Write(static_cast<Word>(offset), size, static_cast<Word>(value)); }, this));
    Check(uc_mmio_map(cpu, Nvnet, Page, [](uc_engine*, std::uint64_t offset, unsigned size, void* context) -> std::uint64_t
                      { return Extract(static_cast<GuestMemory*>(context)->network[offset / 4], static_cast<Word>(offset), size); }, this, [](uc_engine*, std::uint64_t offset, unsigned size, std::uint64_t value, void* context)
                      {
            auto& current = static_cast<GuestMemory*>(context)->network[offset / 4];
            const auto address = static_cast<Word>(offset);
            current = nvnet::RegisterValueAfterWrite(address & ~3u, Merge(current, static_cast<Word>(value), address, size)); }, this));
    EmuUsb0Reset();
    memory = this;
}

GuestMemory::~GuestMemory()
{
    memory = nullptr;
    for(const auto& [address, block] : blocks)
    {
        if(block.physical)
        {
            uc_mem_unmap(cpu, address, block.size);
            uc_mem_unmap(cpu, address - Cached + Shadow, block.size);
        }
    }
    uc_mem_unmap(cpu, Gpu + nv2a::DeviceState::RaminBase, nv2a::DeviceState::RaminSize);
}

void GuestMemory::Pcm(void* context, Word descriptor) noexcept
{
    auto& self = *static_cast<GuestMemory*>(context);
    try
    {
        std::array<Word, 2> entry{};
        if(!self.Transfer(descriptor, entry.data(), nullptr, sizeof(entry)))
        {
            return;
        }
        // AC97 counts individual 16-bit samples. Only complete stereo frames
        // are submitted to SDL, on the emulation thread after the DMA read.
        const Word bytes = (entry[1] & 0xfffe) * 2;
        std::vector<std::uint8_t> data(bytes);
        if(bytes && self.Transfer(entry[0], data.data(), nullptr, bytes))
        {
            self.audioOutput.Submit(data);
        }
    }
    catch(...)
    {
        self.failure = std::current_exception();
    }
}

void GuestMemory::Tick()
{
    codec.Advance();
    if(failure)
    {
        std::rethrow_exception(failure);
    }
    using namespace std::chrono;
    const auto now = steady_clock::now();
    if(now - frame >= milliseconds(1))
    {
        frame = now;
        EmuUsb0SignalInterrupt([] {});
    }
}

bool GuestMemory::Transfer(Word address, void* dest, const void* source, Word bytes) const
{
    if(!address || address >= Ram || !bytes || bytes > Ram - address)
    {
        return false;
    }
    const auto it = blocks.upper_bound(Cached + address);
    if(it != blocks.begin())
    {
        const auto& [base, block] = *std::prev(it);
        const auto offset = Cached + address - base;
        if(block.physical && offset < block.size)
        {
            if(bytes > block.size - offset)
            {
                return false;
            }
            address += Cached;
        }
    }
    return dest ? uc_mem_read(cpu, address, dest, bytes) == UC_ERR_OK : uc_mem_write(cpu, address, source, bytes) == UC_ERR_OK;
}

Word GuestMemory::Allocate(Word base, Word size, Word protection, bool contiguous, Word alignment, Word limit)
{
    const auto access = Permissions(protection);
    if(!size || size > Ram || access < 0 || !std::has_single_bit(alignment) || alignment > Ram)
    {
        return 0;
    }
    size = Align(size, Page);
    base = Align(base, alignment);
    for(const auto& [address, block] : blocks)
    {
        if(address >= limit || address >= base + size)
        {
            break;
        }
        if(address + block.size > base)
        {
            base = Align(address + block.size, alignment);
        }
    }
    if(base >= limit || size > limit - base)
    {
        return 0;
    }
    Mapping block{ size, protection, {} };
    if(contiguous)
    {
        block.physical = std::make_unique<std::uint8_t[]>(size);
        Check(uc_mem_map_ptr(cpu, base, size, access, block.physical.get()));
        Check(uc_mem_map_ptr(cpu, base - Cached + Shadow, size, access, block.physical.get()));
    }
    else
    {
        Check(uc_mem_map(cpu, base, size, access));
    }
    blocks.emplace(base, std::move(block));
    return base;
}

void GuestMemory::Release(Word base)
{
    const auto& block = blocks.at(base);
    Check(uc_mem_unmap(cpu, base, block.size));
    if(block.physical)
    {
        Check(uc_mem_unmap(cpu, base - Cached + Shadow, block.size));
    }
    blocks.erase(base);
}

Word GuestMemory::Physical(Word address) const
{
    return address & 0x07ffffff;
}

Word GuestMemory::Call(Word ordinal, const Word* args)
{
    switch(ordinal)
    {
        case 165: return Allocate(Cached + 0x02000000, args[0], 4, true, Page, Cached + Ram);
        case 166:
        {
            if(args[1] >= Ram || args[1] > args[2])
            {
                return 0;
            }
            const auto first = std::max(args[1], 0x100000u);
            const auto end = std::min(args[2], Ram - 1) + 1;
            return Allocate(Cached + first, args[0], args[4], true, std::max(args[3], Page), Cached + end);
        }
        case 171:
            if(blocks.contains(args[0]) && blocks.at(args[0]).physical)
            {
                Release(args[0]);
            }
            return 0;
        case 173: return Physical(args[0]);
        case 174:
        {
            std::uint8_t byte{};
            return uc_mem_read(cpu, args[0], &byte, 1) == UC_ERR_OK;
        }
        case 179:
        case 180:
        case 217:
        {
            const Word address = args[0];
            const auto it = blocks.upper_bound(address);
            if(it == blocks.begin())
            {
                return ordinal == 217 ? InvalidParameter : 0;
            }
            const auto& [base, block] = *std::prev(it);
            if(address - base >= block.size)
            {
                return ordinal == 217 ? InvalidParameter : 0;
            }
            if(ordinal == 217)
            {
                Write(args[1], std::array{ base, base, block.protection, block.size, 0x1000u, block.protection, 0x20000u });
                return 0;
            }
            return ordinal == 179 ? block.protection : block.size;
        }
        case 184:
        {
            const Word requested = Read<Word>(args[0]);
            const Word size = Read<Word>(args[2]);
            if(!size || size > Ram || args[1] || (args[3] != 0x3000 && args[3] != 0x1000) ||
               (requested && (requested < VirtualBase || requested > VirtualLimit - size || requested % Page)))
            {
                return InvalidParameter;
            }
            const Word address = Allocate(requested ? requested : VirtualBase, size, args[4], false, Page,
                                          requested ? requested + Align(size, Page) : VirtualLimit);
            if(!address)
            {
                return 0xc0000017;
            }
            Write(args[0], address);
            Write(args[2], Align(size, Page));
            return 0;
        }
        case 199:
        {
            const Word base = Read<Word>(args[0]);
            if(!blocks.contains(base) || blocks.at(base).physical || args[2] != 0x8000 || Read<Word>(args[1]))
            {
                return InvalidParameter;
            }
            Write(args[1], blocks.at(base).size);
            Release(base);
            return 0;
        }
        default: throw std::runtime_error("Unexpected memory export");
    }
}
} // namespace cxbx::portable
