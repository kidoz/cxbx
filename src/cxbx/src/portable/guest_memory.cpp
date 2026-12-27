// SPDX-License-Identifier: MIT
#include "guest_memory.h"
#include "guest_virtual_range.h"
#include "core/nvnet.h"
#include "core/section_reference.h"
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
constexpr Word Apu = 0xfe800000;
constexpr Word Page = 4096;
constexpr Word Ram = 64 * 1024 * 1024;
constexpr Word Pool = 0xc0000000;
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
    Check(uc_mem_map(cpu, Cached, 0x100000, UC_PROT_READ | UC_PROT_WRITE));
    gpu = std::make_unique<GuestGpu>(engine, *this);
    const auto readApu = [](uc_engine*, std::uint64_t offset, unsigned size, void* context) -> std::uint64_t
    {
        auto& self = *static_cast<GuestMemory*>(context);
        auto value = self.apu[offset / 4];
        if((offset & ~3ull) == 0x200c)
        {
            const auto elapsed = std::chrono::steady_clock::now() - self.started;
            value = static_cast<Word>(std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count() / 100);
        }
        else if((offset & ~3ull) == 0x20010)
        {
            value = 0x80; // The PIO queue drains synchronously.
        }
        return Extract(value, static_cast<Word>(offset), size);
    };
    const auto writeApu = [](uc_engine*, std::uint64_t offset, unsigned size, std::uint64_t value, void* context)
    {
        auto& reg = static_cast<GuestMemory*>(context)->apu[offset / 4];
        reg = Merge(reg, static_cast<Word>(value), static_cast<Word>(offset), size);
    };
    Check(uc_mmio_map(cpu, Apu, 0x80000, readApu, this, writeApu, this));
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

namespace
{
void CountPages(GuestCpu cpu, const GuestImage::Section& section, int change)
{
    for(const auto counter : { section.head, section.tail })
    {
        if(counter)
        {
            cpu.Write(counter, static_cast<std::uint16_t>(cpu.Read<std::uint16_t>(counter) + change));
        }
    }
}
} // namespace

void GuestMemory::InitializeSections(GuestImage& image)
{
    for(const auto& section : image.sections)
    {
        for(const auto counter : { section.head, section.tail })
        {
            if(counter)
            {
                Write(counter, std::uint16_t{});
            }
        }
    }
    for(const auto& section : image.sections)
    {
        Write(section.header + 24, section.references);
        if(section.references)
        {
            CountPages(*this, section, 1);
        }
        else
        {
            const std::vector<std::uint8_t> zeros(section.size);
            Check(uc_mem_write(cpu, section.address, zeros.data(), zeros.size()));
        }
    }
}

Word GuestMemory::ChangeSection(GuestImage& image, Word header, bool load)
{
    // Use the immutable loader ranges and the relocated snapshot. The
    // running title can change both its headers and its section contents.
    for(auto& section : image.sections)
    {
        if(section.header != header)
        {
            continue;
        }
        const auto update = [&]
        {
            const std::vector<std::uint8_t> zeros(load ? 0 : section.size);
            const auto* data = load ? image.bytes.data() + (section.address - GuestImage::Base) : zeros.data();
            Check(uc_mem_write(cpu, section.address, data, section.size));
            Check(uc_ctl_remove_cache(cpu, section.address, section.address + section.size));
            CountPages(*this, section, load ? 1 : -1);
            return true;
        };
        if(!kernel::ChangeSectionReference(section.references, load, update))
        {
            return InvalidParameter;
        }
        Write(header + 24, section.references);
        return 0;
    }
    return InvalidParameter;
}

GuestMemory::Reboot GuestMemory::Save(Word displayAddress) const
{
    Reboot state;
    const auto launchPage = Read<Word>(LaunchDataPage);
    for(const auto& [base, block] : blocks)
    {
        for(Word i = 0; i < block.persistent.size();)
        {
            if(!block.persistent[i])
            {
                ++i;
                continue;
            }
            const auto first = i;
            while(i < block.persistent.size() && block.persistent[i])
            {
                ++i;
            }
            const auto begin = base + first * Page;
            const auto length = (i - first) * Page;
            const auto* data = block.physical.get() + first * Page;
            state.regions.push_back({ begin, block.protection, { data, data + length } });
            if(launchPage - begin < length)
            {
                state.launchPage = launchPage;
            }
            if(displayAddress - begin < length)
            {
                state.display = displayAddress;
            }
        }
    }
    return state;
}

void GuestMemory::Restore(const Reboot& state)
{
    for(const auto& region : state.regions)
    {
        const auto size = static_cast<Word>(region.bytes.size());
        if(Allocate(region.base, size, region.protection, true, Page, region.base + size) != region.base)
        {
            throw std::runtime_error("Cannot restore persistent guest memory");
        }
        Check(uc_mem_write(cpu, region.base, region.bytes.data(), size));
        blocks.at(region.base).persistent.assign(size / Page, true);
    }
    Write(LaunchDataPage, state.launchPage);
}

GuestMemory::Allocation GuestMemory::PhysicalBlock(Word address) const
{
    if(address < Ram)
    {
        const auto upper = blocks.upper_bound(Cached + address);
        if(upper != blocks.begin())
        {
            const auto& [base, block] = *std::prev(upper);
            if(block.physical && Cached + address - base < block.size)
            {
                return { base - Cached, { block.physical.get(), block.size } };
            }
        }
    }
    return {};
}

std::optional<Word> GuestMemory::TakeScanout()
{
    const auto value = gpu->scanout;
    gpu->scanout.reset();
    return value;
}

Word GuestMemory::Tick()
{
    Word pending = codec.Advance() ? 1u << 6 : 0;
    if(failure)
    {
        std::rethrow_exception(failure);
    }
    using namespace std::chrono;
    const auto now = steady_clock::now();
    if(now - frame >= milliseconds(1))
    {
        frame = now;
        EmuUsb0SignalInterrupt([]
                               { memory->usbInterrupt = true; });
        if(usbInterrupt)
        {
            pending |= 1u << 1;
            usbInterrupt = false;
        }
    }
    if(gpu->Tick(now))
    {
        pending |= 1u << 3;
    }
    return pending;
}

bool GuestMemory::Transfer(Word address, void* dest, const void* source, Word bytes) const
{
    if(!address || address >= Ram || !bytes || bytes > Ram - address)
    {
        return false;
    }
    if(!pinned.empty() && pinned.contains(address / Page))
    {
        while(bytes)
        {
            const auto pin = pinned.find(address / Page);
            if(pin == pinned.end())
            {
                return false;
            }
            const auto guest = pin->second.page + address % Page;
            const auto count = std::min(bytes, Page - address % Page);
            if(dest)
            {
                if(uc_mem_read(cpu, guest, dest, count) != UC_ERR_OK)
                {
                    return false;
                }
                dest = static_cast<char*>(dest) + count;
            }
            else
            {
                if(uc_mem_write(cpu, guest, source, count) != UC_ERR_OK)
                {
                    return false;
                }
                source = static_cast<const char*>(source) + count;
            }
            bytes -= count;
            address += count;
        }
        return true;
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
    std::erase_if(pinned, [&](const auto& entry)
                  { return entry.second.page - base < block.size; });
    Check(uc_mem_unmap(cpu, base, block.size));
    if(block.physical)
    {
        Check(uc_mem_unmap(cpu, base - Cached + Shadow, block.size));
    }
    blocks.erase(base);
}

Word GuestMemory::Physical(Word address) const
{
    return address & (Ram - 1);
}

void GuestMemory::LockPages(Word address, Word size, bool unlock)
{
    if(!size || size > Ram || size - 1 > UINT32_MAX - address)
    {
        return;
    }
    for(Word index = address / Page; index <= (address + size - 1) / Page; ++index)
    {
        const auto page = index * Page;
        const auto physical = Physical(page) / Page;
        const auto it = pinned.find(physical);
        if(it == pinned.end())
        {
            if(!unlock)
            {
                pinned.emplace(physical, Pin{ page, 1 });
            }
        }
        else if(it->second.page == page)
        {
            if(!unlock)
            {
                ++it->second.count;
            }
            else if(!--it->second.count)
            {
                pinned.erase(it);
            }
        }
    }
}

Word GuestMemory::Protect(Word address, Word size, Word protection, Word previous, Operation operation)
{
    const auto it = blocks.upper_bound(address);
    const auto access = Permissions(protection);
    if(it == blocks.begin() || access < 0 || !size)
    {
        return InvalidParameter;
    }
    auto& [base, block] = *std::prev(it);
    const auto offset = address - base;
    if(offset >= block.size || size > block.size - offset)
    {
        return InvalidParameter;
    }
    const auto begin = offset / Page, end = Align(offset + size, Page) / Page;
    const auto length = (end - begin) * Page;
    const auto first = base + begin * Page;
    block.protections.resize(block.size / Page, block.protection);
    if(operation == Operation::Protect && std::find(block.protections.begin() + begin, block.protections.begin() + end, 0u) != block.protections.begin() + end)
    {
        return 0xc000002d; // STATUS_NOT_COMMITTED
    }
    if(operation == Operation::Decommit)
    {
        for(const auto& [key, pin] : pinned)
        {
            if(pin.page - first < length)
            {
                return InvalidParameter;
            }
        }
        // Discard the contents so that a later commit sees fresh zero pages.
        Check(uc_mem_unmap(cpu, first, length));
        Check(uc_mem_map(cpu, first, length, UC_PROT_NONE));
        std::fill(block.protections.begin() + begin, block.protections.begin() + end, 0);
        return 0;
    }
    if(previous)
    {
        Write(previous, block.protections[begin]);
    }
    Check(uc_mem_protect(cpu, first, length, access));
    if(block.physical)
    {
        Check(uc_mem_protect(cpu, first - Cached + Shadow, length, access));
    }
    std::fill(block.protections.begin() + begin, block.protections.begin() + end, protection);
    return 0;
}

Word GuestMemory::Call(Word ordinal, const Word* args)
{
    switch(ordinal)
    {
        case 15:
        {
            const auto base = Allocate(Pool, args[0], 4, false, Page, Pool + Ram);
            if(base)
            {
                blocks.at(base).poolBytes = args[0];
            }
            return base;
        }
        case 17:
        case 23:
        {
            const auto block = blocks.find(args[0]);
            if(block == blocks.end() || !block->second.poolBytes)
            {
                return 0;
            }
            if(ordinal == 23)
            {
                return block->second.poolBytes;
            }
            Release(args[0]);
            return 0;
        }
        case 175:
            LockPages(args[0], args[1], (args[2] & 0xff) != 0);
            return 0;
        case 176:
        {
            const auto physical = Physical(args[0]) / Page;
            const auto pin = pinned.find(physical);
            const auto page = pin == pinned.end() ? Cached + physical * Page : pin->second.page;
            LockPages(page, Page, (args[1] & 0xff) != 0);
            return 0;
        }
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
        case 167:
        case 169:
        {
            if(!args[0] || args[0] > Ram - Page)
            {
                return 0;
            }
            const bool stack = ordinal == 169;
            const auto size = Align(args[0], Page) + (stack ? Page : 0);
            const auto base = Allocate(nextSystem, size, stack ? 4 : args[1], false, Page, 0xf0000000);
            if(!base)
            {
                return 0;
            }
            nextSystem = base + size;
            if(stack)
            {
                blocks.at(base).stack = true;
                Protect(base, Page, 1, 0);
                return nextSystem;
            }
            return base;
        }
        case 168:
        {
            if(args[1])
            {
                Write(args[1], 0x10000u);
            }
            const Word size = args[0] == UINT32_MAX ? 0x10000 : std::max(0x10000u, args[0]);
            if(!instance || blocks.at(instance).size < size)
            {
                const auto base = Allocate(VirtualBase, size, 4, false, Page, VirtualLimit);
                if(!base)
                {
                    return 0;
                }
                if(instance)
                {
                    Release(instance);
                }
                instance = base;
            }
            return instance;
        }
        case 170:
        case 172:
        {
            const Word base = ordinal == 170 ? args[1] - Page : args[0];
            const auto it = blocks.find(base);
            if(base < 0xd0000000 || it == blocks.end() || it->second.stack != (ordinal == 170))
            {
                return 0;
            }
            const auto size = it->second.size;
            if(ordinal == 170 ? args[0] != base + size : (args[1] && (args[1] > size || Align(args[1], Page) != size)))
            {
                return 0;
            }
            Release(base);
            return size / Page;
        }
        case 181:
        {
            if(Read<Word>(args[0]) != 36)
            {
                return 0xc0000004;
            }
            Word total{}, stack{}, pool{}, reserved{}, committed{};
            for(const auto& [base, block] : blocks)
            {
                const auto bytes = block.size - static_cast<Word>(std::count(block.protections.begin(), block.protections.end(), 0u)) * Page;
                total += bytes;
                if(block.poolBytes || block.physical)
                {
                    pool += bytes;
                }
                else if(!block.stack)
                {
                    committed += bytes;
                    reserved += block.size;
                }
                if(block.stack)
                {
                    stack += block.size - Page;
                }
            }
            Write(args[0], std::array{ 36u, Ram / Page, (Ram - std::min(total, Ram)) / Page, committed, reserved, 0u, pool / Page, stack / Page, 0u });
            return 0;
        }
        case 182: return Protect(args[0], args[1], args[2], 0);
        case 204:
        {
            const auto address = Read<Word>(args[0]), size = Read<Word>(args[1]);
            const auto status = Protect(address, size, args[2], args[3]);
            if(!status)
            {
                const auto range = kernel::CoverGuestPages(address, size);
                Write(args[0], range.base);
                Write(args[1], range.size);
            }
            return status;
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
            const auto upper = blocks.upper_bound(args[0]);
            if(upper != blocks.begin())
            {
                const auto& [base, block] = *std::prev(upper);
                const auto offset = args[0] - base;
                if(offset < block.size)
                {
                    return Permissions(block.protections.empty() ? block.protection : block.protections[offset / Page]) > 0;
                }
            }
            std::uint8_t byte{};
            return uc_mem_read(cpu, args[0], &byte, 1) == UC_ERR_OK;
        }
        case 178:
        case 179:
        case 180:
        case 217:
        {
            const Word address = args[0];
            const auto it = blocks.upper_bound(address);
            if(it == blocks.begin() || address - std::prev(it)->first >= std::prev(it)->second.size)
            {
                if(ordinal == 217 && address >= 0xd0000000 && address < nextSystem)
                {
                    const auto page = address & ~(Page - 1);
                    const auto end = it == blocks.end() ? nextSystem : std::min(nextSystem, it->first);
                    Write(args[1], std::array{ page, 0xd0000000u, 1u, end - page, 0x2000u, 0u, 0x20000u });
                    return 0;
                }
                return ordinal == 217 ? InvalidParameter : 0;
            }
            auto& [base, block] = *std::prev(it);
            if(ordinal == 178)
            {
                const auto offset = address - base;
                if(!block.physical || !args[1] || args[1] > block.size - offset)
                {
                    return InvalidParameter;
                }
                block.persistent.resize(block.size / Page);
                std::fill(block.persistent.begin() + offset / Page, block.persistent.begin() + Align(offset + args[1], Page) / Page, (args[2] & 0xff) != 0);
                return 0;
            }
            const auto index = (address - base) / Page;
            const auto current = block.protections.empty() ? block.protection : block.protections[index];
            if(ordinal == 217)
            {
                Word end = block.size / Page;
                if(!block.protections.empty())
                {
                    end = index + 1;
                    while(end < block.size / Page && block.protections[end] == current)
                    {
                        ++end;
                    }
                }
                Write(args[1], std::array{ base + index * Page, base, block.protection, (end - index) * Page, current ? 0x1000u : 0x2000u, current, 0x20000u });
                return 0;
            }
            return ordinal == 179 ? current : block.size - index * Page;
        }
        case 184:
        {
            const Word requested = Read<Word>(args[0]);
            const Word size = Read<Word>(args[2]);
            if(!size || size > Ram || Permissions(args[4]) < 0 || args[1] || (args[3] != 0x3000 && args[3] != 0x1000 && args[3] != 0x2000) ||
               (requested && (requested < VirtualBase || requested > VirtualLimit - size || (args[3] != 0x1000 && requested % Page))))
            {
                return InvalidParameter;
            }
            if(requested && args[3] == 0x1000)
            {
                const auto status = Protect(requested, size, args[4], 0, Operation::Commit);
                if(!status)
                {
                    const auto range = kernel::CoverGuestPages(requested, size);
                    Write(args[0], range.base);
                    Write(args[2], range.size);
                }
                return status;
            }
            const Word address = Allocate(requested ? requested : VirtualBase, size, args[3] == 0x2000 ? 1 : args[4], false, Page,
                                          requested ? requested + Align(size, Page) : VirtualLimit);
            if(!address)
            {
                return 0xc0000017;
            }
            if(args[3] == 0x2000)
            {
                auto& block = blocks.at(address);
                block.protection = args[4];
                block.protections.assign(block.size / Page, 0);
            }
            Write(args[0], address);
            Write(args[2], Align(size, Page));
            return 0;
        }
        case 199:
        {
            const Word base = Read<Word>(args[0]);
            if(base < VirtualBase || base >= VirtualLimit || base == instance)
            {
                return InvalidParameter;
            }
            if(args[2] == 0x4000)
            {
                Word size = Read<Word>(args[1]);
                if(!size && blocks.contains(base))
                {
                    size = blocks.at(base).size;
                }
                const auto status = Protect(base, size, 1, 0, Operation::Decommit);
                if(!status)
                {
                    const auto range = kernel::CoverGuestPages(base, size);
                    Write(args[0], range.base);
                    Write(args[1], range.size);
                }
                return status;
            }
            if(!blocks.contains(base) || args[2] != 0x8000 || Read<Word>(args[1]))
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
