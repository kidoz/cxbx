// SPDX-License-Identifier: MIT
#include "guest_d3d.h"
#include "guest_image.h"
#include "guest_memory.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <utility>
#include <initializer_list>

namespace cxbx::portable
{
namespace
{
constexpr Word D3dGateway = Gateway + 0x800;
constexpr Word InvalidCall = 0x8876086c;
constexpr Word NoMemory = 0x8007000e;
using Globals = d3d::DebugGlobals;

Word Load(const std::uint8_t* src)
{
    Word value;
    std::memcpy(&value, src, sizeof(value));
    return value;
}
} // namespace

enum class GuestD3d::Method
{
    IDirect3D8_CreateDevice,
    Clear,
    Swap,
    GetDebugMarker,
    SetDebugMarker,
    D3DPERF_Reset,
    D3DPERF_GetPushBufferInfo,
    D3DPERF_SetMarker,
    D3DPERF_BeginEvent,
    D3DPERF_EndEvent,
    MakeSpace,
    BlockUntilIdle,
    SetTileNoWait,
    GetTile,
    IsBusy,
    D3DCommonSetMultiSampleModeAndScale,
    GetViewportOffsetAndScale,
    CreatePixelShader,
    SetPixelShader,
    DeletePixelShader,
    SetRenderState_Simple,
    SetRenderState_PSTextureModes
};

GuestD3d::GuestD3d(uc_engine* engine, GuestMemory& ram, const GuestImage& image)
    : GuestCpu{ engine }, memory(ram)
{
    struct Pair
    {
        std::uint16_t offset;
        std::uint8_t value;
    };
    struct Signature
    {
        std::string_view library;
        Word build;
        Method method;
        const char* name;
        std::initializer_list<Pair> pairs;
    };
    static const Signature signatures[] = {
#include "portable_d3d.inc"
    };
    std::string_view library;
    Word build = 0;
    for(const auto& version : image.libraries)
    {
        const std::string_view name(version.name, std::find(version.name, version.name + 8, '\0'));
        if(name == "D3D8" || name == "D3D8D" || name == "D3D8I")
        {
            if(!library.empty() || version.major != 1 || version.minor != 0)
            {
                return;
            }
            library = name;
            build = version.build;
        }
    }
    if(library.empty())
    {
        return;
    }
    instrumented = library != "D3D8";
    std::map<Word, Entry> candidates;
    for(const auto& section : image.sections)
    {
        if(section.codeBytes && instrumented)
        {
            globals.Scan(std::span(image.bytes).subspan(section.address - GuestImage::Base, section.codeBytes), GuestImage::Base, image.bytes.size());
        }
    }
    for(const auto& signature : signatures)
    {
        if(signature.library != library || signature.build != build)
        {
            continue;
        }
        // Only accept one occurrence across all executable, file-backed sections.
        Word address = 0;
        bool ambiguous = false;
        const auto last = std::max_element(signature.pairs.begin(), signature.pairs.end(),
                                           [](Pair a, Pair b)
                                           { return a.offset < b.offset; })
                              ->offset;
        for(const auto& section : image.sections)
        {
            const auto code = std::span(image.bytes).subspan(section.address - GuestImage::Base, section.codeBytes);
            for(Word i = 0; i + last < code.size() && !ambiguous; ++i)
            {
                if(std::all_of(signature.pairs.begin(), signature.pairs.end(), [&](Pair p)
                               { return code[i + p.offset] == p.value; }))
                {
                    ambiguous = address != 0;
                    address = section.address + i;
                }
            }
        }
        if(!address || ambiguous)
        {
            continue;
        }
        const auto* code = image.bytes.data() + address - GuestImage::Base;
        Word operand = 0;
        bool hasOperand = false;
        // The retail SDK still owns its device and dirty state. Decode relocated
        // globals only from validated instructions in the matched entry.
        if(!instrumented)
        {
            switch(signature.method)
            {
                case Method::IDirect3D8_CreateDevice:
                case Method::MakeSpace:
                case Method::SetRenderState_Simple:
                case Method::GetViewportOffsetAndScale:
                case Method::BlockUntilIdle:
                case Method::IsBusy:
                    if(code[0] != 0xa1)
                    {
                        continue;
                    }
                    hasOperand = true;
                    operand = Load(code + 1);
                    break;
                case Method::D3DCommonSetMultiSampleModeAndScale:
                    if(Load(code) != 0x5310ec83 || code[4] != 0x55)
                    {
                        continue;
                    }
                    break;
                case Method::SetPixelShader:
                    if(Load(code) != 0x1d8b5351)
                    {
                        continue;
                    }
                    hasOperand = true;
                    operand = Load(code + 4);
                    break;
                case Method::SetRenderState_PSTextureModes:
                    if(Load(code) != 0x0424448b || code[4] != 0x8b || code[5] != 0x0d || code[10] != 0x89 || code[11] != 0x81 || Load(code + 12) != 0x790)
                    {
                        continue;
                    }
                    hasOperand = true;
                    operand = Load(code + 6);
                    break;
                default: break;
            }
        }
        const Word required = signature.method == Method::SetRenderState_Simple ? 8 : 4;
        if(hasOperand && (operand < GuestImage::Base || operand - GuestImage::Base > image.bytes.size() - required))
        {
            continue;
        }
        if(!candidates.emplace(address, Entry{ signature.method, address, signature.name, operand }).second)
        {
            return;
        }
    }
    Word previous = 0;
    for(const auto& [address, entry] : candidates)
    {
        if(address < previous + 5)
        {
            return;
        }
        previous = address;
        if(entry.method == Method::GetViewportOffsetAndScale || entry.method == Method::IsBusy || entry.method == Method::SetPixelShader ||
           entry.method == Method::SetRenderState_PSTextureModes || entry.method == Method::BlockUntilIdle)
        {
            if(deviceGlobal && deviceGlobal != entry.operand)
            {
                return;
            }
            deviceGlobal = entry.operand;
        }
        if(entry.method == Method::SetRenderState_Simple)
        {
            ring = entry.operand;
        }
    }
    Word slot = D3dGateway;
    for(const auto& [address, entry] : candidates)
    {
        entries.emplace(slot, entry);
        Write<std::uint8_t>(address, 0xe9);
        Write(address + 1, slot - address - 5);
        if(std::getenv("CXBX_PORTABLE_TRACE"))
        {
            std::fprintf(stderr, "D3D8 HLE %08x %s\n", address, entry.name);
        }
        slot += 4;
    }
}

Word GuestD3d::Instrumented(Method method, Word stack)
{
    const auto arg = [&](Word index)
    { return Read<Word>(stack + 4 + 4 * index); };
    using Surface = nv2a::PgraphSurfaceMethod;
    constexpr Word pushSize = 4096;
    const auto statistics = globals.Statistics();
    switch(method)
    {
        case Method::IDirect3D8_CreateDevice:
        {
            if(!arg(4) || !arg(5) || frame)
            {
                return InvalidCall;
            }
            width = Read<Word>(arg(4));
            height = Read<Word>(arg(4) + 4);
            if(width != 640 || height != 480)
            {
                return InvalidCall;
            }
            const Word size = width * height * 4 + pushSize + 4096;
            frame = memory.Call(165, &size);
            if(!frame)
            {
                return NoMemory;
            }
            push = frame + width * height * 4;
            const Word device = push + pushSize;
            Write(device, std::array{ push, push + pushSize });
            Write(arg(5), device);
            memory.SubmitKelvin(Surface::SetSurfaceColorOffset, frame);
            memory.SubmitKelvin(Surface::SetSurfacePitch, width * 4);
            memory.SubmitKelvin(Surface::SetSurfaceClipHorizontal, width << 16);
            memory.SubmitKelvin(Surface::SetSurfaceClipVertical, height << 16);
            return 0;
        }
        case Method::Clear:
        {
            if(!frame || !(arg(2) & 0xf0) || arg(0) > 4096)
            {
                return InvalidCall;
            }
            const Word color = arg(3);
            const auto count = arg(0);
            const auto flags = arg(2) & 0xf0;
            for(Word i = 0; i < std::max(1u, count); ++i)
            {
                const auto rect = count ? Read<std::array<Word, 4>>(arg(1) + 16 * i) : std::array{ 0u, 0u, width, height };
                const auto right = std::min(rect[2], width);
                const auto bottom = std::min(rect[3], height);
                if(rect[0] >= right || rect[1] >= bottom)
                {
                    continue;
                }
                // Encode one word per method, recording exactly the commands
                // executed by the synchronous renderer in the guest ring.
                constexpr Word one = 1u << 18;
                const std::array packet{
                    one | Surface::SetColorClearValue, color,
                    one | Surface::SetClearRectHorizontal, rect[0] | ((right - 1) << 16),
                    one | Surface::SetClearRectVertical, rect[1] | ((bottom - 1) << 16),
                    one | Surface::ClearSurface, flags
                };
                static_assert(pushSize % sizeof(packet) == 0);
                Write(push + static_cast<Word>(performance.pushBytes % pushSize), packet);
                for(unsigned j = 0; j < packet.size(); j += 2)
                {
                    memory.SubmitKelvin(packet[j] & 0x1fff, packet[j + 1]);
                }
                performance.pushBytes += sizeof(packet);
            }
            if(statistics)
            {
                const auto increment = [&](Word index)
                {
                    const auto counter = statistics + Globals::ApiCounters + 4 * index;
                    Write(counter, Read<Word>(counter) + 1);
                };
                increment(Globals::Clear);
                if(globals.singleStep && Read<Word>(globals.singleStep))
                {
                    // All writes above complete synchronously.
                    increment(Globals::BlockUntilIdle);
                }
            }
            return 0;
        }
        case Method::Swap:
            performance.marker = 0;
            memory.Display(frame & 0x03ffffff);
            return 0;
        case Method::GetDebugMarker: return performance.marker;
        case Method::SetDebugMarker: return performance.SetMarker(arg(0));
        case Method::D3DPERF_Reset:
            if(statistics)
            {
                Write(statistics + Globals::CounterStart, std::array<std::uint8_t, Globals::StatisticsSize - Globals::CounterStart>{});
            }
            performance.Reset();
            return 0;
        case Method::D3DPERF_GetPushBufferInfo:
            Write(arg(0), d3d::DescribePushBuffer(push, pushSize, performance.pushBytes));
            return 0;
        case Method::D3DPERF_BeginEvent: return performance.BeginEvent();
        case Method::D3DPERF_EndEvent: return performance.EndEvent();
        case Method::D3DPERF_SetMarker:
            if(std::getenv("CXBX_PORTABLE_TRACE"))
            {
                std::fprintf(stderr, "D3D8 marker %08x %08x\n", arg(0), arg(1));
            }
            return 0;
        default: return InvalidCall;
    }
}

void GuestD3d::ReleaseShader(Word handle)
{
    const auto it = shaders.find(handle);
    if(it != shaders.end() && !it->second && handle != boundShader)
    {
        memory.Call(17, &handle);
        shaders.erase(it);
    }
}

bool GuestD3d::Dispatch(Word address)
{
    if(address < D3dGateway)
    {
        return false;
    }
    const auto it = entries.find(address);
    if(it == entries.end())
    {
        return false;
    }
    const auto& entry = it->second;
    const auto stack = Reg(UC_X86_REG_ESP);
    const auto arg = [&](Word index)
    { return Read<Word>(stack + 4 + 4 * index); };
    const auto finish = [&](Word count, Word result = 0)
    {
        Set(UC_X86_REG_EIP, Read<Word>(stack));
        Set(UC_X86_REG_ESP, stack + 4 + 4 * count);
        Set(UC_X86_REG_EAX, result);
        return true;
    };
    if(std::getenv("CXBX_PORTABLE_TRACE"))
    {
        std::fprintf(stderr, "D3D8 call %s\n", entry.name);
    }
    if(instrumented)
    {
        Word count = 0;
        switch(entry.method)
        {
            case Method::IDirect3D8_CreateDevice:
            case Method::Clear: count = 6; break;
            case Method::Swap:
            case Method::SetDebugMarker:
            case Method::D3DPERF_GetPushBufferInfo: count = 1; break;
            default: break; // Includes cdecl event calls.
        }
        return finish(count, Instrumented(entry.method, stack));
    }
    const auto device = deviceGlobal ? Read<Word>(deviceGlobal) : 0;
    const auto resumeLoad = [&]()
    {
        Set(UC_X86_REG_EAX, Read<Word>(entry.operand));
        Set(UC_X86_REG_EIP, entry.address + 5);
        return true;
    };
    switch(entry.method)
    {
        case Method::IDirect3D8_CreateDevice:
            if(!arg(4) || !arg(5))
            {
                return finish(6, InvalidCall);
            }
            tiles = {};
            // Resume at the original test following MOV EAX,[global]. Retail
            // initializes its own DMA contexts, interrupts and push ring.
            return resumeLoad();
        case Method::SetTileNoWait:
            if(arg(0) >= tiles.size())
            {
                return finish(2, InvalidCall);
            }
            tiles[arg(0)] = arg(1) ? Read<Tile>(arg(1)) : Tile{};
            return finish(2);
        case Method::GetTile:
            if(arg(0) >= tiles.size() || !arg(1))
            {
                return finish(2, InvalidCall);
            }
            Write(arg(1), tiles[arg(0)]);
            return finish(2);
        case Method::IsBusy:
            // The portable FIFO processes submissions synchronously.
            return finish(0);
        case Method::BlockUntilIdle:
            if(!Read<Word>(entry.operand))
            {
                return finish(0);
            }
            return resumeLoad();
        case Method::MakeSpace:
            if(device)
            {
                const Word current = Read<Word>(device);
                const Word end = Read<Word>(device + 4);
                const Word request = Read<Word>(entry.operand);
                if(current && current < end && request <= (end - current) / 4)
                {
                    return finish(0, current);
                }
            }
            // Leave segment rollover and pending callbacks to the SDK.
            return resumeLoad();
        case Method::D3DCommonSetMultiSampleModeAndScale:
            // Preserve the library's sample scale and viewport bookkeeping.
            // The helper uses ECX and EDX, with no stack arguments.
            if(!Reg(UC_X86_REG_ECX))
            {
                return finish(0, InvalidCall);
            }
            Write(stack - 20, Reg(UC_X86_REG_EBX));
            Write(stack - 24, Reg(UC_X86_REG_EBP));
            Set(UC_X86_REG_ESP, stack - 24);
            Set(UC_X86_REG_EIP, entry.address + 5);
            return true;
        case Method::GetViewportOffsetAndScale:
        {
            if(!device || !arg(0) || !arg(1))
            {
                return finish(2, InvalidCall);
            }
            struct Viewport
            {
                Word x, y, w, h;
                float nearZ, farZ;
            };
            const auto vp = Read<Viewport>(device + 0xee0);
            if(std::getenv("CXBX_PORTABLE_TRACE"))
            {
                std::fprintf(stderr, "viewport %u %u %u %u %f %f\n", vp.x, vp.y, vp.w, vp.h, vp.nearZ, vp.farZ);
            }
            const float x = vp.w * 0.5f, y = vp.h * 0.5f;
            Write(arg(0), std::array{ vp.x + x, vp.y + y, vp.nearZ, 0.0f });
            Write(arg(1), std::array{ x, -y, vp.farZ - vp.nearZ, 1.0f });
            return finish(2);
        }
        case Method::CreatePixelShader:
        {
            if(!arg(0) || !arg(1))
            {
                return finish(2, InvalidCall);
            }
            using Definition = std::array<Word, 60>;
            const auto definition = Read<Definition>(arg(0));
            const Word bytes = 12 + sizeof(definition);
            const auto handle = memory.Call(15, &bytes);
            if(!handle)
            {
                return finish(2, NoMemory);
            }
            // The SDK validates the first three words before encoding the
            // combiner registers. Host ownership remains in this session.
            Write(handle, std::array{ 1u, 0u, handle + 12 });
            Write(handle + 12, definition);
            Write(arg(1), handle);
            shaders.emplace(handle, true);
            return finish(2);
        }
        case Method::SetPixelShader:
        {
            const auto handle = arg(0);
            if(!device || (handle && shaders.contains(handle) && !shaders.at(handle)))
            {
                return finish(1, InvalidCall);
            }
            const auto old = std::exchange(boundShader, handle);
            // Keep the previous definition live until the guest has emitted
            // the unbind sequence. Retire it on a later bind or deletion.
            for(auto shader = shaders.begin(); shader != shaders.end();)
            {
                const auto key = (shader++)->first;
                if(key != old)
                {
                    ReleaseShader(key);
                }
            }
            // Continue through the SDK's dirty-state encoder after its saved
            // registers and relocated device load.
            Write(stack - 4, Reg(UC_X86_REG_ECX));
            Write(stack - 8, Reg(UC_X86_REG_EBX));
            Set(UC_X86_REG_ESP, stack - 8);
            Set(UC_X86_REG_EBX, device);
            Set(UC_X86_REG_EIP, entry.address + 8);
            return true;
        }
        case Method::DeletePixelShader:
            if(auto shader = shaders.find(arg(0)); shader != shaders.end())
            {
                shader->second = false;
                ReleaseShader(shader->first);
            }
            return finish(1);
        case Method::SetRenderState_Simple:
        {
            const Word current = Read<Word>(ring), limit = Read<Word>(ring + 4);
            if(!current || current >= limit || limit - current <= 8)
            {
                return resumeLoad();
            }
            Write(current, std::array{ Reg(UC_X86_REG_ECX), Reg(UC_X86_REG_EDX) });
            Write(ring, current + 8);
            return finish(0);
        }
        case Method::SetRenderState_PSTextureModes:
            if(!device)
            {
                return finish(1, InvalidCall);
            }
            Write(device + 0x790, arg(0));
            // Retain the guest dirty flag and public render-state mirror.
            Set(UC_X86_REG_EAX, arg(0));
            Set(UC_X86_REG_ECX, device);
            Set(UC_X86_REG_EIP, entry.address + 16);
            return true;
        default: throw std::runtime_error("Unhandled Direct3D method");
    }
}
} // namespace cxbx::portable
