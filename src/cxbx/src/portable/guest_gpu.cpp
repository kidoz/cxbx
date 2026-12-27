// SPDX-License-Identifier: MIT
#include "guest_gpu.h"
#include "guest_memory.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "hw/nv2a_boot.h"
#include "hw/nv2a_pfifo.h"

namespace cxbx::portable
{
namespace
{
constexpr Word Gpu = 0xfd000000;
constexpr Word Cached = 0x80000000;
constexpr Word Ram = 64 * 1024 * 1024;
constexpr Word Fifo = 0x2000, Graphics = 0x400000, Display = 0x600000;
constexpr Word Interrupt = 0x100, Enable = 0x140;
constexpr Word PushEnable = 0x3200, Channel = 0x3204, DmaPush = 0x3220, DmaState = 0x3228;
constexpr Word Instance = 0x322c, Put = 0x3240, Get = 0x3244, Return = 0x324c, Count = 0x32a0;
constexpr Word Ramht = 0x2210;
Word Mask(unsigned bytes)
{
    return bytes == 1 ? 0xff : bytes == 2 ? 0xffff
                                          : UINT32_MAX;
}
} // namespace

GuestGpu::GuestGpu(uc_engine* engine, GuestMemory& ram) : GuestCpu{ engine }, memory(ram), renderer([this](Word instance, Word offset)
                                                                                                    { return Map(instance, offset); }),
                                                          registers(nv2a::DeviceState::RaminBase / 4)
{
    using Device = nv2a::DeviceState;
    const auto boot = nv2a::DecodeBootRegisters(0, 0, 0, 0, 0);
    Reg32(0) = 0x02a000a1;
    Reg32(0x200) = 0x1100;
    Reg32(PushEnable) = Reg32(DmaPush) = 1;
    Reg32(0x100200) = boot.pfbCfg0;
    Reg32(0x100204) = boot.pfbCfg1;
    Reg32(0x101000) = boot.straps;
    Reg32(0x680500) = 0x11c01;
    Reg32(0x680504) = 0xc01;
    Reg32(0x680508) = 0x201;
    // The user aperture aliases channel zero's DMA registers.
    const auto readChannel = [](uc_engine*, std::uint64_t offset, unsigned size, void* context) -> std::uint64_t
    {
        auto& gpu = *static_cast<GuestGpu*>(context);
        const auto address = static_cast<Word>(offset);
        if((address & ~3u) != 0x40 && (address & ~3u) != 0x44)
        {
            return 0;
        }
        // Like the Windows device, acknowledge a synchronous user submission
        // once the write returns. PFIFO retains the actual pusher state.
        return (gpu.Reg32(Put) >> ((address & 3) * 8)) & Mask(size);
    };
    const auto writeChannel = [](uc_engine*, std::uint64_t offset, unsigned size, std::uint64_t value, void* context)
    {
        if((offset & ~3ull) == 0x40)
        {
            const auto shift = (offset & 3) * 8;
            static_cast<GuestGpu*>(context)->Store(Put, static_cast<Word>(value) << shift, Mask(size) << shift);
        }
    };
    Check(uc_mmio_map(cpu, Gpu + 0x800000, 0x1000, readChannel, this, writeChannel, this));
    const auto readRegister = [](uc_engine*, std::uint64_t offset, unsigned size, void* context) -> std::uint64_t
    {
        auto& gpu = *static_cast<GuestGpu*>(context);
        const auto address = static_cast<Word>(offset);
        Word value = gpu.Reg32(address);
        switch(address & ~3u)
        {
            case Interrupt: value = gpu.Pending(); break;
            case 0x2400:
            case 0x3214: value |= 0x10; break;
            case 0x400700: value = 0; break;
            case 0x400720: value |= 1; break;
            case 0x600808: value = gpu.Reg32(address)++; break;
            case 0x100200: value |= 3; break;
        }
        return (value >> ((address & 3) * 8)) & Mask(size);
    };
    const auto writeRegister = [](uc_engine*, std::uint64_t offset, unsigned size, std::uint64_t value, void* context)
    {
        const auto address = static_cast<Word>(offset);
        const auto shift = (address & 3) * 8;
        static_cast<GuestGpu*>(context)->Store(address & ~3u, static_cast<Word>(value) << shift, Mask(size) << shift);
    };
    Check(uc_mmio_map(cpu, Gpu, Device::RaminBase, readRegister, this, writeRegister, this));
    Check(uc_mem_map_ptr(cpu, Gpu + Device::RaminBase, Device::RaminSize, UC_PROT_READ | UC_PROT_WRITE, device.RaminData()));
}

GuestGpu::~GuestGpu()
{
    uc_mem_unmap(cpu, Gpu + nv2a::DeviceState::RaminBase, nv2a::DeviceState::RaminSize);
    uc_mem_unmap(cpu, Gpu, nv2a::DeviceState::RaminBase);
    uc_mem_unmap(cpu, Gpu + 0x800000, 0x1000);
}

Word GuestGpu::Pending()
{
    Word pending = 0;
    for(const auto& [page, mask] : { std::pair{ Fifo, 0x100u }, std::pair{ Graphics, 0x1000u }, std::pair{ Display, 0x1000000u } })
    {
        if(Reg32(page + Interrupt) & Reg32(page + Enable))
        {
            pending |= mask;
        }
    }
    return pending;
}

bool GuestGpu::Tick(std::chrono::steady_clock::time_point now)
{
    if(now - vblank < std::chrono::microseconds(16667))
    {
        return false;
    }
    vblank = now;
    if(Reg32(Display + Enable) & 1)
    {
        Reg32(Display + Interrupt) |= 1;
    }
    return (Reg32(Enable) & 1) && Pending();
}

void GuestGpu::Store(Word offset, Word value, Word mask)
{
    if(trace && (offset >= 0x2000 && offset < 0x4000) && traceCount++ < 1200)
    {
        std::fprintf(stderr, "gpu %x = %x\n", offset, value);
    }
    auto& reg = Reg32(offset);
    value &= mask;
    switch(offset)
    {
        case 0:
        case Interrupt:
        // CPU writes are synchronous, so PFB write-combine flush is complete.
        case 0x100410:
        case 0x101000: return;
        case 0x8704:
            if(value & 1)
            {
                Reg32(0x8700) = 0;
            }
            return;
        case Fifo + Interrupt:
        case Graphics + Interrupt:
        case Display + Interrupt:
            reg &= ~value;
            return;
        default: reg = (reg & ~mask) | value; break;
    }
    if(offset == Display + 0x800)
    {
        scanout = reg & (Ram - 1);
    }
    if((offset == Put || offset == PushEnable || offset == DmaPush) && (Reg32(PushEnable) & 1) && (Reg32(DmaPush) & 0x1001) == 1)
    {
        Push();
    }
}

void GuestGpu::Push()
{
    using namespace nv2a;
    const auto dma = device.DecodeDmaObject((Reg32(Instance) & 0xffff) << 4);
    PfifoPusherState state{ Reg32(Get), Reg32(DmaState), Reg32(Count), Reg32(Return) };
    auto error = PfifoPusherError::None;
    const auto ring = memory.PhysicalBlock(Reg32(Put));
    if(!ring.bytes.empty())
    {
        submitted = true;
        state.get = PfifoRingStart(state.get, ring.base, static_cast<Word>(ring.bytes.size()));
    }
    if(trace && traceCount++ < 1200 && state.get != Reg32(Put))
    {
        std::fprintf(stderr, "push %x %x ring %x dma %x limit %x\n", state.get, Reg32(Put), ring.base, dma ? dma->LegacyPusherAddress() : 0, dma ? dma->limit : 0);
    }
    // A circular command list must yield even if the guest never writes GET.
    for(Word budget = 65536; state.get != Reg32(Put) && budget; --budget)
    {
        Word word{};
        if(!ring.bytes.empty())
        {
            const Word relative = state.get - ring.base;
            if(relative > ring.bytes.size() - 4)
            {
                error = PfifoPusherError::Protection;
                break;
            }
            std::memcpy(&word, ring.bytes.data() + relative, 4);
        }
        else if(!dma || !IsPfifoDmaWordInRange(state.get, dma->limit) ||
                std::uint64_t(dma->LegacyPusherAddress()) + state.get + 4 > Ram ||
                uc_mem_read(cpu, Cached + dma->LegacyPusherAddress() + state.get, &word, 4) != UC_ERR_OK)
        {
            error = PfifoPusherError::Protection;
            break;
        }
        const auto step = StepPfifoPusher(state, word);
        if(step.kind == PfifoPusherStepKind::Error)
        {
            error = step.error;
            break;
        }
        if(step.kind == PfifoPusherStepKind::Method)
        {
            Method(step.subchannel, step.method, step.data);
        }
    }
    if(error != PfifoPusherError::None)
    {
        if(trace && traceCount++ < 1200)
        {
            std::fprintf(stderr, "push error %u at %x\n", unsigned(error), state.get);
        }
        state.methodState = ApplyPfifoPusherError(state.methodState, error);
        Reg32(DmaPush) |= 0x1000;
        Reg32(Fifo + Interrupt) |= 0x1000;
    }
    Reg32(Get) = state.get;
    Reg32(DmaState) = state.methodState;
    Reg32(Count) = state.dataCount;
    Reg32(Return) = state.subroutine;
}

std::span<std::uint8_t> GuestGpu::Map(Word instance, Word offset) const
{
    // Some guest drivers submit a CPU alias instead of a DMA-relative offset.
    Word limit = Ram;
    if(offset >= Cached && offset < Cached + Ram)
    {
        offset -= Cached;
    }
    else if(instance)
    {
        const auto dma = device.DecodeDmaObject(instance);
        if(!dma || offset > dma->limit || std::uint64_t(dma->AdjustedAddress()) + offset >= Ram)
        {
            return {};
        }
        limit = std::min<std::uint64_t>(Ram, std::uint64_t(dma->limit) - offset + 1);
        offset += dma->AdjustedAddress();
    }
    const auto block = memory.PhysicalBlock(offset);
    if(block.bytes.empty())
    {
        return {};
    }
    const auto tail = block.bytes.subspan(offset - block.base);
    return tail.first(std::min<std::size_t>(limit, tail.size()));
}

void GuestGpu::DmaWrite(Word instance, Word offset, const void* source, Word size)
{
    const auto dma = device.DecodeDmaObject(instance);
    if(!dma || offset > dma->limit || size - 1 > dma->limit - offset ||
       std::uint64_t(dma->AdjustedAddress()) + offset + size > Ram)
    {
        return;
    }
    if(uc_mem_write(cpu, Cached + dma->AdjustedAddress() + offset, source, size) != UC_ERR_OK)
    {
        Reg32(Graphics + Interrupt) |= 0x100000;
    }
}

void GuestGpu::Method(Word channel, Word method, Word data)
{
    if(trace && traceCount++ < 1200)
    {
        std::fprintf(stderr, "method %x %x %x %x\n", channel, classes[channel], method, data);
    }
    if(!method || (method >= 0x180 && method < 0x200))
    {
        const auto object = device.LookupRamht(data, Reg32(Ramht), Reg32(Channel) & 31);
        if(!method)
        {
            if(object)
            {
                classes[channel] = object->objectClass;
            }
            return;
        }
        if(object)
        {
            data = object->instance;
        }
        else if(method == 0x1a4 || method == 0x1a8)
        {
            data = UINT32_MAX;
        }
    }
    if(method == 0x100)
    {
        if(data)
        {
            // The guest interrupt handler checks NSOURCE and the trapped
            // method before acknowledging a software notification.
            Reg32(Graphics + 0x108) = 0x40;
            Reg32(Graphics + 0x704) = ((Reg32(Channel) & 31) << 20) | (channel << 16) | method;
            Reg32(Graphics + 0x708) = data;
            Reg32(Graphics + Interrupt) |= 0x100000;
        }
        return;
    }
    Reg32(Graphics + method) = data;
    if(classes[channel] == 0x62)
    {
        blit.SetSurfacesMethod(method, data);
    }
    else if(classes[channel] == 0x9f && blit.SetBlitMethod(method, data))
    {
        const Word rowBytes = (data & 0xffff) * 4, height = data >> 16;
        const auto src = nv2a::ResolveBlitSpan(blit.source, 0, rowBytes, height);
        const auto dst = nv2a::ResolveBlitSpan(blit.destination, 0, rowBytes, height);
        const auto input = Map(blit.source.dma, src.address);
        const auto output = Map(blit.destination.dma, dst.address);
        if(src.size && dst.size && src.size <= input.size() && dst.size <= output.size())
        {
            static_cast<void>(nv2a::CopyBlitRows(input, output, blit.source.pitch, blit.destination.pitch, rowBytes, height));
        }
    }
    if(classes[channel] != 0x97)
    {
        return;
    }
    renderer.Method(method, data);
    const auto step = nv2a::ApplyPgraphSemaphoreMethod(semaphore, method, data);
    if(step.kind == nv2a::PgraphSemaphoreStepKind::Release)
    {
        const auto& release = step.release;
        DmaWrite(release.contextDmaSemaphore, release.offset, &release.value, 4);
    }
    if(const auto report = nv2a::ApplyPgraphReportMethod(reports, method, data))
    {
        const auto elapsed = std::chrono::steady_clock::now().time_since_epoch();
        const auto time = std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count();
        const std::array row{ static_cast<Word>(time), static_cast<Word>(time >> 32), report->value, 0u };
        DmaWrite(report->contextDma, report->offset, row.data(), sizeof(row));
    }
}
} // namespace cxbx::portable
