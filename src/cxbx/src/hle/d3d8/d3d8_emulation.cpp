// ******************************************************************
// *
// *    .,-:::::    .,::      .::::::::.    .,::      .:
// *  ,;;;'````'    `;;;,  .,;;  ;;;'';;'   `;;;,  .,;;
// *  [[[             '[[,,[['   [[[__[[\.    '[[,,[['
// *  $$$              Y$$$P     $$""""Y$$     Y$$$P
// *  `88bo,__,o,    oP"``"Yo,  _88o,,od8P   oP"``"Yo,
// *    "YUMMMMMP",m"       "Mm,""YUMMMP" ,m"       "Mm,
// *
// *   cxbx->win32->cxbxkrnl->d3d8_emulation.cpp
// *
// *  This file is part of the cxbx project.
// *
// *  cxbx and cxbe are free software; you can redistribute them
// *  and/or modify them under the terms of the GNU General Public
// *  License as published by the Free Software Foundation; either
// *  version 2 of the license, or (at your option) any later version.
// *
// *  This program is distributed in the hope that it will be useful,
// *  but WITHOUT ANY WARRANTY; without even the implied warranty of
// *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// *  GNU General Public License for more details.
// *
// *  You should have recieved a copy of the GNU General Public License
// *  along with this program; see the file LICENSE.
// *  If not, write to the Free Software Foundation, Inc.,
// *  59 Temple Place - Suite 330, Bostom, MA 02111-1307, USA.
// *
// *  (c) 2002-2003 Aaron Robinson <caustik@caustik.com>
// *
// *  All rights reserved
// *
// ******************************************************************
#define _CXBXKRNL_INTERNAL
#define _XBOXKRNL_LOCAL_

// ******************************************************************
// * prevent name collisions
// ******************************************************************
namespace xboxkrnl
{
#include <xboxkrnl/xboxkrnl.h>
};

#include "emulation_runtime.h"
#include "../runtime/runtime_options.h"
#include "core/vertex_shader_translator.h"
#include "vsh_decoder.h"
#include "vsh_decoder_internal.h"
#include "vsh_cpu_device_state.h"
#include "vsh_shader_creation.h"
#include "vsh_shader_registry.h"
#include "fs_emulation.h"
#include "xbox_video.h"
#include "host_input_lifecycle.h"
#include "shared_video_config.h"
#include "host_backend.h"
#include "native_bridge.h"
#include "core/d3d_fixed_function.h"
#include "core/d3d_push_buffer.h"
#include "core/d3d_pixel_shader.h"
#include "core/d3d_pixel_shader_translate.h"
#include "core/d3d_present.h"
#include "core/d3d_texture.h"
#include "core/trace.h"
#include "core/yuy2_converter.h"

// ******************************************************************
// * prevent name collisions
// ******************************************************************
namespace XTL
{
#include "d3d8_emulation.h"
#include "xg_emulation.h"
}; // namespace XTL

#include "runtime_resource_ids.gen.h"

#include <process.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <clocale>
#include <bit>
#include <cmath>
#include <cstring>
#include <execution>
#include <limits>
#include <mutex>
#include <new>
#include <utility>
#include <vector>

extern "C" bool EmuNv2aExecutePushBuffer(const DWORD* Buffer, DWORD Size);
extern "C" bool EmuNv2aExecuteGuestPushBuffer(DWORD GuestAddress, DWORD Size);
extern "C" void EmuNv2aEnableHleRaster();
extern "C" void EmuNv2aSetTransformConstant(ULONG HardwareIndex, const float* Value);
extern "C" bool EmuNv2aSetRenderState(ULONG Method, ULONG Value);

// ******************************************************************
// * Global(s)
// ******************************************************************
HWND XTL::g_hEmuWindow = NULL; // Rendering Window

// ******************************************************************
// * Static Function(s)
// ******************************************************************
static DWORD WINAPI EmuRenderWindow(LPVOID);
static DWORD WINAPI EmuCreateDeviceProxy(LPVOID);
static LRESULT WINAPI EmuMsgProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
static DWORD WINAPI EmuUpdateTickCount(LPVOID);
static DWORD EmuCheckAllocationSize(LPVOID);
static inline bool EmuVerifyResourceIsRegistered(XTL::X_D3DResource* pResource);
static void* EmuRenderTargetKey(XTL::X_D3DSurface* surface);
static HRESULT EmuVshGetViewport(XTL::D3DVIEWPORT8* viewport);
static void EmuRememberHostResource(void* pHostResource);
static void EmuRememberOwnedGuestResource(XTL::X_D3DResource* pResource);
static void EmuAdjustPower2(UINT* dwWidth, UINT* dwHeight);
static void EmuFlushTiledSurfaceLock(XTL::X_D3DResource* pResource);
static void EmuFlushTiledSurfaceLocks();
static HRESULT EmuLockTiledSurface(XTL::X_D3DResource* pResource, XTL::D3DLOCKED_RECT* pLockedRect, CONST RECT* pRect, DWORD Flags);
static bool EmuD3DIsReadableRange(const void* base, DWORD bytes);
static void EmuCommitTextureContainerLocks();
static void EmuForgetTextureContainerState(XTL::IDirect3DBaseTexture8* pHostTexture);
static void EmuInvalidateTextureContainerForSurface(XTL::IDirect3DSurface8* pLevelHostSurface);
static void EmuMirrorCopiedRectsToTrackedLinear(
    XTL::IDirect3DSurface8* pHostSource, XTL::IDirect3DSurface8* pHostDestination,
    CONST RECT* pSourceRectsArray, UINT cRects, CONST POINT* pDestPointsArray);
static bool EmuCopyRectsFromTargetNative(XTL::X_D3DSurface* pSourceSurface,
                                         XTL::X_D3DSurface* pDestinationSurface,
                                         CONST RECT* pSourceRectsArray,
                                         UINT cRects,
                                         CONST POINT* pDestPointsArray);

// ******************************************************************
// * Static Variable(s)
// ******************************************************************
static XTL::LPDIRECT3DDEVICE8 g_pD3DDevice8 = NULL; // Direct3D8 Device
// g_pD3DDevice8 is the HLE-owned device (native_bridge.h); no host
// Direct3D8 runtime is involved. The device is owned through this pointer:
// its Release() never reaches zero, so the device proxy destroys it.
static cxbx::d3d8::native::Device* g_pNativeDevice = NULL;
static BOOL g_bSupportsYUY2 = FALSE;                // Does device support YUY2 overlays?
static BOOL g_bStage0ConvertedYuv = FALSE;
static XTL::LPDIRECTDRAW7 g_pDD7 = NULL;                // DirectDraw7
static XTL::LPDIRECTDRAWSURFACE7 g_pDDSPrimary = NULL;  // DirectDraw7 Primary Surface
static XTL::LPDIRECTDRAWSURFACE7 g_pDDSOverlay7 = NULL; // DirectDraw7 Overlay Surface
static DWORD g_dwOverlayW = 640;                        // Cached Overlay Width
static DWORD g_dwOverlayH = 480;                        // Cached Overlay Height

// Converted copy of the latest UpdateOverlay frame (a CPU BGRA block owned
// by the shared YUY2 conversion cache); composited over the backbuffer at
// Swap while the title keeps the overlay enabled.
static const BYTE* g_pOverlayFrameBgra = nullptr;
static DWORD g_dwOverlayFrameW = 0, g_dwOverlayFrameH = 0;
static std::atomic<std::uint32_t> g_OverlayFrameGeneration{ 0 };
static std::atomic<bool> g_OverlayAwaitingSwap{ false };
static LARGE_INTEGER g_NextOverlayUpdate = {};
static LARGE_INTEGER g_NextSwapPresent = {};

// State programs share NV2A instruction memory with ordinary vertex shaders.
// Loading a shader copies its instructions, independent of handle lifetime.
static constexpr DWORD EmuStateShaderVersion = 0x7378;
static constexpr std::size_t EmuShaderSlots = XTL::VshShaderRegistry::CpuFallbackMetadata::maxInstructions;
static std::array<std::uint32_t, EmuShaderSlots * 4> g_ShaderInstructions{};
static std::array<DWORD, EmuShaderSlots> g_ShaderVersions{};
static Xbe::Header* g_XbeHeader = NULL; // XbeHeader
static uint32 g_XbeHeaderSize = 0;      // XbeHeaderSize
static XTL::D3DCAPS8 g_D3DCaps;         // Direct3D8 Caps
static HBRUSH g_hBgBrush = NULL;        // Background Brush
static std::atomic_bool g_bRenderWindowActive{ false };
static XBVideo g_XBVideo;
static DWORD g_D3DDebugMarker = 0;
static uint08* g_pD3DPerfStatistics = NULL;
static volatile DWORD* g_pD3DSingleStepPusher = NULL;
static bool g_bD3DDebugGlobalsScanned = false;

struct EmuD3DPushBufferInfo
{
    DWORD PushBufferSize;
    DWORD PushSegmentSize;
    DWORD PushSegmentCount;
    DWORD* pPushBase;
    DWORD* pPushLimit;
    ULONGLONG PushBufferBytesWritten;
};

static_assert(sizeof(EmuD3DPushBufferInfo) == 32,
              "D3DPUSHBUFFERINFO must retain the Xbox ABI layout");

static std::array<DWORD, 16> g_D3DPerfPushBuffer = {};
static ULONGLONG g_D3DPerfPushBufferBytesWritten = 0;
static INT g_D3DPerfEventDepth = 0;

// Last D3D wrapper entered -- a lightweight (single store) entry trace so the
// vectored-exception dump can name the HLE wrapper that was on the call path
// when the guest faults (originally the 0xE06D7363/D3DERR_NOTAVAILABLE storm
// on the Turok Evolution render path). Printed by the vectored handler in
// emulation_runtime.cpp via
// EmuGetLastD3DCall(). The store is now unconditional (it earned its keep on
// every Turok crash triage); CXBX_D3D_CALL_STATS additionally counts the
// calls per wrapper and dumps the table every 128 Swaps, which shows what a
// title's frame is actually made of (e.g. a black screen: are draws even
// running?).
static volatile const char* g_LastD3DCall = NULL;

#define EMU_D3D_CALL_STATS_SLOTS 96
struct EmuD3DCallStat
{
    const char* Name;
    DWORD Count;
};
static EmuD3DCallStat g_D3DCallStats[EMU_D3D_CALL_STATS_SLOTS] = { 0 };
static int g_D3DCallStatsEnabled = -1;

static bool EmuD3DReadEnvironment(const char* Name, char* Value,
                                  DWORD ValueCapacity)
{
    if(Value == NULL || ValueCapacity == 0)
    {
        return false;
    }

    Value[0] = '\0';
    const DWORD Length = GetEnvironmentVariableA(Name, Value, ValueCapacity);
    return Length != 0 && Length < ValueCapacity;
}

static bool EmuD3DEnvironmentEnabled(const char* Name)
{
    char Value[2] = {};
    return EmuD3DReadEnvironment(Name, Value, sizeof(Value));
}

static void EmuD3DTraceEntry(const char* Name)
{
    g_LastD3DCall = Name;

    if(g_D3DCallStatsEnabled < 0)
        g_D3DCallStatsEnabled = EmuD3DEnvironmentEnabled("CXBX_D3D_CALL_STATS") ? 1 : 0;

    if(!g_D3DCallStatsEnabled)
        return;

    // Names are string literals, so pointer identity suffices.
    for(int i = 0; i < EMU_D3D_CALL_STATS_SLOTS; i++)
    {
        if(g_D3DCallStats[i].Name == Name)
        {
            g_D3DCallStats[i].Count++;
            return;
        }

        if(g_D3DCallStats[i].Name == NULL)
        {
            g_D3DCallStats[i].Name = Name;
            g_D3DCallStats[i].Count = 1;
            return;
        }
    }
}

// Frame profile (CXBX_FRAME_PROFILE=1): coarse per-frame host-cost split for
// the push-buffer path, printed every 128 Swaps. POD-only timing helpers so
// the call sites stay legal inside __try bodies.
struct EmuDrawCosts
{
    LONGLONG draws, deferred, clip, range, stage, expand;
    unsigned byteBinds, paletteBinds;
    std::uint64_t texels;
    double submitNs;
    unsigned checks;
};

enum class EmuReadKind : unsigned
{
    Range,
    Texture,
    Descriptor,
    Vertices,
    Palette,
    Count
};

struct EmuReadCost
{
    LONGLONG ticks;
    std::uint64_t bytes;
    unsigned calls;
};

struct EmuShaderCosts
{
    DWORD hash;
    unsigned draws;
    unsigned changes;
    std::uint64_t vertices;
    std::uint64_t tail;
    double transformNs;
    double executeNs;
};

struct EmuFrameProfile
{
    bool enabled;
    bool checked;
    LARGE_INTEGER freq;
    EmuDrawCosts costs;
    std::array<EmuReadCost, static_cast<unsigned>(EmuReadKind::Count)> reads;
    double frameNs;
    double replayNs;
    double cpuDrawNs;
    double transformNs;
    double swapTransformNs;
    double longestTransformNs;
    DWORD longestShader;
    std::uint64_t shaderVertices;
    std::array<EmuShaderCosts, 64> shaders;
    DWORD lastShader;
    unsigned otherShaders;
    double applyNs;
    DWORD frames;
    LARGE_INTEGER lastSwap;
};
static thread_local EmuFrameProfile g_FrameProfile = {};

// Use only inside host-side helpers. A guest ABI wrapper may restore guest
// FS before its local destructors run, which would invalidate a host clock call.
struct EmuDrawTimer
{
    LONGLONG& ticks;
    LARGE_INTEGER start{};

    EmuReadCost* read = nullptr;

    EmuDrawTimer(EmuReadKind kind, SIZE_T bytes) : EmuDrawTimer(g_FrameProfile.costs.range)
    {
        if(start.QuadPart)
        {
            ++g_FrameProfile.costs.checks;
            read = &g_FrameProfile.reads[static_cast<unsigned>(kind)];
            read->bytes += bytes;
            ++read->calls;
        }
    }

    explicit EmuDrawTimer(LONGLONG& total) : ticks(total)
    {
        if(g_FrameProfile.enabled)
            QueryPerformanceCounter(&start);
    }

    ~EmuDrawTimer()
    {
        if(start.QuadPart)
        {
            LARGE_INTEGER end;
            QueryPerformanceCounter(&end);
            ticks += end.QuadPart - start.QuadPart;
            if(read)
                read->ticks += end.QuadPart - start.QuadPart;
        }
    }
};

static void EmuFrameProfileStart(LARGE_INTEGER& Start)
{
    if(!g_FrameProfile.checked)
    {
        g_FrameProfile.checked = true;
        g_FrameProfile.enabled = EmuD3DEnvironmentEnabled("CXBX_FRAME_PROFILE");
        QueryPerformanceFrequency(&g_FrameProfile.freq);
        QueryPerformanceCounter(&g_FrameProfile.lastSwap);
    }
    if(g_FrameProfile.enabled)
        QueryPerformanceCounter(&Start);
    else
        Start = g_FrameProfile.lastSwap;
}

static void EmuFrameProfileAccumulate(double& Total, const LARGE_INTEGER& Start)
{
    if(!g_FrameProfile.enabled)
        return;
    LARGE_INTEGER end;
    QueryPerformanceCounter(&end);
    Total += static_cast<double>(end.QuadPart - Start.QuadPart) * 1000000000.0 /
             static_cast<double>(g_FrameProfile.freq.QuadPart);
}

static void EmuFrameProfileFrame(void)
{
    if(!g_FrameProfile.checked)
    {
        g_FrameProfile.checked = true;
        g_FrameProfile.enabled = EmuD3DEnvironmentEnabled("CXBX_FRAME_PROFILE");
        QueryPerformanceFrequency(&g_FrameProfile.freq);
        QueryPerformanceCounter(&g_FrameProfile.lastSwap);
    }
    if(!g_FrameProfile.enabled)
        return;

    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    g_FrameProfile.frameNs += static_cast<double>(now.QuadPart - g_FrameProfile.lastSwap.QuadPart) *
                              1000000000.0 / static_cast<double>(g_FrameProfile.freq.QuadPart);
    g_FrameProfile.lastSwap = now;

    static const bool detail = EmuD3DEnvironmentEnabled("CXBX_VK_PROFILE");
    if(detail)
    {
        const auto us = [](LONGLONG ticks)
        {
            return ticks * 1000000 / g_FrameProfile.freq.QuadPart;
        };
        auto& fs = g_EmuFsSwap;
        const auto& costs = g_FrameProfile.costs;
        printf("D3DCOST| v=1 guest=%lld returns=%u cpu_draw=%lld deferred=%lld clip=%lld "
               "range=%lld checks=%u stage=%lld submit=%lld\n",
               fs.timeGuest ? us(fs.guestTicks) : -1LL, fs.guestReturns,
               us(costs.draws), us(costs.deferred), us(costs.clip), us(costs.range),
               costs.checks, us(costs.stage), static_cast<long long>(costs.submitNs / 1000.0));
        printf("D3DTEX| v=1 byte_binds=%u palette_binds=%u texels=%llu expand=%lld\n",
               costs.byteBinds, costs.paletteBinds, costs.texels, us(costs.expand));
        fs.timeGuest = g_bEmuFSContentSwap && fs.Active;
        fs.guestTicks = 0;
        fs.guestReturns = 0;
        g_FrameProfile.costs = {};
        printf("D3DSTAT| v=1 transform_us=%llu max_us=%llu shader=%08lX\n",
               static_cast<unsigned long long>(g_FrameProfile.swapTransformNs / 1000.0),
               static_cast<unsigned long long>(g_FrameProfile.longestTransformNs / 1000.0),
               g_FrameProfile.longestShader);
        g_FrameProfile.swapTransformNs = 0;
        g_FrameProfile.longestTransformNs = 0;
        g_FrameProfile.longestShader = 0;
    }
    if(++g_FrameProfile.frames < 128)
        return;

    const double frameMs = g_FrameProfile.frameNs / 128.0 / 1000000.0;
    const double replayMs = g_FrameProfile.replayNs / 128.0 / 1000000.0;
    const double cpuDrawMs = g_FrameProfile.cpuDrawNs / 128.0 / 1000000.0;
    const double applyMs = g_FrameProfile.applyNs / 128.0 / 1000000.0;
    printf("FRMPROF| frame=%.2fms replay=%.2fms (cpuDraw=%.2fms apply=%.2fms) other=%.2fms "
           "transform=%.3fms vertices=%llu\n",
           frameMs, replayMs, cpuDrawMs, applyMs, frameMs - replayMs,
           g_FrameProfile.transformNs / 128000000.0, g_FrameProfile.shaderVertices);
    fflush(stdout);
    static constexpr const char* readNames[] = { "range", "texture", "descriptor", "vertices", "palette" };
    static_assert(std::size(readNames) == static_cast<unsigned>(EmuReadKind::Count));
    for(std::size_t i = 0; i < g_FrameProfile.reads.size(); ++i)
    {
        auto& read = g_FrameProfile.reads[i];
        if(!read.calls)
            continue;
        printf("D3DREAD| v=1 kind=%s calls=%u bytes=%llu us=%lld\n",
               readNames[i], read.calls, read.bytes, read.ticks * 1000000 / g_FrameProfile.freq.QuadPart);
        read = {};
    }
    for(auto& cost : g_FrameProfile.shaders)
    {
        if(!cost.draws)
            break;
        printf("VSHCOST| v=1 hash=%08lX draws=%u changes=%u vertices=%llu tail=%llu "
               "transform_us=%llu execute_us=%llu\n",
               cost.hash, cost.draws, cost.changes, cost.vertices, cost.tail,
               static_cast<unsigned long long>(cost.transformNs / 1000.0),
               static_cast<unsigned long long>(cost.executeNs / 1000.0));
        cost = {};
    }
    if(g_FrameProfile.otherShaders)
        printf("VSHCOST| overflow draws=%u\n", g_FrameProfile.otherShaders);
    g_FrameProfile.otherShaders = 0;
    g_FrameProfile.frameNs = 0;
    g_FrameProfile.replayNs = 0;
    g_FrameProfile.cpuDrawNs = 0;
    g_FrameProfile.transformNs = 0;
    g_FrameProfile.shaderVertices = 0;
    g_FrameProfile.applyNs = 0;
    g_FrameProfile.frames = 0;
}

static void EmuD3DDumpCallStats(void)
{
    printf("D3DSTAT| ---- calls since last dump ----\n");
    for(int i = 0; i < EMU_D3D_CALL_STATS_SLOTS && g_D3DCallStats[i].Name != NULL; i++)
    {
        printf("D3DSTAT| %-32s %u\n", g_D3DCallStats[i].Name, g_D3DCallStats[i].Count);
        g_D3DCallStats[i].Count = 0;
    }
}

template <size_t Size>
constexpr uint32 EmuD3DTraceId(const char (&Name)[Size])
{
    uint32 hash = 2166136261u;
    for(size_t i = 0; i + 1 < Size; ++i)
    {
        hash ^= static_cast<std::uint8_t>(Name[i]);
        hash *= 16777619u;
    }
    return hash;
}

#define D3D_TRACE(name)                                                                  \
    do                                                                                   \
    {                                                                                    \
        cxbx::trace::RecordFlight(cxbx::trace::Event::D3dBoundary, EmuD3DTraceId(name)); \
        EmuD3DTraceEntry(name);                                                          \
    } while(0)
extern "C" const char* EmuGetLastD3DCall(void)
{
    return (const char*)g_LastD3DCall;
}

static HRESULT EmuHostEndScene()
{
    __try
    {
        return g_pD3DDevice8->EndScene();
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        return D3DERR_INVALIDCALL;
    }
}

// The Vulkan backend presents windowed only: its swapchain owns the emulator
// window, so the fullscreen video setting is ignored.
static bool EmuHostFullscreen()
{
    if(!g_XBVideo.GetFullscreen())
    {
        return false;
    }
    static bool s_Reported = false;
    if(!s_Reported)
    {
        s_Reported = true;
        printf("VULKAN| fullscreen video setting ignored: the Vulkan backend "
               "presents windowed\n");
    }
    return false;
}

static HRESULT EmuHostPresent(const RECT*, const RECT*, HWND, const RGNDATA*,
                              cxbx::d3d8::PresentPacing* pacing)
{
    // Without a renderer there is nothing to present: the window keeps its
    // last frame and the guest keeps running.
    cxbx::d3d8::HostBackendPresentFrame(nullptr, 0, 0, 0, pacing);
    if(pacing)
        pacing->Wait(); // No submission, or already consumed by the renderer.
    return D3D_OK;
}

static HRESULT EmuHostBeginScene()
{
    __try
    {
        return g_pD3DDevice8->BeginScene();
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        return D3DERR_INVALIDCALL;
    }
}

// Native-Vulkan migration P2: with the backend rendering, the guest-visible
// backbuffer is the Vulkan render target, read back into this shadow on
// demand (pixel probes and backbuffer LockRects).
static unsigned char* g_EmuVulkanShadow = nullptr;
static unsigned g_EmuVulkanShadowWidth = 0;
static unsigned g_EmuVulkanShadowHeight = 0;
static unsigned g_EmuVulkanShadowPitch = 0;

static bool EmuEnsureBackbufferShadow()
{
    unsigned width = 0;
    unsigned height = 0;
    if(!cxbx::d3d8::HostBackendTargetSize(&width, &height) || width == 0 ||
       height == 0)
    {
        return false;
    }
    const unsigned pitch = width * 4;
    if(!g_EmuVulkanShadow || g_EmuVulkanShadowWidth != width || g_EmuVulkanShadowHeight != height)
    {
        delete[] g_EmuVulkanShadow;
        g_EmuVulkanShadow = new(std::nothrow) unsigned char[pitch * height]{};
        g_EmuVulkanShadowWidth = width;
        g_EmuVulkanShadowHeight = height;
        g_EmuVulkanShadowPitch = pitch;
    }
    return g_EmuVulkanShadow != nullptr;
}
static bool EmuIsBackbufferTexture(const cxbx::d3d::RecordedTextureDescriptor& texture)
{
    return cxbx::d3d::IsBackbufferTexture(texture, reinterpret_cast<DWORD>(g_EmuVulkanShadow),
                                          g_EmuVulkanShadowWidth, g_EmuVulkanShadowHeight);
}
static bool EmuVulkanSyncBackbufferShadow()
{
    if(!EmuEnsureBackbufferShadow())
        return false;
    const unsigned width = g_EmuVulkanShadowWidth;
    const unsigned height = g_EmuVulkanShadowHeight;
    const unsigned pitch = g_EmuVulkanShadowPitch;
    if(!cxbx::d3d8::HostBackendReadFrame(g_EmuVulkanShadow, pitch))
    {
        return false;
    }
    {
        static LONG dumpsWritten = 0;
        char enabled[8] = {};
        if(dumpsWritten < 4 &&
           GetEnvironmentVariableA("CXBX_VULKAN_DUMP_SHADOW", enabled,
                                   sizeof(enabled)) != 0 &&
           enabled[0] == '1')
        {
            ++dumpsWritten;
            char directory[MAX_PATH];
            directory[0] = '\0';
            GetTempPathA(MAX_PATH, directory);
            char path[MAX_PATH];
            wsprintfA(path, "%scxbx_vulkan_shadow_%ld.bmp", directory,
                      static_cast<long>(dumpsWritten));
            // Minimal 32-bit BMP: file header + info header + bottom-up rows.
            const unsigned size = pitch * height;
            const unsigned fileSize = 54 + size;
            unsigned char header[54] = {};
            header[0] = 'B';
            header[1] = 'M';
            memcpy(header + 2, &fileSize, 4);
            header[10] = 54;
            header[14] = 40;
            memcpy(header + 18, &width, 4);
            memcpy(header + 22, &height, 4);
            header[26] = 1;
            header[28] = 32;
            FILE* file = fopen(path, "wb");
            if(file != nullptr)
            {
                fwrite(header, 1, 54, file);
                for(int row = static_cast<int>(height) - 1; row >= 0; --row)
                {
                    fwrite(g_EmuVulkanShadow + static_cast<size_t>(row) * pitch,
                           1, pitch, file);
                }
                fclose(file);
                printf("VULKAN| shadow dump: %s\n", path);
            }
        }
    }
    return true;
}

extern "C" void EmuNv2aBlitResolvedFrame();

// Raw-NV2A present hook for emulation_runtime.cpp. A title that never drives
// the HLE D3D8 device still produces guest scanout frames, and a Vulkan
// presenter that owns the window surface must show them or the window stays
// black behind its swapchain. Returns false when no host presenter is active,
// leaving the GDI overlay path in charge.
extern "C" bool EmuHostBackendPresentRawFrame(const void* pixels,
                                              unsigned int width,
                                              unsigned int height,
                                              unsigned int pitch)
{
    return cxbx::d3d8::HostBackendPresentExternalFrame(pixels, width, height,
                                                       pitch);
}

// Xbox D3DVBLANKDATA and its cdecl callback ABI.
struct EmuVBlankData
{
    DWORD vblank;
    DWORD swap;
    DWORD flags;
};
using EmuVBlankCallback = void(__cdecl*)(EmuVBlankData*);

extern "C" void EmuStartVblankThread();
static std::recursive_mutex g_VBlankMutex;
static EmuVBlankCallback g_VBlankCallback = nullptr;
static std::atomic<DWORD> g_CompletedSwaps{ 0 };
static DWORD g_LastVBlankSwap = 0;

static bool EmuCallVBlankCallback(EmuVBlankCallback callback, EmuVBlankData* data)
{
    bool succeeded = true;
    EmuSwapFS(); // Xbox FS
    __try
    {
        callback(data);
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        succeeded = false;
    }
    EmuSwapFS(); // Win2k/XP FS
    return succeeded;
}

extern "C" void EmuD3DVerticalBlankTick()
{
    // Serialize unregister with delivery. A callback can also remove itself.
    const std::lock_guard lock(g_VBlankMutex);
    const auto callback = g_VBlankCallback;
    if(callback == nullptr)
        return;

    const DWORD swap = g_CompletedSwaps.load(std::memory_order_relaxed);
    constexpr DWORD swapDone = 1;
    EmuVBlankData data = {
        static_cast<DWORD>(GetTickCount64() * 60 / 1000),
        swap, swap != g_LastVBlankSwap ? swapDone : 0UL
    };
    g_LastVBlankSwap = swap;
    if(!EmuCallVBlankCallback(callback, &data))
    {
        if(g_VBlankCallback == callback)
            g_VBlankCallback = nullptr;
        EmuWarning("Vertical blank callback faulted");
    }
}

static void EmuSetVBlankCallback(PVOID callback)
{
    const std::lock_guard lock(g_VBlankMutex);
    if(g_VBlankCallback == nullptr)
        g_LastVBlankSwap = g_CompletedSwaps.load(std::memory_order_relaxed);
    g_VBlankCallback = reinterpret_cast<EmuVBlankCallback>(callback);
    if(callback != nullptr)
        EmuStartVblankThread();
}

static HRESULT EmuPresentHostDevice(const RECT* sourceRect, const RECT* destinationRect,
                                    HWND destinationWindow, const RGNDATA* dirtyRegion,
                                    cxbx::d3d8::PresentPacing* pacing = nullptr)
{
    HRESULT endSceneResult = D3D_OK;
    HRESULT presentResult = D3D_OK;
    HRESULT beginSceneResult = D3D_OK;
    for(const cxbx::d3d::PresentSceneStep step : cxbx::d3d::PresentSceneSteps())
    {
        switch(step)
        {
            case cxbx::d3d::PresentSceneStep::EndScene:
                endSceneResult = EmuHostEndScene();
                break;
            case cxbx::d3d::PresentSceneStep::Present:
                presentResult = EmuHostPresent(sourceRect, destinationRect, destinationWindow,
                                               dirtyRegion, pacing);
                break;
            case cxbx::d3d::PresentSceneStep::BeginScene:
                beginSceneResult = EmuHostBeginScene();
                break;
        }
    }

    if(SUCCEEDED(presentResult))
        g_CompletedSwaps.fetch_add(1, std::memory_order_relaxed);

    if(FAILED(endSceneResult))
    {
        static LONG warningCount = 0;
        if(InterlockedIncrement(&warningCount) <= 4)
        {
            EmuWarning("D3D8 host EndScene failed before Present (hr=0x%.08lX)",
                       endSceneResult);
        }
    }

    // A windowed host Present that silently starts failing (or recovering) is
    // exactly how a title "fades to black" while its backbuffer stays correct;
    // log every transition so display-path failures are visible in run logs.
    static HRESULT s_LastPresentResult = D3D_OK;
    if(presentResult != s_LastPresentResult)
    {
        printf("EmuD3D8 (0x%X): host Present result changed 0x%.08lX -> 0x%.08lX\n",
               GetCurrentThreadId(), static_cast<unsigned long>(s_LastPresentResult),
               static_cast<unsigned long>(presentResult));
        fflush(stdout);
        s_LastPresentResult = presentResult;
    }

    if(FAILED(presentResult))
    {
        return presentResult;
    }
    return beginSceneResult;
}

// XDK 5849 D3DPERF_APICounters values used by the HLE debug bridge.
enum EmuD3DPerfApiCounter
{
    EMU_API_D3DDEVICE_BLOCKUNTILIDLE = 18,
    EMU_API_D3DDEVICE_CLEAR = 21,
    EMU_D3DAPI_MAX = 255
};

enum EmuD3DPerfLayout
{
    EMU_D3DPERF_WAIT_COUNTER_OFFSET = 0x33A50,
    EMU_D3DPERF_WAIT_COUNTER_DWORDS = 120,
    EMU_D3DPERF_API_COUNTER_OFFSET = 0x33C30,
    EMU_D3DPERF_RENDER_COUNTER_OFFSET = 0x3402C,
    EMU_D3DPERF_RENDER_COUNTER_DWORDS = 166,
    EMU_D3DPERF_TEXTURE_COUNTER_OFFSET = 0x342C4,
    EMU_D3DPERF_TEXTURE_COUNTER_DWORDS = 32,
    EMU_D3DPERF_REQUIRED_SIZE = 0x34344
};

static DWORD* EmuD3DPerfApiCounters()
{
    return g_pD3DPerfStatistics == NULL ? NULL : (DWORD*)(g_pD3DPerfStatistics + EMU_D3DPERF_API_COUNTER_OFFSET);
}

// Locate the two debug-runtime globals without depending on title link
// addresses. D3DPERF_GetStatistics and D3DPERF_GetNames are consecutive,
// 16-byte-aligned accessors (mov eax, <static>; ret). Requiring the pair
// prevents unrelated accessors from being mistaken for the statistics block.
// The single-step reference is identified by its surrounding pusher validation
// sequence. Relocated operands are deliberately decoded rather than embedded
// in OOVPAs.
static void EmuLocateD3DDebugGlobals()
{
    if(g_bD3DDebugGlobalsScanned || g_XbeHeader == NULL)
        return;

    g_bD3DDebugGlobalsScanned = true;

    const uint32 ImageBase = g_XbeHeader->dwBaseAddr;
    const uint32 ImageEnd = ImageBase + g_XbeHeader->dwSizeofImage;
    const uint32 SectionOffset = g_XbeHeader->dwSectionHeadersAddr - ImageBase;
    if(ImageEnd < ImageBase || SectionOffset >= g_XbeHeaderSize ||
       g_XbeHeader->dwSections >
           (g_XbeHeaderSize - SectionOffset) / sizeof(Xbe::SectionHeader))
        return;

    Xbe::SectionHeader* pSections =
        (Xbe::SectionHeader*)((uint08*)g_XbeHeader + SectionOffset);
    uint08* pDebugStatisticsCandidate = NULL;

    for(uint32 SectionIndex = 0; SectionIndex < g_XbeHeader->dwSections; SectionIndex++)
    {
        Xbe::SectionHeader* pSection = &pSections[SectionIndex];
        if(!pSection->dwFlags.bExecutable || pSection->dwVirtualSize < 22 ||
           pSection->dwVirtualAddr < ImageBase ||
           pSection->dwVirtualAddr > ImageEnd ||
           pSection->dwVirtualSize > ImageEnd - pSection->dwVirtualAddr)
            continue;

        uint08* pCode = (uint08*)pSection->dwVirtualAddr;
        const uint32 ScanSize = pSection->dwVirtualSize - 21;
        for(uint32 Offset = 0; Offset < ScanSize; Offset++)
        {
            uint08* p = pCode + Offset;

            if(g_pD3DPerfStatistics == NULL &&
               p[0] == 0xB8 && p[5] == 0xC3 &&
               p[6] == 0xCC && p[7] == 0xCC && p[8] == 0xCC &&
               p[9] == 0xCC && p[10] == 0xCC && p[11] == 0xCC &&
               p[12] == 0xCC && p[13] == 0xCC && p[14] == 0xCC &&
               p[15] == 0xCC && p[16] == 0xB8 && p[21] == 0xC3)
            {
                const uint32 Statistics = *(uint32*)(p + 1);
                if(Statistics >= ImageBase &&
                   Statistics <= ImageEnd &&
                   EMU_D3DPERF_REQUIRED_SIZE <= ImageEnd - Statistics)
                {
                    g_pD3DPerfStatistics = (uint08*)Statistics;
                }
            }

            // The debug library places a regular function after the accessor
            // rather than GetNames. Retain that candidate, but prefer the
            // profile library's accessor pair if one appears later.
            if(g_pD3DPerfStatistics == NULL &&
               pDebugStatisticsCandidate == NULL &&
               p[0] == 0xB8 && p[5] == 0xC3 &&
               p[6] == 0xCC && p[7] == 0xCC && p[8] == 0xCC &&
               p[9] == 0xCC && p[10] == 0xCC && p[11] == 0xCC &&
               p[12] == 0xCC && p[13] == 0xCC && p[14] == 0xCC &&
               p[15] == 0xCC && p[16] == 0x55 && p[17] == 0x8B &&
               p[18] == 0xEC)
            {
                const uint32 Statistics = *(uint32*)(p + 1);
                if(Statistics >= ImageBase &&
                   Statistics <= ImageEnd &&
                   EMU_D3DPERF_REQUIRED_SIZE <= ImageEnd - Statistics)
                {
                    pDebugStatisticsCandidate = (uint08*)Statistics;
                }
            }

            if(g_pD3DSingleStepPusher == NULL &&
               p[0] == 0xF6 && p[1] == 0x05 && p[6] == 0x01 && p[7] == 0x74 &&
               p[9] == 0xF6 && p[10] == 0x86 && p[11] == 0xD8 &&
               p[12] == 0x08 && p[13] == 0x00 && p[14] == 0x00 && p[15] == 0xC0)
            {
                const uint32 SingleStep = *(uint32*)(p + 2);
                if(SingleStep >= ImageBase && SingleStep + sizeof(DWORD) <= ImageEnd)
                    g_pD3DSingleStepPusher = (volatile DWORD*)SingleStep;
            }

            if(g_pD3DPerfStatistics != NULL && g_pD3DSingleStepPusher != NULL)
                return;
        }
    }

    if(g_pD3DPerfStatistics == NULL)
    {
        g_pD3DPerfStatistics = pDebugStatisticsCandidate;
    }
}

#define EMU_D3DLOCK_TILED    0x40
#define EMU_D3DLOCK_READONLY 0x80

struct EmuTiledSurfaceLock
{
    XTL::X_D3DResource* pResource;
    XTL::IDirect3DSurface8* pSurface8;
    // Set when the host surface refused a direct lock (render targets are
    // not lockable on the device, while every Xbox surface is): the guest
    // edits a system-memory image instead, and the commit copies it back
    // with CopyRects.
    XTL::IDirect3DSurface8* pStagingSurface8;
    bool StagingWritable;
    // Depth-stencil host surfaces can be neither locked nor copied: the
    // guest edits a raw buffer instead. A uniform edit is mirrored into the
    // depth buffer (EmuCommitTiledSurfaceLock); other content is dropped.
    uint08* pRawStaging;
    DWORD RawStagingSize;
    // What the lock exposes of the staged depth buffer -- the locked
    // rectangle, or else the whole buffer -- as pixels with the row pitch
    // in bytes, and the surface's host format.
    DWORD RawStagingX, RawStagingY, RawStagingWidth, RawStagingHeight;
    DWORD RawStagingPitch;
    bool RawStagingWhole;
    DWORD RawStagingFormat;
    // What the last scan found the guest had written in that region: whether
    // a dword at all, the first one in scan order (the next scan waits until
    // it changes), and whether every written dword holds its value.
    bool RawStagingWritten;
    DWORD RawStagingFirstX, RawStagingFirstY, RawStagingFirstValue;
    bool RawStagingUniform;
};

static EmuTiledSurfaceLock g_TiledSurfaceLocks[8] = {};

// P8 C3-surface: the native byte container for surfaces, the exact analogue
// of the texture container. Under the Vulkan backend, writable full-surface
// guest locks are served from container memory (the guest's edits land in
// native bytes immediately) and commits push the rows back into the host
// surface at the same flush points the tiled-lock machinery uses (Clear,
// Present, Swap, CopyRects, re-locks). UMA-aliased lock bits (surfaces whose
// granted pBits is the host mapping of emulated RAM) stay on the host path.
// Keyed by the host surface pointer; the later slices re-key on the guest
// resource when host objects go away.
//
// The registry is a fixed slot array under one mutex, NOT a vector: Turok
// decodes movies on a guest thread while the render thread presents, so a
// reallocating registry (or a forget that frees a served buffer) corrupted
// the heap deterministically at world load. Slots keep buffer pointers
// stable, and a slot referenced by an outstanding served lock is never
// reclaimed or resized.
#define EMU_SURFACE_CONTAINER_SLOTS 16

struct EmuNativeSurface
{
    XTL::IDirect3DSurface8* pHostSurface = nullptr;
    // Slice C: the GUEST surface pointer when known -- releases resolve by
    // it, so a recycled host pointer can never alias a live container.
    XTL::X_D3DResource* pGuestResource = nullptr;
    std::vector<BYTE> Pixels; // linear rows, host-format byte layout
    UINT Pitch = 0;
    UINT Width = 0;
    UINT Height = 0;
    UINT HostFormat = 0;
    bool Used = false;
};
static EmuNativeSurface g_EmuNativeSurfaces[EMU_SURFACE_CONTAINER_SLOTS] = {};

static std::mutex& EmuSurfaceContainerMutex()
{
    static std::mutex mutex;
    return mutex;
}

extern "C" ULONG EmuContiguousBlockBase(ULONG HostAddress, ULONG* BlockSize);

// Uncapped serve/commit tracing (CXBX_SURFACE_CONTAINER_TRACE=1): correlates
// the last container operations before a title fault.
static bool EmuSurfaceContainerTraceEnabled()
{
    static int enabled = -1;
    if(enabled < 0)
    {
        enabled = EmuD3DEnvironmentEnabled("CXBX_SURFACE_CONTAINER_TRACE")
                      ? 1
                      : 0;
    }
    return enabled != 0;
}

// Registry structure helpers; callers hold EmuSurfaceContainerMutex().
static EmuNativeSurface* EmuNativeSurfaceFind(
    XTL::IDirect3DSurface8* pHostSurface)
{
    for(auto& slot : g_EmuNativeSurfaces)
    {
        if(slot.Used && slot.pHostSurface == pHostSurface)
        {
            return &slot;
        }
    }
    return nullptr;
}

// POD-only __try helpers: functions that construct unwinding objects
// (std::vector containers) cannot carry their own __try bodies.
static bool EmuTryHostSurfaceDesc(XTL::IDirect3DSurface8* pHostSurface,
                                  XTL::D3DSURFACE_DESC* pDescription)
{
    __try
    {
        return SUCCEEDED(pHostSurface->GetDesc(pDescription));
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

static void EmuSafeHostSurfaceUnlock(XTL::IDirect3DSurface8* pHostSurface)
{
    __try
    {
        pHostSurface->UnlockRect();
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

static void EmuSafeHostTextureLevelUnlock(XTL::IDirect3DTexture8* pTexture8)
{
    __try
    {
        pTexture8->UnlockRect(0);
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

// Outstanding served locks: the guest holds a pointer into container memory
// with no UnlockRect wrapper to observe, so commits run at the shared flush
// points instead.
struct EmuSurfaceContainerLock
{
    XTL::X_D3DResource* pResource = nullptr;
    XTL::IDirect3DSurface8* pSurface8 = nullptr;
    bool Writable = false;
    // Set while a commit is copying this slot's rows: a registry-full steal
    // must not retire (and thereby unprotect) a claim whose buffer the copy
    // is still reading.
    bool Committing = false;
    // Monotonic claim order: the registry-full steal retires the oldest.
    unsigned long ClaimSeq = 0;
};
static EmuSurfaceContainerLock g_EmuSurfaceContainerLocks[8] = {};
static unsigned long g_EmuSurfaceContainerLockSeq = 0;

// Lock-slot array helpers. The _Locked forms require the caller to hold
// EmuSurfaceContainerMutex(); the plain forms take it themselves. Slot
// addresses are stable (fixed array), so a pointer handed out alongside the
// mutex stays valid, but its claim must only be dropped under the mutex.
static EmuSurfaceContainerLock* EmuFindSurfaceContainerLockLocked(
    XTL::X_D3DResource* pResource)
{
    for(unsigned v = 0;
        v < sizeof(g_EmuSurfaceContainerLocks) / sizeof(g_EmuSurfaceContainerLocks[0]);
        v++)
    {
        if(g_EmuSurfaceContainerLocks[v].pResource == pResource)
        {
            return &g_EmuSurfaceContainerLocks[v];
        }
    }
    return nullptr;
}

static EmuSurfaceContainerLock* EmuFindSurfaceContainerLock(
    XTL::X_D3DResource* pResource)
{
    std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
    return EmuFindSurfaceContainerLockLocked(pResource);
}

static EmuSurfaceContainerLock* EmuFindFreeSurfaceContainerLockLocked()
{
    EmuSurfaceContainerLock* pRetired = nullptr;
    for(unsigned v = 0;
        v < sizeof(g_EmuSurfaceContainerLocks) / sizeof(g_EmuSurfaceContainerLocks[0]);
        v++)
    {
        EmuSurfaceContainerLock& slot = g_EmuSurfaceContainerLocks[v];
        if(slot.pResource == NULL)
        {
            slot.ClaimSeq = ++g_EmuSurfaceContainerLockSeq;
            return &slot;
        }
        // Steal candidate: the oldest claim no commit is copying. A slot
        // mid-commit keeps its claim; the retired content was already
        // best-effort (the same retirement policy as the tiled-lock
        // registry).
        if(!slot.Committing &&
           (pRetired == nullptr || slot.ClaimSeq < pRetired->ClaimSeq))
        {
            pRetired = &slot;
        }
    }
    if(pRetired == nullptr)
    {
        // Every slot is mid-commit: hand out slot 0 to preserve liveness.
        pRetired = &g_EmuSurfaceContainerLocks[0];
    }
    pRetired->ClaimSeq = ++g_EmuSurfaceContainerLockSeq;
    return pRetired;
}

static void EmuReleaseSurfaceContainerLockSlotLocked(
    EmuSurfaceContainerLock* pSlot)
{
    pSlot->pResource = NULL;
    pSlot->pSurface8 = nullptr;
    pSlot->Writable = false;
    pSlot->Committing = false;
}

static void EmuReleaseSurfaceContainerLockSlot(
    EmuSurfaceContainerLock* pSlot)
{
    std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
    EmuReleaseSurfaceContainerLockSlotLocked(pSlot);
}

// True when any outstanding served lock still hands out this surface's
// container buffer; the caller holds EmuSurfaceContainerMutex().
static bool EmuSurfaceSlotServedLocked(
    XTL::IDirect3DSurface8* pHostSurface)
{
    for(unsigned v = 0;
        v < sizeof(g_EmuSurfaceContainerLocks) / sizeof(g_EmuSurfaceContainerLocks[0]);
        v++)
    {
        if(g_EmuSurfaceContainerLocks[v].pSurface8 == pHostSurface)
        {
            return true;
        }
    }
    return false;
}

// Drops a container entry by GUEST surface pointer (slice C: releases
// resolve by guest identity, so a recycled host pointer can never alias a
// live container). A surface with an outstanding served lock keeps its
// slot (the buffer is live guest-visible memory); the caller's divergence
// concern is handled by re-seeding at the next full lock.
static void EmuNativeSurfaceForget(XTL::X_D3DResource* pGuestSurface)
{
    std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
    for(auto& slot : g_EmuNativeSurfaces)
    {
        if(slot.Used && slot.pGuestResource == pGuestSurface &&
           !EmuSurfaceSlotServedLocked(slot.pHostSurface))
        {
            slot.Used = false;
            slot.pHostSurface = nullptr;
            slot.pGuestResource = nullptr;
            slot.Pixels.clear();
            slot.Pixels.shrink_to_fit();
            return;
        }
    }
}

// Pushes one outstanding served lock's container rows back into the host
// surface. A refusal (render targets and depth surfaces do not take host
// locks) keeps the container: the guest's bytes stay readable through later
// container-served locks. The open-lock entry is released only after the
// copy so the slot stays reserved (no eviction, no resize) throughout.
//
// Containers carry the same pattern-filled slop tail as YUY2 decode buffers:
// title decoders that assume Xbox pitch/size padding write PAST Pitch*Height,
// and an exactly-sized container turned that into host heap corruption.
#define EMU_SURFACE_CONTAINER_SLOP 0x4000
#define EMU_SURFACE_CONTAINER_SLOP_FILL 0xC5

static int s_SurfaceCommitRefusalWarnings = 0;

// Mutex-guarded container lookup for commit paths (separate helper: the
// commit body itself carries __try and must stay POD-only).
static EmuNativeSurface* EmuCommitAcquireContainerSurface(
    XTL::IDirect3DSurface8* pSurface8)
{
    std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
    return pSurface8 != nullptr ? EmuNativeSurfaceFind(pSurface8) : nullptr;
}

// Mutex-carried slot claim for the commit body (separate helper: the commit
// body itself carries __try and must stay free of unwinding objects).
// Returns false when the slot is empty or another commit already owns it.
// The Committing flag keeps a registry-full steal from retiring this claim
// (and dropping the eviction protection its buffer relies on) until the
// copy ends.
static bool EmuClaimSurfaceContainerLockForCommit(
    EmuSurfaceContainerLock* pLock, XTL::IDirect3DSurface8** ppSurface8,
    bool* pWritable)
{
    std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
    if(pLock->pResource == NULL || pLock->Committing)
    {
        return false;
    }
    *ppSurface8 = pLock->pSurface8;
    *pWritable = pLock->Writable;
    pLock->Committing = true;
    return true;
}

static void EmuCommitSurfaceContainerLock(EmuSurfaceContainerLock* pLock)
{
    XTL::IDirect3DSurface8* pSurface8 = nullptr;
    bool writable = false;
    if(!EmuClaimSurfaceContainerLockForCommit(pLock, &pSurface8, &writable))
    {
        return;
    }
    EmuNativeSurface* pNative = EmuCommitAcquireContainerSurface(pSurface8);

    if(pNative == nullptr || !writable)
    {
        EmuReleaseSurfaceContainerLockSlot(pLock);
        return;
    }

    XTL::D3DLOCKED_RECT locked = {};
    HRESULT hRet = D3DERR_INVALIDCALL;
    __try
    {
        hRet = pSurface8->LockRect(&locked, NULL, 0);
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        hRet = D3DERR_INVALIDCALL;
    }
    if(FAILED(hRet))
    {
        if(EmuSurfaceContainerTraceEnabled())
            printf("SURF| commit tid=%X host=0x%.08lX %ux%u REFUSED\n",
                   GetCurrentThreadId(),
                   reinterpret_cast<unsigned long>(pSurface8),
                   static_cast<unsigned>(pNative->Width),
                   static_cast<unsigned>(pNative->Height));
        if(s_SurfaceCommitRefusalWarnings++ < 3)
        {
            printf("*Warning* surface container commit refused by the host "
                   "surface (content kept in the native container)\n");
        }
        EmuReleaseSurfaceContainerLockSlot(pLock);
        return;
    }

    const UINT rowBytes = min(pNative->Pitch, static_cast<UINT>(locked.Pitch));
    for(UINT y = 0; y < pNative->Height; ++y)
    {
        memcpy(static_cast<BYTE*>(locked.pBits) +
                   static_cast<std::size_t>(y) * locked.Pitch,
               pNative->Pixels.data() +
                   static_cast<std::size_t>(y) * pNative->Pitch,
               rowBytes);
    }

    // Report how far the title wrote past the nominal Pitch*Height block
    // (same diagnostic as the YUY2 tail: the overwrite is harmless here, but
    // an exactly-sized buffer would have corrupted the host heap).
    {
        BYTE* pSlop =
            pNative->Pixels.data() +
            static_cast<std::size_t>(pNative->Pitch) * pNative->Height;
        DWORD overrun = 0;
        for(DWORD i = EMU_SURFACE_CONTAINER_SLOP; i > 0; --i)
        {
            if(pSlop[i - 1] != EMU_SURFACE_CONTAINER_SLOP_FILL)
            {
                overrun = i;
                break;
            }
        }
        if(overrun != 0 && s_SurfaceCommitRefusalWarnings++ < 6)
        {
            printf("*Warning* surface container %ux%u was overwritten 0x%X "
                   "bytes past its %u-byte buffer\n",
                   static_cast<unsigned>(pNative->Width),
                   static_cast<unsigned>(pNative->Height),
                   static_cast<unsigned>(overrun),
                   static_cast<unsigned>(pNative->Pitch * pNative->Height));
        }
        if(overrun != 0)
        {
            memset(pSlop, EMU_SURFACE_CONTAINER_SLOP_FILL,
                   EMU_SURFACE_CONTAINER_SLOP);
        }
    }
    __try
    {
        pSurface8->UnlockRect();
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
    }

    if(EmuSurfaceContainerTraceEnabled())
        printf("SURF| commit tid=%X host=0x%.08lX %ux%u pitch=%lu ok\n",
               GetCurrentThreadId(),
               reinterpret_cast<unsigned long>(pSurface8),
               static_cast<unsigned>(pNative->Width),
               static_cast<unsigned>(pNative->Height),
               static_cast<unsigned long>(pNative->Pitch));

    EmuReleaseSurfaceContainerLockSlot(pLock);
}

static void EmuCommitSurfaceContainerLock(XTL::X_D3DResource* pResource)
{
    if(pResource == NULL)
    {
        return;
    }
    if(EmuSurfaceContainerLock* pLock = EmuFindSurfaceContainerLock(pResource))
    {
        EmuCommitSurfaceContainerLock(pLock);
    }
}

static void EmuCommitSurfaceContainerLocks()
{
    EmuSurfaceContainerLock* pending[sizeof(g_EmuSurfaceContainerLocks) / sizeof(g_EmuSurfaceContainerLocks[0])];
    unsigned count = 0;
    {
        // Snapshot the occupied slots under the mutex (slot addresses are
        // stable); the commits themselves copy rows and call the host, so
        // they run with the registry mutex released.
        std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
        for(unsigned v = 0;
            v < sizeof(g_EmuSurfaceContainerLocks) / sizeof(g_EmuSurfaceContainerLocks[0]);
            v++)
        {
            if(g_EmuSurfaceContainerLocks[v].pResource != NULL &&
               !g_EmuSurfaceContainerLocks[v].Committing)
            {
                pending[count++] = &g_EmuSurfaceContainerLocks[v];
            }
        }
    }
    for(unsigned v = 0; v < count; v++)
    {
        EmuCommitSurfaceContainerLock(pending[v]);
    }
}

// True when [pBase, pBase+size) is committed and readable. VirtualQuery
// walks without faulting: a faulting probe is NOT viable here because the
// vectored guest-trap machinery repairs the SEH chain on the first pass and
// a real fault then bypasses inner __except handlers entirely.
static bool EmuSpanReadable(const void* pBase, std::size_t Size)
{
    if(pBase == nullptr || Size == 0)
    {
        return false;
    }
    const BYTE* pCursor = static_cast<const BYTE*>(pBase);
    const BYTE* pEnd = pCursor + Size;
    while(pCursor < pEnd)
    {
        MEMORY_BASIC_INFORMATION info = {};
        if(VirtualQuery(pCursor, &info, sizeof(info)) != sizeof(info))
        {
            return false;
        }
        if(info.State != MEM_COMMIT)
        {
            return false;
        }
        if((info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0 ||
           info.Protect == 0)
        {
            return false;
        }
        const BYTE* pRegionEnd =
            static_cast<const BYTE*>(info.BaseAddress) + info.RegionSize;
        if(pRegionEnd <= pCursor)
        {
            return false;
        }
        pCursor = pRegionEnd;
    }
    return true;
}

// Seed-copy helper: some granted locks hand out pBits that is not safely
// readable for Pitch*Height (Turok's movie surfaces hit an unmapped page),
// and a faulting seed turns a granted lock into a failed one -- which the
// title's decoder then mishandles (it memcpy's into the zeroed pBits). The
// __try keeps the fault inside the boundary; the caller falls back to the
// host lock on failure. POD-only: FromLock carries the registry mutex.
static bool EmuSeedSurfaceContainerSafe(BYTE* pDst, UINT dstPitch,
                                        const void* pSrc, UINT srcPitch,
                                        UINT rows, UINT rowBytes)
{
    __try
    {
        for(UINT y = 0; y < rows; ++y)
        {
            memcpy(pDst + static_cast<std::size_t>(y) * dstPitch,
                   static_cast<const BYTE*>(pSrc) +
                       static_cast<std::size_t>(y) * srcPitch,
                   rowBytes);
        }
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
    return true;
}

// Re-serves a host lock the surface just granted from the container: the
// held host bits seed it, the host lock is released, and the guest edits
// native bytes that commits push back at the shared flush points. Called
// only after a successful host LockRect, so every host object here is alive
// -- the container never calls through a surface the guest may have freed.
// Registry structure mutations hold EmuSurfaceContainerMutex: guest movie
// decoders lock surfaces on their own thread while the render thread
// presents, so unsynchronized registry edits corrupted the heap.
static HRESULT EmuServeSurfaceContainerFromLock(
    XTL::X_D3DResource* pResource, XTL::IDirect3DSurface8* pSurface8,
    XTL::D3DLOCKED_RECT* pLockedRect, bool writable)
{
    // A serve is already outstanding for this resource: the guest keeps
    // editing the same container view. Re-seeding (or resizing) here would
    // free or stale-fill memory an earlier served pointer still references,
    // so discard the fresh host bits and hand back the live container.
    // A unique_lock (not a lock_guard): the claim below releases it manually
    // so EmuSafeHostSurfaceUnlock can run its SEH outside the registry
    // mutex -- the guard destructor must then be a no-op on return.
    std::unique_lock<std::mutex> lock(EmuSurfaceContainerMutex());
    EmuSurfaceContainerLock* pOpen = EmuFindSurfaceContainerLockLocked(pResource);
    if(pOpen != nullptr)
    {
        EmuNativeSurface* pServed = EmuNativeSurfaceFind(pSurface8);
        if(pServed == nullptr)
        {
            if(EmuSurfaceContainerTraceEnabled())
                printf("SURF| serve tid=%X res=0x%.08lX host=0x%.08lX FALLBACK "
                       "open-lock without container\n",
                       GetCurrentThreadId(),
                       reinterpret_cast<unsigned long>(pResource),
                       reinterpret_cast<unsigned long>(pSurface8));
            return D3DERR_INVALIDCALL;
        }
        EmuSafeHostSurfaceUnlock(pSurface8);
        pLockedRect->pBits = pServed->Pixels.data();
        pLockedRect->Pitch = static_cast<LONG>(pServed->Pitch);
        pOpen->Writable = pOpen->Writable || writable;
        if(EmuSurfaceContainerTraceEnabled())
            printf("SURF| serve tid=%X res=0x%.08lX host=0x%.08lX RELOCK %ux%u "
                   "pitch=%lu bits=0x%.08lX\n",
                   GetCurrentThreadId(),
                   reinterpret_cast<unsigned long>(pResource),
                   reinterpret_cast<unsigned long>(pSurface8),
                   static_cast<unsigned>(pServed->Width),
                   static_cast<unsigned>(pServed->Height),
                   static_cast<unsigned long>(pServed->Pitch),
                   reinterpret_cast<unsigned long>(pServed->Pixels.data()));
        return D3D_OK;
    }

    XTL::D3DSURFACE_DESC description = {};
    if(!EmuTryHostSurfaceDesc(pSurface8, &description) ||
       description.Width == 0 || description.Height == 0)
    {
        if(EmuSurfaceContainerTraceEnabled())
            printf("SURF| serve tid=%X res=0x%.08lX host=0x%.08lX FALLBACK "
                   "desc\n",
                   GetCurrentThreadId(),
                   reinterpret_cast<unsigned long>(pResource),
                   reinterpret_cast<unsigned long>(pSurface8));
        return D3DERR_INVALIDCALL;
    }

    EmuNativeSurface* pNative = EmuNativeSurfaceFind(pSurface8);
    if(pNative == nullptr)
    {
        // First free slot, then any slot no served lock references.
        for(auto& slot : g_EmuNativeSurfaces)
        {
            if(!slot.Used)
            {
                pNative = &slot;
                break;
            }
        }
        if(pNative == nullptr)
        {
            for(auto& slot : g_EmuNativeSurfaces)
            {
                if(!EmuSurfaceSlotServedLocked(slot.pHostSurface))
                {
                    pNative = &slot;
                    break;
                }
            }
        }
        if(pNative == nullptr)
        {
            return D3DERR_INVALIDCALL;
        }
        pNative->Used = true;
        pNative->pHostSurface = pSurface8;
        pNative->pGuestResource = pResource;
        pNative->HostFormat = static_cast<UINT>(description.Format);
    }
    if(pNative->Width != description.Width ||
       pNative->Height != description.Height ||
       pNative->Pitch != static_cast<UINT>(pLockedRect->Pitch))
    {
        pNative->Width = description.Width;
        pNative->Height = description.Height;
        pNative->Pitch = static_cast<UINT>(pLockedRect->Pitch);
        pNative->Pixels.resize(static_cast<std::size_t>(pNative->Pitch) *
                                   pNative->Height +
                               EMU_SURFACE_CONTAINER_SLOP);
    }
    else if(pNative->Pixels.size() ==
            static_cast<std::size_t>(pNative->Pitch) * pNative->Height)
    {
        // A container allocated before the slop tail existed.
        pNative->Pixels.resize(static_cast<std::size_t>(pNative->Pitch) *
                                   pNative->Height +
                               EMU_SURFACE_CONTAINER_SLOP);
    }
    memset(pNative->Pixels.data() +
               static_cast<std::size_t>(pNative->Pitch) * pNative->Height,
           EMU_SURFACE_CONTAINER_SLOP_FILL, EMU_SURFACE_CONTAINER_SLOP);

    // Seed the container with the content the host lock granted. If the
    // granted bits are not readable at this geometry, abandon the serve: the
    // guest keeps the held host lock and its host bits -- byte-for-byte the
    // pre-interception outcome (a served fallback here would turn a granted
    // lock into a failed one, which the title mishandles).
    const UINT rowBytes = min(pNative->Pitch, static_cast<UINT>(pLockedRect->Pitch));
    const LONG grantedPitch = pLockedRect->Pitch;
    const std::size_t grantedBytes =
        static_cast<std::size_t>(pNative->Pitch) * pNative->Height;

    // UMA alias detection: Turok's XMV player locks surfaces whose granted
    // pBits IS the host mapping of emulated RAM (physically-aliased
    // resources). The guest reads and writes that memory directly through
    // the resource's own pointers, so the interception must not stand
    // between them -- the guest keeps the host lock and its native bits.
    {
        ULONG contiguousBlockSize = 0;
        if(EmuContiguousBlockBase(
               static_cast<ULONG>(reinterpret_cast<uintptr_t>(
                   pLockedRect->pBits)),
               &contiguousBlockSize) != 0)
        {
            if(EmuSurfaceContainerTraceEnabled())
            {
                printf("SURF| serve tid=%X res=0x%.08lX host=0x%.08lX FALLBACK "
                       "uma bits=0x%.08lX\n",
                       GetCurrentThreadId(),
                       reinterpret_cast<unsigned long>(pResource),
                       reinterpret_cast<unsigned long>(pSurface8),
                       reinterpret_cast<unsigned long>(pLockedRect->pBits));
                fflush(stdout);
            }
            pNative->Used = false;
            pNative->pHostSurface = nullptr;
            pNative->Pixels.clear();
            pNative->Pixels.shrink_to_fit();
            return D3DERR_INVALIDCALL;
        }
    }

    const bool bitsReadable = EmuSpanReadable(pLockedRect->pBits, grantedBytes);
    if(EmuSurfaceContainerTraceEnabled())
    {
        printf("SURF| probe tid=%X res=0x%.08lX host=0x%.08lX %ux%u "
               "bits=0x%.08lX readable=%d\n",
               GetCurrentThreadId(),
               reinterpret_cast<unsigned long>(pResource),
               reinterpret_cast<unsigned long>(pSurface8),
               static_cast<unsigned>(pNative->Width),
               static_cast<unsigned>(pNative->Height),
               reinterpret_cast<unsigned long>(pLockedRect->pBits),
               bitsReadable ? 1 : 0);
        fflush(stdout);
    }
    if(!bitsReadable)
    {
        if(EmuSurfaceContainerTraceEnabled())
        {
            printf("SURF| serve tid=%X res=0x%.08lX host=0x%.08lX FALLBACK "
                   "bits unreadable\n",
                   GetCurrentThreadId(),
                   reinterpret_cast<unsigned long>(pResource),
                   reinterpret_cast<unsigned long>(pSurface8));
            fflush(stdout);
        }
        pNative->Used = false;
        pNative->pHostSurface = nullptr;
        pNative->Pixels.clear();
        pNative->Pixels.shrink_to_fit();
        return D3DERR_INVALIDCALL;
    }
    if(!EmuSeedSurfaceContainerSafe(pNative->Pixels.data(), pNative->Pitch,
                                    pLockedRect->pBits, pLockedRect->Pitch,
                                    pNative->Height, rowBytes))
    {
        if(EmuSurfaceContainerTraceEnabled())
        {
            printf("SURF| serve tid=%X res=0x%.08lX host=0x%.08lX FALLBACK "
                   "seed fault\n",
                   GetCurrentThreadId(),
                   reinterpret_cast<unsigned long>(pResource),
                   reinterpret_cast<unsigned long>(pSurface8));
            fflush(stdout);
        }
        pNative->Used = false;
        pNative->pHostSurface = nullptr;
        pNative->Pixels.clear();
        pNative->Pixels.shrink_to_fit();
        return D3DERR_INVALIDCALL;
    }

    EmuSurfaceContainerLock* pSlot = EmuFindFreeSurfaceContainerLockLocked();
    // Claim the open-lock entry before releasing the mutex so the container
    // slot this serve hands out is referenced (evict/forget-proof) from now
    // on. An occupied slot is evicted by dropping its entry (a 16-slots-deep
    // eviction means heavy churn; the stale content was already best-effort)
    // -- committing it here would deadlock on the registry mutex and would
    // release the freshly claimed entry.
    pSlot->pResource = pResource;
    pSlot->pSurface8 = pSurface8;
    pSlot->Writable = writable;
    pSlot->Committing = false;
    lock.unlock();

    // Release the host lock and hand the guest the container memory.
    EmuSafeHostSurfaceUnlock(pSurface8);
    pLockedRect->pBits = pNative->Pixels.data();
    pLockedRect->Pitch = static_cast<LONG>(pNative->Pitch);
    if(EmuSurfaceContainerTraceEnabled())
        printf("SURF| serve tid=%X res=0x%.08lX host=0x%.08lX %ux%u pitch=%lu "
               "fmt=%u bits=0x%.08lX (granted %lux%lu lockpitch=%ld)\n",
               GetCurrentThreadId(),
               reinterpret_cast<unsigned long>(pResource),
               reinterpret_cast<unsigned long>(pSurface8),
               static_cast<unsigned>(pNative->Width),
               static_cast<unsigned>(pNative->Height),
               static_cast<unsigned long>(pNative->Pitch),
               static_cast<unsigned>(pNative->HostFormat),
               reinterpret_cast<unsigned long>(pNative->Pixels.data()),
               static_cast<unsigned long>(description.Width),
               static_cast<unsigned long>(description.Height),
               grantedPitch);
    return D3D_OK;
}

#define EMU_YUY2_TEXTURE_SLOTS 16

struct EmuYuy2TextureInfo
{
    XTL::X_D3DResource* pHandle;
    uint08* pPixels;
    DWORD Width;
    DWORD Height;
    DWORD Pitch;
    ULONG RefCount;
    DWORD DataSize; // Pitch * Height (start of the canary tail)
    DWORD ContentHash;
    bool HashValid;
    bool OwnsPixels;
};

// The video decoder writes frames into pPixels through LockRect; a decoder
// that assumes Xbox pitch/size padding writes PAST Pitch*Height and, on a
// plain new[] block, corrupts the host heap (detected only much later by an
// unrelated free). Give every buffer a pattern-filled slop tail: moderate
// overwrites land harmlessly, and the Release path measures and reports how
// far the title actually wrote.
#define EMU_YUY2_TAIL_SLOP 0x4000
#define EMU_YUY2_TAIL_FILL 0xC5

extern "C" BYTE* EmuResolvePhysicalHostSpan(ULONG Address, ULONG Size); // emulation_runtime.cpp
static bool EmuD3DTexTraceEnabled();

static EmuYuy2TextureInfo g_Yuy2Textures[EMU_YUY2_TEXTURE_SLOTS] = {};

static EmuYuy2TextureInfo* EmuFindYuy2Texture(const XTL::X_D3DResource* pHandle)
{
    for(int i = 0; i < EMU_YUY2_TEXTURE_SLOTS; i++)
    {
        if(g_Yuy2Textures[i].pHandle == pHandle)
            return &g_Yuy2Textures[i];
    }

    return NULL;
}

static HRESULT EmuRegisterYuy2Texture(XTL::X_D3DResource* pHandle,
                                      uint08* pPixels,
                                      DWORD Width,
                                      DWORD Height,
                                      DWORD Pitch)
{
    if(pHandle == NULL || pPixels == NULL || Width == 0 || Height == 0 ||
       Width > MAXDWORD / 2)
    {
        return D3DERR_INVALIDCALL;
    }

    const DWORD MinimumPitch = Width * 2;
    if(Pitch < MinimumPitch || Height > MAXDWORD / Pitch)
    {
        return D3DERR_INVALIDCALL;
    }

    const DWORD DataSize = Pitch * Height;

    if(EmuD3DTexTraceEnabled())
    {
        printf("TEX| yuy2-register handle=0x%.08lX pixels=0x%.08lX %lux%lu pitch=%lu\n",
               (unsigned long)(uintptr_t)pHandle, (unsigned long)(uintptr_t)pPixels,
               (unsigned long)Width, (unsigned long)Height, (unsigned long)Pitch);
        fflush(stdout);
    }

    // The Xbox header's Data field carries a PHYSICAL address, and the movie
    // decoder writes its frames through the 0x8xxxxxxx physical alias -- so
    // trap-emulated stores land wherever the physical-span resolver sends
    // them. Registration must resolve the buffer the same way, with the same
    // helper, or the display converts from a different backing than the
    // decoder writes (observed as Turok's solid-green intro: the display read
    // untouched memory while frames landed in the tracked contiguous block).
    // Identity-mapped blocks resolve to the same pointer, so the historical
    // working cases are unchanged.
    {
        const ULONG RawAddress = (ULONG)(uintptr_t)pPixels;
        BYTE* pResolved = NULL;

        if(RawAddress < 0x10000000)
        {
            pResolved = EmuResolvePhysicalHostSpan(0x80000000u | RawAddress, DataSize);
        }
        if(pResolved == NULL)
        {
            pResolved = EmuResolvePhysicalHostSpan(RawAddress, DataSize);
        }

        if(pResolved != NULL && (BYTE*)(uintptr_t)RawAddress != pResolved &&
           EmuD3DIsReadableRange(pResolved, DataSize))
        {
            printf("EmuD3D8 (0x%X): YUY2 register resolved frame buffer 0x%.08X -> 0x%.08X (+0x%X).\n",
                   GetCurrentThreadId(), RawAddress,
                   (DWORD)(uintptr_t)pResolved, DataSize);
            fflush(stdout);
            pPixels = pResolved;
        }
    }

    if(!EmuD3DIsReadableRange(pPixels, DataSize))
    {
        // Nothing resolved and the raw range is not host-committed either:
        // back it on demand as a last resort so registration cannot fail
        // silently (an unregistered movie surface dies later on the unfilled
        // host-surface field).
        void* pCommitted = VirtualAlloc(pPixels, DataSize, MEM_COMMIT, PAGE_READWRITE);
        if(pCommitted == NULL)
        {
            pCommitted = VirtualAlloc(pPixels, DataSize, MEM_RESERVE | MEM_COMMIT,
                                      PAGE_READWRITE);
        }

        if(pCommitted == NULL || !EmuD3DIsReadableRange(pPixels, DataSize))
        {
            EmuWarning("YUY2 register: could not back frame buffer 0x%.08X (+0x%X)",
                       (DWORD)(uintptr_t)pPixels, DataSize);
            return D3DERR_INVALIDCALL;
        }

        printf("EmuD3D8 (0x%X): YUY2 register backed frame buffer 0x%.08X (+0x%X) on demand.\n",
               GetCurrentThreadId(), (DWORD)(uintptr_t)pPixels, DataSize);
        fflush(stdout);
    }

    EmuYuy2TextureInfo* pInfo = EmuFindYuy2Texture(pHandle);
    if(pInfo == NULL)
    {
        for(int i = 0; i < EMU_YUY2_TEXTURE_SLOTS; ++i)
        {
            if(g_Yuy2Textures[i].pHandle == NULL)
            {
                pInfo = &g_Yuy2Textures[i];
                break;
            }
        }
    }

    if(pInfo == NULL)
    {
        return E_OUTOFMEMORY;
    }
    if(pInfo->OwnsPixels)
    {
        return D3DERR_INVALIDCALL;
    }

    pInfo->pHandle = pHandle;
    pInfo->pPixels = pPixels;
    pInfo->Width = Width;
    pInfo->Height = Height;
    pInfo->Pitch = Pitch;
    pInfo->RefCount =
        (std::max)(1ul, pHandle->Common & X_D3DCOMMON_REFCOUNT_MASK);
    pInfo->DataSize = DataSize;
    pInfo->ContentHash = 0;
    pInfo->HashValid = false;
    pInfo->OwnsPixels = false;

    g_dwOverlayW = Width;
    g_dwOverlayH = Height;
    return D3D_OK;
}

static XTL::X_D3DTexture* EmuCreateYuy2Texture(DWORD Width, DWORD Height)
{
    for(int i = 0; i < EMU_YUY2_TEXTURE_SLOTS; i++)
    {
        EmuYuy2TextureInfo* pInfo = &g_Yuy2Textures[i];
        if(pInfo->pHandle != NULL)
            continue;

        DWORD Pitch = Width * 2;
        DWORD DataSize = (DWORD)((size_t)Pitch * Height);
        uint08* pPixels = new uint08[(size_t)DataSize + EMU_YUY2_TAIL_SLOP];
        memset(pPixels, 0, DataSize);
        memset(pPixels + DataSize, EMU_YUY2_TAIL_FILL, EMU_YUY2_TAIL_SLOP);

        pInfo->pHandle = (XTL::X_D3DResource*)((uint32)pPixels | 0x80000000);
        pInfo->pPixels = pPixels;
        pInfo->Width = Width;
        pInfo->Height = Height;
        pInfo->Pitch = Pitch;
        pInfo->RefCount = 1;
        pInfo->DataSize = DataSize;
        pInfo->ContentHash = 0;
        pInfo->HashValid = false;
        pInfo->OwnsPixels = true;

        return (XTL::X_D3DTexture*)pInfo->pHandle;
    }

    return NULL;
}

static HRESULT EmuLockYuy2Texture(EmuYuy2TextureInfo* pInfo,
                                  XTL::D3DLOCKED_RECT* pLockedRect,
                                  CONST RECT* pRect)
{
    if(pInfo == NULL || pLockedRect == NULL)
        return D3DERR_INVALIDCALL;

    DWORD Left = 0;
    DWORD Top = 0;
    if(pRect != NULL)
    {
        if(pRect->left < 0 || pRect->top < 0 || pRect->right > (LONG)pInfo->Width ||
           pRect->bottom > (LONG)pInfo->Height || pRect->left >= pRect->right ||
           pRect->top >= pRect->bottom)
            return D3DERR_INVALIDCALL;

        Left = (DWORD)pRect->left;
        Top = (DWORD)pRect->top;
    }

    pLockedRect->Pitch = pInfo->Pitch;
    pLockedRect->pBits = pInfo->pPixels + (size_t)Top * pInfo->Pitch + (size_t)Left * 2;

    static int s_YuvLockTraceEnabled = -1;
    static DWORD s_YuvLockSequence = 0;
    if(s_YuvLockTraceEnabled < 0)
    {
        s_YuvLockTraceEnabled = getenv("CXBX_YUV_TRACE") != NULL ? 1 : 0;
    }
    if(s_YuvLockTraceEnabled == 1)
    {
        const DWORD sequence = ++s_YuvLockSequence;
        if(sequence <= 8 || sequence % 60 == 0)
        {
            printf("YUV| lock seq=%lu handle=0x%.08lX bits=0x%.08lX pitch=%lu\n",
                   static_cast<unsigned long>(sequence),
                   reinterpret_cast<unsigned long>(pInfo->pHandle),
                   reinterpret_cast<unsigned long>(pLockedRect->pBits),
                   static_cast<unsigned long>(pLockedRect->Pitch));
        }
    }
    return D3D_OK;
}

// ******************************************************************
// * Cached Direct3D State Variable(s)
// ******************************************************************
static XTL::X_D3DSurface* g_pCachedRenderTarget = NULL;
static XTL::X_D3DSurface* g_pBackBufferSurface = nullptr;
static XTL::X_D3DSurface* g_pCachedZStencilSurface = NULL;
static XTL::X_D3DPushBuffer* g_pRecordingPushBuffer = NULL;
static constexpr DWORD EmuXboxTextureStageCount = 4;
static std::array<cxbx::d3d::TexturePalette, EmuXboxTextureStageCount> g_EmuPalettes{};
// Host state blocks retain COM objects, but Xbox push buffers retain guest
// resource identities whose host backing can change before replay.
static std::array<XTL::X_D3DResource*, EmuXboxTextureStageCount>
    g_EmuBoundGuestTextures = {};
static std::array<cxbx::d3d::RecordedTextureDescriptor, EmuXboxTextureStageCount>
    g_EmuBoundGuestTextureDescriptors = {};

struct EmuRecordedPushBufferDraw
{
    XTL::D3DPRIMITIVETYPE primitiveType = XTL::D3DPT_POINTLIST;
    UINT primitiveCount = 0;
    UINT stride = 0;
    DWORD stateBlock = 0;
    std::array<XTL::X_D3DResource*, EmuXboxTextureStageCount> guestTextures = {};
    std::array<cxbx::d3d::RecordedTextureDescriptor, EmuXboxTextureStageCount>
        guestTextureDescriptors = {};
    std::vector<BYTE> vertices;
};

struct EmuRecordedPushBuffer
{
    XTL::X_D3DPushBuffer* pushBuffer = NULL;
    const DWORD* registeredData = nullptr;
    DWORD registeredBytes = 0;
    std::vector<EmuRecordedPushBufferDraw> draws;
    std::size_t byteCount = 0;
};

struct EmuRegisteredVertexBuffer
{
    XTL::X_D3DVertexBuffer* resource = nullptr;
    const BYTE* guestData = nullptr;
    DWORD byteSize = 0;
};

struct EmuCreatedIndexBuffer
{
    XTL::X_D3DIndexBuffer* resource = nullptr;
    BYTE* guestData = nullptr;
    DWORD byteSize = 0;
};

static std::vector<EmuRecordedPushBuffer> g_EmuRecordedPushBuffers;
static std::vector<EmuRegisteredVertexBuffer> g_EmuRegisteredVertexBuffers;
static std::vector<EmuCreatedIndexBuffer> g_EmuCreatedIndexBuffers;
constexpr std::size_t EMU_RECORDED_DRAW_LIMIT = 256;
constexpr std::size_t EMU_RECORDED_BYTE_LIMIT = 16 * 1024 * 1024;

static DWORD EmuCaptureD3DStateBlock()
{
    DWORD stateBlock = 0;
    __try
    {
        g_pD3DDevice8->CreateStateBlock(XTL::D3DSBT_ALL, &stateBlock);
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        stateBlock = 0;
    }
    if(stateBlock != 0)
    {
        cxbx::d3d8::HostBackendStateBlockCapture(stateBlock);
    }
    return stateBlock;
}

static void EmuDeleteD3DStateBlock(DWORD stateBlock)
{
    if(stateBlock == 0 || g_pD3DDevice8 == NULL)
    {
        return;
    }
    cxbx::d3d8::HostBackendStateBlockDelete(stateBlock);
    __try
    {
        g_pD3DDevice8->DeleteStateBlock(stateBlock);
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

static EmuRecordedPushBuffer* EmuFindRecordedPushBuffer(XTL::X_D3DPushBuffer* pushBuffer)
{
    for(EmuRecordedPushBuffer& recording : g_EmuRecordedPushBuffers)
    {
        if(recording.pushBuffer == pushBuffer)
        {
            return &recording;
        }
    }
    return NULL;
}

static EmuRegisteredVertexBuffer* EmuFindRegisteredVertexBuffer(
    XTL::X_D3DVertexBuffer* vertexBuffer)
{
    for(EmuRegisteredVertexBuffer& registration : g_EmuRegisteredVertexBuffers)
    {
        if(registration.resource == vertexBuffer)
        {
            return &registration;
        }
    }
    return nullptr;
}

static void EmuDiscardRegisteredVertexBuffer(XTL::X_D3DVertexBuffer* vertexBuffer)
{
    for(std::vector<EmuRegisteredVertexBuffer>::iterator registration =
            g_EmuRegisteredVertexBuffers.begin();
        registration != g_EmuRegisteredVertexBuffers.end(); ++registration)
    {
        if(registration->resource == vertexBuffer)
        {
            g_EmuRegisteredVertexBuffers.erase(registration);
            return;
        }
    }
}

static void EmuResetRegisteredVertexBuffer(XTL::X_D3DVertexBuffer* vertexBuffer,
                                           const void* guestData, DWORD byteSize)
{
    EmuRegisteredVertexBuffer* registration = EmuFindRegisteredVertexBuffer(vertexBuffer);
    if(registration != nullptr)
    {
        registration->guestData = static_cast<const BYTE*>(guestData);
        registration->byteSize = byteSize;
        return;
    }

    try
    {
        g_EmuRegisteredVertexBuffers.push_back(
            { vertexBuffer, static_cast<const BYTE*>(guestData), byteSize });
    }
    catch(...)
    {
    }
}

static EmuCreatedIndexBuffer* EmuFindCreatedIndexBuffer(
    XTL::X_D3DIndexBuffer* indexBuffer)
{
    for(EmuCreatedIndexBuffer& created : g_EmuCreatedIndexBuffers)
    {
        if(created.resource == indexBuffer)
        {
            return &created;
        }
    }
    return nullptr;
}

static bool EmuTrackCreatedIndexBuffer(XTL::X_D3DIndexBuffer* indexBuffer,
                                       BYTE* guestData, DWORD byteSize)
{
    try
    {
        g_EmuCreatedIndexBuffers.push_back({ indexBuffer, guestData, byteSize });
        return true;
    }
    catch(...)
    {
        return false;
    }
}

static void EmuDiscardCreatedIndexBuffer(XTL::X_D3DIndexBuffer* indexBuffer)
{
    for(std::vector<EmuCreatedIndexBuffer>::iterator created =
            g_EmuCreatedIndexBuffers.begin();
        created != g_EmuCreatedIndexBuffers.end(); ++created)
    {
        if(created->resource == indexBuffer)
        {
            delete[] created->guestData;
            g_EmuCreatedIndexBuffers.erase(created);
            return;
        }
    }
}

// A registered index buffer keeps its title-owned backing store, as a
// registered vertex buffer does: the title may fill or reuse the buffer
// after Register, and the draw reads what is there at draw time.
struct EmuRegisteredIndexBuffer
{
    XTL::X_D3DIndexBuffer* resource = nullptr;
    const BYTE* guestData = nullptr;
    DWORD byteSize = 0;
};

static std::vector<EmuRegisteredIndexBuffer> g_EmuRegisteredIndexBuffers;

static EmuRegisteredIndexBuffer* EmuFindRegisteredIndexBuffer(
    XTL::X_D3DIndexBuffer* indexBuffer)
{
    for(EmuRegisteredIndexBuffer& registration : g_EmuRegisteredIndexBuffers)
    {
        if(registration.resource == indexBuffer)
        {
            return &registration;
        }
    }
    return nullptr;
}

static void EmuDiscardRegisteredIndexBuffer(XTL::X_D3DIndexBuffer* indexBuffer)
{
    for(std::vector<EmuRegisteredIndexBuffer>::iterator registration =
            g_EmuRegisteredIndexBuffers.begin();
        registration != g_EmuRegisteredIndexBuffers.end(); ++registration)
    {
        if(registration->resource == indexBuffer)
        {
            g_EmuRegisteredIndexBuffers.erase(registration);
            return;
        }
    }
}

static void EmuResetRegisteredIndexBuffer(XTL::X_D3DIndexBuffer* indexBuffer,
                                          const void* guestData, DWORD byteSize)
{
    EmuRegisteredIndexBuffer* registration = EmuFindRegisteredIndexBuffer(indexBuffer);
    if(registration != nullptr)
    {
        registration->guestData = static_cast<const BYTE*>(guestData);
        registration->byteSize = byteSize;
        return;
    }

    try
    {
        g_EmuRegisteredIndexBuffers.push_back(
            { indexBuffer, static_cast<const BYTE*>(guestData), byteSize });
    }
    catch(...)
    {
    }
}

static void EmuReleaseRecordedPushBufferState(EmuRecordedPushBuffer& recording)
{
    if(g_pD3DDevice8 != NULL)
    {
        for(EmuRecordedPushBufferDraw& draw : recording.draws)
        {
            if(draw.stateBlock != 0)
            {
                EmuDeleteD3DStateBlock(draw.stateBlock);
                draw.stateBlock = 0;
            }
        }
    }
}

static void EmuDiscardRecordedPushBuffer(XTL::X_D3DPushBuffer* pushBuffer)
{
    for(std::vector<EmuRecordedPushBuffer>::iterator recording = g_EmuRecordedPushBuffers.begin();
        recording != g_EmuRecordedPushBuffers.end(); ++recording)
    {
        if(recording->pushBuffer == pushBuffer)
        {
            EmuReleaseRecordedPushBufferState(*recording);
            g_EmuRecordedPushBuffers.erase(recording);
            return;
        }
    }
}

static EmuRecordedPushBuffer* EmuResetRecordedPushBuffer(XTL::X_D3DPushBuffer* pushBuffer)
{
    EmuRecordedPushBuffer* recording = EmuFindRecordedPushBuffer(pushBuffer);
    if(recording != NULL)
    {
        EmuReleaseRecordedPushBufferState(*recording);
        recording->draws.clear();
        recording->byteCount = 0;
        return recording;
    }

    try
    {
        g_EmuRecordedPushBuffers.push_back({ pushBuffer });
        return &g_EmuRecordedPushBuffers.back();
    }
    catch(...)
    {
        return NULL;
    }
}

static UINT EmuRecordedDrawVertexCount(XTL::D3DPRIMITIVETYPE primitiveType, UINT primitiveCount)
{
    switch(primitiveType)
    {
        case XTL::D3DPT_POINTLIST: return primitiveCount;
        case XTL::D3DPT_LINELIST: return primitiveCount * 2;
        case XTL::D3DPT_LINESTRIP: return primitiveCount + 1;
        case XTL::D3DPT_TRIANGLELIST: return primitiveCount * 3;
        case XTL::D3DPT_TRIANGLESTRIP:
        case XTL::D3DPT_TRIANGLEFAN: return primitiveCount + 2;
        default: return 0;
    }
}

// Copy exactly the requested bytes while validating access. VirtualQuery
// can walk the entire remaining allocation even for a 12-byte header.
// Never reinterpret an unreadable pointer as a physical address here.
static bool EmuD3DReadGuest(const void* source, void* destination, SIZE_T bytes, EmuReadKind kind)
{
    EmuDrawTimer timer(kind, bytes);
    SIZE_T copied = 0;
    return source && bytes &&
           ReadProcessMemory(GetCurrentProcess(), source, destination, bytes, &copied) &&
           copied == bytes;
}

static cxbx::d3d::RecordedTextureDescriptor EmuCaptureRecordedTextureDescriptor(
    XTL::X_D3DResource* resource)
{
    XTL::X_D3DPixelContainer texture{};
    if(resource == nullptr ||
       (reinterpret_cast<std::uintptr_t>(resource) & 0x80000000u) != 0 ||
       !EmuD3DReadGuest(resource, &texture, sizeof(texture), EmuReadKind::Descriptor))
    {
        return {};
    }

    if((texture.Common & static_cast<DWORD>(X_D3DCOMMON_TYPE_MASK)) != X_D3DCOMMON_TYPE_TEXTURE)
    {
        return {};
    }

    return cxbx::d3d::CaptureRecordedTextureDescriptor(
        texture.Common, texture.Data, texture.Format, texture.Size);
}

static void EmuAppendRecordedDraw(EmuRecordedPushBuffer& recording,
                                  XTL::D3DPRIMITIVETYPE primitiveType, UINT primitiveCount,
                                  const void* vertices, UINT stride)
{
    if(vertices == NULL || stride == 0 || recording.draws.size() >= EMU_RECORDED_DRAW_LIMIT)
    {
        return;
    }

    const UINT vertexCount = EmuRecordedDrawVertexCount(primitiveType, primitiveCount);
    if(vertexCount == 0 ||
       vertexCount > (std::numeric_limits<std::size_t>::max)() / stride)
    {
        return;
    }
    const std::size_t byteCount = static_cast<std::size_t>(vertexCount) * stride;
    if(byteCount > EMU_RECORDED_BYTE_LIMIT - recording.byteCount)
    {
        return;
    }

    EmuRecordedPushBufferDraw draw;
    draw.primitiveType = primitiveType;
    draw.primitiveCount = primitiveCount;
    draw.stride = stride;
    draw.stateBlock = EmuCaptureD3DStateBlock();
    draw.guestTextures = g_EmuBoundGuestTextures;
    draw.guestTextureDescriptors = g_EmuBoundGuestTextureDescriptors;

    try
    {
        const BYTE* vertexBytes = static_cast<const BYTE*>(vertices);
        draw.vertices.assign(vertexBytes, vertexBytes + byteCount);
        recording.draws.push_back(std::move(draw));
        recording.byteCount += byteCount;
    }
    catch(...)
    {
        if(draw.stateBlock != 0)
        {
            EmuDeleteD3DStateBlock(draw.stateBlock);
        }
    }
}

// Byte offset of EmuVshCpuVertex::fogValue (declared below the recorded-draw
// replay that consumes it); pinned to the layout by the static_assert at the
// definition.
constexpr unsigned int kEmuVshCpuVertexSpecularOffset = 24;
constexpr unsigned int kEmuVshCpuVertexFogOffset = 140;

static void EmuRecordPushBufferDraw(XTL::D3DPRIMITIVETYPE primitiveType, UINT primitiveCount,
                                    const void* vertices, UINT stride)
{
    if(g_pRecordingPushBuffer == NULL)
    {
        return;
    }
    EmuRecordedPushBuffer* recording = EmuFindRecordedPushBuffer(g_pRecordingPushBuffer);
    if(recording != NULL)
    {
        EmuAppendRecordedDraw(*recording, primitiveType, primitiveCount, vertices, stride);
    }
}

// A draw reached a path that needs the Vulkan renderer while none is
// available (the presenter never came up, or the device was lost). Nothing
// can be drawn then; say so once and let the guest carry on, as it would
// after a draw the hardware accepted.
static void EmuD3DReportNoRenderer(const char* what)
{
    static LONG s_Reported = 0;
    if(InterlockedIncrement(&s_Reported) == 1)
    {
        EmuWarning("%s skipped: the Vulkan renderer is not available", what);
    }
}

static DWORD g_D3DDebugFrame = 0;
static DWORD g_D3DDebugDrawIndex = 0;

static bool EmuD3DDrawTraceEnabled()
{
    static const bool enabled = EmuD3DEnvironmentEnabled("CXBX_D3D_DRAW_TRACE");
    return enabled;
}

// Limit output to the first five refusals and every 1024th after that.
// Include the running total so that skipped records remain countable.
static void EmuD3DReportRefusedDraw(const char* api, const char* reason,
                                    DWORD fvf, DWORD primitiveType,
                                    DWORD count)
{
    static volatile LONG s_Refused = 0;
    const LONG total = InterlockedIncrement(&s_Refused);
    if(total <= 5 || total % 1024 == 0)
    {
        if(EmuD3DDrawTraceEnabled() && g_D3DDebugDrawIndex != 0)
            printf("DRAWFAIL| frame=%lu draw=%lu api=%s reason=%s\n",
                   g_D3DDebugFrame, g_D3DDebugDrawIndex - 1, api, reason);
        EmuWarning("%s %s (fvf=0x%.08lX prim=%lu count=%lu; %ld refused so far)",
                   api, reason, fvf,
                   static_cast<unsigned long>(primitiveType),
                   static_cast<unsigned long>(count), total);
    }
}

static bool EmuReplayRecordedDraws(const EmuRecordedPushBuffer& recording)
{
    if(recording.draws.empty())
    {
        return true;
    }

    // The replay draws into the Vulkan target; state blocks resolve through
    // the backend mirror. The recorded vertices carry the CPU-fallback
    // layout (EmuVshCpuVertex: diffuse at 20, texcoords at 28, four sets).
    if(cxbx::d3d8::HostBackendRenders())
    {
        for(const EmuRecordedPushBufferDraw& draw : recording.draws)
        {
            if(draw.stateBlock != 0)
            {
                cxbx::d3d8::HostBackendStateBlockApply(draw.stateBlock);
            }
            cxbx::d3d8::HostBackendDrawUP(draw.primitiveType,
                                          draw.primitiveCount,
                                          draw.vertices.data(), draw.stride,
                                          20, 28, 4,
                                          kEmuVshCpuVertexFogOffset, kEmuVshCpuVertexSpecularOffset);
        }
        return true;
    }

    EmuD3DReportNoRenderer("RunPushBuffer recorded draws");
    return true;
}

static bool EmuReplayRecordedPushBuffer(XTL::X_D3DPushBuffer* pushBuffer)
{
    EmuRecordedPushBuffer* recording = EmuFindRecordedPushBuffer(pushBuffer);
    return recording == NULL || EmuReplayRecordedDraws(*recording);
}

// ******************************************************************
// * EmuD3DTiles (8 Tiles Max)
// ******************************************************************
XTL::X_D3DTILE XTL::EmuD3DTileCache[0x08] = { 0 };

// ******************************************************************
// * EmuD3DDeferredRenderState
// ******************************************************************
DWORD* XTL::EmuD3DDeferredRenderState;
DWORD* XTL::EmuD3DGuestCullMode;

// ******************************************************************
// * EmuD3DDeferredTextureState
// ******************************************************************
DWORD* XTL::EmuD3DDeferredTextureState;

// ******************************************************************
// * EmuD3D8CreateDeviceProxyData
// ******************************************************************
struct EmuD3D8CreateDeviceProxyData
{
    XTL::X_D3DPRESENT_PARAMETERS* pPresentationParameters;
    XTL::IDirect3DDevice8** ppReturnedDeviceInterface;
    volatile bool bReady;
    volatile HRESULT hRet;
} g_EmuD3D8CreateDeviceProxyData = { 0 };

// ******************************************************************
// * func: XTL::EmuD3DInit
// ******************************************************************
VOID XTL::EmuD3DInit(Xbe::Header* XbeHeader, uint32 XbeHeaderSize)
{
    cxbx::platform::GetSharedVideoConfig(g_XBVideo);

    // ******************************************************************
    // * store XbeHeader and XbeHeaderSize for further use
    // ******************************************************************
    g_XbeHeader = XbeHeader;
    g_XbeHeaderSize = XbeHeaderSize;

    // ******************************************************************
    // * create a thread dedicated to timing
    // ******************************************************************
    {
        DWORD dwThreadId;

        CreateThread(NULL, NULL, EmuUpdateTickCount, NULL, NULL, &dwThreadId);
    }

    // ******************************************************************
    // * create a thread dedicated to creating devices
    // ******************************************************************
    {
        DWORD dwThreadId;

        CreateThread(NULL, NULL, EmuCreateDeviceProxy, NULL, NULL, &dwThreadId);
    }

    // ******************************************************************
    // * spark up a new thread to handle window message processing
    // ******************************************************************
    {
        DWORD dwThreadId;

        g_bRenderWindowActive.store(false, std::memory_order_relaxed);

        CreateThread(NULL, NULL, EmuRenderWindow, NULL, NULL, &dwThreadId);

        while(!g_bRenderWindowActive.load(std::memory_order_acquire))
        {
            Sleep(10);
        }

        Sleep(50);
    }

    // ******************************************************************
    // * retrieve caps
    // ******************************************************************
    {
        using namespace XTL;

        // No host Direct3D8 runtime is involved: the caps are the constants
        // the native device reports.
        const cxbx::d3d8::native::DeviceCaps reported =
            cxbx::d3d8::native::ReportedCaps();
        ZeroMemory(&g_D3DCaps, sizeof(g_D3DCaps));
        g_D3DCaps.DeviceType = static_cast<D3DDEVTYPE>(reported.deviceType);
        g_D3DCaps.PresentationIntervals = reported.presentationIntervals;
        g_D3DCaps.DevCaps = reported.devCaps;
        g_D3DCaps.MaxPointSize = reported.maxPointSize;
    }

    // ******************************************************************
    // * create DirectDraw7
    // ******************************************************************
    {
        using namespace XTL;

        HRESULT hRet = DirectDrawCreateEx(NULL, (void**)&g_pDD7, IID_IDirectDraw7, NULL);

        if(FAILED(hRet))
            EmuCleanup("Could not initialize DirectDraw7");

        hRet = g_pDD7->SetCooperativeLevel(0, DDSCL_NORMAL);

        if(FAILED(hRet))
            EmuCleanup("Could not set cooperative level");
    }

    // ******************************************************************
    // * create default device
    // ******************************************************************
    {
        XTL::X_D3DPRESENT_PARAMETERS PresParam;

        ZeroMemory(&PresParam, sizeof(PresParam));

        PresParam.BackBufferWidth = 640;
        PresParam.BackBufferHeight = 480;
        PresParam.BackBufferFormat = 6; /* X_D3DFMT_A8R8G8B8 */
        PresParam.BackBufferCount = 1;
        PresParam.EnableAutoDepthStencil = TRUE;
        PresParam.AutoDepthStencilFormat = 0x2A; /* X_D3DFMT_D24S8 */
        PresParam.SwapEffect = XTL::D3DSWAPEFFECT_DISCARD;

        EmuSwapFS(); // XBox FS
        XTL::EmuIDirect3D8_CreateDevice(0, XTL::D3DDEVTYPE_HAL, 0, 0x00000040, &PresParam, &g_pD3DDevice8);
        EmuSwapFS(); // Win2k/XP FS
    }
}

// ******************************************************************
// * func: XTL::EmuD3DCleanup
// ******************************************************************
VOID XTL::EmuD3DCleanup()
{
    EmuSetVBlankCallback(nullptr);
    // Release the Vulkan presenter (swapchain, device, instance) before the
    // render window and host input wind down.
    cxbx::d3d8::HostBackendShutdown();

    cxbx::platform::ShutdownHostInput();

    return;
}

// ******************************************************************
// * func: EmuRenderWindow
// ******************************************************************
static DWORD WINAPI EmuRenderWindow(LPVOID)
{
    // ******************************************************************
    // * register window class
    // ******************************************************************
    {
#ifdef _DEBUG
        HMODULE hCxbxDll = GetModuleHandle("cxbxkrnl.dll");
#else
        HMODULE hCxbxDll = GetModuleHandle("cxbx.dll");
#endif

        LOGBRUSH logBrush = { BS_SOLID, RGB(0, 0, 0) };

        g_hBgBrush = CreateBrushIndirect(&logBrush);

        WNDCLASSEX wc = {
            sizeof(WNDCLASSEX),
            CS_CLASSDC,
            EmuMsgProc,
            0, 0, GetModuleHandle(NULL),
            LoadIcon(hCxbxDll, MAKEINTRESOURCE(IDI_CXBX)),
            LoadCursor(NULL, IDC_ARROW),
            (HBRUSH)(g_hBgBrush), NULL,
            "CxbxRender",
            NULL
        };

        RegisterClassEx(&wc);
    }

    // ******************************************************************
    // * create the window
    // ******************************************************************
    {
        char AsciiTitle[50];

        // ******************************************************************
        // * retrieve xbe title (if possible)
        // ******************************************************************
        {
            char tAsciiTitle[40] = "Unknown";

            uint32 CertAddr = g_XbeHeader->dwCertificateAddr - g_XbeHeader->dwBaseAddr;

            if(CertAddr + 0x0C + 40 < g_XbeHeaderSize)
            {
                Xbe::Certificate* XbeCert = (Xbe::Certificate*)((uint32)g_XbeHeader + CertAddr);

                setlocale(LC_ALL, "English");

                wcstombs(tAsciiTitle, XbeCert->wszTitleName, 40);
            }

            sprintf(AsciiTitle, "cxbx : Emulating %s", tAsciiTitle);
        }

        // ******************************************************************
        // * Create Window
        // ******************************************************************
        {
            DWORD dwStyle = WS_OVERLAPPEDWINDOW;

            // Match the Vulkan surface to physical client pixels, including
            // on a scaled desktop. Guest backbuffer dimensions stay unchanged.
            SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
            const UINT dpi = GetDpiForSystem();
            int x = 100, y = 100, nWidth = 640, nHeight = 480;
            sscanf(g_XBVideo.GetVideoResolution(), "%d x %d", &nWidth, &nHeight);
            RECT client = { 0, 0, MulDiv(nWidth, static_cast<int>(dpi), 96),
                             MulDiv(nHeight, static_cast<int>(dpi), 96) };
            if(AdjustWindowRectExForDpi(&client, dwStyle, FALSE, 0, dpi))
            {
                nWidth = client.right - client.left;
                nHeight = client.bottom - client.top;
            }

            if(EmuHostFullscreen())
            {
                x = y = nWidth = nHeight = 0;
                dwStyle = WS_POPUP;
            }

            XTL::g_hEmuWindow = CreateWindow(
                "CxbxRender", AsciiTitle,
                dwStyle, x, y, nWidth, nHeight,
                GetDesktopWindow(), NULL, GetModuleHandle(NULL), NULL);
        }
    }

    ShowWindow(XTL::g_hEmuWindow, SW_SHOWDEFAULT);
    UpdateWindow(XTL::g_hEmuWindow);

    // Bring up the Vulkan presenter on the render window; rendering starts
    // once the guest creates its device.
    cxbx::d3d8::HostBackendInitialize(XTL::g_hEmuWindow);

    // ******************************************************************
    // * initialize direct input
    // ******************************************************************
    if(!cxbx::platform::InitializeHostInput())
        EmuCleanup("Could not initialize DirectInput!");

    printf("EmuD3D8 (0x%X): Message-Pump thread is running.\n", GetCurrentThreadId());

    // ******************************************************************
    // * message processing loop
    // ******************************************************************
    {
        MSG msg;

        ZeroMemory(&msg, sizeof(msg));
        g_bRenderWindowActive.store(true, std::memory_order_release);

        DWORD NextResolvedBlit = 0;
        while(msg.message != WM_QUIT)
        {
            // Only raw GPU scanouts publish immediate frame notifications.
            // Preserve the polling cadence for software and HLE titles.
            const bool Gpu = cxbx::runtime::Current().gpu;
            const DWORD Now = GetTickCount();
            if(Gpu || static_cast<LONG>(Now - NextResolvedBlit) >= 0)
            {
                EmuNv2aBlitResolvedFrame();
                NextResolvedBlit = Now + 16;
            }
            if(PeekMessage(&msg, NULL, 0U, 0U, PM_REMOVE))
            {
                TranslateMessage(&msg);
                DispatchMessage(&msg);
            }
            else if(Gpu)
            {
                // Raw scanout posts WM_NULL after publishing a new snapshot.
                // Keep a timeout for missed notifications during startup.
                MsgWaitForMultipleObjectsEx(0, nullptr, 16, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            }
            else
            {
                Sleep(10);
            }
        }

        g_bRenderWindowActive.store(false, std::memory_order_release);

        EmuCleanup(NULL);
    }

    return 0;
}

// ******************************************************************
// * func: EmuMsgProc
// ******************************************************************
static LRESULT WINAPI EmuMsgProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    static DWORD dwRestoreSleepRate = EmuAutoSleepRate;

    switch(msg)
    {
        case WM_DESTROY:
            DeleteObject(g_hBgBrush);
            PostQuitMessage(0);
            return 0;

        case WM_INPUT_DEVICE_CHANGE:
            cxbx::platform::NotifyHostInputDeviceChange();
            return 0;

        case WM_KEYUP:
        case WM_KEYDOWN:
            if(wParam == VK_ESCAPE && msg == WM_KEYDOWN)
            {
                PostMessage(hWnd, WM_CLOSE, 0, 0);
            }
            else
            {
                cxbx::platform::UpdateKeyboardPad(static_cast<unsigned int>(wParam), msg == WM_KEYDOWN);
            }
            break;

        case WM_SETFOCUS:
            EmuAutoSleepRate = dwRestoreSleepRate;
            break;

        case WM_KILLFOCUS:
            cxbx::platform::ReleaseKeyboardPad();
            dwRestoreSleepRate = EmuAutoSleepRate;
            EmuAutoSleepRate = 0;
            break;

        case WM_CLOSE:
            DestroyWindow(hWnd);
            break;

        case WM_SETCURSOR:
            if(EmuHostFullscreen())
            {
                SetCursor(NULL);
                return 0;
            }
            return DefWindowProc(hWnd, msg, wParam, lParam);

        default:
            return DefWindowProc(hWnd, msg, wParam, lParam);
    }

    return 0;
}

// ******************************************************************
// * func: EmuUpdateTickCount
// ******************************************************************
static DWORD WINAPI EmuUpdateTickCount(LPVOID)
{
    printf("EmuD3D8 (0x%X): Timing thread is running.\n", GetCurrentThreadId());

    timeBeginPeriod(1);

    while(true)
    {
        xboxkrnl::KeTickCount = timeGetTime();
        Sleep(1);
    }

    timeEndPeriod(1);
}

// ******************************************************************
// * func: EmuNativeDeviceLog
// ******************************************************************
// Log hook of the native device. Its messages are literals, so each one is
// reported once however often the device reaches it.
static void EmuNativeDeviceLog(const char* message)
{
    static std::atomic<const char*> s_Reported[32] = {};
    static std::atomic<unsigned int> s_NextSlot(0);

    for(const std::atomic<const char*>& slot : s_Reported)
    {
        if(slot.load(std::memory_order_relaxed) == message)
        {
            return;
        }
    }
    s_Reported[s_NextSlot.fetch_add(1, std::memory_order_relaxed) % 32].store(
        message, std::memory_order_relaxed);
    EmuWarning("Native D3D8 device: %s", message);
}

// ******************************************************************
// * func: EmuNativeReadTarget
// ******************************************************************
// Read hook of the native device: a keyed render target through the seam.
// The main target is addressed by a null key, which the keyed read refuses,
// and is only readable as a whole: its size must be the one asked for.
static bool EmuNativeReadTarget(void* key, void* dst, unsigned int pitch,
                                unsigned int width, unsigned int height)
{
    if(key == nullptr)
    {
        unsigned int targetWidth = 0;
        unsigned int targetHeight = 0;
        if(!cxbx::d3d8::HostBackendTargetSize(&targetWidth, &targetHeight) ||
           targetWidth != width || targetHeight != height)
        {
            return false;
        }
        return cxbx::d3d8::HostBackendReadMainTarget(dst, pitch);
    }
    return cxbx::d3d8::HostBackendReadTargetPixels(key, dst, pitch, width, height);
}

// ******************************************************************
// * func: EmuCreateNativeDevice
// ******************************************************************
// Native-Vulkan migration slice C: the Vulkan backend's device, in place of
// IDirect3D8::CreateDevice. The backend holds the render targets' content;
// the device reaches it through the hooks. Runs on the proxy thread.
static HRESULT EmuCreateNativeDevice(const XTL::X_D3DPRESENT_PARAMETERS* presentationParameters,
                                     XTL::IDirect3DDevice8** returnedDeviceInterface)
{
    cxbx::d3d8::native::BackendHooks hooks = {};
    hooks.readTarget = EmuNativeReadTarget;
    hooks.writeTarget = cxbx::d3d8::HostBackendWriteTargetPixels;
    hooks.clear = cxbx::d3d8::HostBackendClear;
    hooks.log = EmuNativeDeviceLog;

    long result = E_FAIL;
    g_pNativeDevice = cxbx::d3d8::native::CreateInitializedDevice(
        hooks, presentationParameters->BackBufferWidth,
        presentationParameters->BackBufferHeight, presentationParameters->BackBufferFormat,
        presentationParameters->EnableAutoDepthStencil
            ? presentationParameters->AutoDepthStencilFormat
            : 0,
        &result);
    *returnedDeviceInterface = static_cast<XTL::IDirect3DDevice8*>(
        cxbx::d3d8::native::DeviceInterface(g_pNativeDevice));
    return static_cast<HRESULT>(result);
}

// ******************************************************************
// * func: EmuCreateDeviceProxy
// ******************************************************************
static DWORD WINAPI EmuCreateDeviceProxy(LPVOID)
{
    printf("EmuD3D8 (0x%X): CreateDevice proxy thread is running.\n", GetCurrentThreadId());

    while(true)
    {
        // if we have been signalled, create the device with cached parameters
        if(g_EmuD3D8CreateDeviceProxyData.bReady)
        {
            printf("EmuD3D8 (0x%X): CreateDevice proxy thread recieved request.\n", GetCurrentThreadId());

            XTL::X_D3DPRESENT_PARAMETERS* pPresentationParameters =
                g_EmuD3D8CreateDeviceProxyData.pPresentationParameters;

            // The native device is owned, not reference-counted: its
            // Release() never reaches zero. Destroying it detaches the
            // resources that outlive it.
            if(g_pNativeDevice != NULL)
            {
                printf("EmuD3D8 (0x%X): CreateDevice proxy thread releasing old Device.\n", GetCurrentThreadId());

                cxbx::d3d8::native::DestroyDevice(g_pNativeDevice);
                g_pNativeDevice = NULL;
                g_pD3DDevice8 = 0;
            }

            // ******************************************************************
            // * verify no ugly circumstances
            // ******************************************************************
            if(pPresentationParameters->BufferSurfaces[0] != NULL || pPresentationParameters->DepthStencilSurface != NULL)
                EmuWarning("DepthStencilSurface != NULL and/or BufferSurfaces[0] != NULL");

            // ******************************************************************
            // * make adjustments to the parameters: the device takes the
            // * request as the Xbox made it, with the backbuffer sized from
            // * the configured video resolution
            // ******************************************************************
            {
                pPresentationParameters->Windowed = !EmuHostFullscreen();

                sscanf(g_XBVideo.GetVideoResolution(), "%d x %d", &pPresentationParameters->BackBufferWidth, &pPresentationParameters->BackBufferHeight);

                pPresentationParameters->BackBufferFormat = XTL::EmuXB2PC_D3DFormat(pPresentationParameters->BackBufferFormat);
                pPresentationParameters->AutoDepthStencilFormat = XTL::EmuXB2PC_D3DFormat(pPresentationParameters->AutoDepthStencilFormat);

                // TODO: Support Xbox extensions if possible
                if(pPresentationParameters->MultiSampleType != 0)
                {
                    EmuWarning("MultiSampleType 0x%.08X is not supported!", pPresentationParameters->MultiSampleType);

                    pPresentationParameters->MultiSampleType = XTL::D3DMULTISAMPLE_NONE;

                    // TODO: Check card for multisampling abilities
                    //            if(pPresentationParameters->MultiSampleType == 0x00001121)
                    //                pPresentationParameters->MultiSampleType = D3DMULTISAMPLE_2_SAMPLES;
                    //            else
                    //                EmuCleanup("Unknown MultiSampleType (0x%.08X)", pPresentationParameters->MultiSampleType);
                }
            }

            // ******************************************************************
            // * create the device
            // ******************************************************************
            const HRESULT hRet = EmuCreateNativeDevice(
                pPresentationParameters,
                g_EmuD3D8CreateDeviceProxyData.ppReturnedDeviceInterface);
            g_EmuD3D8CreateDeviceProxyData.hRet = hRet;

            // ******************************************************************
            // * report error
            // ******************************************************************
            if(FAILED(hRet))
            {
                printf("EmuD3D8 (0x%X): CreateDevice params: %ux%u fmt=%u count=%u swap=%u windowed=%u "
                       "zenable=%u zfmt=%u flags=0x%X msaa=0x%X\n",
                       GetCurrentThreadId(), pPresentationParameters->BackBufferWidth, pPresentationParameters->BackBufferHeight,
                       (UINT)pPresentationParameters->BackBufferFormat, pPresentationParameters->BackBufferCount, (UINT)pPresentationParameters->SwapEffect,
                       pPresentationParameters->Windowed, pPresentationParameters->EnableAutoDepthStencil, (UINT)pPresentationParameters->AutoDepthStencilFormat,
                       pPresentationParameters->Flags, (UINT)pPresentationParameters->MultiSampleType);
                fflush(stdout);

                if(hRet == D3DERR_INVALIDCALL)
                    EmuCleanup("IDirect3D8::CreateDevice failed (Invalid Call)");
                else if(hRet == D3DERR_NOTAVAILABLE)
                    EmuCleanup("IDirect3D8::CreateDevice failed (Not Available)");
                else if(hRet == D3DERR_OUTOFVIDEOMEMORY)
                    EmuCleanup("IDirect3D8::CreateDevice failed (Out of Video Memory)");

                EmuCleanup("IDirect3D8::CreateDevice failed (Unknown 0x%.08X)", hRet);
            }

            // ******************************************************************
            // * it is necessary to store this pointer globally for emulation
            // ******************************************************************
            g_pD3DDevice8 = *g_EmuD3D8CreateDeviceProxyData.ppReturnedDeviceInterface;

            // Native-Vulkan migration P2: size the backend render target to
            // the emulated device's backbuffer.
            cxbx::d3d8::HostBackendSetTargetSize(
                pPresentationParameters->BackBufferWidth,
                pPresentationParameters->BackBufferHeight);

            // The backbuffer is the backend's main target: the device serves
            // the backbuffer's copies and clears through it.
            {
                XTL::IDirect3DSurface8* pBackBuffer = NULL;
                if(SUCCEEDED(g_pD3DDevice8->GetBackBuffer(
                       0, XTL::D3DBACKBUFFER_TYPE_MONO, &pBackBuffer)) &&
                   pBackBuffer != NULL)
                {
                    cxbx::d3d8::native::SetSurfaceBackendTarget(pBackBuffer, NULL);
                    pBackBuffer->Release();
                }
            }

            // Xbox D3D starts fixed-function lighting disabled, unlike host
            // Direct3D 8. Titles may rely on this default before their first
            // render-state write.
            g_pD3DDevice8->SetRenderState(XTL::D3DRS_LIGHTING, FALSE);

            // YUY2 texture sampling support does not imply that the separate
            // DirectDraw hardware-overlay path is available or can target
            // this window. Keep XMV presentation on the deterministic
            // software conversion path.
            g_bSupportsYUY2 = FALSE;

            // ******************************************************************
            // * Update Caches
            // ******************************************************************
            {
                g_ShaderVersions.fill(0);
                g_pCachedRenderTarget = new XTL::X_D3DSurface();
                EmuRememberOwnedGuestResource(g_pCachedRenderTarget);
                g_pD3DDevice8->GetRenderTarget(&g_pCachedRenderTarget->EmuSurface8);
                // The native device owns its main surface even while an
                // offscreen target is bound. Both queries share one wrapper.
                g_pBackBufferSurface = g_pCachedRenderTarget;
                g_pBackBufferSurface->Common = DWORD{ X_D3DCOMMON_TYPE_SURFACE } | 1u;
                // The guest lock word aliases the host interface throughout this ABI.
                // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
                EmuRememberHostResource(g_pBackBufferSurface->EmuSurface8);
                if(EmuEnsureBackbufferShadow())
                    g_pBackBufferSurface->Data = reinterpret_cast<DWORD>(g_EmuVulkanShadow);

                // A missing depth buffer must stay null. Returning a blank
                // wrapper causes a later restore to register a phantom surface.
                XTL::IDirect3DSurface8* depth = nullptr;
                g_pCachedZStencilSurface = nullptr;
                if(SUCCEEDED(g_pD3DDevice8->GetDepthStencilSurface(&depth)) && depth != nullptr)
                {
                    g_pCachedZStencilSurface = new XTL::X_D3DSurface();
                    // The guest resource ABI aliases the lock word with the host interface.
                    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
                    g_pCachedZStencilSurface->EmuSurface8 = depth;
                    EmuRememberOwnedGuestResource(g_pCachedZStencilSurface);
                }
            }

            // ******************************************************************
            // * Begin Scene
            // ******************************************************************
            g_pD3DDevice8->BeginScene();

            // ******************************************************************
            // * Initially, show a black screen
            // ******************************************************************
            g_pD3DDevice8->Clear(0, 0, D3DCLEAR_TARGET, 0, 0, 0);
            EmuPresentHostDevice(nullptr, nullptr, nullptr, nullptr);

            // signal completion
            g_EmuD3D8CreateDeviceProxyData.bReady = false;
        }

        Sleep(1);
    }
}

// ******************************************************************
// * func: EmuCheckAllocationSize
// ******************************************************************
static DWORD EmuCheckAllocationSize(PVOID pBase)
{
    MEMORY_BASIC_INFORMATION MemoryBasicInfo;

    DWORD dwRet = VirtualQuery(pBase, &MemoryBasicInfo, sizeof(MemoryBasicInfo));

    if(dwRet == 0)
        return 0;

    if(MemoryBasicInfo.State != MEM_COMMIT)
        return 0;

    return MemoryBasicInfo.RegionSize - ((DWORD)pBase - (DWORD)MemoryBasicInfo.BaseAddress);
}

static bool EmuD3DIsReadableRange(const void* base, DWORD bytes)
{
    EmuDrawTimer timer(EmuReadKind::Range, bytes);
    if(base == NULL || bytes == 0)
    {
        return false;
    }

    const uintptr_t begin = reinterpret_cast<uintptr_t>(base);
    const uintptr_t end = begin + bytes;
    if(end < begin)
    {
        return false;
    }

    uintptr_t current = begin;
    while(current < end)
    {
        MEMORY_BASIC_INFORMATION memory = {};
        if(VirtualQuery(reinterpret_cast<const void*>(current),
                        &memory,
                        sizeof(memory)) != sizeof(memory) ||
           memory.State != MEM_COMMIT ||
           (memory.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0)
        {
            return false;
        }

        const uintptr_t regionEnd =
            reinterpret_cast<uintptr_t>(memory.BaseAddress) + memory.RegionSize;
        if(regionEnd <= current)
        {
            return false;
        }
        current = regionEnd;
    }

    return true;
}

extern "C" ULONG EmuContiguousBlockBase(ULONG HostAddress, ULONG* BlockSize);
extern "C" ULONG EmuContiguousHostFromPhysical(ULONG PhysicalAddress);
extern "C" ULONG EmuSystemHostFromPhysical(ULONG PhysicalAddress, ULONG Size);

static bool EmuD3DCopyReadableRange(const void* source, DWORD bytes,
                                    std::vector<BYTE>& copy)
{
    if(source == nullptr || bytes == 0)
    {
        return false;
    }

    try
    {
        copy.resize(bytes);
    }
    catch(...)
    {
        return false;
    }

    SIZE_T bytesRead = 0;
    if(ReadProcessMemory(GetCurrentProcess(), source, copy.data(), bytes, &bytesRead) &&
       bytesRead == bytes)
    {
        return true;
    }

    // Xbox resources may carry an identity-map alias or another pointer-shaped
    // value whose low 26 bits are the physical RAM address.  Reverse-map that
    // address through the contiguous-allocation tracker before treating a texture
    // as missing.  The tracker returns zero unless the complete address belongs
    // to a live guest allocation, so arbitrary unreadable host pointers fail closed.
    const ULONG physicalAddress = cxbx::d3d::XboxPhysicalAddress(
        reinterpret_cast<std::uintptr_t>(source));
    ULONG hostAddress = EmuContiguousHostFromPhysical(physicalAddress);
    if(hostAddress == 0)
    {
        hostAddress = EmuSystemHostFromPhysical(physicalAddress, bytes);
    }
    bytesRead = 0;
    if(hostAddress == 0 ||
       !ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(hostAddress),
                          copy.data(), bytes, &bytesRead) ||
       bytesRead != bytes)
    {
        copy.clear();
        return false;
    }
    return true;
}

// ******************************************************************
// * func: EmuVerifyResourceIsRegistered
// ******************************************************************
// Host-side D3D objects we created (device creates and Register). A non-zero
// Lock that is NOT one of these belongs to a NATIVE-created Xbox resource
// whose Lock field holds a guest lock cookie -- treating it as a host
// interface hands garbage to the host device (silently no-ops under the SEH
// guards) and the resource renders black.
static std::vector<void*> g_EmuKnownHostResources;
static std::vector<XTL::X_D3DResource*> g_EmuOwnedGuestResources;

static void EmuRememberHostResource(void* pHostResource)
{
    if(pHostResource == nullptr)
        return;
    for(void* known : g_EmuKnownHostResources)
        if(known == pHostResource)
            return;
    g_EmuKnownHostResources.push_back(pHostResource);
}

static bool EmuIsKnownHostResource(void* pHostResource)
{
    for(void* known : g_EmuKnownHostResources)
        if(known == pHostResource)
            return true;
    return false;
}

static void EmuForgetHostResource(void* pHostResource)
{
    for(auto resource = g_EmuKnownHostResources.begin();
        resource != g_EmuKnownHostResources.end(); ++resource)
    {
        if(*resource == pHostResource)
        {
            g_EmuKnownHostResources.erase(resource);
            return;
        }
    }
}

static void EmuRememberOwnedGuestResource(XTL::X_D3DResource* pResource)
{
    if(pResource != NULL)
    {
        g_EmuOwnedGuestResources.push_back(pResource);
    }
}

static bool EmuForgetOwnedGuestResource(XTL::X_D3DResource* pResource)
{
    for(auto resource = g_EmuOwnedGuestResources.begin();
        resource != g_EmuOwnedGuestResources.end(); ++resource)
    {
        if(*resource == pResource)
        {
            g_EmuOwnedGuestResources.erase(resource);
            return true;
        }
    }

    return false;
}

static inline bool EmuVerifyResourceIsRegistered(XTL::X_D3DResource* pResource)
{
    bool bNeedsRegister = pResource->Lock == 0;

    // A texture-typed resource created by the NATIVE runtime (unmatched
    // CreateTexture2) carries a full Xbox header and a guest Lock value;
    // register it so a real host texture backs it.
    if(!bNeedsRegister &&
       (pResource->Common & X_D3DCOMMON_TYPE_MASK) == X_D3DCOMMON_TYPE_TEXTURE &&
       !EmuIsKnownHostResource((void*)pResource->Lock))
    {
        bNeedsRegister = true;
    }

    if(bNeedsRegister)
    {
        EmuSwapFS(); // XBox FS;
        XTL::EmuIDirect3DResource8_Register(pResource, 0 /*(PVOID)pResource->Data*/);
        EmuSwapFS(); // Win2k/XP FS
        EmuRememberHostResource((void*)pResource->Lock);
    }
    return bNeedsRegister;
}

// A stale guest header can carry arbitrary data in the Lock/host-pointer
// union. Only texture headers can be registered here. Some HLE-created
// textures have no guest header and already have a host backing object.
static bool EmuReadTextureBinding(XTL::X_D3DResource* resource,
                                  cxbx::d3d::RecordedTextureDescriptor& descriptor)
{
    descriptor = {};
    if(resource == nullptr || (reinterpret_cast<std::uintptr_t>(resource) & 0x80000000u) != 0)
        return true;

    // Validate the header and snapshot the descriptor in one read per bind.
    // Registration can rewrite Data, so refresh after a new registration.
    XTL::X_D3DPixelContainer texture{};
    const bool complete = EmuD3DReadGuest(resource, &texture, sizeof(texture), EmuReadKind::Texture);
    auto& header = static_cast<XTL::X_D3DResource&>(texture);
    if(!complete && !EmuD3DReadGuest(resource, &header, sizeof(header), EmuReadKind::Texture))
        return false;
    const DWORD type = header.Common & static_cast<DWORD>(X_D3DCOMMON_TYPE_MASK);
    if(type == X_D3DCOMMON_TYPE_TEXTURE)
    {
        if(!complete)
            return false;
        descriptor = cxbx::d3d::CaptureRecordedTextureDescriptor(
            header.Common, header.Data, texture.Format, texture.Size);
        return true;
    }

    // Only host-owned shells may have just the base header.
    return type == 0 && header.EmuResource8 != nullptr &&
           std::find(g_EmuOwnedGuestResources.begin(), g_EmuOwnedGuestResources.end(), resource) !=
               g_EmuOwnedGuestResources.end();
}

static EmuYuy2TextureInfo* EmuResolveYuy2Texture(
    XTL::X_D3DResource* pResource, cxbx::d3d::RecordedTextureDescriptor* descriptor = nullptr)
{
    EmuYuy2TextureInfo* pInfo = EmuFindYuy2Texture(pResource);
    if(pInfo == NULL && pResource != NULL &&
       (reinterpret_cast<uintptr_t>(pResource) & 0x80000000u) == 0)
    {
        if(EmuVerifyResourceIsRegistered(pResource) && descriptor)
            *descriptor = EmuCaptureRecordedTextureDescriptor(pResource);
        pInfo = EmuFindYuy2Texture(pResource);
    }

    return pInfo;
}

// ******************************************************************
// * func: EmuAdjustPower2
// ******************************************************************
static void EmuAdjustPower2(UINT* dwWidth, UINT* dwHeight)
{
    UINT NewWidth = 0, NewHeight = 0;

    int v;

    for(v = 0; v < 32; v++)
    {
        int mask = 1 << v;

        if(*dwWidth & mask)
            NewWidth = mask;

        if(*dwHeight & mask)
            NewHeight = mask;
    }

    if(*dwWidth != NewWidth)
    {
        NewWidth <<= 1;
        printf("*Warning* needed to resize width (%d->%d)\n", *dwWidth, NewWidth);
    }

    if(*dwHeight != NewHeight)
    {
        NewHeight <<= 1;
        printf("*Warning* needed to resize height (%d->%d)\n", *dwHeight, NewHeight);
    }

    *dwWidth = NewWidth;
    *dwHeight = NewHeight;
}

// ******************************************************************
// * func: EmuFindTiledSurfaceLock
// ******************************************************************
static EmuTiledSurfaceLock* EmuFindTiledSurfaceLock(XTL::X_D3DResource* pResource)
{
    for(unsigned v = 0; v < sizeof(g_TiledSurfaceLocks) / sizeof(g_TiledSurfaceLocks[0]); v++)
    {
        if(g_TiledSurfaceLocks[v].pResource == pResource)
            return &g_TiledSurfaceLocks[v];
    }

    return NULL;
}

// ******************************************************************
// * func: EmuFindFreeTiledSurfaceLock
// ******************************************************************
static EmuTiledSurfaceLock* EmuFindFreeTiledSurfaceLock()
{
    for(unsigned v = 0; v < sizeof(g_TiledSurfaceLocks) / sizeof(g_TiledSurfaceLocks[0]); v++)
    {
        if(g_TiledSurfaceLocks[v].pResource == NULL)
            return &g_TiledSurfaceLocks[v];
    }

    return &g_TiledSurfaceLocks[0];
}

// The depth a staged dword stands for in a host depth format: the low 24
// bits for D24S8 and its kin (D3DFMT_D24S8 75, D3DFMT_D24X8 74,
// D3DFMT_D24X4S4 79), the low 16 for D16 (80), the low 15 for D15S1 (73),
// and a float for the rest.
static float EmuStagedDepthValue(DWORD HostFormat, DWORD Value)
{
    DWORD depthBits;
    switch(HostFormat)
    {
        case 74:
        case 75:
        case 79:
            depthBits = 24;
            break;
        case 80:
            depthBits = 16;
            break;
        case 73:
            depthBits = 15;
            break;
        default:
        {
            float depth;
            memcpy(&depth, &Value, 4);
            return depth;
        }
    }
    const DWORD mask = (1u << depthBits) - 1u;
    return static_cast<float>(Value & mask) / static_cast<float>(mask);
}

// A bit outside the depth bits of a host depth format (the stencil or an
// unused bit); zero for the float formats, which have none.
static DWORD EmuStagedDepthMarkerBit(DWORD HostFormat)
{
    switch(HostFormat)
    {
        case 73:
            return 0x00008000u;
        case 74:
        case 75:
        case 79:
            return 0x01000000u;
        case 80:
            return 0x00010000u;
        default:
            return 0;
    }
}

// The staged dword at pixel (x, y).
static DWORD EmuStagedDepthAt(const EmuTiledSurfaceLock* pLock, DWORD x, DWORD y)
{
    DWORD word;
    memcpy(&word, pLock->pRawStaging + y * pLock->RawStagingPitch + x * 4, 4);
    return word;
}

// The untouched marker at pixel (x, y): a buffer the guest has not written
// still holds it. The depth bits are clear (it reads as depth 0) and the
// marker bit is set in a checkerboard: whatever value is written over a
// region of two or more pixels misses the marker at one of them, so a
// written buffer is told from the untouched one, which is never uniform.
static DWORD EmuStagedDepthMarker(const EmuTiledSurfaceLock* pLock, DWORD x, DWORD y)
{
    return ((x + y) & 1) ? EmuStagedDepthMarkerBit(pLock->RawStagingFormat) : 0;
}

// Scans the lock's region for what the guest wrote and records it in the
// lock: true when every written dword holds one value. Only written dwords
// count, so a fill of the surface at the size the title knows it is uniform
// whatever the emulator's padded copy measures.
static bool EmuScanStagedDepth(EmuTiledSurfaceLock* pLock)
{
    pLock->RawStagingWritten = false;
    pLock->RawStagingUniform = false;
    for(DWORD y = pLock->RawStagingY; y < pLock->RawStagingY + pLock->RawStagingHeight; ++y)
    {
        for(DWORD x = pLock->RawStagingX; x < pLock->RawStagingX + pLock->RawStagingWidth; ++x)
        {
            const DWORD word = EmuStagedDepthAt(pLock, x, y);
            if(word == EmuStagedDepthMarker(pLock, x, y))
                continue;
            if(!pLock->RawStagingWritten)
            {
                pLock->RawStagingWritten = true;
                pLock->RawStagingFirstX = x;
                pLock->RawStagingFirstY = y;
                pLock->RawStagingFirstValue = word;
                pLock->RawStagingUniform = true;
            }
            else if(word != pLock->RawStagingFirstValue)
            {
                pLock->RawStagingUniform = false;
            }
        }
    }
    return pLock->RawStagingUniform;
}

// True while nothing the last scan saw was written since: the first written
// dword it found still holds its value or, before any was, every sampled
// dword of the region still holds its untouched marker. The samples cover
// both halves of the checkerboard.
static bool EmuStagedDepthHolds(const EmuTiledSurfaceLock* pLock)
{
    if(pLock->RawStagingWidth == 0 || pLock->RawStagingHeight == 0)
        return true;
    if(pLock->RawStagingWritten)
    {
        return EmuStagedDepthAt(pLock, pLock->RawStagingFirstX, pLock->RawStagingFirstY) ==
               pLock->RawStagingFirstValue;
    }
    const DWORD x0 = pLock->RawStagingX, y0 = pLock->RawStagingY;
    const DWORD x1 = x0 + pLock->RawStagingWidth - 1, y1 = y0 + pLock->RawStagingHeight - 1;
    const DWORD xs[3] = { x0, x0 + 1 < x1 ? x0 + 1 : x1, x1 };
    const DWORD ys[3] = { y0, y0 + 1 < y1 ? y0 + 1 : y1, y1 };
    for(unsigned iy = 0; iy < 3; ++iy)
    {
        for(unsigned ix = 0; ix < 3; ++ix)
        {
            if(EmuStagedDepthAt(pLock, xs[ix], ys[iy]) != EmuStagedDepthMarker(pLock, xs[ix], ys[iy]))
                return false;
        }
    }
    return true;
}

// Depth-stencil host surfaces can be neither locked nor copied: a staged
// uniform value reaches the depth buffer as a clear of what the lock
// exposed, the rectangle or the whole target.
static void EmuMirrorStagedDepth(const EmuTiledSurfaceLock* pLock, DWORD Value)
{
    const float depth = EmuStagedDepthValue(pLock->RawStagingFormat, Value);
    XTL::D3DRECT Rect = {};
    Rect.x1 = (LONG)pLock->RawStagingX;
    Rect.y1 = (LONG)pLock->RawStagingY;
    Rect.x2 = (LONG)(pLock->RawStagingX + pLock->RawStagingWidth);
    Rect.y2 = (LONG)(pLock->RawStagingY + pLock->RawStagingHeight);
    const bool whole = pLock->RawStagingWhole;
    __try
    {
        g_pD3DDevice8->Clear(whole ? 0 : 1, whole ? NULL : &Rect,
                             D3DCLEAR_ZBUFFER, 0, depth, 0);
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

// Bring the depth buffer in line with the lock: a uniform value is mirrored
// once, when it first appears; a buffer the guest has not written or wrote
// unevenly changes nothing. The scan is skipped while nothing the last one
// saw was written since, so a draw before an unchanged lock costs a lookup.
static void EmuSyncStagedDepth(EmuTiledSurfaceLock* pLock)
{
    if(EmuStagedDepthHolds(pLock))
        return;
    if(EmuScanStagedDepth(pLock))
        EmuMirrorStagedDepth(pLock, pLock->RawStagingFirstValue);
}

// ******************************************************************
// * func: EmuCommitTiledSurfaceLock
// ******************************************************************
static void EmuCommitTiledSurfaceLock(EmuTiledSurfaceLock* pLock)
{
    if(pLock->pRawStaging != NULL)
    {
        // Depth-stencil host surfaces can be neither locked nor copied back.
        // A title that fills its depth surface from the CPU (an Xbox idiom:
        // clear the depth buffer through a tiled lock) has its uniform fill
        // mirrored into the host depth buffer with Clear. Other content is
        // dropped, and a read-only lock never changes the surface, so it
        // commits nothing at all.
        if(pLock->StagingWritable)
        {
            EmuSyncStagedDepth(pLock);
            if(pLock->RawStagingWritten && !pLock->RawStagingUniform)
            {
                static int s_RawDepthDrops = 0;
                if(s_RawDepthDrops++ < 3)
                    printf("*Warning* staged depth commit drops what the guest wrote in "
                           "%ux%u: not one value\n",
                           (unsigned)pLock->RawStagingWidth, (unsigned)pLock->RawStagingHeight);
            }
        }
        free(pLock->pRawStaging);
        pLock->pRawStaging = NULL;
        pLock->RawStagingSize = 0;
        pLock->RawStagingWritten = false;
        return;
    }

    if(pLock->pStagingSurface8 != NULL)
    {
        // Staged lock: the host surface was never directly locked. Hand the
        // edited image back with CopyRects (read-only locks skip the copy).
        pLock->pStagingSurface8->UnlockRect();
        if(pLock->StagingWritable)
        {
            __try
            {
                const HRESULT CopyResult = g_pD3DDevice8->CopyRects(
                    pLock->pStagingSurface8, NULL, 0, pLock->pSurface8, NULL);
                if(FAILED(CopyResult))
                {
                    printf("*Warning* staged surface commit failed (0x%.08X)\n",
                           static_cast<uint32>(CopyResult));
                }
            }
            __except(EXCEPTION_EXECUTE_HANDLER)
            {
                EmuWarning("staged surface commit caught a host fault");
            }
        }
        pLock->pStagingSurface8->Release();
        pLock->pStagingSurface8 = NULL;
        pLock->StagingWritable = false;
        return;
    }

    // The guest UnlockRect is not HLE-patched in this tree. Commit the host
    // surface before presenting; otherwise D3D8 can display stale/partial data.
    pLock->pSurface8->UnlockRect();
}

// ******************************************************************
// * func: EmuFlushTiledSurfaceLock
// ******************************************************************
static void EmuFlushTiledSurfaceLock(XTL::X_D3DResource* pResource)
{
    EmuTiledSurfaceLock* pLock = EmuFindTiledSurfaceLock(pResource);
    if(pLock == NULL)
        return;

    EmuCommitTiledSurfaceLock(pLock);

    if(pLock->pSurface8 != NULL)
        pLock->pSurface8->Release();

    pLock->pResource = NULL;
    pLock->pSurface8 = NULL;
}

// ******************************************************************
// * func: EmuFlushTiledSurfaceLocks
// ******************************************************************
static void EmuFlushTiledSurfaceLocks()
{
    for(unsigned v = 0; v < sizeof(g_TiledSurfaceLocks) / sizeof(g_TiledSurfaceLocks[0]); v++)
    {
        if(g_TiledSurfaceLocks[v].pResource != NULL)
            EmuFlushTiledSurfaceLock(g_TiledSurfaceLocks[v].pResource);
    }
}

// ******************************************************************
// * func: EmuApplyStagedDepthLocks
// ******************************************************************
// A staged depth edit is ordinary memory on the Xbox (UnlockRect is an empty
// inline there): the next draw must see it. Re-apply every writable staged
// depth buffer's uniform value without releasing it -- the guest may still
// write through the pointer. A buffer is rescanned once the first dword the
// last scan found written changes, or, if it found none, a sampled dword.
static void EmuApplyStagedDepthLocks()
{
    for(unsigned v = 0; v < sizeof(g_TiledSurfaceLocks) / sizeof(g_TiledSurfaceLocks[0]); v++)
    {
        EmuTiledSurfaceLock* pLock = &g_TiledSurfaceLocks[v];
        if(pLock->pRawStaging == NULL || !pLock->StagingWritable)
            continue;
        EmuSyncStagedDepth(pLock);
    }
}

// ******************************************************************
// * func: EmuLockTiledSurface
// ******************************************************************
static HRESULT EmuLockTiledSurface(XTL::X_D3DResource* pResource, XTL::D3DLOCKED_RECT* pLockedRect, CONST RECT* pRect, DWORD Flags)
{
    if(pLockedRect == NULL)
        return D3DERR_INVALIDCALL;

    XTL::IDirect3DSurface8* pSurface8 = pResource->EmuSurface8;
    if(pSurface8 == NULL)
        return D3DERR_INVALIDCALL;

    EmuFlushTiledSurfaceLock(pResource);
    EmuCommitSurfaceContainerLock(pResource);

    EmuTiledSurfaceLock* pLock = EmuFindFreeTiledSurfaceLock();
    if(pLock->pResource != NULL)
        EmuFlushTiledSurfaceLock(pLock->pResource);

    pSurface8->UnlockRect();

    DWORD NewFlags = 0;
    if(Flags & EMU_D3DLOCK_READONLY)
        NewFlags |= D3DLOCK_READONLY;

    HRESULT hRet = pSurface8->LockRect(pLockedRect, pRect, NewFlags);
    if(FAILED(hRet))
    {
        // Render targets (and other non-lockable surfaces) refuse LockRect,
        // while every Xbox surface is lockable. Stage the lock
        // through a system-memory image: the guest edits the image, and the
        // commit copies it back with CopyRects.
        XTL::D3DSURFACE_DESC Desc = {};
        __try
        {
            hRet = pSurface8->GetDesc(&Desc);
        }
        __except(EXCEPTION_EXECUTE_HANDLER)
        {
            hRet = D3DERR_INVALIDCALL;
        }
        if(FAILED(hRet) || Desc.Width == 0 || Desc.Height == 0)
        {
            printf("*Warning* staged lock: GetDesc failed (hr=0x%.08X, %lux%lu)\n",
                   static_cast<uint32>(hRet),
                   static_cast<unsigned long>(Desc.Width),
                   static_cast<unsigned long>(Desc.Height));
            return D3DERR_INVALIDCALL;
        }

        XTL::IDirect3DSurface8* pStaging = NULL;
        HRESULT StagingResult = D3DERR_INVALIDCALL;
        __try
        {
            StagingResult = g_pD3DDevice8->CreateImageSurface(
                Desc.Width, Desc.Height, Desc.Format, &pStaging);
        }
        __except(EXCEPTION_EXECUTE_HANDLER)
        {
            StagingResult = D3DERR_INVALIDCALL;
        }
        if(FAILED(StagingResult) || pStaging == NULL)
        {
            // Image surfaces refuse depth-stencil formats, and neither the
            // device nor the backend offers depth readback. Hand the guest a
            // zero-filled raw buffer instead of failing the lock (a failed
            // Xbox lock is followed by a write through the returned pointer).
            const int HostFormat = (int)Desc.Format;
            const bool DepthFormat =
                HostFormat == 75 /*D3DFMT_D24S8*/ || HostFormat == 80 /*D3DFMT_D16*/ ||
                HostFormat == 71 /*D3DFMT_D32*/ || HostFormat == 73 /*D3DFMT_D15S1*/ ||
                HostFormat == 74 /*D3DFMT_D24X8*/ || HostFormat == 79 /*D3DFMT_D24X4S4*/;
            if(!DepthFormat)
            {
                printf("*Warning* staged lock: CreateImageSurface %ux%u fmt=%d failed "
                       "(hr=0x%.08X)\n",
                       (unsigned)Desc.Width, (unsigned)Desc.Height,
                       HostFormat, static_cast<uint32>(StagingResult));
                return D3DERR_INVALIDCALL;
            }

            const DWORD BytesPerPixel = 4;
            const DWORD RawPitch = Desc.Width * BytesPerPixel;
            const DWORD RawSize = RawPitch * Desc.Height;
            // Twice the surface, zeroed. A title may read past what it locked
            // (Arx Fatalis multiplies the byte pitch by four again and reads
            // tens of kilobytes past the end of its 640x480 depth surface),
            // and on the console the memory after a surface is mapped: such
            // a read finds zeroed memory here instead of a fault.
            const DWORD RawAlloc = RawSize * 2;
            uint08* pRaw = (uint08*)calloc(RawAlloc, 1);
            if(pRaw == NULL)
                return E_OUTOFMEMORY;
            // For a writable lock the untouched marker is clear depth bits
            // with a bit outside them set in a checkerboard, so that a dword
            // still holding it was never written (EmuStagedDepthMarker); a
            // read-only lock is never scanned and stays plain zero, depth 0.
            // The float formats have no such bit.
            if((Flags & EMU_D3DLOCK_READONLY) == 0)
            {
                const DWORD Marker = EmuStagedDepthMarkerBit((DWORD)HostFormat);
                for(DWORD row = 0; row < Desc.Height; ++row)
                {
                    for(DWORD column = (row + 1) & 1; column < Desc.Width; column += 2)
                    {
                        memcpy(pRaw + row * RawPitch + column * 4, &Marker, 4);
                    }
                }
            }

            pLockedRect->Pitch = (LONG)RawPitch;

            // What the lock exposes -- the rectangle, clipped to the buffer,
            // or else the whole buffer -- and what a uniform write reaches.
            // The pointer addresses the first exposed pixel.
            DWORD x = 0, y = 0, width = Desc.Width, height = Desc.Height;
            if(pRect != nullptr)
            {
                LONG left = pRect->left, top = pRect->top;
                LONG right = pRect->right, bottom = pRect->bottom;
                if(left < 0)
                    left = 0;
                if(top < 0)
                    top = 0;
                if(left > (LONG)Desc.Width)
                    left = (LONG)Desc.Width;
                if(top > (LONG)Desc.Height)
                    top = (LONG)Desc.Height;
                if(right > (LONG)Desc.Width)
                    right = (LONG)Desc.Width;
                if(bottom > (LONG)Desc.Height)
                    bottom = (LONG)Desc.Height;
                x = (DWORD)left;
                y = (DWORD)top;
                width = right > left ? (DWORD)(right - left) : 0;
                height = bottom > top ? (DWORD)(bottom - top) : 0;
            }
            pLockedRect->pBits = pRaw + y * RawPitch + x * 4;

            pLock->pResource = pResource;
            pLock->pSurface8 = pSurface8;
            pLock->pSurface8->AddRef();
            pLock->pStagingSurface8 = NULL;
            pLock->StagingWritable = (Flags & EMU_D3DLOCK_READONLY) == 0;
            pLock->pRawStaging = pRaw;
            pLock->RawStagingSize = RawAlloc;
            pLock->RawStagingX = x;
            pLock->RawStagingY = y;
            pLock->RawStagingWidth = width;
            pLock->RawStagingHeight = height;
            pLock->RawStagingPitch = RawPitch;
            pLock->RawStagingWhole = pRect == nullptr;
            pLock->RawStagingFormat = (DWORD)HostFormat;
            pLock->RawStagingWritten = false;
            pLock->RawStagingFirstX = 0;
            pLock->RawStagingFirstY = 0;
            pLock->RawStagingFirstValue = 0;
            pLock->RawStagingUniform = false;

            static int s_RawDepthLocks = 0;
            if(s_RawDepthLocks++ < 3)
                printf("*Warning* staged depth lock %ux%u as raw buffer (contents "
                       "not preserved)\n",
                       (unsigned)Desc.Width, (unsigned)Desc.Height);
            return D3D_OK;
        }

        __try
        {
            // Seed the staging copy so read-modify-write locks see the
            // current content; a refusal here only means stale image data.
            g_pD3DDevice8->CopyRects(pSurface8, NULL, 0, pStaging, NULL);
        }
        __except(EXCEPTION_EXECUTE_HANDLER)
        {
        }

        StagingResult = pStaging->LockRect(pLockedRect, pRect, NewFlags);
        if(FAILED(StagingResult))
        {
            pStaging->Release();
            return StagingResult;
        }

        pLock->pResource = pResource;
        pLock->pSurface8 = pSurface8;
        pLock->pSurface8->AddRef();
        pLock->pStagingSurface8 = pStaging;
        pLock->StagingWritable = (Flags & EMU_D3DLOCK_READONLY) == 0;

        return D3D_OK;
    }

    pLock->pResource = pResource;
    pLock->pSurface8 = pSurface8;
    pLock->pSurface8->AddRef();

    return D3D_OK;
}

// ******************************************************************
// * func: EmuIDirect3D8_CreateDevice
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3D8_CreateDevice(
    UINT Adapter,
    D3DDEVTYPE DeviceType,
    HWND hFocusWindow,
    DWORD BehaviorFlags,
    X_D3DPRESENT_PARAMETERS* pPresentationParameters,
    IDirect3DDevice8** ppReturnedDeviceInterface)
{
    D3D_TRACE("CreateDevice");
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3D8_CreateDevice\n"
               "(\n"
               "   Adapter                   : 0x%.08X\n"
               "   DeviceType                : 0x%.08X\n"
               "   hFocusWindow              : 0x%.08X\n"
               "   BehaviorFlags             : 0x%.08X\n"
               "   pPresentationParameters   : 0x%.08X\n"
               "   ppReturnedDeviceInterface : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Adapter, DeviceType, hFocusWindow,
               BehaviorFlags, pPresentationParameters, ppReturnedDeviceInterface);
    }
#endif

    // Cache parameters. The adapter, device type, focus window and behavior
    // flags were host Direct3D8's: the native device takes the presentation
    // parameters only.
    g_EmuD3D8CreateDeviceProxyData.pPresentationParameters = pPresentationParameters;
    g_EmuD3D8CreateDeviceProxyData.ppReturnedDeviceInterface = ppReturnedDeviceInterface;

    // Signal proxy thread, and wait for completion
    g_EmuD3D8CreateDeviceProxyData.bReady = true;

    while(g_EmuD3D8CreateDeviceProxyData.bReady)
        Sleep(10);

    EmuSwapFS(); // XBox FS

    return g_EmuD3D8CreateDeviceProxyData.hRet;
}

// ******************************************************************
// * func: EmuIDirect3D8_GetAdapterModeCount
// ******************************************************************
UINT WINAPI XTL::EmuIDirect3D8_GetAdapterModeCount(
    UINT Adapter)
{
    D3D_TRACE("GetAdapterModeCount");
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3D8_GetAdapterModeCount\n"
               "(\n"
               "   Adapter                   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Adapter);
    }
#endif

    // NOTE: WARNING: We should return only modes that should exist on a real
    // Xbox. This could even be configurable, if desirable.

    // ******************************************************************
    // * the adapter is the native device's Xbox mode table
    // ******************************************************************
    std::size_t modeCount = 0;
    cxbx::d3d8::native::AdapterModes(&modeCount);
    const UINT ret = static_cast<UINT>(modeCount);

    EmuSwapFS(); // XBox FS

    return ret;
}

// ******************************************************************
// * func: EmuIDirect3D8_GetAdapterDisplayMode
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3D8_GetAdapterDisplayMode(
    UINT Adapter,
    X_D3DDISPLAYMODE* pMode)
{
    D3D_TRACE("GetAdapterDisplayMode");
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3D8_GetAdapterDisplayMode\n"
               "(\n"
               "   Adapter                   : 0x%.08X\n"
               "   pMode                     : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Adapter, pMode);
    }
#endif

    // NOTE: WARNING: We should cache the "Emulated" display mode and return
    // This value. We can initialize the cache with the default Xbox mode data.

    // ******************************************************************
    // * the adapter's current mode is the native device's first Xbox mode
    // ******************************************************************
    HRESULT hRet = D3D_OK;
    {
        D3DDISPLAYMODE* pPCMode = (D3DDISPLAYMODE*)pMode;
        std::size_t modeCount = 0;
        const cxbx::d3d8::native::DisplayMode* modes =
            cxbx::d3d8::native::AdapterModes(&modeCount);
        pPCMode->Width = modes[0].width;
        pPCMode->Height = modes[0].height;
        pPCMode->RefreshRate = modes[0].refreshRate;
        pPCMode->Format = static_cast<D3DFORMAT>(modes[0].format);

        // Convert Format (PC->Xbox)
        pMode->Format = EmuPC2XB_D3DFormat(pPCMode->Format);

        // TODO: Make this configurable in the future?
        // D3DPRESENTFLAG_FIELD | D3DPRESENTFLAG_INTERLACED | D3DPRESENTFLAG_LOCKABLE_BACKBUFFER
        pMode->Flags = 0x000000A1;
    }

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirect3D8_EnumAdapterModes
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3D8_EnumAdapterModes(
    UINT Adapter,
    UINT Mode,
    X_D3DDISPLAYMODE* pMode)
{
    D3D_TRACE("EnumAdapterModes");
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3D8_EnumAdapterModes\n"
               "(\n"
               "   Adapter                   : 0x%.08X\n"
               "   Mode                      : 0x%.08X\n"
               "   pMode                     : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Adapter, Mode, pMode);
    }
#endif

    // NOTE: WARNING: We should probably only return valid xbox display modes,
    // this should be coordinated with GetAdapterModeCount, etc.

    // ******************************************************************
    // * the native device's Xbox mode table is the enumeration
    // ******************************************************************
    HRESULT hRet;
    {
        D3DDISPLAYMODE* pPCMode = (D3DDISPLAYMODE*)pMode;
        std::size_t modeCount = 0;
        const cxbx::d3d8::native::DisplayMode* modes =
            cxbx::d3d8::native::AdapterModes(&modeCount);
        if(Mode >= modeCount)
        {
            hRet = D3DERR_INVALIDCALL;
        }
        else
        {
            pPCMode->Width = modes[Mode].width;
            pPCMode->Height = modes[Mode].height;
            pPCMode->RefreshRate = modes[Mode].refreshRate;
            pPCMode->Format = static_cast<D3DFORMAT>(modes[Mode].format);
            hRet = D3D_OK;
        }

        if(SUCCEEDED(hRet))
        {
            // ******************************************************************
            // * adjust the parameters between the Xbox and PC D3D8 conventions
            // ******************************************************************

            // Convert Format (PC->Xbox)
            pMode->Format = EmuPC2XB_D3DFormat(pPCMode->Format);

            // TODO: Make this configurable in the future?
            // D3DPRESENTFLAG_FIELD | D3DPRESENTFLAG_INTERLACED | D3DPRESENTFLAG_LOCKABLE_BACKBUFFER
            pMode->Flags = 0x000000A1;
        }
    }

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirect3D8_KickOffAndWaitForIdle
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3D8_KickOffAndWaitForIdle()
{
    D3D_TRACE("KickOffAndWaitForIdle");
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3D8_KickOffAndWaitForIdle()\n", GetCurrentThreadId());
    }
#endif

    // TODO: Actually do something here?

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_AddRef
// ******************************************************************
ULONG WINAPI XTL::EmuIDirect3DDevice8_AddRef()
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("AddRef");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_AddRef()\n", GetCurrentThreadId());
    }
#endif

    ULONG ret = g_pD3DDevice8->AddRef();

    EmuSwapFS(); // XBox FS

    return ret;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_BeginStateBlock
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_BeginStateBlock()
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("BeginStateBlock");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_BeginStateBlock()\n", GetCurrentThreadId());
    }
#endif

    ULONG ret = g_pD3DDevice8->BeginStateBlock();

    if(SUCCEEDED(static_cast<HRESULT>(ret)))
    {
        cxbx::d3d8::HostBackendStateBlockBegin();
    }

    EmuSwapFS(); // XBox FS

    return ret;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_CaptureStateBlock
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_CaptureStateBlock(DWORD Token)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("CaptureStateBlock");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_CaptureStateBlock\n"
               "(\n"
               "   Token               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Token);
    }
#endif

    ULONG ret = g_pD3DDevice8->CaptureStateBlock(Token);

    if(SUCCEEDED(static_cast<HRESULT>(ret)))
    {
        cxbx::d3d8::HostBackendStateBlockCapture(Token);
    }

    EmuSwapFS(); // XBox FS

    return ret;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_ApplyStateBlock
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_ApplyStateBlock(DWORD Token)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("ApplyStateBlock");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_ApplyStateBlock\n"
               "(\n"
               "   Token               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Token);
    }
#endif

    ULONG ret = g_pD3DDevice8->ApplyStateBlock(Token);

    if(SUCCEEDED(static_cast<HRESULT>(ret)))
    {
        cxbx::d3d8::HostBackendStateBlockApply(Token);
    }

    EmuSwapFS(); // XBox FS

    return ret;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_EndStateBlock
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_EndStateBlock(DWORD* pToken)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("EndStateBlock");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_EndStateBlock\n"
               "(\n"
               "   pToken              : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pToken);
    }
#endif

    ULONG ret = g_pD3DDevice8->EndStateBlock(pToken);

    if(SUCCEEDED(static_cast<HRESULT>(ret)) && pToken != NULL)
    {
        cxbx::d3d8::HostBackendStateBlockEnd(*pToken);
    }

    EmuSwapFS(); // XBox FS

    return ret;
}

// POD-only __try helper: locks the destination surface for a native copy.
static bool EmuLockSurfaceForWrite(XTL::IDirect3DSurface8* pHostSurface,
                                   XTL::D3DLOCKED_RECT* pLocked)
{
    __try
    {
        return SUCCEEDED(pHostSurface->LockRect(pLocked, NULL, 0));
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

static bool EmuLockSurfaceForRead(XTL::IDirect3DSurface8* pHostSurface,
                                  XTL::D3DLOCKED_RECT* pLocked)
{
    __try
    {
        return SUCCEEDED(pHostSurface->LockRect(pLocked, NULL,
                                                D3DLOCK_READONLY));
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// P8 C3: serves whole-surface and rect-list like-format CopyRects whose
// source is a backend registry target. Reads the target's live pixels (the
// host surface holds stale bytes under the render path) and writes the
// destination -- host surface, plus the served container view when one is
// outstanding. Guest-only destinations (created by the unpatched guest
// library, no host surface) receive the rows in their guest-RAM Data
// allocation, which is the memory the title's own locks read. Returns false
// when the copy does not apply and the device copy should run instead.
static bool EmuCopyRectsFromTargetNative(
    XTL::X_D3DSurface* pSourceSurface, XTL::X_D3DSurface* pDestinationSurface,
    CONST RECT* pSourceRectsArray, UINT cRects, CONST POINT* pDestPointsArray)
{
    if(EmuSurfaceContainerTraceEnabled())
    {
        printf("SURF| rt-copy enter src_host=0x%.08lX dst_host=0x%.08lX\n",
               reinterpret_cast<unsigned long>(pSourceSurface->EmuSurface8),
               reinterpret_cast<unsigned long>(pDestinationSurface->EmuSurface8));
        fflush(stdout);
    }
    XTL::D3DSURFACE_DESC SrcDesc = {};
    if(pSourceSurface->EmuSurface8 == NULL ||
       FAILED(pSourceSurface->EmuSurface8->GetDesc(&SrcDesc)) ||
       SrcDesc.Width == 0 || SrcDesc.Height == 0)
    {
        return false;
    }
    // 4-byte texel formats only (A8R8G8B8 / X8R8G8B8 -- the Xbox RT set).
    if(SrcDesc.Format != 21 && SrcDesc.Format != 22)
    {
        return false;
    }
    const UINT rowBytes = SrcDesc.Width * 4;

    std::vector<BYTE> pixels(static_cast<std::size_t>(SrcDesc.Width) *
                             SrcDesc.Height * 4);
    bool readOk = cxbx::d3d8::HostBackendReadTargetPixels(
        EmuRenderTargetKey(pSourceSurface), pixels.data(), rowBytes, SrcDesc.Width,
        SrcDesc.Height);
    if(EmuSurfaceContainerTraceEnabled())
    {
        printf("SURF| rt-copy readback ok=%d\n", readOk ? 1 : 0);
        fflush(stdout);
    }
    if(!readOk)
    {
        return false;
    }

    // Resolve the copy list: NULL rects = one whole-surface copy. Every
    // rect must sit inside the source and its destination offset must keep
    // the copy inside the destination.
    struct CopyRectEntry
    {
        RECT src;
        POINT dst;
    };
    std::vector<CopyRectEntry> copies;
    if(cRects == 0)
    {
        copies.push_back({{0, 0, (LONG)SrcDesc.Width, (LONG)SrcDesc.Height},
                          {0, 0}});
    }
    else
    {
        for(UINT i = 0; i < cRects; ++i)
        {
            const RECT& r = pSourceRectsArray[i];
            const POINT& p = pDestPointsArray[i];
            if(r.left < 0 || r.top < 0 || r.right > (LONG)SrcDesc.Width ||
               r.bottom > (LONG)SrcDesc.Height || r.left >= r.right ||
               r.top >= r.bottom || p.x < 0 || p.y < 0 ||
               p.x + (r.right - r.left) > (LONG)SrcDesc.Width ||
               p.y + (r.bottom - r.top) > (LONG)SrcDesc.Height)
            {
                return false;
            }
            copies.push_back({r, p});
        }
    }

    // Guest-only destination: write the rows straight into the surface's
    // guest-RAM allocation. The pixel-container header carries the geometry
    // the guest's own locks will use.
    if(pDestinationSurface->EmuSurface8 == NULL)
    {
        const XTL::X_D3DPixelContainer* pContainer =
            reinterpret_cast<const XTL::X_D3DPixelContainer*>(pDestinationSurface);
        const DWORD guestWidth =
            (pContainer->Size & X_D3DSIZE_WIDTH_MASK) + 1;
        const DWORD guestHeight =
            ((pContainer->Size & X_D3DSIZE_HEIGHT_MASK) >>
             X_D3DSIZE_HEIGHT_SHIFT) + 1;
        const DWORD guestPitch =
            (((pContainer->Size & X_D3DSIZE_PITCH_MASK) >>
              X_D3DSIZE_PITCH_SHIFT) + 1) * 64;
        if(EmuSurfaceContainerTraceEnabled())
        {
            printf("SURF| rt-copy dst guest-only data=0x%.08lX common=0x%.08lX "
                   "size=0x%.08lX fmt=0x%.08lX guest=%lux%lu pitch=%lu\n",
                   reinterpret_cast<unsigned long>(pDestinationSurface->Data),
                   static_cast<unsigned long>(pDestinationSurface->Common),
                   static_cast<unsigned long>(pContainer->Size),
                   static_cast<unsigned long>(pContainer->Format),
                   guestWidth, guestHeight, guestPitch);
            fflush(stdout);
        }
        if(pDestinationSurface->Data == 0 ||
           guestWidth < SrcDesc.Width || guestHeight < SrcDesc.Height ||
           guestPitch < rowBytes)
        {
            return false;
        }
        BYTE* pGuest = nullptr;
        ULONG contiguousSize = 0;
        const ULONG dstData = pDestinationSurface->Data;
        if(EmuContiguousBlockBase(dstData, &contiguousSize) != 0)
        {
            // Kernel-contiguous allocations are host memory handed to the
            // guest raw: the pointer is directly writable here.
            pGuest = reinterpret_cast<BYTE*>(static_cast<uintptr_t>(dstData));
            const ULONG blockBase = EmuContiguousBlockBase(dstData, nullptr);
            if(blockBase != 0 &&
               dstData - blockBase + guestPitch * guestHeight > contiguousSize)
            {
                return false;
            }
        }
        else
        {
            pGuest = EmuResolvePhysicalHostSpan(
                pDestinationSurface->Data,
                static_cast<ULONG>(guestPitch) * guestHeight);
        }
        if(pGuest == nullptr)
        {
            return false;
        }
        for(const CopyRectEntry& copy : copies)
        {
            for(LONG y = copy.src.top; y < copy.src.bottom; ++y)
            {
                memcpy(pGuest +
                           static_cast<std::size_t>(copy.dst.y + y - copy.src.top) *
                               guestPitch +
                           static_cast<std::size_t>(copy.dst.x) * 4,
                       pixels.data() +
                           static_cast<std::size_t>(y) * rowBytes +
                           static_cast<std::size_t>(copy.src.left) * 4,
                       static_cast<std::size_t>(copy.src.right - copy.src.left) * 4);
            }
        }
        return true;
    }

    XTL::D3DSURFACE_DESC DstDesc = {};
    if(FAILED(pDestinationSurface->EmuSurface8->GetDesc(&DstDesc)) ||
       DstDesc.Format != SrcDesc.Format || DstDesc.Width < SrcDesc.Width ||
       DstDesc.Height < SrcDesc.Height)
    {
        return false;
    }

    // The rows are about to land behind a texture container's back: lay the
    // captured bytes into the host texture and drop the capture BEFORE the
    // write. The bake locks this very level, and baking afterwards would lay
    // the stale snapshot over the copied region.
    EmuInvalidateTextureContainerForSurface(pDestinationSurface->EmuSurface8);

    XTL::D3DLOCKED_RECT locked = {};
    if(!EmuLockSurfaceForWrite(pDestinationSurface->EmuSurface8, &locked))
    {
        return false;
    }

    for(const CopyRectEntry& copy : copies)
    {
        for(LONG y = copy.src.top; y < copy.src.bottom; ++y)
        {
            memcpy(static_cast<BYTE*>(locked.pBits) +
                       static_cast<std::size_t>(copy.dst.y + y - copy.src.top) *
                           locked.Pitch +
                       static_cast<std::size_t>(copy.dst.x) * 4,
                   pixels.data() +
                       static_cast<std::size_t>(y) * rowBytes +
                       static_cast<std::size_t>(copy.src.left) * 4,
                   static_cast<std::size_t>(copy.src.right - copy.src.left) * 4);
        }
    }
    EmuSafeHostSurfaceUnlock(pDestinationSurface->EmuSurface8);

    // A served destination lock keeps the container bytes authoritative for
    // the guest: update them too.
    if(EmuFindSurfaceContainerLock(pDestinationSurface) != nullptr)
    {
        if(EmuNativeSurface* pNative =
               EmuNativeSurfaceFind(pDestinationSurface->EmuSurface8))
        {
            const UINT containerRows = pNative->Height;
            const UINT containerRowBytes =
                min(pNative->Pitch, (UINT)(SrcDesc.Width * 4));
            for(const CopyRectEntry& copy : copies)
            {
                for(LONG y = copy.src.top; y < copy.src.bottom && y < (LONG)containerRows; ++y)
                {
                    memcpy(pNative->Pixels.data() +
                               static_cast<std::size_t>(copy.dst.y + y - copy.src.top) *
                                   pNative->Pitch +
                               static_cast<std::size_t>(copy.dst.x) * 4,
                           pixels.data() +
                               static_cast<std::size_t>(y) * rowBytes +
                               static_cast<std::size_t>(copy.src.left) * 4,
                           containerRowBytes < static_cast<std::size_t>(copy.src.right - copy.src.left) * 4
                               ? containerRowBytes
                               : static_cast<std::size_t>(copy.src.right - copy.src.left) * 4);
                }
            }
        }
    }
    return true;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_CopyRects
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_CopyRects(
    X_D3DSurface* pSourceSurface,
    CONST RECT* pSourceRectsArray,
    UINT cRects,
    X_D3DSurface* pDestinationSurface,
    CONST POINT* pDestPointsArray)
{
    D3D_TRACE("CopyRects");
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_CopyRects\n"
               "(\n"
               "   pSourceSurface      : 0x%.08X\n"
               "   pSourceRectsArray   : 0x%.08X\n"
               "   cRects              : 0x%.08X\n"
               "   pDestinationSurface : 0x%.08X\n"
               "   pDestPointsArray    : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pSourceSurface, pSourceRectsArray, cRects,
               pDestinationSurface, pDestPointsArray);
    }
#endif

    // ******************************************************************
    // * Redirect to PC D3D
    // ******************************************************************
    if(EmuSurfaceContainerTraceEnabled())
    {
        printf("SURF| copyrects wrapper src=0x%.08lX dst=0x%.08lX cRects=%lu\n",
               reinterpret_cast<unsigned long>(
                   pSourceSurface ? pSourceSurface->EmuSurface8 : 0),
               reinterpret_cast<unsigned long>(
                   pDestinationSurface ? pDestinationSurface->EmuSurface8 : 0),
               static_cast<unsigned long>(cRects));
        fflush(stdout);
    }
    // Container-served surface locks commit at the shared flush points; a
    // copy between a guest lock and the next flush must see the guest's
    // bytes, so retire outstanding locks first.
    EmuCommitSurfaceContainerLocks();
    EmuCommitTextureContainerLocks();

    // P8 C3: a render-target source's current pixels live in the backend's
    // target registry -- the host surface holds stale bytes. For like-format
    // copies (whole surface or validated rect lists), read the registry
    // target back and write the destination directly; unlike formats keep
    // the device copy (stale for RT sources -- a documented gap). The
    // details live in a helper: this wrapper carries __try, which forbids
    // unwinding locals in its frame.
    bool NativeCopied = false;
    if(pSourceSurface != NULL && pDestinationSurface != NULL &&
       pSourceSurface->EmuSurface8 != NULL)
    {
        __try
        {
            NativeCopied = EmuCopyRectsFromTargetNative(
                pSourceSurface, pDestinationSurface, pSourceRectsArray,
                cRects, pDestPointsArray);
        }
        __except(EXCEPTION_EXECUTE_HANDLER)
        {
            NativeCopied = false;
        }
    }

    HRESULT hRet = D3D_OK;
    if(!NativeCopied)
    {
        // A copy into a texture's level surface updates the host texture
        // behind the container's back. Lay the captured bytes into the host
        // texture and drop the capture BEFORE the copy lands, so the bind
        // pull falls back to a host texture holding both the registered
        // texels and the copy (unless a served lock is outstanding, in
        // which case the container stays authoritative). A failed copy then
        // leaves the texture showing exactly the captured bytes.
        if(cxbx::d3d8::HostBackendRenders() &&
           pDestinationSurface != NULL && pDestinationSurface->EmuSurface8 != NULL)
        {
            EmuInvalidateTextureContainerForSurface(pDestinationSurface->EmuSurface8);
        }

        __try
        {
            hRet = g_pD3DDevice8->CopyRects(
                pSourceSurface->EmuSurface8,
                pSourceRectsArray,
                cRects,
                pDestinationSurface->EmuSurface8,
                pDestPointsArray);
        }
        __except(EXCEPTION_EXECUTE_HANDLER)
        {
            hRet = D3DERR_INVALIDCALL;
        }
    }

    // The copy reached the host level of a registered linear texture only.
    // Mirror the copied texels into the guest block the next bind rebuilds
    // the texture from.
    if((NativeCopied || SUCCEEDED(hRet)) && pSourceSurface != NULL &&
       pSourceSurface->EmuSurface8 != NULL && pDestinationSurface != NULL &&
       pDestinationSurface->EmuSurface8 != NULL)
    {
        EmuMirrorCopiedRectsToTrackedLinear(
            pSourceSurface->EmuSurface8, pDestinationSurface->EmuSurface8,
            pSourceRectsArray, cRects, pDestPointsArray);
    }

    EmuSwapFS(); // Xbox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_CreateImageSurface
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_CreateImageSurface(
    UINT Width,
    UINT Height,
    X_D3DFORMAT Format,
    X_D3DSurface** ppBackBuffer)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("CreateImageSurface");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_CreateImageSurface\n"
               "(\n"
               "   Width               : 0x%.08X\n"
               "   Height              : 0x%.08X\n"
               "   Format              : 0x%.08X\n"
               "   ppBackBuffer        : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Width, Height, Format, ppBackBuffer);
    }
#endif

    *ppBackBuffer = new X_D3DSurface();
    EmuRememberOwnedGuestResource(*ppBackBuffer);

    D3DFORMAT PCFormat = EmuXB2PC_D3DFormat(Format);

    HRESULT hRet = g_pD3DDevice8->CreateImageSurface(Width, Height, PCFormat, &((*ppBackBuffer)->EmuSurface8));

    EmuSwapFS(); // Xbox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_GetBackBuffer2
// ******************************************************************
XTL::X_D3DSurface* WINAPI XTL::EmuIDirect3DDevice8_GetBackBuffer2(
    INT BackBuffer)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("GetBackBuffer2");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_GetBackBuffer2\n"
               "(\n"
               "   BackBuffer          : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), BackBuffer);
    }
#endif

    /* Temporarily? removed
    X_D3DSurface *pBackBuffer = new X_D3DSurface();

    if(BackBuffer == -1)
    {
        static IDirect3DSurface8 *pCachedPrimarySurface = 0;

        if(pCachedPrimarySurface == 0)
        {
            // create a buffer to return
            // TODO: Verify the surface is always 640x480
            g_pD3DDevice8->CreateImageSurface(640, 480, D3DFMT_A8R8G8B8, &pBackBuffer->EmuSurface8);
        }
        else
            pBackBuffer->EmuSurface8 = pCachedPrimarySurface;

        HRESULT hRet = g_pD3DDevice8->GetFrontBuffer(pBackBuffer->EmuSurface8);

        if(FAILED(hRet))
        {
            EmuWarning("Could not retrieve primary surface, using backbuffer");
            pBackBuffer->EmuSurface8->Release();
            pBackBuffer->EmuSurface8 = 0;
            BackBuffer = 0;
        }

        // Debug: Save this image temporarily
        //D3DXSaveSurfaceToFile("C:\\Aaron\\Textures\\FrontBuffer.bmp", D3DXIFF_BMP, pBackBuffer->EmuSurface8, NULL, NULL);
    }

    if(BackBuffer != -1)
        g_pD3DDevice8->GetBackBuffer(BackBuffer, D3DBACKBUFFER_TYPE_MONO, &(pBackBuffer->EmuSurface8));
    */

    if(BackBuffer == -1)
        BackBuffer = 0;
    IDirect3DSurface8* surface = nullptr;
    // GetBackBuffer supplies the caller's reference. Allocating a wrapper
    // per query would leak it while the device holds its own reference.
    if(FAILED(g_pD3DDevice8->GetBackBuffer(BackBuffer, D3DBACKBUFFER_TYPE_MONO, &surface)) ||
       // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
       !g_pBackBufferSurface || surface != g_pBackBufferSurface->EmuSurface8)
        EmuCleanup("Unable to retrieve back buffer");
    EmuSwapFS(); // Xbox FS

    return g_pBackBufferSurface;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_GetBackBuffer
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_GetBackBuffer(
    INT BackBuffer,
    D3DBACKBUFFER_TYPE Type,
    X_D3DSurface** ppBackBuffer)
{
    D3D_TRACE("GetBackBuffer");
// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        EmuSwapFS(); // Win2k/XP FS
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_GetBackBuffer\n"
               "(\n"
               "   BackBuffer          : 0x%.08X\n"
               "   Type                : 0x%.08X\n"
               "   ppBackBuffer        : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), BackBuffer, Type, ppBackBuffer);
        EmuSwapFS(); // Xbox FS
    }
#endif

    *ppBackBuffer = EmuIDirect3DDevice8_GetBackBuffer2(BackBuffer);

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetViewport
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_SetViewport(
    CONST D3DVIEWPORT8* pViewport)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetViewport");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetViewport\n"
               "(\n"
               "   pViewport           : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pViewport);
    }
#endif

    // On Xbox the NV2A imposes no relationship between the viewport and the
    // render target: a viewport may extend past the framebuffer (it just
    // clips), and MinZ/MaxZ may lie outside [0,1]. The backend clips by
    // itself, so the viewport is taken exactly as the title set it (Turok
    // Evolution's render-to-texture path sets a 512x512 viewport against a
    // 640x480 backbuffer).

    // Record the full viewport into the backend mirror (the CPU-fallback
    // projection and the fixed-function draw path read it back).
    {
        const float recorded[6] = {
            static_cast<float>(pViewport->X), static_cast<float>(pViewport->Y),
            static_cast<float>(pViewport->Width), static_cast<float>(pViewport->Height),
            pViewport->MinZ, pViewport->MaxZ
        };
        cxbx::d3d8::HostBackendRecordViewport(recorded);
    }

    // Pretransformed draws map through the viewport inside the backend
    // shader, so the render path needs the live viewport.
    if(cxbx::d3d8::HostBackendRenders())
    {
        cxbx::d3d8::HostBackendSetViewport(pViewport->X, pViewport->Y,
                                           pViewport->Width,
                                           pViewport->Height);
    }

    const FLOAT XboxHalfWidth = static_cast<FLOAT>(pViewport->Width) * 0.5f;
    const FLOAT XboxHalfHeight = static_cast<FLOAT>(pViewport->Height) * 0.5f;
    const FLOAT XboxViewportScale[4] = {
        XboxHalfWidth,
        -XboxHalfHeight,
        pViewport->MaxZ - pViewport->MinZ,
        0.0f,
    };
    const FLOAT XboxViewportOffset[4] = {
        static_cast<FLOAT>(pViewport->X) + XboxHalfWidth,
        static_cast<FLOAT>(pViewport->Y) + XboxHalfHeight,
        pViewport->MinZ,
        0.0f,
    };
    EmuNv2aSetTransformConstant(58, XboxViewportScale);
    EmuNv2aSetTransformConstant(59, XboxViewportOffset);

    EmuSwapFS(); // Xbox FS

    return D3D_OK;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_GetViewportOffsetAndScale
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_GetViewportOffsetAndScale(
    FLOAT* pOffset,
    FLOAT* pScale)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("GetViewportOffsetAndScale");

    D3DVIEWPORT8 Viewport = {};
    const HRESULT Result = EmuVshGetViewport(&Viewport);
    if(SUCCEEDED(Result))
    {
        const FLOAT HalfWidth = static_cast<FLOAT>(Viewport.Width) * 0.5f;
        const FLOAT HalfHeight = static_cast<FLOAT>(Viewport.Height) * 0.5f;

        pOffset[0] = static_cast<FLOAT>(Viewport.X) + HalfWidth;
        pOffset[1] = static_cast<FLOAT>(Viewport.Y) + HalfHeight;
        pOffset[2] = Viewport.MinZ;
        pOffset[3] = 0.0f;

        pScale[0] = HalfWidth;
        pScale[1] = -HalfHeight;
        pScale[2] = Viewport.MaxZ - Viewport.MinZ;
        pScale[3] = 0.0f;
    }
    else
    {
        memset(pOffset, 0, sizeof(FLOAT) * 4);
        memset(pScale, 0, sizeof(FLOAT) * 4);
    }

    EmuSwapFS(); // Xbox FS
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetShaderConstantMode
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_SetShaderConstantMode(
    DWORD dwMode // TODO: Fill out enumeration
)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetShaderConstantMode");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetShaderConstantMode\n"
               "(\n"
               "   dwMode              : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), dwMode);
    }
#endif

    // TODO: Actually implement this

    EmuSwapFS(); // Xbox FS

    return S_OK;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_GetRenderTarget
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_GetRenderTarget(
    X_D3DSurface** ppRenderTarget)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("GetRenderTarget");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_GetRenderTarget\n"
               "(\n"
               "   ppRenderTarget      : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), ppRenderTarget);
    }
#endif

    IDirect3DSurface8* pSurface8 = g_pCachedRenderTarget->EmuSurface8;

    pSurface8->AddRef();

    *ppRenderTarget = g_pCachedRenderTarget;

    EmuSwapFS(); // Xbox FS

    return D3D_OK;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_GetRenderTarget2
// ******************************************************************
XTL::X_D3DSurface* WINAPI XTL::EmuIDirect3DDevice8_GetRenderTarget2()
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("GetRenderTarget2");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_GetRenderTarget2()\n",
               GetCurrentThreadId());
    }
#endif

    IDirect3DSurface8* pSurface8 = g_pCachedRenderTarget->EmuSurface8;

    pSurface8->AddRef();

    EmuSwapFS(); // Xbox FS

    return g_pCachedRenderTarget;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_GetDepthStencilSurface
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_GetDepthStencilSurface(
    X_D3DSurface** ppZStencilSurface)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("GetDepthStencilSurface");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_GetDepthStencilSurface\n"
               "(\n"
               "   ppZStencilSurface   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), ppZStencilSurface);
    }
#endif

    *ppZStencilSurface = g_pCachedZStencilSurface;
    if(!g_pCachedZStencilSurface)
    {
        EmuSwapFS();
        return D3DERR_NOTFOUND;
    }

    // The active member of this guest resource union is the bound surface.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
    IDirect3DSurface8* pSurface8 = g_pCachedZStencilSurface->EmuSurface8;
    pSurface8->AddRef();

    EmuSwapFS(); // Xbox FS

    return D3D_OK;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_GetDepthStencilSurface2
// ******************************************************************
XTL::X_D3DSurface* WINAPI XTL::EmuIDirect3DDevice8_GetDepthStencilSurface2()
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("GetDepthStencilSurface2");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_GetDepthStencilSurface2()\n",
               GetCurrentThreadId());
    }
#endif

    if(EmuSurfaceContainerTraceEnabled())
        printf("SURFACE| query depth=%p\n", g_pCachedZStencilSurface);
    if(g_pCachedZStencilSurface == NULL)
    {
        EmuSwapFS(); // Xbox FS
        return NULL;
    }

    IDirect3DSurface8* pSurface8 = g_pCachedZStencilSurface->EmuSurface8;

    if(pSurface8 != 0)
        pSurface8->AddRef();

    EmuSwapFS(); // Xbox FS

    return g_pCachedZStencilSurface;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_GetTile
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_GetTile(
    DWORD Index,
    X_D3DTILE* pTile)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("GetTile");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_GetTile\n"
               "(\n"
               "   Index               : 0x%.08X\n"
               "   pTile               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Index, pTile);
    }
#endif

    if(pTile != NULL)
        memcpy(pTile, &EmuD3DTileCache[Index], sizeof(X_D3DTILE));

    EmuSwapFS(); // XBox FS

    return D3D_OK;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetTileNoWait
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_SetTileNoWait(
    DWORD Index,
    CONST X_D3DTILE* pTile)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetTileNoWait");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetTileNoWait\n"
               "(\n"
               "   Index               : 0x%.08X\n"
               "   pTile               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Index, pTile);
    }
#endif

    if(pTile != NULL)
        memcpy(&EmuD3DTileCache[Index], pTile, sizeof(X_D3DTILE));

    EmuSwapFS(); // XBox FS

    return D3D_OK;
}

static void EmuVshDumpRejectedShader(
    XTL::VshDiagnostics::ShaderWordView xboxFunction,
    XTL::VshDiagnostics::ShaderWordView d3dFunction,
    XTL::VshDiagnostics::ShaderWordView xboxDeclaration,
    XTL::VshDiagnostics::ShaderWordView d3dDeclaration, const char* reason)
{
    try
    {
        const std::span<const float> constants = XTL::VshCpuDeviceState::Constants();
        const XTL::VshDiagnostics::TranslationCapture capture = {
            xboxFunction,
            d3dFunction,
            xboxDeclaration,
            d3dDeclaration,
            reason,
            constants.data(),
            constants.size(),
            nullptr,
            0,
            "canonical",
        };
        XTL::VshDiagnostics::DumpRejectedTranslation(stdout, capture);
        if(!xboxFunction.empty() && (xboxFunction[0] & 0xFFFFu) == 0x2078u)
        {
            static std::array<std::uint32_t, 256> replayedHashes{};
            static std::size_t replayedHashCount = 0;
            const std::uint32_t hash = XTL::VshDiagnostics::HashXboxFunction(xboxFunction);
            bool alreadyCaptured = false;
            for(std::size_t index = 0; index < replayedHashCount; ++index)
            {
                alreadyCaptured = alreadyCaptured || replayedHashes[index] == hash;
            }
            if(!alreadyCaptured)
            {
                if(replayedHashCount < replayedHashes.size())
                {
                    replayedHashes[replayedHashCount++] = hash;
                }
                else
                {
                    replayedHashes[hash % replayedHashes.size()] = hash;
                }
                XTL::VshDiagnostics::DumpReplayCapture(stdout, capture);
            }
        }
    }
    catch(...)
    {
        EmuWarning("VshDecoder: rejected-shader diagnostic capture raised a host exception");
    }
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_CreateVertexShader
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_CreateVertexShader(
    CONST DWORD* pDeclaration,
    CONST DWORD* pFunction,
    DWORD* pHandle,
    DWORD Usage)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("CreateVertexShader");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_CreateVertexShader\n"
               "(\n"
               "   pDeclaration        : 0x%.08X\n"
               "   pFunction           : 0x%.08X\n"
               "   pHandle             : 0x%.08X\n"
               "   Usage               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pDeclaration, pFunction, pHandle, Usage);
    }
#endif

    // ******************************************************************
    // * create emulated shader struct
    // ******************************************************************
    X_D3DVertexShader* pD3DVertexShader = new X_D3DVertexShader();

    // Todo: Intelligently fill out these fields as necessary
    ZeroMemory(pD3DVertexShader, sizeof(X_D3DVertexShader));

    if(pFunction != nullptr && (pFunction[0] & 0xFFFFu) == EmuStateShaderVersion)
    {
        const DWORD count = pFunction[0] >> 16u;
        if(!count || count > EmuShaderSlots ||
           !XTL::VshShaderRegistry::Register(pD3DVertexShader, false, {}, {}))
        {
            delete pD3DVertexShader;
            EmuSwapFS();
            return D3DERR_INVALIDCALL;
        }
        auto* state = XTL::VshShaderRegistry::Find(pD3DVertexShader);
        state->instructionCount = count;
        std::copy_n(pFunction, 1 + count * 4, state->function.begin());
        *pHandle = reinterpret_cast<DWORD>(pD3DVertexShader);
        EmuSwapFS();
        return D3D_OK;
    }

    // An Xbox function blob (version token low word 0x2078) is 128-bit NV2A
    // vertex-program microcode, and the Xbox declaration carries extended
    // data-type codes -- neither is host-consumable. Recompile the microcode
    // into vs.1.1 bytecode and rewrite the declaration types (EmuVshDecoder).
    const bool isXboxFunction = pFunction != NULL && (pFunction[0] & 0xFFFF) == 0x2078;
    const std::vector<std::uint32_t> fixedFunction =
        isXboxFunction ? VshInternal::CopyXboxFunction(pFunction)
                       : std::vector<std::uint32_t>{};
    const std::vector<std::uint32_t> fixedDeclaration =
        pDeclaration != nullptr ? VshInternal::CopyXboxDeclaration(pDeclaration)
                                : std::vector<std::uint32_t>{};
    // A declaration can be created before the program is uploaded. Keep
    // the original Xbox types for the CPU fetch at SelectVertexShader.
    if(!pFunction && pDeclaration)
    {
        std::array<std::uint32_t, VshShaderRegistry::CpuFallbackMetadata::maxDeclarationTokens> translated{};
        const auto result = VshDiagnostics::TranslateXboxDeclaration(fixedDeclaration, translated);
        if(result.disposition == VshDiagnostics::XboxFunctionDisposition::Reject ||
           !result.cpuCompatible || !result.tokenCount || result.tokenCount > fixedDeclaration.size() ||
           !VshShaderRegistry::Register(pD3DVertexShader, false, {}, {}))
        {
            delete pD3DVertexShader;
            *pHandle = 0;
            EmuSwapFS();
            return D3DERR_INVALIDCALL;
        }
        auto* metadata = VshShaderRegistry::Find(pD3DVertexShader);
        metadata->declarationTokenCount = result.tokenCount;
        std::copy_n(fixedDeclaration.begin(), result.tokenCount, metadata->declaration.begin());
        *pHandle = reinterpret_cast<DWORD>(pD3DVertexShader);
        EmuSwapFS();
        return D3D_OK;
    }
    // The emulator-owned device has no vertex-program stage: every program
    // runs on the CPU executor, including one the vs.1.1 translation could
    // express. CXBX_VSH_NO_CPU_ROUTING=1 leaves such a program without an
    // executor instead (A/B attribution of a rendering change).
    static const bool routeToCpu = !EmuD3DEnvironmentEnabled("CXBX_VSH_NO_CPU_ROUTING");
    const XTL::VshShaderCreation::Plan creationPlan =
        XTL::VshShaderCreation::BuildPlan({
            fixedFunction,
            fixedDeclaration,
            isXboxFunction,
            pDeclaration != nullptr,
            EmuWarning,
            !routeToCpu,
        });
    std::vector<DWORD> translatedFunction(creationPlan.translatedFunction.size());
    std::transform(creationPlan.translatedFunction.begin(),
                   creationPlan.translatedFunction.end(), translatedFunction.begin(),
                   [](std::uint32_t word)
                   { return static_cast<DWORD>(word); });
    const XTL::VshDiagnostics::ShaderWordView translatedDeclaration =
        creationPlan.translatedDeclarationAvailable
            ? XTL::VshDiagnostics::ShaderWordView{
                  creationPlan.translatedDeclaration.data(),
                  creationPlan.declarationTokenCount,
              }
            : XTL::VshDiagnostics::ShaderWordView{};

    if(creationPlan.disposition == XTL::VshShaderCreation::Disposition::Reject)
    {
        EmuVshDumpRejectedShader(fixedFunction, creationPlan.translatedFunction,
                                 fixedDeclaration, translatedDeclaration,
                                 creationPlan.reason.c_str());
        if(pHandle != nullptr)
        {
            *pHandle = 0;
        }
        delete pD3DVertexShader;
        EmuSwapFS(); // XBox FS
        return D3DERR_INVALIDCALL;
    }
    const bool cpuFallback =
        creationPlan.disposition == XTL::VshShaderCreation::Disposition::ExecuteOnCpu;
    const bool wasRecompiled = !creationPlan.translatedFunction.empty();
    // The vs.1.1 translation requires texture coordinate outputs to start
    // at oT0 and stay contiguous, while an Xbox shader may write only oT2
    // and oT3 (Arx Fatalis' intro-video shader). Compact the written oT set
    // and keep the game-stage -> translated-stage mapping so texture binds
    // follow.
    std::uint8_t texcoordRemapFrom[4] = {};
    std::uint8_t texcoordRemapTo[4] = {};
    std::uint32_t texcoordRemapCount = 0;
    if(!cpuFallback && !translatedFunction.empty() &&
       pDeclaration != nullptr && translatedFunction.back() == 0x0000FFFFu)
    {
        auto D3dTokensFor = [](DWORD opcode) -> int
        {
            switch(opcode & 0xFFFF)
            {
                case 0: return 1; // nop
                case 1:
                case 6:
                case 7:
                case 14:
                case 15:
                case 16:
                    return 3; // 1 source
                case 2:
                case 5:
                case 8:
                case 9:
                case 10:
                case 11:
                case 12:
                case 13:
                case 17:
                    return 4;     // 2 sources
                case 4: return 5; // mad
                default: return -1;
            }
        };
        bool written[4] = {};
        std::size_t index = 1;
        bool walkedFully = true;
        while(index + 1 < translatedFunction.size())
        {
            const int tokens = D3dTokensFor(translatedFunction[index]);
            if(tokens < 0)
            {
                walkedFully = false;
                break;
            }
            const DWORD dest = translatedFunction[index + 1];
            if(((dest >> 28) & 7u) == 6u)
            {
                const DWORD reg = dest & 0xFu;
                if(reg < 4) written[reg] = true;
            }
            index += static_cast<std::size_t>(tokens);
        }
        if(walkedFully && index + 1 == translatedFunction.size())
        {
            std::uint32_t newReg = 0;
            for(DWORD reg = 0; reg < 4; ++reg)
            {
                if(!written[reg]) continue;
                if(reg != newReg)
                {
                    texcoordRemapFrom[texcoordRemapCount] = (std::uint8_t)reg;
                    texcoordRemapTo[texcoordRemapCount] = (std::uint8_t)newReg;
                    ++texcoordRemapCount;
                }
                ++newReg;
            }
            if(texcoordRemapCount > 0)
            {
                DWORD remapped[4] = { 0, 1, 2, 3 };
                for(std::uint32_t entry = 0; entry < texcoordRemapCount; ++entry)
                    remapped[texcoordRemapFrom[entry]] = texcoordRemapTo[entry];
                for(std::size_t tokenIndex = 1;
                    tokenIndex + 1 < translatedFunction.size();)
                {
                    const int tokens = D3dTokensFor(translatedFunction[tokenIndex]);
                    DWORD& dest = translatedFunction[tokenIndex + 1];
                    if(((dest >> 28) & 7u) == 6u && (dest & 0xFu) < 4)
                        dest = (dest & 0xFFFFF800u) | remapped[dest & 0xFu];
                    tokenIndex += static_cast<std::size_t>(tokens);
                }
                printf("EmuD3D8 (0x%X): compacted %u texture-coordinate output(s) to "
                       "oT0..oT%u.\n",
                       GetCurrentThreadId(), texcoordRemapCount,
                       newReg - 1);
            }
        }
    }

    const XTL::VshDiagnostics::ShaderWordView ownedDeclaration =
        fixedDeclaration.empty()
            ? XTL::VshDiagnostics::ShaderWordView{}
            : XTL::VshDiagnostics::ShaderWordView{ fixedDeclaration.data(),
                                                   creationPlan.declarationTokenCount };
    if(!XTL::VshShaderRegistry::Register(pD3DVertexShader, cpuFallback, fixedFunction,
                                         ownedDeclaration))
    {
        delete pD3DVertexShader;
        EmuSwapFS(); // XBox FS
        return E_OUTOFMEMORY;
    }
    if(cpuFallback)
        VshShaderRegistry::Find(pD3DVertexShader)->screenPosition =
            VshDiagnostics::WritesScreenPosition(fixedFunction);
    if(texcoordRemapCount > 0)
    {
        if(XTL::VshShaderRegistry::CpuFallbackMetadata* registeredMetadata =
               XTL::VshShaderRegistry::Find(pD3DVertexShader))
        {
            registeredMetadata->texcoordRemapCount = texcoordRemapCount;
            for(std::uint32_t entry = 0; entry < texcoordRemapCount; ++entry)
            {
                registeredMetadata->texcoordRemapFrom[entry] = texcoordRemapFrom[entry];
                registeredMetadata->texcoordRemapTo[entry] = texcoordRemapTo[entry];
            }
        }
    }

    *pHandle = (DWORD)pD3DVertexShader;

    if(cpuFallback)
    {
        printf("VSH| fallback hash=%08X mode=cpu reason=%s\n",
               static_cast<unsigned int>(XTL::VshDiagnostics::HashXboxFunction(fixedFunction)),
               creationPlan.reason.c_str());
        fflush(stdout);
    }
    else if(wasRecompiled)
    {
        // Accepted, but nothing executes it: the CPU executor was not an
        // option (no declaration, or one it cannot fetch vertices through).
        EmuWarning("CreateVertexShader: program %08X has no executor under the "
                   "Vulkan render path (%s); its draws are dropped",
                   static_cast<unsigned int>(
                       XTL::VshDiagnostics::HashXboxFunction(fixedFunction)),
                   pDeclaration == nullptr
                       ? "the CPU executor needs a declaration"
                       : "the declaration uses tessellator or extension tokens");
    }

    EmuSwapFS(); // XBox FS

    return D3D_OK;
}

static DWORD* g_InlinePushCursor = nullptr;
alignas(64) static thread_local std::array<DWORD, 16 * 1024> g_PushScratch{};
static thread_local DWORD g_LastScratchPut = 0;

extern "C" void EmuD3DSetPushCursor(DWORD* cursor)
{
    g_InlinePushCursor = cursor;
}

static void EmuSetTransformConstant(DWORD index, std::span<const float, 4> value)
{
    XTL::VshCpuDeviceState::SetConstant(index, value);
    EmuNv2aSetTransformConstant(index, value.data());
}

// Inline D3DDevice_BeginState/EndState writes packets directly into the
// current push span at D3D__Device[D3DDEVICE_PUT] without calling MakeSpace.
// Consume only the newly appended span on each flush: native guest ring bytes
// go through EmuD3DReadGuest while MakeSpace scratch reservations are host
// memory. Incremental cursors prevent re-applying earlier uploads.
static void EmuFlushInlineConstants()
{
    if(g_InlinePushCursor == nullptr)
        return;
    static std::mutex flushMutex;
    std::lock_guard<std::mutex> lock(flushMutex);

    const DWORD cursorAddr = reinterpret_cast<DWORD>(g_InlinePushCursor);
    DWORD put = 0;
    if(!EmuD3DReadGuest(reinterpret_cast<const void*>(cursorAddr), &put,
                        sizeof(put), EmuReadKind::Range))
    {
        return;
    }

    const DWORD scratchBegin = reinterpret_cast<DWORD>(g_PushScratch.data());
    const DWORD scratchEnd = scratchBegin + sizeof(g_PushScratch);
    if(put >= scratchBegin && put <= scratchEnd)
    {
        const DWORD start =
            (g_LastScratchPut >= scratchBegin && g_LastScratchPut <= put)
                ? g_LastScratchPut
                : scratchBegin;
        g_LastScratchPut = put;
        if(put > start)
        {
            const auto* words = reinterpret_cast<const DWORD*>(start);
            const size_t wordCount = (put - start) / sizeof(DWORD);
            cxbx::d3d::ApplyPushStreamTransformConstants(
                std::span<const DWORD>{ words, wordCount },
                EmuSetTransformConstant);
        }
        return;
    }

    if(put < 0x01000000u || put >= 0x40000000u)
        return;
    static DWORD lastRingPut = 0;
    static bool ringInitialized = false;
    if(!ringInitialized || put < lastRingPut || put - lastRingPut > 256 * 1024 ||
       (put - lastRingPut) % sizeof(DWORD) != 0)
    {
        lastRingPut = put;
        ringInitialized = true;
        return;
    }
    const DWORD bytes = put - lastRingPut;
    lastRingPut = put;
    if(bytes == 0)
        return;
    std::vector<DWORD> words(bytes / sizeof(DWORD), 0);
    if(!EmuD3DReadGuest(reinterpret_cast<const void*>(put - bytes),
                        words.data(), bytes, EmuReadKind::Texture))
    {
        return;
    }
    cxbx::d3d::ApplyPushStreamTransformConstants(
        std::span<const DWORD>{ words }, EmuSetTransformConstant);
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetVertexShaderConstant
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_SetVertexShaderConstant(
    INT Register,
    CONST PVOID pConstantData,
    DWORD ConstantCount)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetVertexShaderConstant");
    EmuFlushInlineConstants();

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetVertexShaderConstant\n"
               "(\n"
               "   Register            : 0x%.08X\n"
               "   pConstantData       : 0x%.08X\n"
               "   ConstantCount       : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Register, pConstantData, ConstantCount);
    }
#endif

    // Mirror the program constants into the CPU-fallback constant file and
    // the NV2A transform constants (Xbox registers sit at 96..191 there).
    // The whole Xbox range fits, so every constant is taken as given; a
    // title's call succeeds on hardware and must succeed here too.
    if(pConstantData != nullptr && ConstantCount != 0)
    {
        __try
        {
            const float* source = static_cast<const float*>(pConstantData);
            for(DWORD constant = 0; constant < ConstantCount; ++constant)
            {
                const std::int64_t hardwareIndex = static_cast<std::int64_t>(Register) + 96 + constant;
                if(hardwareIndex >= 0 && hardwareIndex < 192)
                {
                    EmuSetTransformConstant(static_cast<DWORD>(hardwareIndex),
                                            std::span<const float, 4>{ &source[constant * 4], 4 });
                }
            }
        }
        __except(EXCEPTION_EXECUTE_HANDLER)
        {
            EmuWarning("SetVertexShaderConstant could not mirror guest constant data");
        }
    }

    EmuSwapFS(); // XBox FS

    return D3D_OK;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetVertexShaderConstantNotInline
// ******************************************************************
VOID __fastcall XTL::EmuIDirect3DDevice8_SetVertexShaderConstantNotInline(
    INT Register,
    CONST PVOID pConstantData,
    DWORD ConstantCount)
{
#ifdef _DEBUG_TRACE
    {
        EmuSwapFS(); // Win2k/XP FS
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetVertexShaderConstantNotInline\n"
               "(\n"
               "   Register            : 0x%.08X\n"
               "   pConstantData       : 0x%.08X\n"
               "   ConstantCount       : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Register, pConstantData, ConstantCount);
        EmuSwapFS(); // XBox FS
    }
#endif

    XTL::EmuIDirect3DDevice8_SetVertexShaderConstant(Register - 96, pConstantData, ConstantCount / 4);
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetVertexShaderConstant1
// ******************************************************************
VOID __fastcall XTL::EmuIDirect3DDevice8_SetVertexShaderConstant1(
    INT Register,
    CONST PVOID pConstantData)
{
// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        EmuSwapFS(); // Win2k/XP FS
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetVertexShaderConstant1\n"
               "(\n"
               "   Register            : 0x%.08X\n"
               "   pConstantData       : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Register, pConstantData);
        EmuSwapFS(); // XBox FS
    }
#endif

    XTL::EmuIDirect3DDevice8_SetVertexShaderConstant(Register - 96, pConstantData, 1);

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetVertexShaderConstant4
// ******************************************************************
VOID __fastcall XTL::EmuIDirect3DDevice8_SetVertexShaderConstant4(
    INT Register,
    CONST PVOID pConstantData)
{
// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        EmuSwapFS(); // Win2k/XP FS
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetVertexShaderConstant4\n"
               "(\n"
               "   Register            : 0x%.08X\n"
               "   pConstantData       : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Register, pConstantData);
        EmuSwapFS(); // XBox FS
    }
#endif

    XTL::EmuIDirect3DDevice8_SetVertexShaderConstant(Register - 96, pConstantData, 4);

    return;
}

// ******************************************************************
// * Pixel-shader fixed-function fallback
// ******************************************************************
// Combiner programs the translator cannot express exactly get a marker
// handle: they own no translated program, and the backend interprets their
// raw combiner definition.
#define X_PIXELSHADER_FALLBACK_MARKER 0xF5000000u
#define X_PIXELSHADER_FALLBACK_MASK   0xFF000000u

static DWORD g_EmuCurrentPixelShaderHandle = 0;
static cxbx::d3d::XboxPixelShaderDefinition g_EmuPixelShaderCombinerState{};
// texbem consumes four BUMPENVMAT values. Do not bind a translated texbem
// program until the title has supplied all of them for the affected stage.
static std::array<std::uint8_t, 8> g_EmuBumpEnvMatrixWrites{};

struct EmuPixelShaderFallbackDefinition
{
    DWORD handle = 0;
    cxbx::d3d::XboxPixelShaderDefinition definition{};
};

static std::vector<EmuPixelShaderFallbackDefinition> g_EmuPixelShaderFallbacks;

static const cxbx::d3d::XboxPixelShaderDefinition* EmuFindTranslatedPixelShader(
    DWORD handle);

static const cxbx::d3d::XboxPixelShaderDefinition* EmuFindPixelShaderFallback(
    DWORD handle)
{
    for(const auto& fallback : g_EmuPixelShaderFallbacks)
    {
        if(fallback.handle == handle)
        {
            return &fallback.definition;
        }
    }
    return nullptr;
}

static cxbx::d3d::PixelShaderFallback EmuCurrentPixelShaderFallback()
{
    const auto* definition = EmuFindPixelShaderFallback(g_EmuCurrentPixelShaderHandle);
    if(definition == nullptr)
    {
        definition = EmuFindTranslatedPixelShader(g_EmuCurrentPixelShaderHandle);
    }
    return definition != nullptr
               ? cxbx::d3d::ClassifyPixelShaderFallback(*definition)
               : cxbx::d3d::PixelShaderFallback::TextureModulate;
}

// ******************************************************************
// * Graphics debugging aids (all opt-in via environment variables)
// ******************************************************************
// CXBX_D3D_DRAW_TRACE=1      one DRAW| line per guest draw call
// CXBX_D3D_SKIP_DRAWS=i[:j]  skip guest draws with per-frame index in [i,j)
// CXBX_D3D_DUMP_DRAWS=i[:j]  after each guest draw with per-frame index in
//                            [i,j), dump the backbuffer to %TEMP%\cxbx_draw\
// CXBX_D3D_DUMP_FRAMES=i[:j] limit draw dumps to frames in [i,j)
// CXBX_D3D_TEXTURE_DUMP=1    dump the converted level 0 of every registered
//                            texture/surface to %TEMP%\cxbx_tex\
// CXBX_D3D_DUMP_BOUND_TEXTURE=frame:draw|frame:*
//                            dump the stage-0 host texture before one draw, or
//                            each unique stage-0 texture in a frame, to
//                            %TEMP%\cxbx_bound_tex\
// CXBX_TEX_TRACE=1           one TEX| line per registered texture/surface
// CXBX_PSH_DUMP=1            dump the 60-dword combiner definition of every
//                            pixel shader that lands on the fixed-function
//                            fallback
// CXBX_D3D_PERF_MARKERS=1    emit D3DPERF (PIX) frame/draw events so external
//                            captures (apitrace, DXVK d3d8 + RenderDoc) are
//                            self-describing


static bool EmuD3DParseDrawRange(const char* value, DWORD& begin, DWORD& end)
{
    if(value == NULL || *value == '\0')
        return false;

    char* cursor = NULL;
    begin = strtoul(value, &cursor, 0);
    if(cursor != NULL && (*cursor == ':' || *cursor == '-'))
        end = strtoul(cursor + 1, NULL, 0);
    else
        end = begin + 1;
    return end > begin;
}

// Build "%TEMP%\<subDirectory>\<fileName>" and make sure the directory exists.
static void EmuD3DDebugDumpPath(char* buffer, std::size_t size,
                                const char* subDirectory, const char* fileName)
{
    char tempPath[MAX_PATH] = { 0 };
    const DWORD length = GetTempPathA(MAX_PATH, tempPath);
    if(length == 0 || length >= MAX_PATH)
        tempPath[0] = '\0';

    char directory[MAX_PATH];
    snprintf(directory, sizeof(directory), "%s%s", tempPath, subDirectory);
    CreateDirectoryA(directory, NULL);
    snprintf(buffer, size, "%s\\%s", directory, fileName);
}

// DXT (BC1/BC2/BC3) decompression for the texture dumper -- most of what
// real titles register is compressed, so the dumper decodes it rather than
// skipping it.
#define EMU_FOURCC_DXT1 0x31545844u
#define EMU_FOURCC_DXT2 0x32545844u
#define EMU_FOURCC_DXT3 0x33545844u
#define EMU_FOURCC_DXT4 0x34545844u
#define EMU_FOURCC_DXT5 0x35545844u

// Decompress a whole DXT level (pitch = bytes per block row) to ARGB.
static void EmuD3DDecodeDxt(const BYTE* bits, INT pitch, DWORD width,
                            DWORD height, DWORD fourCC, std::vector<DWORD>& out)
{
    const DWORD blockBytes = fourCC == EMU_FOURCC_DXT1 ? 8 : 16;
    const DWORD blocksAcross = (width + 3) / 4;
    const DWORD blocksDown = (height + 3) / 4;
    out.assign(static_cast<std::size_t>(width) * height, 0);

    for(DWORD blockY = 0; blockY < blocksDown; ++blockY)
    {
        const BYTE* blockRow = bits + static_cast<std::size_t>(blockY) * pitch;
        for(DWORD blockX = 0; blockX < blocksAcross; ++blockX)
        {
            std::uint32_t blockPixels[16];
            cxbx::d3d::DecodeDxtBlock(
                blockRow + static_cast<std::size_t>(blockX) * blockBytes, fourCC,
                blockPixels);
            for(DWORD y = 0; y < 4 && blockY * 4 + y < height; ++y)
            {
                for(DWORD x = 0; x < 4 && blockX * 4 + x < width; ++x)
                {
                    out[static_cast<std::size_t>(blockY * 4 + y) * width +
                        blockX * 4 + x] = blockPixels[y * 4 + x];
                }
            }
        }
    }
}

// Write one locked surface level as a 32-bit top-down BMP. Uncompressed
// 32/16-bit host formats are expanded directly and DXT1-5 levels are
// decompressed first; anything else is skipped by returning false.
static bool EmuD3DWriteBmp(const char* path, DWORD width, DWORD height,
                           INT pitch, const void* bits, XTL::D3DFORMAT format)
{
    if(bits == NULL || width == 0 || height == 0)
        return false;

    std::vector<DWORD> decoded;
    const DWORD formatValue = static_cast<DWORD>(format);
    if(formatValue == EMU_FOURCC_DXT1 || formatValue == EMU_FOURCC_DXT2 ||
       formatValue == EMU_FOURCC_DXT3 || formatValue == EMU_FOURCC_DXT4 ||
       formatValue == EMU_FOURCC_DXT5)
    {
        EmuD3DDecodeDxt(static_cast<const BYTE*>(bits), pitch, width, height,
                        formatValue, decoded);
        bits = decoded.data();
        pitch = static_cast<INT>(width * 4);
        format = XTL::D3DFMT_A8R8G8B8;
    }
    else if(format != XTL::D3DFMT_A8R8G8B8 && format != XTL::D3DFMT_X8R8G8B8 &&
            format != XTL::D3DFMT_R5G6B5 && format != XTL::D3DFMT_A1R5G5B5 && format != XTL::D3DFMT_X1R5G5B5 &&
            format != XTL::D3DFMT_A4R4G4B4 && format != XTL::D3DFMT_L8 &&
            format != XTL::D3DFMT_A8)
        return false;

    HANDLE file = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    if(file == INVALID_HANDLE_VALUE)
        return false;

    const DWORD imageBytes = width * height * 4;
    BITMAPFILEHEADER fileHeader = { 0 };
    BITMAPINFOHEADER infoHeader = { 0 };
    fileHeader.bfType = 0x4D42; // 'BM'
    fileHeader.bfOffBits = sizeof(fileHeader) + sizeof(infoHeader);
    fileHeader.bfSize = fileHeader.bfOffBits + imageBytes;
    infoHeader.biSize = sizeof(infoHeader);
    infoHeader.biWidth = static_cast<LONG>(width);
    infoHeader.biHeight = -static_cast<LONG>(height); // top-down
    infoHeader.biPlanes = 1;
    infoHeader.biBitCount = 32;
    infoHeader.biCompression = BI_RGB;
    infoHeader.biSizeImage = imageBytes;

    std::vector<DWORD> row(width);
    DWORD written = 0;
    bool ok = WriteFile(file, &fileHeader, sizeof(fileHeader), &written, NULL) != 0 &&
              WriteFile(file, &infoHeader, sizeof(infoHeader), &written, NULL) != 0;
    for(DWORD y = 0; ok && y < height; ++y)
    {
        const BYTE* source = static_cast<const BYTE*>(bits) +
                             static_cast<std::size_t>(y) * pitch;
        if(format == XTL::D3DFMT_A8R8G8B8 || format == XTL::D3DFMT_X8R8G8B8)
        {
            std::memcpy(row.data(), source, width * 4);
        }
        else if(format == XTL::D3DFMT_A8)
        {
            cxbx::d3d::ExpandAlphaTexture(source, width, reinterpret_cast<BYTE*>(row.data()));
        }
        else if(format == XTL::D3DFMT_L8)
        {
            cxbx::d3d::ExpandByteTexture(source, width, reinterpret_cast<BYTE*>(row.data()), false);
        }
        else if(format == XTL::D3DFMT_R5G6B5)
        {
            const WORD* pixels = reinterpret_cast<const WORD*>(source);
            for(DWORD x = 0; x < width; ++x)
            {
                const WORD p = pixels[x];
                const DWORD r = ((p >> 11) & 0x1F) * 255 / 31;
                const DWORD g = ((p >> 5) & 0x3F) * 255 / 63;
                const DWORD b = (p & 0x1F) * 255 / 31;
                row[x] = 0xFF000000u | (r << 16) | (g << 8) | b;
            }
        }
        else if(format == XTL::D3DFMT_A1R5G5B5 || format == XTL::D3DFMT_X1R5G5B5)
        {
            const WORD* pixels = reinterpret_cast<const WORD*>(source);
            for(DWORD x = 0; x < width; ++x)
            {
                const WORD p = pixels[x];
                const DWORD a = format == XTL::D3DFMT_X1R5G5B5 || (p & 0x8000) != 0 ? 255 : 0;
                const DWORD r = ((p >> 10) & 0x1F) * 255 / 31;
                const DWORD g = ((p >> 5) & 0x1F) * 255 / 31;
                const DWORD b = (p & 0x1F) * 255 / 31;
                row[x] = (a << 24) | (r << 16) | (g << 8) | b;
            }
        }
        else // A4R4G4B4
        {
            const WORD* pixels = reinterpret_cast<const WORD*>(source);
            for(DWORD x = 0; x < width; ++x)
            {
                const WORD p = pixels[x];
                const DWORD a = ((p >> 12) & 0xF) * 17;
                const DWORD r = ((p >> 8) & 0xF) * 17;
                const DWORD g = ((p >> 4) & 0xF) * 17;
                const DWORD b = (p & 0xF) * 17;
                row[x] = (a << 24) | (r << 16) | (g << 8) | b;
            }
        }
        ok = WriteFile(file, row.data(), width * 4, &written, NULL) != 0;
    }

    CloseHandle(file);
    return ok;
}

// The backbuffer and render targets are the backend's own (nothing else is
// ever drawn into them), so the ground-truth dumps read them back directly:
// mainTarget selects the present-source target, otherwise the target draws
// currently land in.
static bool EmuVulkanDumpTarget(const char* path, bool mainTarget)
{
    unsigned width = 0;
    unsigned height = 0;
    const bool sized =
        mainTarget ? cxbx::d3d8::HostBackendTargetSize(&width, &height)
                   : cxbx::d3d8::HostBackendCurrentTargetSize(&width, &height);
    if(!sized || width == 0 || height == 0)
    {
        return false;
    }
    const unsigned pitch = width * 4;
    std::vector<unsigned char> pixels(static_cast<std::size_t>(pitch) * height);
    const bool read =
        mainTarget ? cxbx::d3d8::HostBackendReadMainTarget(pixels.data(), pitch)
                   : cxbx::d3d8::HostBackendReadFrame(pixels.data(), pitch);
    if(!read)
    {
        return false;
    }
    return EmuD3DWriteBmp(path, width, height, static_cast<INT>(pitch),
                          pixels.data(), XTL::D3DFMT_A8R8G8B8);
}

static bool EmuD3DDumpBackbuffer(const char* path)
{
    if(cxbx::d3d8::HostBackendRenders())
    {
        return EmuVulkanDumpTarget(path, true);
    }
    XTL::IDirect3DSurface8* backBuffer = nullptr;
    bool dumped = false;
    __try
    {
        if(g_pD3DDevice8 != 0 &&
           SUCCEEDED(g_pD3DDevice8->GetBackBuffer(
               0, XTL::D3DBACKBUFFER_TYPE_MONO, &backBuffer)) &&
           backBuffer != nullptr)
        {
            XTL::D3DSURFACE_DESC description = {
                XTL::D3DFMT_UNKNOWN, XTL::D3DRTYPE_SURFACE, 0, XTL::D3DPOOL_DEFAULT,
                0, XTL::D3DMULTISAMPLE_NONE, 0, 0
            };
            XTL::D3DLOCKED_RECT locked{};
            if(SUCCEEDED(backBuffer->GetDesc(&description)) &&
               SUCCEEDED(backBuffer->LockRect(&locked, nullptr, D3DLOCK_READONLY)))
            {
                dumped = EmuD3DWriteBmp(path, description.Width, description.Height,
                                        locked.Pitch, locked.pBits, description.Format);
                backBuffer->UnlockRect();
            }
            backBuffer->Release();
            backBuffer = nullptr;
        }
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        if(backBuffer != nullptr)
        {
            backBuffer->Release();
        }
        dumped = false;
    }
    return dumped;
}

// Dump the CURRENTLY BOUND render target (not the swap-chain back buffer), so a
// render-to-texture pass can be inspected directly -- e.g. is Turok's world
// actually landing in its 512x512 RT, or is the RT black? A D3DPOOL_DEFAULT
// render target is not lockable, so copy it into a system-memory scratch
// surface (CopyRects) before locking.
static bool EmuD3DDumpCurrentRenderTarget(const char* path)
{
    if(cxbx::d3d8::HostBackendRenders())
    {
        return EmuVulkanDumpTarget(path, false);
    }
    XTL::IDirect3DSurface8* renderTarget = nullptr;
    XTL::IDirect3DSurface8* scratch = nullptr;
    bool dumped = false;
    __try
    {
        if(g_pD3DDevice8 != 0 &&
           SUCCEEDED(g_pD3DDevice8->GetRenderTarget(&renderTarget)) &&
           renderTarget != nullptr)
        {
            XTL::D3DSURFACE_DESC description{};
            XTL::D3DLOCKED_RECT locked{};
            if(SUCCEEDED(renderTarget->GetDesc(&description)))
            {
                if(SUCCEEDED(renderTarget->LockRect(&locked, nullptr, D3DLOCK_READONLY)))
                {
                    dumped = EmuD3DWriteBmp(path, description.Width, description.Height,
                                            locked.Pitch, locked.pBits, description.Format);
                    renderTarget->UnlockRect();
                }
                else if(SUCCEEDED(g_pD3DDevice8->CreateImageSurface(
                            description.Width, description.Height, description.Format, &scratch)) &&
                        scratch != nullptr &&
                        SUCCEEDED(g_pD3DDevice8->CopyRects(renderTarget, nullptr, 0, scratch, nullptr)) &&
                        SUCCEEDED(scratch->LockRect(&locked, nullptr, D3DLOCK_READONLY)))
                {
                    dumped = EmuD3DWriteBmp(path, description.Width, description.Height,
                                            locked.Pitch, locked.pBits, description.Format);
                    scratch->UnlockRect();
                }
            }
        }
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        dumped = false;
    }
    if(scratch != nullptr)
    {
        scratch->Release();
    }
    if(renderTarget != nullptr)
    {
        renderTarget->Release();
    }
    return dumped;
}

// D3DPERF (PIX-style) event bridge. The D3DPERF_* exports live in d3d9.dll
// and are process-wide, so capture tools that honor them (apitrace,
// PIX-era tools) pick the labels up regardless. Without such a tool they
// are cheap no-ops.
typedef int(WINAPI* EmuD3DPerfBeginEventProc)(DWORD color, LPCWSTR name);
typedef int(WINAPI* EmuD3DPerfEndEventProc)(void);
typedef void(WINAPI* EmuD3DPerfSetMarkerProc)(DWORD color, LPCWSTR name);

static EmuD3DPerfBeginEventProc g_pfnD3DPerfBeginEvent = NULL;
static EmuD3DPerfEndEventProc g_pfnD3DPerfEndEvent = NULL;
static EmuD3DPerfSetMarkerProc g_pfnD3DPerfSetMarker = NULL;
static int g_D3DPerfMarkersEnabled = -1;

static bool EmuD3DPerfMarkersActive(void)
{
    if(g_D3DPerfMarkersEnabled < 0)
    {
        g_D3DPerfMarkersEnabled = 0;
        if(getenv("CXBX_D3D_PERF_MARKERS") != NULL)
        {
            const HMODULE d3d9 = LoadLibraryExA("d3d9.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if(d3d9 != NULL)
            {
                g_pfnD3DPerfBeginEvent = reinterpret_cast<EmuD3DPerfBeginEventProc>(
                    GetProcAddress(d3d9, "D3DPERF_BeginEvent"));
                g_pfnD3DPerfEndEvent = reinterpret_cast<EmuD3DPerfEndEventProc>(
                    GetProcAddress(d3d9, "D3DPERF_EndEvent"));
                g_pfnD3DPerfSetMarker = reinterpret_cast<EmuD3DPerfSetMarkerProc>(
                    GetProcAddress(d3d9, "D3DPERF_SetMarker"));
                if(g_pfnD3DPerfBeginEvent != NULL && g_pfnD3DPerfEndEvent != NULL &&
                   g_pfnD3DPerfSetMarker != NULL)
                {
                    g_D3DPerfMarkersEnabled = 1;
                }
            }
        }
    }
    return g_D3DPerfMarkersEnabled == 1;
}

static void EmuD3DPerfFrameBoundary(void)
{
    if(!EmuD3DPerfMarkersActive())
        return;

    static bool s_FrameOpen = false;
    if(s_FrameOpen)
        g_pfnD3DPerfEndEvent();

    WCHAR name[64];
    swprintf(name, 64, L"Frame %lu", static_cast<unsigned long>(g_D3DDebugFrame));
    g_pfnD3DPerfBeginEvent(0xFF4080FFu, name);
    s_FrameOpen = true;
}

// Called at the top of every guest draw wrapper. Assigns the draw its
// per-frame index, traces/marks it, and returns false when the draw falls
// inside the CXBX_D3D_SKIP_DRAWS bisection range (the caller must skip it).
static void EmuFlushBoundHostTextureLocks();
static void EmuTraceBoundTextureAtDraw();
static void EmuDumpBoundTextureAtDraw();
static XTL::IDirect3DBaseTexture8* EmuBoundHostTexture(DWORD stage);

static bool EmuD3DDrawGate(const char* what, DWORD pcPrimitiveType,
                           DWORD primitiveCount)
{
    static int s_SkipEnabled = -1;
    static DWORD s_SkipBegin = 0, s_SkipEnd = 0;

    // Xbox texture locks expose unified memory and do not require a matching
    // UnlockRect call. The device does, so commit every bound texture before
    // the guest submits a draw, even when it bound the texture only once.
    EmuFlushBoundHostTextureLocks();
    EmuTraceBoundTextureAtDraw();
    EmuDumpBoundTextureAtDraw();

    const DWORD index = g_D3DDebugDrawIndex++;

    if(s_SkipEnabled < 0)
    {
        char Value[64] = {};
        s_SkipEnabled =
            EmuD3DReadEnvironment("CXBX_D3D_SKIP_DRAWS", Value, sizeof(Value)) &&
                    EmuD3DParseDrawRange(Value, s_SkipBegin, s_SkipEnd)
                ? 1
                : 0;
    }
    const bool skipped =
        s_SkipEnabled == 1 && index >= s_SkipBegin && index < s_SkipEnd;

    if(EmuD3DDrawTraceEnabled())
    {
        DWORD vertexShader = 0;
        if(g_pD3DDevice8 != 0)
            g_pD3DDevice8->GetVertexShader(&vertexShader);
        // Which texture is actually bound when the draw issues, plus the
        // stage-0 colour op. A textured quad that renders flat white has
        // either lost its binding between SetTexture and the draw, or has a
        // stage op that ignores the texture -- the trace could not tell those
        // apart while it reported only the shader handles. The binding lives
        // in the HLE (the device object is never told), so it is read from
        // there; a YUV texture has a guest resource but no host object.
        XTL::IDirect3DBaseTexture8* boundTexture = NULL;
        DWORD stage0ColorOp = 0;
        DWORD stage0ColorArg1 = 0;
        if(g_pD3DDevice8 != 0)
        {
            boundTexture = EmuBoundHostTexture(0);
            if(!cxbx::d3d8::HostBackendGetTextureStageState(0, XTL::D3DTSS_COLOROP, &stage0ColorOp))
            {
                g_pD3DDevice8->GetTextureStageState(0, XTL::D3DTSS_COLOROP, &stage0ColorOp);
            }
            if(!cxbx::d3d8::HostBackendGetTextureStageState(0, XTL::D3DTSS_COLORARG1, &stage0ColorArg1))
            {
                g_pD3DDevice8->GetTextureStageState(0, XTL::D3DTSS_COLORARG1, &stage0ColorArg1);
            }
        }
        const auto state = [](XTL::D3DRENDERSTATETYPE type)
        {
            DWORD value = 0;
            if(!cxbx::d3d8::HostBackendGetRenderState(type, &value) && g_pD3DDevice8)
            {
                g_pD3DDevice8->GetRenderState(type, &value);
            }
            return value;
        };
        const auto* shader = XTL::VshShaderRegistry::Current();
        DWORD blendColor = 0;
        cxbx::d3d8::HostBackendGetRenderState(XTL::EMU_D3DRS_BLENDCOLOR, &blendColor);
        printf("DRAW| frame=%lu draw=%lu %s prim=%lu count=%lu vsh=0x%08lX "
               "psh=0x%08lX tex0=0x%08lX guest0=0x%08lX yuv=%u op=%lu arg1=0x%lX "
               "vs_hash=%08X blend=%lu/%lu/%lu/%lu z=%lu/%lu/%lu alpha=%lu/%lu/%lu "
               "bc=%08lX cw=%lu cull=%lu stencil=%lu/%lu/%lu/%lu/%lu/%lu/%lu/%lu%s\n",
               static_cast<unsigned long>(g_D3DDebugFrame),
               static_cast<unsigned long>(index), what,
               static_cast<unsigned long>(pcPrimitiveType),
               static_cast<unsigned long>(primitiveCount),
               static_cast<unsigned long>(vertexShader),
               static_cast<unsigned long>(g_EmuCurrentPixelShaderHandle),
               reinterpret_cast<unsigned long>(boundTexture),
               reinterpret_cast<unsigned long>(g_EmuBoundGuestTextures[0]),
               g_bStage0ConvertedYuv ? 1u : 0u,
               static_cast<unsigned long>(stage0ColorOp),
               static_cast<unsigned long>(stage0ColorArg1),
               shader ? static_cast<unsigned int>(shader->hash) : 0u,
               state(XTL::D3DRS_ALPHABLENDENABLE), state(XTL::D3DRS_SRCBLEND),
               state(XTL::D3DRS_DESTBLEND), state(XTL::D3DRS_BLENDOP),
               state(XTL::D3DRS_ZENABLE), state(XTL::D3DRS_ZWRITEENABLE), state(XTL::D3DRS_ZFUNC),
               state(XTL::D3DRS_ALPHATESTENABLE), state(XTL::D3DRS_ALPHAFUNC), state(XTL::D3DRS_ALPHAREF),
               blendColor, state(XTL::D3DRS_COLORWRITEENABLE), state(XTL::D3DRS_CULLMODE),
               state(XTL::D3DRS_STENCILENABLE), state(XTL::D3DRS_STENCILFUNC),
               state(XTL::D3DRS_STENCILREF), state(XTL::D3DRS_STENCILMASK),
               state(XTL::D3DRS_STENCILWRITEMASK), state(XTL::D3DRS_STENCILFAIL),
               state(XTL::D3DRS_STENCILZFAIL), state(XTL::D3DRS_STENCILPASS),
               skipped ? " SKIPPED" : "");
    }

    if(!skipped && EmuD3DPerfMarkersActive())
    {
        WCHAR marker[128];
        swprintf(marker, 128, L"%S draw=%lu prim=%lu count=%lu", what,
                 static_cast<unsigned long>(index),
                 static_cast<unsigned long>(pcPrimitiveType),
                 static_cast<unsigned long>(primitiveCount));
        g_pfnD3DPerfSetMarker(0xFF00FF00u, marker);
    }

    return !skipped;
}

// Called after a guest draw was submitted to the host device; dumps the
// backbuffer when the draw falls inside the CXBX_D3D_DUMP_DRAWS range.
static void EmuD3DDrawPost(void)
{
    static int s_DumpEnabled = -1;
    static DWORD s_DumpBegin = 0, s_DumpEnd = 0;
    static bool s_FrameRangeParsed = false;
    static bool s_FrameRangeEnabled = false;
    static DWORD s_FrameBegin = 0, s_FrameEnd = 0;
    static LONG s_DumpsRemaining = 64;

    if(s_DumpEnabled < 0)
    {
        char Value[64] = {};
        s_DumpEnabled =
            EmuD3DReadEnvironment("CXBX_D3D_DUMP_DRAWS", Value, sizeof(Value)) &&
                    EmuD3DParseDrawRange(Value, s_DumpBegin, s_DumpEnd)
                ? 1
                : 0;
    }
    if(s_DumpEnabled != 1)
    {
        return;
    }

    if(!s_FrameRangeParsed)
    {
        char Value[64] = {};
        s_FrameRangeEnabled =
            EmuD3DReadEnvironment("CXBX_D3D_DUMP_FRAMES", Value, sizeof(Value)) &&
            EmuD3DParseDrawRange(Value, s_FrameBegin, s_FrameEnd);
        s_FrameRangeParsed = true;
    }
    if(s_FrameRangeEnabled &&
       (g_D3DDebugFrame < s_FrameBegin || g_D3DDebugFrame >= s_FrameEnd))
    {
        return;
    }

    const DWORD index = g_D3DDebugDrawIndex != 0 ? g_D3DDebugDrawIndex - 1 : 0;
    if(index < s_DumpBegin || index >= s_DumpEnd || s_DumpsRemaining <= 0)
    {
        return;
    }

    s_DumpsRemaining--;

    char fileName[64];
    snprintf(fileName, sizeof(fileName), "f%05lu_d%04lu.bmp",
             static_cast<unsigned long>(g_D3DDebugFrame),
             static_cast<unsigned long>(index));
    char path[MAX_PATH * 2];
    EmuD3DDebugDumpPath(path, sizeof(path), "cxbx_draw", fileName);
    if(EmuD3DDumpBackbuffer(path))
        printf("DRAW| dumped %s\n", path);
    else
        printf("DRAW| backbuffer dump failed (%s)\n", path);

    // Also dump the currently bound render target, so a render-to-texture pass
    // (Turok's 512x512 world RT) can be inspected directly instead of only the
    // composited back buffer.
    char rtFile[64];
    snprintf(rtFile, sizeof(rtFile), "f%05lu_d%04lu_rt.bmp",
             static_cast<unsigned long>(g_D3DDebugFrame),
             static_cast<unsigned long>(index));
    char rtPath[MAX_PATH * 2];
    EmuD3DDebugDumpPath(rtPath, sizeof(rtPath), "cxbx_rt", rtFile);
    if(EmuD3DDumpCurrentRenderTarget(rtPath))
        printf("DRAW| dumped RT %s\n", rtPath);
}

// Combiner programs the ps.1.1 translator could express exactly, keyed by
// the handle the device minted; the definition is mirrored into the backend
// at SetPixelShader.
struct EmuTranslatedPixelShader
{
    DWORD handle;
    std::vector<cxbx::d3d::PixelShaderConstant> constants;
    cxbx::d3d::XboxPixelShaderDefinition definition;
};

static std::vector<EmuTranslatedPixelShader> g_EmuTranslatedPixelShaders;

// A translated combiner program is keyed by a handle the device minted;
// the program itself stays in g_EmuTranslatedPixelShaders.
static HRESULT EmuMintPixelShaderHandle(const DWORD* pTokens, DWORD* pHandle)
{
    __try
    {
        return g_pD3DDevice8->CreatePixelShader(pTokens, pHandle);
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        return D3DERR_INVALIDCALL;
    }
}

static HRESULT EmuSetTranslatedPixelShaderConstants(DWORD Handle, DWORD Register,
                                                    CONST PVOID pConstantData,
                                                    DWORD ConstantCount)
{
    if(ConstantCount != 0 && pConstantData == nullptr)
        return D3DERR_INVALIDCALL;

    for(const auto& shader : g_EmuTranslatedPixelShaders)
    {
        if(shader.handle != Handle)
            continue;

        HRESULT result = D3D_OK;
        const float* source = static_cast<const float*>(pConstantData);
        for(const auto& constant : shader.constants)
        {
            if(constant.xboxRegister < Register ||
               constant.xboxRegister - Register >= ConstantCount)
            {
                continue;
            }

            const DWORD sourceIndex = constant.xboxRegister - Register;
            const HRESULT setResult = g_pD3DDevice8->SetPixelShaderConstant(
                constant.index, source + sourceIndex * 4, 1);
            if(FAILED(setResult))
                result = setResult;
        }
        return result;
    }

    // Fallback marker handles carry no constant mapping.
    return D3D_OK;
}

static const cxbx::d3d::XboxPixelShaderDefinition* EmuFindTranslatedPixelShader(
    DWORD handle)
{
    for(const auto& shader : g_EmuTranslatedPixelShaders)
    {
        if(shader.handle == handle)
        {
            return &shader.definition;
        }
    }
    return nullptr;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_CreatePixelShader
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_CreatePixelShader(
    CONST DWORD* pFunction,
    DWORD* pHandle)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("CreatePixelShader");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_CreatePixelShader\n"
               "(\n"
               "   pFunction           : 0x%.08X\n"
               "   pHandle             : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pFunction, pHandle);
    }
#endif

    // ******************************************************************
    // * translate, else approximate
    // ******************************************************************
    // pFunction is an Xbox X_D3DPIXELSHADERDEF (NV2A register-combiner state),
    // not PC ps.1.x bytecode. Combiner programs the conservative translator
    // can express exactly get a device-minted handle; everything else gets
    // a fallback marker handle. SetPixelShader mirrors the definition of
    // either kind into the backend's combiner interpreter.
    static DWORD s_PixelShaderFallbackCounter = 0;

    cxbx::d3d::XboxPixelShaderDefinition definition{};
    SIZE_T bytesRead = 0;
    const bool definitionReadable =
        ReadProcessMemory(GetCurrentProcess(), pFunction, definition.data(),
                          sizeof(definition), &bytesRead) &&
        bytesRead == sizeof(definition);

    static int s_PshTranslateEnabled = -1;
    if(s_PshTranslateEnabled < 0)
    {
        char value[16] = {};
        const DWORD length = GetEnvironmentVariableA("CXBX_PSH_TRANSLATE", value,
                                                     sizeof(value));
        s_PshTranslateEnabled = (length == 0 || value[0] != '0') ? 1 : 0;
    }

    const char* failureReason = "translate_disabled";
    if(definitionReadable && s_PshTranslateEnabled == 1)
    {
        cxbx::d3d::PixelShaderTranslation translation =
            cxbx::d3d::TranslatePixelShader(definition);
        if(translation.ok())
        {
            if(SUCCEEDED(EmuMintPixelShaderHandle(
                   reinterpret_cast<const DWORD*>(translation.bytecode.data()),
                   pHandle)))
            {
                const DWORD hash =
                    cxbx::d3d::ResourceContentHash(
                        definition.data(), sizeof(definition));
                printf("PSH| translated handle=0x%08lX hash=0x%08lX combiners=%lu "
                       "arith=%u tex=%u const=%u\n",
                       static_cast<unsigned long>(*pHandle),
                       static_cast<unsigned long>(hash),
                       static_cast<unsigned long>(definition[53] & 0x0Fu),
                       translation.arithmetic, translation.textures,
                       static_cast<unsigned>(translation.constants.size()));

                g_EmuTranslatedPixelShaders.push_back(
                    { *pHandle, std::move(translation.constants), definition });

                EmuSwapFS(); // XBox FS
                return D3D_OK;
            }
            failureReason = "host_rejected_bytecode";
        }
        else
        {
            failureReason = translation.failure;
        }
    }

    HRESULT hRet = D3D_OK;
    {
        *pHandle = X_PIXELSHADER_FALLBACK_MARKER | (++s_PixelShaderFallbackCounter & 0x00FFFFFF);
        if(definitionReadable)
        {
            g_EmuPixelShaderFallbacks.push_back({ *pHandle, definition });

            // The combiner was approximated, not translated -- always say
            // which approximation each shader got and why translation bailed,
            // so a wrong material is attributable without a rebuild.
            const DWORD hash = cxbx::d3d::ResourceContentHash(
                definition.data(), sizeof(definition));
            const cxbx::d3d::PixelShaderFallback fallback =
                cxbx::d3d::ClassifyPixelShaderFallback(definition);
            printf("PSH| fallback_create handle=0x%08lX hash=0x%08lX combiners=%lu class=%s reason=%s\n",
                   static_cast<unsigned long>(*pHandle),
                   static_cast<unsigned long>(hash),
                   static_cast<unsigned long>(definition[53] & 0x0Fu),
                   cxbx::d3d::PixelShaderFallbackName(fallback),
                   failureReason);

            static int s_PshDumpEnabled = -1;
            if(s_PshDumpEnabled < 0)
                s_PshDumpEnabled = EmuD3DEnvironmentEnabled("CXBX_PSH_DUMP") ? 1 : 0;
            if(s_PshDumpEnabled == 1)
            {
                for(std::size_t word = 0;
                    word < cxbx::d3d::XboxPixelShaderDefinitionWords; word += 6)
                {
                    printf("PSH|   def[%02u]", static_cast<unsigned int>(word));
                    for(std::size_t column = 0;
                        column < 6 &&
                        word + column < cxbx::d3d::XboxPixelShaderDefinitionWords;
                        ++column)
                    {
                        printf(" %08lX",
                               static_cast<unsigned long>(definition[word + column]));
                    }
                    printf("\n");
                }
            }
        }
        else
        {
            printf("PSH| fallback_create handle=0x%08lX definition unreadable (0x%08lX)\n",
                   static_cast<unsigned long>(*pHandle),
                   reinterpret_cast<unsigned long>(pFunction));
        }
        hRet = D3D_OK;
    }

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetPixelShader
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_SetPixelShader(
    DWORD Handle)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetPixelShader");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetPixelShader\n"
               "(\n"
               "   Handle             : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Handle);
    }
#endif

    // ******************************************************************
    // * apply to the backend
    // ******************************************************************
    // Mirror the active combiner program into the backend: nullptr for
    // handle 0 and for handles with no stored definition, which fall back
    // to the fixed cascade. The combiner interpreter runs every translated
    // definition; there is no fixed-function approximation to select.
    g_EmuCurrentPixelShaderHandle = Handle;
    {
        const auto* definition = EmuFindPixelShaderFallback(Handle);
        if(definition == nullptr)
        {
            definition = EmuFindTranslatedPixelShader(Handle);
        }
        if(definition != nullptr)
        {
            g_EmuPixelShaderCombinerState = *definition;
        }
        cxbx::d3d8::HostBackendSetPixelShader(definition != nullptr
                                                  ? g_EmuPixelShaderCombinerState.data()
                                                  : nullptr);
    }

    EmuSwapFS(); // XBox FS

    return D3D_OK;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetPixelShaderProgram
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_SetPixelShaderProgram(
    CONST DWORD* pFunction)
{
    D3D_TRACE("SetPixelShaderProgram");

    DWORD Handle = 0;
    HRESULT Result = EmuIDirect3DDevice8_CreatePixelShader(pFunction, &Handle);
    if(SUCCEEDED(Result))
    {
        Result = EmuIDirect3DDevice8_SetPixelShader(Handle);
    }

    return Result;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetPixelShaderConstant
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_SetPixelShaderConstant(
    DWORD Register,
    CONST PVOID pConstantData,
    DWORD ConstantCount)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetPixelShaderConstant");

#ifdef _DEBUG_TRACE
    printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetPixelShaderConstant\n"
           "(\n"
           "   Register            : 0x%.08X\n"
           "   pConstantData       : 0x%.08X\n"
           "   ConstantCount       : 0x%.08X\n"
           ");\n",
           GetCurrentThreadId(), Register, pConstantData, ConstantCount);
#endif

    static int s_PshTraceEnabled = -1;
    if(s_PshTraceEnabled < 0)
        s_PshTraceEnabled = EmuD3DEnvironmentEnabled("CXBX_PSH_TRACE") ? 1 : 0;
    if(s_PshTraceEnabled == 1)
    {
        float first[4] = {};
        SIZE_T bytesRead = 0;
        const bool readable = ConstantCount != 0 && pConstantData != nullptr &&
                              ReadProcessMemory(GetCurrentProcess(), pConstantData, first, sizeof(first),
                                                &bytesRead) &&
                              bytesRead == sizeof(first);
        printf("PSH| constant handle=0x%08lX xbox_c=%lu count=%lu",
               static_cast<unsigned long>(g_EmuCurrentPixelShaderHandle),
               static_cast<unsigned long>(Register),
               static_cast<unsigned long>(ConstantCount));
        if(readable)
            printf(" first={%.6g,%.6g,%.6g,%.6g}", first[0], first[1], first[2], first[3]);
        else
            printf(" first=unreadable");
        printf("\n");
    }

    // P4: combiner constants live in the backend UBO. The Xbox combiner
    // constant registers are 0..7 (higher registers only matter to the
    // vs.1.1 path, which the CPU fallback consumes).
    if(cxbx::d3d8::HostBackendRenders() && pConstantData != nullptr)
    {
        const float* constants = static_cast<const float*>(pConstantData);
        for(DWORD c = 0; c < ConstantCount && Register + c < 8; ++c)
        {
            cxbx::d3d8::HostBackendSetPixelShaderConstant(
                Register + c, constants + static_cast<size_t>(c) * 4);
        }
    }

    HRESULT Result = EmuSetTranslatedPixelShaderConstants(
        g_EmuCurrentPixelShaderHandle, Register, pConstantData, ConstantCount);

    EmuSwapFS(); // Xbox FS

    return Result;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetTextureState_BorderColor
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_SetTextureState_BorderColor(
    DWORD Stage,
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetTextureState_BorderColor");

    cxbx::d3d8::HostBackendRecordTextureStageState(Stage, D3DTSS_BORDERCOLOR, Value);
    cxbx::d3d8::HostBackendSetSamplerState(Stage, 4, Value);

    EmuSwapFS(); // Xbox FS

    return D3D_OK;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetTextureState_ColorKeyColor
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_SetTextureState_ColorKeyColor(
    DWORD Stage,
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetTextureState_ColorKeyColor");

    // Host Direct3D 8 has no texture-stage color-key equivalent. Keep the
    // call side-effect free; texture conversion paths implement formats that
    // require explicit alpha rather than relying on this NV2A comparison.
    (void)Stage;
    (void)Value;

    EmuSwapFS(); // Xbox FS
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetTextureState_BumpEnv
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_SetTextureState_BumpEnv(
    DWORD Stage,
    D3DTEXTURESTAGESTATETYPE Type,
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetTextureState_BumpEnv");

    constexpr DWORD XboxBumpEnvMat00 = 22;
    constexpr DWORD XboxBumpEnvMat01 = 23;
    constexpr DWORD XboxBumpEnvMat11 = 24;
    constexpr DWORD XboxBumpEnvMat10 = 25;
    constexpr DWORD XboxBumpEnvLScale = 26;
    constexpr DWORD XboxBumpEnvLOffset = 27;
    const DWORD xboxType = static_cast<DWORD>(Type);

    if(Stage < 8 && xboxType >= XboxBumpEnvMat00 && xboxType <= XboxBumpEnvLOffset)
    {
        // Xbox and PC D3D8 assign different numeric values to the bump-env
        // states. Forwarding the guest enum directly silently updates an
        // unrelated host state, which makes texbem sample without displacement.
        D3DTEXTURESTAGESTATETYPE hostType = D3DTSS_BUMPENVMAT00;
        switch(xboxType)
        {
            case XboxBumpEnvMat00:
                hostType = D3DTSS_BUMPENVMAT00;
                break;
            case XboxBumpEnvMat01:
                hostType = D3DTSS_BUMPENVMAT01;
                break;
            case XboxBumpEnvMat10:
                hostType = D3DTSS_BUMPENVMAT10;
                break;
            case XboxBumpEnvMat11:
                hostType = D3DTSS_BUMPENVMAT11;
                break;
            case XboxBumpEnvLScale:
                hostType = D3DTSS_BUMPENVLSCALE;
                break;
            case XboxBumpEnvLOffset:
                hostType = D3DTSS_BUMPENVLOFFSET;
                break;
            default:
                EmuWarning("SetTextureState_BumpEnv ignored unsupported type 0x%.08lX",
                           Type);
                EmuSwapFS(); // Xbox FS
                return;
        }
        g_pD3DDevice8->SetTextureStageState(Stage, hostType, Value);

        std::uint8_t matrixBit = 0;
        unsigned int rendererType = 0;
        switch(xboxType)
        {
            case XboxBumpEnvMat00:
                matrixBit = 0x01u;
                rendererType = 0;
                break;
            case XboxBumpEnvMat01:
                matrixBit = 0x02u;
                rendererType = 1;
                break;
            case XboxBumpEnvMat10:
                matrixBit = 0x04u;
                rendererType = 2;
                break;
            case XboxBumpEnvMat11:
                matrixBit = 0x08u;
                rendererType = 3;
                break;
            case XboxBumpEnvLScale:
                rendererType = 4;
                break;
            case XboxBumpEnvLOffset:
                rendererType = 5;
                break;
        }
        g_EmuBumpEnvMatrixWrites[Stage] |= matrixBit;
        // The combiner interpreter consumes the same state under the Vulkan
        // flavor; the Xbox enum orders MAT11 before MAT10, hence the switch.
        cxbx::d3d8::HostBackendSetBumpEnvState(Stage, rendererType, Value);
    }
    else
    {
        EmuWarning("SetTextureState_BumpEnv ignored invalid stage/type (%lu, 0x%.08lX)",
                   Stage,
                   Type);
    }

    EmuSwapFS(); // Xbox FS
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_BeginVisibilityTest
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_BeginVisibilityTest()
{
    D3D_TRACE("BeginVisibilityTest");
    // Direct3D 8 on Windows has no occlusion-query equivalent. The matching
    // result wrapper reports a conservative visible result when implemented.
}

HRESULT WINAPI XTL::EmuIDirect3DDevice8_EndVisibilityTest(DWORD Index)
{
    D3D_TRACE("EndVisibilityTest");
    (void)Index;
    return D3D_OK;
}

HRESULT WINAPI XTL::EmuIDirect3DDevice8_GetVisibilityTestResult(
    DWORD Index,
    UINT* pResult,
    ULONGLONG* pTimeStamp)
{
    D3D_TRACE("GetVisibilityTestResult");
    (void)Index;

    if(pResult != NULL)
        *pResult = 1;
    if(pTimeStamp != NULL)
        *pTimeStamp = 0;

    return D3D_OK;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_DeletePixelShader
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_DeletePixelShader(DWORD Handle)
{
    if(Handle != 0 && Handle == g_EmuCurrentPixelShaderHandle)
    {
        // P4: the active combiner program went away; fall back to the fixed
        // cascade for subsequent draws.
        cxbx::d3d8::HostBackendSetPixelShader(nullptr);
        g_EmuCurrentPixelShaderHandle = 0;
    }
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("DeletePixelShader");

#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_DeletePixelShader"
               "(Handle = 0x%.08X);\n",
               GetCurrentThreadId(), Handle);
    }
#endif

    // Xbox register-combiner definitions that the host cannot compile are
    // represented by marker handles. They own no host shader. Zero and repeat
    // deletion are likewise harmless at the Xbox API boundary.
    if(Handle != 0 &&
       (Handle & X_PIXELSHADER_FALLBACK_MASK) != X_PIXELSHADER_FALLBACK_MARKER)
    {
        HRESULT hRet = g_pD3DDevice8->DeletePixelShader(Handle);
        if(FAILED(hRet))
        {
            EmuWarning("DeletePixelShader failed for handle 0x%.08X", Handle);
        }

        g_EmuTranslatedPixelShaders.erase(
            std::remove_if(g_EmuTranslatedPixelShaders.begin(),
                           g_EmuTranslatedPixelShaders.end(),
                           [Handle](const EmuTranslatedPixelShader& shader)
                           {
                               return shader.handle == Handle;
                           }),
            g_EmuTranslatedPixelShaders.end());
    }
    else if((Handle & X_PIXELSHADER_FALLBACK_MASK) == X_PIXELSHADER_FALLBACK_MARKER)
    {
        g_EmuPixelShaderFallbacks.erase(
            std::remove_if(g_EmuPixelShaderFallbacks.begin(),
                           g_EmuPixelShaderFallbacks.end(),
                           [Handle](const EmuPixelShaderFallbackDefinition& fallback)
                           {
                               return fallback.handle == Handle;
                           }),
            g_EmuPixelShaderFallbacks.end());
    }

    EmuSwapFS(); // XBox FS
}

// ******************************************************************
// * Swizzled-texture write-through
// ******************************************************************
// Xbox SWIZZLED texture formats store texels in Morton order; titles upload
// pre-swizzled assets through LockRect and the hardware samples them
// swizzled. The host texture is linear, so the Morton-order bytes must be
// unswizzled before the host samples them. Track every swizzled-format
// texture created through the D3D wrappers; a writable LockRect marks the
// level dirty, and the pending block is unswizzled in place right before the
// host lock is released (SetTexture's flush, or a re-lock). The Register
// path has its own unswizzle and does not use this.
struct EmuSwizzledTextureLevelLock
{
    void* pBits;
    INT Pitch;
};

#define EMU_SWIZZLED_TEXTURE_MAX_LEVELS 16

struct EmuSwizzledTextureInfo
{
    XTL::IDirect3DBaseTexture8* pHostTexture;
    DWORD dwBPP;
    DWORD dwDirtyLevels; // bitmask of levels with pending Morton-order writes
    EmuSwizzledTextureLevelLock Levels[EMU_SWIZZLED_TEXTURE_MAX_LEVELS];

    // Guest-visible Morton-order backing (X_D3DResource::Data). Titles with a
    // native D3DX/XGraphics upload path write texels straight through the
    // resource's Data pointer, never calling a LockRect wrapper; the block is
    // unswizzled into the host texture at bind time.
    BYTE* pGuestData;
    DWORD dwGuestSize;
    DWORD dwWidth;
    DWORD dwHeight;
    bool bLockPathUsed;   // a LockRect wrapper wrote this texture: trust it
    bool bGuestCommitted; // the Data-pointer upload already ran
    bool bTiledGuestLevel = false; // level zero was written through its tiled surface
};

static std::vector<EmuSwizzledTextureInfo> g_EmuSwizzledTextures;

static bool EmuXboxFormatIsSwizzled(DWORD XboxFormat, DWORD* pdwBPP)
{
    switch(XboxFormat)
    {
        case 0x06: /* A8R8G8B8 */
        case 0x07: /* X8R8G8B8 */
            *pdwBPP = 4;
            return true;
        case 0x03: /* X1R5G5B5 */
        case 0x04: /* A4R4G4B4 */
        case 0x05: /* R5G6B5 */
        case 0x28: /* G8B8 */
        case 0x1A: /* A8L8 */
            *pdwBPP = 2;
            return true;
        case 0x0B: /* P8 */
        case 0x19: /* A8 */
            *pdwBPP = 1;
            return true;
    }
    return false;
}

static bool EmuXboxFormatIsLinear(DWORD xboxFormat, DWORD* bytesPerPixel)
{
    switch(xboxFormat)
    {
        case 0x11: // LIN_R5G6B5
        case 0x1C: // LIN_X1R5G5B5
        case 0x1D: // LIN_A4R4G4B4
        case 0x30: // LIN_D16
        case 0x17: // LIN_G8B8
        case 0x20: // LIN_A8L8
        {
            *bytesPerPixel = 2;
            return true;
        }
        case 0x12: // LIN_A8R8G8B8
        {
            *bytesPerPixel = 4;
            return true;
        }
        case 0x13: // LIN_L8
        case 0x1B: // LIN_AL8
        {
            *bytesPerPixel = 1;
            return true;
        }
        default:
        {
            return false;
        }
    }
}

static EmuSwizzledTextureInfo* EmuFindSwizzledTexture(
    XTL::IDirect3DBaseTexture8* pHostTexture)
{
    if(pHostTexture == nullptr)
    {
        return nullptr;
    }
    for(auto& info : g_EmuSwizzledTextures)
    {
        if(info.pHostTexture == pHostTexture)
        {
            return &info;
        }
    }
    return nullptr;
}

static void EmuDiscardSwizzledTexture(XTL::IDirect3DBaseTexture8* pHostTexture)
{
    for(auto it = g_EmuSwizzledTextures.begin(); it != g_EmuSwizzledTextures.end(); ++it)
    {
        if(it->pHostTexture == pHostTexture)
        {
            if(it->pGuestData != nullptr)
            {
                _aligned_free(it->pGuestData);
            }
            g_EmuSwizzledTextures.erase(it);
            return;
        }
    }
}

static bool EmuD3DTexTraceEnabled()
{
    static int s_Enabled = -1;
    if(s_Enabled < 0)
        s_Enabled = EmuD3DEnvironmentEnabled("CXBX_TEX_TRACE") ? 1 : 0;
    return s_Enabled == 1;
}

// LINEAR texture metadata serves two purposes: registered resources with guest
// backing need a fresh upload, while host-created linear textures still need
// texel-space coordinate normalization when sampled.
struct EmuLinearTextureRefresh
{
    XTL::IDirect3DBaseTexture8* pHostTexture;
    const BYTE* pGuestData;
    DWORD dwPitch;
    DWORD dwWidth;
    DWORD dwHeight;
    DWORD dwBPP;
    bool alphaLuminance;
    bool shadowMap = false;
    bool writableMapping = false;
};

static std::vector<EmuLinearTextureRefresh> g_EmuLinearTextureRefreshes;

static void EmuTrackLinearTexture(XTL::IDirect3DBaseTexture8* pHostTexture,
                                  const BYTE* pGuestData, DWORD dwPitch,
                                  DWORD dwWidth, DWORD dwHeight, DWORD dwBPP,
                                  bool alphaLuminance, bool shadowMap = false)
{
    if(pHostTexture == nullptr)
    {
        return;
    }
    for(auto& entry : g_EmuLinearTextureRefreshes)
    {
        if(entry.pHostTexture == pHostTexture)
        {
            entry = { pHostTexture, pGuestData, dwPitch, dwWidth, dwHeight, dwBPP, alphaLuminance, shadowMap };
            return;
        }
    }
    g_EmuLinearTextureRefreshes.push_back(
        { pHostTexture, pGuestData, dwPitch, dwWidth, dwHeight, dwBPP, alphaLuminance, shadowMap });

    if(EmuD3DTexTraceEnabled())
    {
        printf("TEX| linear-track host=0x%p guest=0x%p pitch=%lu %lux%lu bpp=%lu\n",
               pHostTexture, pGuestData, dwPitch, dwWidth, dwHeight, dwBPP);
        fflush(stdout);
    }
}

static void EmuDiscardLinearTexture(XTL::IDirect3DBaseTexture8* pHostTexture)
{
    for(auto it = g_EmuLinearTextureRefreshes.begin();
        it != g_EmuLinearTextureRefreshes.end(); ++it)
    {
        if(it->pHostTexture == pHostTexture)
        {
            g_EmuLinearTextureRefreshes.erase(it);
            return;
        }
    }
}

// Device-created linear textures have no guest block. Their level-zero
// mapping points directly into the host texture's CPU storage.
static EmuLinearTextureRefresh* EmuLinearTextureLayout(
    XTL::IDirect3DBaseTexture8* pHostTexture)
{
    for(auto& entry : g_EmuLinearTextureRefreshes)
    {
        if(entry.pHostTexture == pHostTexture)
            return &entry;
    }
    return nullptr;
}

static const EmuLinearTextureRefresh* EmuLinearTrackedEntry(
    XTL::IDirect3DBaseTexture8* pHostTexture)
{
    const auto* entry = EmuLinearTextureLayout(pHostTexture);
    if(!entry || !entry->pGuestData ||
       !EmuD3DIsReadableRange(entry->pGuestData,
                              static_cast<std::size_t>(entry->dwPitch) * entry->dwHeight))
        return nullptr;
    return entry;
}

// Whether a level-0 lock of a registered linear texture is served from its
// guest block. The bind rebuilds that texture from the block whichever
// backend renders, so the host path would take the title's writes to a copy
// the next bind discards. CXBX_NO_GUEST_DIRECT_REG restores the host path.
static bool EmuLinearLockServesGuest()
{
    return !EmuD3DEnvironmentEnabled("CXBX_NO_GUEST_DIRECT_REG");
}

// Serves a level-0 lock of a registered linear texture from its guest block:
// a full lock maps the block, a sub-rect one maps the block at the rect's
// first texel, both with the block's pitch -- the memory an Xbox LockRect
// returns. The title's writes therefore land where the bind's live refresh
// reads. Returns false when the texture is not tracked or the rect lies
// outside it; the caller then keeps the host path.
static bool EmuServeLinearTrackedLock(
    XTL::IDirect3DBaseTexture8* pHostTexture, CONST RECT* pRect,
    XTL::D3DLOCKED_RECT* pLockedRect)
{
    const EmuLinearTextureRefresh* entry = EmuLinearTrackedEntry(pHostTexture);
    if(entry == nullptr)
    {
        return false;
    }
    const BYTE* bits = entry->pGuestData;
    if(pRect != nullptr)
    {
        if(pRect->left < 0 || pRect->top < 0 ||
           pRect->right <= pRect->left || pRect->bottom <= pRect->top ||
           pRect->right > (LONG)entry->dwWidth ||
           pRect->bottom > (LONG)entry->dwHeight)
        {
            return false;
        }
        bits += static_cast<std::size_t>(pRect->top) * entry->dwPitch +
                static_cast<std::size_t>(pRect->left) * entry->dwBPP;
    }
    pLockedRect->pBits = const_cast<BYTE*>(bits);
    pLockedRect->Pitch = static_cast<LONG>(entry->dwPitch);
    return true;
}

static void EmuCopyLinearTexture(XTL::IDirect3DTexture8* pTexture,
                                 const BYTE* pGuestData, DWORD dwPitch,
                                 DWORD dwWidth, DWORD dwHeight, DWORD dwBPP)
{
    XTL::D3DLOCKED_RECT lock;
    __try
    {
        if(FAILED(pTexture->LockRect(0, &lock, NULL, 0)))
            return;

        const DWORD rowBytes = dwWidth * dwBPP;
        BYTE* destination = static_cast<BYTE*>(lock.pBits);
        const BYTE* source = pGuestData;
        for(DWORD y = 0; y < dwHeight; y++)
        {
            memcpy(destination, source, rowBytes);
            destination += lock.Pitch;
            source += dwPitch;
        }
        pTexture->UnlockRect(0);
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

// P8 part 2 slice A: the native pixel container. Under the Vulkan backend
// the container is the authoritative level-0 store: the mirror binds from
// it without a host LockRect, title locks write it in place, the linear
// refresh copies guest rows into it, and the swizzled commit unswizzles
// level 0 into it. The d3d8 fallback flavor never consults it and keeps
// today's host-texture paths. Keyed by the host texture pointer; slice C
// re-keys on the guest resource when the host objects go away.
struct EmuNativeTexture
{
    XTL::IDirect3DBaseTexture8* pHostTexture = nullptr;
    // Slice C: the GUEST resource pointer (stable for the resource's
    // lifetime) when known -- binds and releases resolve by it first, so a
    // recycled host pointer can never alias a live container.
    XTL::X_D3DResource* pGuestResource = nullptr;
    cxbx::d3d::RecordedTextureDescriptor unbackedLayout{};
    std::vector<BYTE> Pixels; // level-0 texels, host-format byte layout
    std::vector<BYTE> PaletteIndices; // unswizzled P8, expanded with the bound stage palette
    UINT Pitch = 0;
    UINT Width = 0;
    UINT Height = 0;
    UINT HostFormat = 0;
    // The level-0 payload as the guest block held it at Register, for a
    // compressed registered texture only (its container is captured once).
    const BYTE* pCompressedSource = nullptr;
    std::size_t CompressedSourceBytes = 0;
    // Registered swizzled textures borrow the title's Morton-order storage.
    // Only the renderer's copy uses linear rows.
    BYTE* swizzledSource = nullptr;
    bool swizzledDirty = false;

    void RefreshSwizzledLevel()
    {
        if(!swizzledDirty || !swizzledSource ||
           !EmuD3DIsReadableRange(swizzledSource, Pitch * Height))
            return;
        XTL::EmuXGUnswizzleRect(swizzledSource, Width, Height, 1,
                                Pixels.data(), Pitch, {}, {}, Pitch / Width);
        swizzledDirty = false;
    }

    UINT StorageRows() const
    {
        return cxbx::d3d::HostTextureStorageRows(HostFormat, Height);
    }
};
static std::vector<EmuNativeTexture> g_EmuNativeTextures;

// Diagnostic (CXBX_TEX_TRACE): a compressed container is captured once, at
// Register. Report how much of its payload is non-zero and how much of the
// guest block it came from is non-zero now: a container that was captured
// before the title wrote its texels stays blank, and only the comparison
// with the live block tells that from a blank source.
static size_t EmuCountNonZeroBytes(const BYTE* bytes, std::size_t size)
{
    if(bytes == nullptr ||
       !EmuD3DIsReadableRange(bytes, static_cast<DWORD>(size)))
    {
        return 0;
    }
    size_t count = 0;
    for(std::size_t offset = 0; offset < size; ++offset)
    {
        count += bytes[offset] != 0;
    }
    return count;
}

static void EmuTraceCompressedContainerBind(const EmuNativeTexture& native,
                                            const void* key)
{
    static int traceEnabled = -1;
    if(traceEnabled < 0)
    {
        traceEnabled = EmuD3DTexTraceEnabled() ? 1 : 0;
    }
    if(traceEnabled != 1)
    {
        return;
    }
    struct Seen
    {
        const void* Key;
        unsigned int Binds;
    };
    // The first binds of each key, and no more than this many keys.
    static Seen seen[64] = {};
    Seen* slot = nullptr;
    for(auto& entry : seen)
    {
        if(entry.Key == key)
        {
            slot = &entry;
            break;
        }
    }
    if(slot == nullptr)
    {
        for(auto& entry : seen)
        {
            if(entry.Key == nullptr)
            {
                entry.Key = key;
                slot = &entry;
                break;
            }
        }
        if(slot == nullptr)
        {
            return;
        }
    }
    if(slot->Binds++ >= 3)
    {
        return;
    }
    const bool dxt = native.HostFormat == 0x31545844 ||
                     native.HostFormat == 0x32545844 ||
                     native.HostFormat == 0x33545844 ||
                     native.HostFormat == 0x34545844 ||
                     native.HostFormat == 0x35545844;
    if(!dxt)
    {
        return;
    }
    const std::size_t payload = static_cast<std::size_t>(native.Pitch) *
                                ((native.Height + 3) / 4);
    const bool guestReadable =
        native.pCompressedSource != nullptr &&
        EmuD3DIsReadableRange(
            native.pCompressedSource,
            static_cast<DWORD>(native.CompressedSourceBytes));
    char guestText[24] = "unreadable";
    if(guestReadable)
    {
        snprintf(guestText, sizeof(guestText), "%lu",
                 static_cast<unsigned long>(EmuCountNonZeroBytes(
                     native.pCompressedSource, native.CompressedSourceBytes)));
    }
    printf("TEX| compressed-bind key=0x%.08lX %ux%u pitch=%u fmt=%u "
           "payload=%lu container_nonzero=%lu guest_nonzero=%s\n",
           reinterpret_cast<unsigned long>(key), native.Width,
           native.Height, native.Pitch, native.HostFormat,
           static_cast<unsigned long>(payload),
           static_cast<unsigned long>(
               EmuCountNonZeroBytes(native.Pixels.data(),
                                    (std::min)(payload, native.Pixels.size()))),
           guestText);
    fflush(stdout);
}

static EmuNativeTexture* EmuNativeTextureFind(
    XTL::IDirect3DBaseTexture8* pHostTexture)
{
    for(auto& entry : g_EmuNativeTextures)
    {
        if(entry.pHostTexture == pHostTexture)
        {
            return &entry;
        }
    }
    return nullptr;
}

// CXBX_VK_DRAW_TRACE=1 gates the texture-container lifecycle traces.
static bool EmuVkBindTraceEnabled()
{
    static int enabled = -1;
    if(enabled < 0)
    {
        char value[8] = {};
        enabled = GetEnvironmentVariableA("CXBX_VK_DRAW_TRACE", value,
                                           sizeof(value)) != 0 &&
                  value[0] == '1' ? 1 : 0;
    }
    return enabled != 0;
}

// Bind-time lookup: prefer the guest identity, fall back to the host
// pointer for entries that never learned it.
static EmuNativeTexture* EmuNativeTextureFindForBind(
    XTL::IDirect3DBaseTexture8* pHostTexture, XTL::X_D3DResource* pGuestResource)
{
    if(pGuestResource != nullptr)
    {
        for(auto& entry : g_EmuNativeTextures)
        {
            if(entry.pGuestResource == pGuestResource)
            {
                return &entry;
            }
        }
        if(EmuVkBindTraceEnabled())
        {
            static unsigned missLogged = 0;
            ++missLogged;
            if(missLogged == 1 || missLogged % 500 == 0)
            {
                printf("VKBIND| pid=%u tid=%X guest scan miss #%u key=%p "
                       "entries=%u host=%p registry=%p guests=",
                       GetCurrentProcessId(), GetCurrentThreadId(),
                       missLogged, pGuestResource,
                       static_cast<unsigned>(g_EmuNativeTextures.size()),
                       pHostTexture,
                       static_cast<const void*>(&g_EmuNativeTextures));
                for(std::size_t i = 0; i < g_EmuNativeTextures.size(); ++i)
                {
                    printf("%s%p", i ? "," : "",
                           g_EmuNativeTextures[i].pGuestResource);
                }
                printf("\n");
                fflush(stdout);
            }
        }
    }
    return pHostTexture != nullptr ? EmuNativeTextureFind(pHostTexture)
                                   : nullptr;
}

// Titles can rebuild a temporary linear header on the stack for each view,
// clearing Lock without releasing the previous host texture. Keep one live
// shell for the same guest and layout instead of allocating two images per bind.
static XTL::IDirect3DBaseTexture8* EmuFindUnbackedTexture(
    const XTL::X_D3DPixelContainer* texture)
{
    const auto layout = cxbx::d3d::CaptureRecordedTextureDescriptor(
        texture->Common, texture->Data, texture->Format, texture->Size);
    std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
    for(const auto& entry : g_EmuNativeTextures)
    {
        if(entry.pGuestResource == texture &&
           cxbx::d3d::CanReuseUnbackedLinearTexture(entry.unbackedLayout, layout) &&
           entry.pHostTexture != nullptr && EmuIsKnownHostResource(entry.pHostTexture))
        {
            return entry.pHostTexture;
        }
    }
    return nullptr;
}

// Attaches the guest identity to an existing container (Register-time).
static void EmuNativeTextureAttachGuest(
    XTL::IDirect3DBaseTexture8* pHostTexture, XTL::X_D3DResource* pGuestResource)
{
    if(pHostTexture == nullptr || pGuestResource == nullptr)
    {
        return;
    }
    const auto layout = pGuestResource->Data == 0
                            ? EmuCaptureRecordedTextureDescriptor(pGuestResource)
                            : cxbx::d3d::RecordedTextureDescriptor{};
    std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
    if(EmuNativeTexture* entry = EmuNativeTextureFind(pHostTexture))
    {
        entry->pGuestResource = pGuestResource;
        entry->unbackedLayout = layout;
    }
}

static void EmuNativeTextureForgetGuest(XTL::X_D3DResource* pGuestResource)
{
    if(pGuestResource == nullptr)
    {
        return;
    }
    if(EmuVkBindTraceEnabled())
    {
        printf("VKFORGET| guest key=%p\n", pGuestResource);
        fflush(stdout);
    }
    std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
    for(std::size_t i = 0; i < g_EmuNativeTextures.size(); ++i)
    {
        if(g_EmuNativeTextures[i].pGuestResource == pGuestResource)
        {
            g_EmuNativeTextures.erase(g_EmuNativeTextures.begin() + i);
            return;
        }
    }
}

// Creates the container for pHostTexture when missing, pre-filling level 0
// from the host texture so the first lock sees Register-time content.
// Returns null when the host texture cannot be read.
static EmuNativeTexture* EmuNativeTextureEnsure(
    XTL::IDirect3DBaseTexture8* pHostTexture)
{
    if(EmuNativeTexture* existing = EmuNativeTextureFind(pHostTexture))
    {
        return existing;
    }
    XTL::IDirect3DTexture8* pTexture8 =
        static_cast<XTL::IDirect3DTexture8*>(pHostTexture);
    XTL::D3DSURFACE_DESC description = {};
    if(FAILED(pTexture8->GetLevelDesc(0, &description)) ||
       description.Width == 0 || description.Height == 0)
    {
        return nullptr;
    }
    XTL::D3DLOCKED_RECT locked = {};
    if(FAILED(pTexture8->LockRect(0, &locked, NULL, D3DLOCK_READONLY)))
    {
        return nullptr;
    }
    EmuNativeTexture entry;
    entry.pHostTexture = pHostTexture;
    entry.Pitch = static_cast<UINT>(locked.Pitch);
    entry.Width = description.Width;
    entry.Height = description.Height;
    entry.HostFormat = static_cast<UINT>(description.Format);
    if(locked.pBits == nullptr || locked.Pitch <= 0 ||
       entry.StorageRows() > SIZE_MAX / entry.Pitch)
    {
        pTexture8->UnlockRect(0);
        return nullptr;
    }
    entry.Pixels.resize(static_cast<std::size_t>(entry.Pitch) * entry.StorageRows());
    memcpy(entry.Pixels.data(), locked.pBits, entry.Pixels.size());
    pTexture8->UnlockRect(0);
    g_EmuNativeTextures.push_back(std::move(entry));
    return &g_EmuNativeTextures.back();
}

// Adopts an already-pulled level-0 image as the container birth content
// (the mirror pull path; avoids a second host lock).
static EmuNativeTexture* EmuNativeTextureAdopt(
    XTL::IDirect3DBaseTexture8* pHostTexture, const void* pBits, UINT pitch,
    UINT width, UINT height, UINT hostFormat)
{
    if(pBits == nullptr || pitch == 0 || width == 0 || height == 0)
    {
        return nullptr;
    }
    EmuNativeTexture entry;
    entry.pHostTexture = pHostTexture;
    entry.Pitch = pitch;
    entry.Width = width;
    entry.Height = height;
    entry.HostFormat = hostFormat;
    entry.Pixels.resize(static_cast<std::size_t>(pitch) * entry.StorageRows());
    memcpy(entry.Pixels.data(), pBits, entry.Pixels.size());
    g_EmuNativeTextures.push_back(std::move(entry));
    return &g_EmuNativeTextures.back();
}

static void EmuNativeTextureForget(XTL::IDirect3DBaseTexture8* pHostTexture,
                                   const char* caller = "unknown")
{
    // Self-locking: no caller may hold the registry mutex (std::mutex is not
    // recursive).
    std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
    for(std::size_t i = 0; i < g_EmuNativeTextures.size(); ++i)
    {
        if(g_EmuNativeTextures[i].pHostTexture == pHostTexture)
        {
            if(EmuVkBindTraceEnabled())
            {
                printf("VKFORGET| host %p (%s)\n", pHostTexture, caller);
                fflush(stdout);
            }
            g_EmuNativeTextures.erase(g_EmuNativeTextures.begin() + i);
            return;
        }
    }
}

// Mutex-carrying Ensure for call sites inside __try functions (the lock
// must not live in a frame that carries SEH).
static void EmuNativeTextureEnsureThreadsafe(
    XTL::IDirect3DBaseTexture8* pHostTexture)
{
    std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
    EmuNativeTextureEnsure(pHostTexture);
}

// Stage 2: finds or creates the guest-keyed container (zero-filled plus
// slop) at the given tight pitch. Returns null when the host pointer maps
// to a container owned by a different guest resource. Callers hold the
// mutex while filling.
static EmuNativeTexture* EmuNativeTextureEnsureGuestContainer(
    XTL::IDirect3DBaseTexture8* pHostTexture, XTL::X_D3DResource* pGuestResource,
    UINT width, UINT height, UINT pitch, UINT hostFormat)
{
    std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
    EmuNativeTexture* entry = nullptr;
    const bool traceDecisions = EmuVkBindTraceEnabled();
    for(auto& candidate : g_EmuNativeTextures)
    {
        if(candidate.pGuestResource == pGuestResource)
        {
            entry = &candidate;
            break;
        }
    }
    if(entry == nullptr)
    {
        if(EmuNativeTexture* byHost = EmuNativeTextureFind(pHostTexture))
        {
            if(byHost->pGuestResource != nullptr)
            {
                // The host pointer maps to a container owned by a different
                // guest resource: never overwrite it.
                if(traceDecisions)
                {
                    printf("VKENSURE| guest=%p host=%p REJECTED owned-by=%p "
                           "size=%u\n", pGuestResource, pHostTexture,
                           byHost->pGuestResource,
                           static_cast<unsigned>(g_EmuNativeTextures.size()));
                    fflush(stdout);
                }
                return nullptr;
            }
            if(traceDecisions)
            {
                printf("VKENSURE| guest=%p host=%p SEPARATE entry for owned "
                       "host shell size=%u\n", pGuestResource, pHostTexture,
                       static_cast<unsigned>(g_EmuNativeTextures.size()));
                fflush(stdout);
            }
        }
        g_EmuNativeTextures.push_back({});
        entry = &g_EmuNativeTextures.back();
        if(traceDecisions)
        {
            printf("VKENSURE| pid=%u guest=%p host=%p CREATED "
                   "size=%u cap=%u\n", GetCurrentProcessId(),
                   pGuestResource, pHostTexture,
                   static_cast<unsigned>(g_EmuNativeTextures.size()),
                   static_cast<unsigned>(g_EmuNativeTextures.capacity()));
            fflush(stdout);
        }
    }
    // A level reload can reuse the guest header for a different allocation.
    // Rebind its container before writing any rows with the new geometry.
    entry->swizzledSource = nullptr;
    entry->swizzledDirty = false;
    if(entry->pHostTexture != pHostTexture || entry->Width != width ||
       entry->Height != height || entry->Pitch != pitch || entry->HostFormat != hostFormat)
    {
        entry->pCompressedSource = nullptr;
        entry->CompressedSourceBytes = 0;
        entry->pHostTexture = pHostTexture;
        entry->pGuestResource = pGuestResource;
        entry->HostFormat = hostFormat;
        entry->Width = width;
        entry->Height = height;
        entry->Pitch = pitch;
        entry->Pixels.resize(static_cast<std::size_t>(pitch) * entry->StorageRows());
    }
    return entry;
}

// Stage 2 pilot: fills the container GUEST-DIRECT from the Register
// conversion's validated linear rows -- the host texture is never locked
// or written. Keyed by the host pointer with the guest resource attached
// (binds and releases resolve by the guest identity).
static void EmuNativeTextureEnsureGuestFilled(
    XTL::IDirect3DBaseTexture8* pHostTexture, XTL::X_D3DResource* pGuestResource,
    const void* pRows, UINT srcPitch, UINT width, UINT height,
    UINT hostFormat, UINT bytesPerPixel)
{
    if(pHostTexture == nullptr || pGuestResource == nullptr || pRows == nullptr ||
       width == 0 || height == 0 || hostFormat == 0 || bytesPerPixel == 0)
    {
        return;
    }
    EmuNativeTexture* entry = EmuNativeTextureEnsureGuestContainer(
        pHostTexture, pGuestResource, width, height, width * bytesPerPixel,
        hostFormat);
    if(entry == nullptr)
    {
        return;
    }
    const UINT rowBytes = min(entry->Pitch, srcPitch);
    for(UINT y = 0; y < entry->StorageRows(); ++y)
    {
        memcpy(entry->Pixels.data() +
                   static_cast<std::size_t>(y) * entry->Pitch,
               static_cast<const BYTE*>(pRows) +
                   static_cast<std::size_t>(y) * srcPitch,
               rowBytes);
    }
}

// P8 C3-texture: served level-0 locks. The texture analogue of the surface
// container handoff: a granted writable full lock of level 0 is re-served
// from the container (the guest edits native bytes; commits push the rows
// back into the host texture at the shared flush points), and the bind pull
// serves the container instead of re-reading the host texture. Swizzled
// textures are excluded -- their Morton-order lock machinery owns the lock
// bytes and updates the container through its own commit path.
struct EmuTextureContainerLock
{
    XTL::X_D3DResource* pResource = nullptr;
    XTL::IDirect3DTexture8* pTexture8 = nullptr;
    XTL::IDirect3DBaseTexture8* pHostTexture = nullptr;
    bool Writable = false;
    // Set while a commit is copying this slot's rows: a registry-full steal
    // must not retire a claim whose buffer the copy is still reading.
    bool Committing = false;
    // Monotonic claim order: the registry-full steal retires the oldest.
    unsigned long ClaimSeq = 0;
};
static EmuTextureContainerLock g_EmuTextureContainerLocks[8] = {};
static unsigned long g_EmuTextureContainerLockSeq = 0;

// Lock-slot array helpers. The _Locked forms require the caller to hold
// EmuSurfaceContainerMutex(); the plain forms take it themselves.
static EmuTextureContainerLock* EmuFindTextureContainerLockLocked(
    XTL::X_D3DResource* pResource)
{
    for(auto& slot : g_EmuTextureContainerLocks)
    {
        if(slot.pResource == pResource)
        {
            return &slot;
        }
    }
    return nullptr;
}

static EmuTextureContainerLock* EmuFindTextureContainerLock(
    XTL::X_D3DResource* pResource)
{
    std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
    return EmuFindTextureContainerLockLocked(pResource);
}

static EmuTextureContainerLock* EmuFindTextureContainerLockByHostLocked(
    XTL::IDirect3DBaseTexture8* pHostTexture)
{
    for(auto& slot : g_EmuTextureContainerLocks)
    {
        if(slot.pHostTexture == pHostTexture)
        {
            return &slot;
        }
    }
    return nullptr;
}

static EmuTextureContainerLock* EmuFindTextureContainerLockByHost(
    XTL::IDirect3DBaseTexture8* pHostTexture)
{
    std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
    return EmuFindTextureContainerLockByHostLocked(pHostTexture);
}

static EmuTextureContainerLock* EmuFindFreeTextureContainerLockLocked()
{
    EmuTextureContainerLock* pRetired = nullptr;
    for(auto& slot : g_EmuTextureContainerLocks)
    {
        if(slot.pResource == nullptr)
        {
            slot.ClaimSeq = ++g_EmuTextureContainerLockSeq;
            return &slot;
        }
        if(!slot.Committing &&
           (pRetired == nullptr || slot.ClaimSeq < pRetired->ClaimSeq))
        {
            pRetired = &slot;
        }
    }
    if(pRetired == nullptr)
    {
        // Every slot is mid-commit: hand out slot 0 to preserve liveness.
        pRetired = &g_EmuTextureContainerLocks[0];
    }
    pRetired->ClaimSeq = ++g_EmuTextureContainerLockSeq;
    return pRetired;
}

static void EmuReleaseTextureContainerLockSlotLocked(
    EmuTextureContainerLock* pSlot)
{
    pSlot->pResource = nullptr;
    pSlot->pTexture8 = nullptr;
    pSlot->pHostTexture = nullptr;
    pSlot->Writable = false;
    pSlot->Committing = false;
}

static void EmuReleaseTextureContainerLockSlot(
    EmuTextureContainerLock* pSlot)
{
    std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
    EmuReleaseTextureContainerLockSlotLocked(pSlot);
}

// Pushes one outstanding served texture lock's container rows back into the
// host texture's level 0. Host textures always take level locks, so there is
// no refusal path (unlike surfaces).
// Mutex-guarded container lookup; the returned pointer is only valid while
// the registry mutex is held (the registry is a vector, so a concurrent
// claim can reallocate it).
static EmuNativeTexture* EmuAcquireTextureContainer(
    XTL::IDirect3DBaseTexture8* pHostTexture)
{
    std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
    return pHostTexture != nullptr ? EmuNativeTextureFind(pHostTexture)
                                   : nullptr;
}

// Mutex-held row copy; separate helper because the commit body carries __try.
static void EmuCommitCopyTextureRows(XTL::IDirect3DBaseTexture8* pHostTexture,
                                     void* pDstBits, LONG dstPitch)
{
    std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
    if(EmuNativeTexture* pNative = EmuNativeTextureFind(pHostTexture))
    {
        const UINT rowBytes = min(pNative->Pitch, static_cast<UINT>(dstPitch));
        for(UINT y = 0; y < pNative->StorageRows(); ++y)
        {
            memcpy(static_cast<BYTE*>(pDstBits) +
                       static_cast<std::size_t>(y) * dstPitch,
                   pNative->Pixels.data() +
                       static_cast<std::size_t>(y) * pNative->Pitch,
                   rowBytes);
        }
    }
}

// Mutex-carried slot claim for the commit body (separate helper: the commit
// body itself carries __try and must stay free of unwinding objects).
// Returns false when the slot is empty or another commit already owns it;
// the claim is held (Committing) until the copy ends.
static bool EmuClaimTextureContainerLockForCommit(
    EmuTextureContainerLock* pLock, XTL::IDirect3DTexture8** ppTexture8,
    XTL::IDirect3DBaseTexture8** ppHostTexture, bool* pWritable)
{
    std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
    if(pLock->pResource == nullptr || pLock->Committing)
    {
        return false;
    }
    *ppTexture8 = pLock->pTexture8;
    *ppHostTexture = pLock->pHostTexture;
    *pWritable = pLock->Writable;
    pLock->Committing = true;
    return true;
}

static void EmuCommitTextureContainerLock(EmuTextureContainerLock* pLock)
{
    XTL::IDirect3DTexture8* pTexture8 = nullptr;
    XTL::IDirect3DBaseTexture8* pHostTexture = nullptr;
    bool writable = false;
    if(!EmuClaimTextureContainerLockForCommit(pLock, &pTexture8,
                                              &pHostTexture, &writable))
    {
        return;
    }

    if(pTexture8 == nullptr || !writable)
    {
        EmuReleaseTextureContainerLockSlot(pLock);
        return;
    }

    XTL::D3DLOCKED_RECT locked = {};
    HRESULT hRet = D3DERR_INVALIDCALL;
    __try
    {
        hRet = pTexture8->LockRect(0, &locked, NULL, 0);
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        hRet = D3DERR_INVALIDCALL;
    }
    if(FAILED(hRet))
    {
        EmuReleaseTextureContainerLockSlot(pLock);
        return;
    }

    EmuCommitCopyTextureRows(pHostTexture, locked.pBits, locked.Pitch);
    __try
    {
        pTexture8->UnlockRect(0);
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
    }
    EmuReleaseTextureContainerLockSlot(pLock);
}

static void EmuCommitTextureContainerLock(XTL::X_D3DResource* pResource)
{
    if(pResource == NULL)
    {
        return;
    }
    if(EmuTextureContainerLock* pLock = EmuFindTextureContainerLock(pResource))
    {
        EmuCommitTextureContainerLock(pLock);
    }
}

// Mutex note: texture locks run on the guest's D3D threads like surface
// locks; the commits themselves run with the registry mutex released (the
// snapshot below hands out stable slot addresses).
static void EmuCommitTextureContainerLocks()
{
    EmuTextureContainerLock* pending[sizeof(g_EmuTextureContainerLocks) / sizeof(g_EmuTextureContainerLocks[0])];
    unsigned count = 0;
    {
        std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
        for(unsigned v = 0;
            v < sizeof(g_EmuTextureContainerLocks) / sizeof(g_EmuTextureContainerLocks[0]);
            v++)
        {
            if(g_EmuTextureContainerLocks[v].pResource != nullptr &&
               !g_EmuTextureContainerLocks[v].Committing)
            {
                pending[count++] = &g_EmuTextureContainerLocks[v];
            }
        }
    }
    for(unsigned v = 0; v < count; v++)
    {
        EmuCommitTextureContainerLock(pending[v]);
    }
}

// Guest-direct Register (Stage 2) fills only the native byte container and
// leaves the host texture an empty metadata shell. An un-modeled write path
// (level-surface locks, CopyRects into levels) drops the container so the
// bind pull falls back to the host texture -- but with an unbaked shell that
// pull samples black (Turok Evolution's frontend textures lock their level
// surfaces right after Register, so the menu/3D background came out black).
// Bake the captured bytes into the host shell before the drop: the fallback
// then reads exactly what the container held.
// Callers bake before the write lands -- the level-surface lock bakes before
// taking the lock, CopyRects bakes before the copy -- because baking after
// the write would lay the stale snapshot over the new texels.
// SEH-carrying half: lock host level 0 and copy the snapshotted rows.
// Separate from the caller so a C++ try (vector snapshot) and SEH __try
// never coexist in one function.
static void EmuBakeHostTextureRows(
    XTL::IDirect3DTexture8* pTexture8, const BYTE* pixels, UINT pitch,
    UINT rows)
{
    XTL::D3DLOCKED_RECT locked = {};
    HRESULT hRet = D3DERR_INVALIDCALL;
    __try
    {
        hRet = pTexture8->LockRect(0, &locked, NULL, 0);
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        hRet = D3DERR_INVALIDCALL;
    }
    if(FAILED(hRet) || locked.pBits == nullptr || locked.Pitch <= 0)
    {
        return;
    }
    const UINT rowBytes = min(pitch, static_cast<UINT>(locked.Pitch));
    for(UINT y = 0; y < rows; ++y)
    {
        memcpy(static_cast<BYTE*>(locked.pBits) +
                   static_cast<std::size_t>(y) * locked.Pitch,
               pixels + static_cast<std::size_t>(y) * pitch, rowBytes);
    }
    __try
    {
        pTexture8->UnlockRect(0);
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

static void EmuBakeHostTextureFromContainer(
    XTL::IDirect3DBaseTexture8* pHostTexture)
{
    if(pHostTexture == nullptr ||
       pHostTexture->GetType() != XTL::D3DRTYPE_TEXTURE)
    {
        return;
    }
    std::vector<BYTE> pixels;
    UINT containerPitch = 0;
    UINT containerHeight = 0;
    UINT containerFormat = 0;
    try
    {
        std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
        EmuNativeTexture* pNative = EmuNativeTextureFind(pHostTexture);
        if(pNative == nullptr || pNative->Pixels.empty() ||
           pNative->Pitch == 0)
        {
            return;
        }
        pNative->RefreshSwizzledLevel();
        pixels = pNative->Pixels;
        containerPitch = pNative->Pitch;
        containerHeight = pNative->Height;
        containerFormat = pNative->HostFormat;
    }
    catch(...)
    {
        return;
    }

    UINT rows = cxbx::d3d::HostTextureStorageRows(containerFormat, containerHeight);
    const std::size_t availableRows = pixels.size() / containerPitch;
    if(rows > availableRows)
    {
        rows = static_cast<UINT>(availableRows);
    }
    if(rows == 0)
    {
        return;
    }

    EmuBakeHostTextureRows(
        static_cast<XTL::IDirect3DTexture8*>(pHostTexture), pixels.data(),
        containerPitch, rows);
}

// Drops the texture container and any outstanding served lock when the host
// texture dies or an un-modeled write path (level-surface locks, CopyRects
// into levels) invalidates the captured bytes: the bind pull falls back to
// the host texture, which is authoritative.
static void EmuForgetTextureContainerState(
    XTL::IDirect3DBaseTexture8* pHostTexture)
{
    if(pHostTexture == nullptr)
    {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
        if(EmuTextureContainerLock* pLock =
               EmuFindTextureContainerLockByHostLocked(pHostTexture))
        {
            // A slot mid-commit releases itself when its copy ends; clearing
            // it here could drop whichever claim took the slot over in the
            // meantime.
            if(!pLock->Committing)
            {
                EmuReleaseTextureContainerLockSlotLocked(pLock);
            }
        }
    }
    // Takes the registry mutex itself.
    EmuNativeTextureForget(pHostTexture, "un-modeled write / host death");
}

// Re-serves a granted writable full level-0 lock from the container. Called
// only after a successful host LockRect on a non-swizzled texture, so every
// host object here is alive. Returns false when the serve was abandoned (the
// guest keeps the held host lock and its host bits).
static bool EmuServeTextureContainerFromLock(
    XTL::X_D3DResource* pResource, XTL::IDirect3DTexture8* pTexture8,
    XTL::D3DLOCKED_RECT* pLockedRect)
{
    // Registry mutations (vector claims) serialize against the bind pull,
    // commits, and the other capture paths through the shared registry
    // mutex; guest lock threads can race the render thread here.
    std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
    // A serve is already outstanding: the guest keeps editing the same
    // container view; discard the fresh host bits.
    if(EmuFindTextureContainerLockLocked(pResource) != nullptr)
    {
        EmuNativeTexture* pServed = EmuNativeTextureFind(pTexture8);
        if(pServed != nullptr)
        {
            EmuSafeHostTextureLevelUnlock(pTexture8);
            pLockedRect->pBits = pServed->Pixels.data();
            pLockedRect->Pitch = static_cast<LONG>(pServed->Pitch);
        }
        return pServed != nullptr;
    }

    XTL::D3DSURFACE_DESC description = {};
    if(FAILED(pTexture8->GetLevelDesc(0, &description)) ||
       description.Width == 0 || description.Height == 0)
    {
        return false;
    }

    // The host texture lock bits must be fully readable before seeding; see
    // the surface container for why faulting probes are not viable.
    const UINT rows = cxbx::d3d::HostTextureStorageRows(description.Format, description.Height);
    if(pLockedRect->Pitch <= 0 ||
       !EmuSpanReadable(pLockedRect->pBits, static_cast<std::size_t>(pLockedRect->Pitch) * rows))
    {
        if(EmuSurfaceContainerTraceEnabled())
        {
            printf("SURF| tex-serve tid=%X tex=0x%.08lX FALLBACK bits "
                   "unreadable\n",
                   GetCurrentThreadId(),
                   reinterpret_cast<unsigned long>(pTexture8));
            fflush(stdout);
        }
        return false;
    }

    bool freshlyClaimed = false;
    EmuNativeTexture* pNative = EmuNativeTextureFind(pTexture8);
    if(pNative == nullptr)
    {
        EmuNativeTexture entry;
        entry.pHostTexture = pTexture8;
        entry.Pitch = static_cast<UINT>(pLockedRect->Pitch);
        entry.Width = description.Width;
        entry.Height = description.Height;
        entry.HostFormat = static_cast<UINT>(description.Format);
        entry.Pixels.resize(static_cast<std::size_t>(entry.Pitch) *
                                rows +
                            EMU_SURFACE_CONTAINER_SLOP);
        g_EmuNativeTextures.push_back(std::move(entry));
        pNative = &g_EmuNativeTextures.back();
        freshlyClaimed = true;
    }
    else if(pNative->HostFormat != static_cast<UINT>(description.Format) ||
            pNative->Width != description.Width ||
            pNative->Height != description.Height ||
            pNative->Pitch != static_cast<UINT>(pLockedRect->Pitch))
    {
        pNative->HostFormat = static_cast<UINT>(description.Format);
        pNative->Width = description.Width;
        pNative->Height = description.Height;
        pNative->Pitch = static_cast<UINT>(pLockedRect->Pitch);
        pNative->Pixels.resize(static_cast<std::size_t>(pNative->Pitch) *
                                   rows +
                               EMU_SURFACE_CONTAINER_SLOP);
    }

    if(!EmuSeedSurfaceContainerSafe(
           pNative->Pixels.data(), pNative->Pitch, pLockedRect->pBits,
           pLockedRect->Pitch, rows,
           min(pNative->Pitch, static_cast<UINT>(pLockedRect->Pitch))))
    {
        if(EmuSurfaceContainerTraceEnabled())
        {
            printf("SURF| tex-serve tid=%X tex=0x%.08lX FALLBACK seed "
                   "fault\n",
                   GetCurrentThreadId(),
                   reinterpret_cast<unsigned long>(pTexture8));
            fflush(stdout);
        }
        if(freshlyClaimed)
        {
            g_EmuNativeTextures.pop_back();
        }
        return false;
    }

    EmuTextureContainerLock* pSlot = EmuFindFreeTextureContainerLockLocked();
    pSlot->pResource = pResource;
    pSlot->pTexture8 = pTexture8;
    pSlot->pHostTexture = pTexture8;
    pSlot->Writable = true;
    pSlot->Committing = false;

    // Release the host lock and hand the guest the container memory.
    EmuSafeHostTextureLevelUnlock(pTexture8);
    pLockedRect->pBits = pNative->Pixels.data();
    pLockedRect->Pitch = static_cast<LONG>(pNative->Pitch);
    if(EmuSurfaceContainerTraceEnabled())
    {
        printf("SURF| tex-serve tid=%X tex=0x%.08lX %ux%u pitch=%lu "
               "bits=0x%.08lX\n",
               GetCurrentThreadId(),
               reinterpret_cast<unsigned long>(pTexture8),
               static_cast<unsigned>(pNative->Width),
               static_cast<unsigned>(pNative->Height),
               static_cast<unsigned long>(pNative->Pitch),
               reinterpret_cast<unsigned long>(pNative->Pixels.data()));
        fflush(stdout);
    }
    return true;
}

// Re-captures level 0 into the container after an un-modeled write path
// (swizzled commit) produced fresh linear rows in the host texture.
static void EmuRefreshTextureContainerFromLock(
    XTL::IDirect3DBaseTexture8* pHostTexture, const void* pBits, LONG pitch,
    UINT width, UINT height)
{
    if(pHostTexture == nullptr || pBits == nullptr || pitch <= 0 ||
       width == 0 || height == 0)
    {
        return;
    }
    if(EmuTextureContainerLock* pOpen =
           EmuFindTextureContainerLockByHost(pHostTexture))
    {
        // A served lock is outstanding: the container holds the guest's
        // newest bytes; do not overwrite them with the host snapshot.
        (void)pOpen;
        return;
    }
    if(!EmuSpanReadable(pBits, static_cast<std::size_t>(pitch) * height))
    {
        EmuNativeTextureForget(pHostTexture, "refresh span unreadable");
        return;
    }
    std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
    if(EmuFindTextureContainerLockByHostLocked(pHostTexture) != nullptr)
    {
        // Re-check under the mutex: a serve may have claimed meanwhile.
        return;
    }
    EmuNativeTexture* pNative = EmuNativeTextureEnsure(pHostTexture);
    if(pNative == nullptr)
    {
        return;
    }
    const UINT rowBytes = min(pNative->Pitch, static_cast<UINT>(pitch));
    for(UINT y = 0; y < pNative->StorageRows() && y < height; ++y)
    {
        memcpy(pNative->Pixels.data() +
                   static_cast<std::size_t>(y) * pNative->Pitch,
               static_cast<const BYTE*>(pBits) +
                   static_cast<std::size_t>(y) * pitch,
               rowBytes);
    }
}

// P8 part 2 slice B: the native byte container for vertex/index buffers,
// the exact analogue of the texture container. Under the Vulkan backend the
// CPU-fallback draw paths read the container instead of host Lock(READONLY),
// and title vertex-buffer locks write it in place. Keyed by the host buffer
// pointer (vertex and index buffers share the registry); slice C re-keys on
// the guest resource.
//
// The registry is a fixed slot array under EmuSurfaceContainerMutex, NOT a
// vector: the surface registry converted away from a reallocating vector
// after multi-threaded churn corrupted the heap, and the buffer paths run on
// the same guest threads. Containers carry the surface container's slop
// tail: title writers overrun a locked buffer's nominal size the same way
// they overrun locked surfaces, and an exactly-sized container turned that
// into host heap corruption.
#define EMU_BUFFER_CONTAINER_SLOTS 256

struct EmuNativeBuffer
{
    void* pHostBuffer = nullptr;
    // Slice C: the GUEST wrapper pointer when known -- releases resolve by
    // it, so a recycled host buffer pointer can never alias a live
    // container.
    void* pGuestResource = nullptr;
    std::vector<BYTE> Bytes; // Size payload bytes plus the slop tail
    UINT Size = 0;
    bool Used = false;
    // Monotonic adoption order: the registry-full eviction retires the
    // oldest (eviction is harmless -- the next lock re-births the buffer).
    unsigned long ClaimSeq = 0;
};
static EmuNativeBuffer g_EmuNativeBuffers[EMU_BUFFER_CONTAINER_SLOTS] = {};
static unsigned long g_EmuNativeBufferSeq = 0;

// Caller holds EmuSurfaceContainerMutex(). The returned pointer (and its
// Bytes buffer) stays stable while the mutex is held; hand the guest memory
// only inside that window.
static EmuNativeBuffer* EmuNativeBufferFindLocked(void* pHostBuffer)
{
    for(auto& slot : g_EmuNativeBuffers)
    {
        if(slot.Used && slot.pHostBuffer == pHostBuffer)
        {
            return &slot;
        }
    }
    return nullptr;
}

// Adopts an already-locked host buffer image as the container birth content
// (the consumer lock paths and the Register fill sites). Self-locking: no
// caller may hold EmuSurfaceContainerMutex().
static void EmuNativeBufferAdopt(void* pHostBuffer, const void* pData,
                                 UINT size)
{
    if(pData == nullptr || size == 0)
    {
        return;
    }
    std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
    if(EmuNativeBuffer* existing = EmuNativeBufferFindLocked(pHostBuffer))
    {
        existing->Bytes.assign(static_cast<const BYTE*>(pData),
                               static_cast<const BYTE*>(pData) + size);
        existing->Size = size;
        existing->Bytes.resize(
            static_cast<std::size_t>(size) + EMU_SURFACE_CONTAINER_SLOP,
            EMU_SURFACE_CONTAINER_SLOP_FILL);
        return;
    }
    EmuNativeBuffer* pSlot = nullptr;
    for(auto& slot : g_EmuNativeBuffers)
    {
        if(!slot.Used)
        {
            pSlot = &slot;
            break;
        }
    }
    if(pSlot == nullptr)
    {
        // Registry full: retire the oldest container. The retired buffer's
        // next lock re-births it, so eviction only costs a host pull.
        pSlot = &g_EmuNativeBuffers[0];
        for(auto& slot : g_EmuNativeBuffers)
        {
            if(slot.ClaimSeq < pSlot->ClaimSeq)
            {
                pSlot = &slot;
            }
        }
    }
    pSlot->Used = true;
    pSlot->pHostBuffer = pHostBuffer;
    pSlot->pGuestResource = nullptr;
    pSlot->Size = size;
    pSlot->ClaimSeq = ++g_EmuNativeBufferSeq;
    pSlot->Bytes.assign(static_cast<const BYTE*>(pData),
                        static_cast<const BYTE*>(pData) + size);
    pSlot->Bytes.resize(
        static_cast<std::size_t>(size) + EMU_SURFACE_CONTAINER_SLOP,
        EMU_SURFACE_CONTAINER_SLOP_FILL);
}

// Drops a container when the host buffer dies, so a recycled pointer never
// resolves to stale bytes. Self-locking.
static void EmuNativeBufferForget(void* pHostBuffer)
{
    if(pHostBuffer == nullptr)
    {
        return;
    }
    std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
    if(EmuNativeBuffer* existing = EmuNativeBufferFindLocked(pHostBuffer))
    {
        existing->Used = false;
        existing->pHostBuffer = nullptr;
        existing->pGuestResource = nullptr;
        existing->Size = 0;
        existing->Bytes.clear();
        existing->Bytes.shrink_to_fit();
    }
}

// Slice C: attaches the GUEST wrapper identity to a buffer container so
// releases resolve by it (a recycled host pointer can never alias).
static void EmuNativeBufferAttachGuest(void* pHostBuffer,
                                       void* pGuestResource)
{
    if(pHostBuffer == nullptr || pGuestResource == nullptr)
    {
        return;
    }
    std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
    if(EmuNativeBuffer* existing = EmuNativeBufferFindLocked(pHostBuffer))
    {
        existing->pGuestResource = pGuestResource;
    }
}

static void EmuNativeBufferForgetGuest(void* pGuestResource)
{
    if(pGuestResource == nullptr)
    {
        return;
    }
    std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
    for(auto& slot : g_EmuNativeBuffers)
    {
        if(slot.Used && slot.pGuestResource == pGuestResource)
        {
            slot.Used = false;
            slot.pHostBuffer = nullptr;
            slot.pGuestResource = nullptr;
            slot.Size = 0;
            slot.Bytes.clear();
            slot.Bytes.shrink_to_fit();
            return;
        }
    }
}

// Serves a guest vertex-buffer lock from the container: base +
// OffsetToLock, bounded by the locked range (SizeToLock 0 locks to the end
// of the buffer). Returns false when no container backs the buffer or the
// range leaves it, so the caller falls back to the host lock. The mutex
// lives in this frame: the caller's body carries __try.
static bool EmuServeNativeBufferLock(void* pHostBuffer, UINT OffsetToLock,
                                     UINT SizeToLock, BYTE** ppbData)
{
    std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
    EmuNativeBuffer* native = EmuNativeBufferFindLocked(pHostBuffer);
    if(native == nullptr || OffsetToLock > native->Size ||
       (SizeToLock != 0 && OffsetToLock + SizeToLock > native->Size))
    {
        return false;
    }
    *ppbData = native->Bytes.data() + OffsetToLock;
    return true;
}

// Serves a CPU-fallback read (VSH draw paths) with the whole container view.
// Returns 0 when no container backs the buffer.
static UINT EmuServeNativeBufferBytes(void* pHostBuffer, BYTE** ppData)
{
    std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
    if(EmuNativeBuffer* native = EmuNativeBufferFindLocked(pHostBuffer))
    {
        *ppData = native->Bytes.data();
        return native->Size;
    }
    return 0;
}

static void EmuRefreshLinearTexture(XTL::IDirect3DBaseTexture8* pBaseTexture)
{
    if(pBaseTexture == nullptr)
    {
        return;
    }

    for(size_t i = 0; i < g_EmuLinearTextureRefreshes.size(); i++)
    {
        const EmuLinearTextureRefresh& entry = g_EmuLinearTextureRefreshes[i];
        if(entry.pHostTexture != pBaseTexture)
        {
            continue;
        }

        if(entry.pGuestData != nullptr &&
           !IsBadReadPtr(entry.pGuestData,
                         (size_t)entry.dwPitch * entry.dwHeight))
        {
            // With the renderer the refreshed rows land in the container, the
            // backend mirror's source; without it they are copied into the
            // device texture as before.
            if(cxbx::d3d8::HostBackendRenders())
            {
                std::lock_guard<std::mutex> lock(
                    EmuSurfaceContainerMutex());
                if(EmuNativeTexture* native = EmuNativeTextureEnsure(pBaseTexture))
                {
                    const DWORD rowBytes = entry.dwWidth * entry.dwBPP;
                    for(DWORD y = 0; y < entry.dwHeight; ++y)
                    {
                        memcpy(native->Pixels.data() +
                                   static_cast<std::size_t>(y) * native->Pitch,
                               entry.pGuestData +
                                   static_cast<std::size_t>(y) * entry.dwPitch,
                               rowBytes);
                    }
                }
                return;
            }
            EmuCopyLinearTexture(static_cast<XTL::IDirect3DTexture8*>(pBaseTexture),
                                 entry.pGuestData, entry.dwPitch,
                                 entry.dwWidth, entry.dwHeight, entry.dwBPP);
        }
        return;
    }
}

static void EmuConfigureLinearTextureCoordinates(
    DWORD stage, XTL::IDirect3DBaseTexture8* baseTexture)
{
    static bool linearStages[4] = {};
    if(stage >= 4 || g_pD3DDevice8 == nullptr)
    {
        return;
    }

    const auto* linearTexture = EmuLinearTextureLayout(baseTexture);
    // Shadow coordinates are scaled after projection by the fragment shader.
    if(linearTexture && linearTexture->shadowMap)
    {
        linearTexture = nullptr;
    }

    if(linearTexture == nullptr && !linearStages[stage])
    {
        return;
    }

    XTL::D3DMATRIX transform = {};
    transform.m[0][0] = 1.0f;
    transform.m[1][1] = 1.0f;
    transform.m[2][2] = 1.0f;
    transform.m[3][3] = 1.0f;
    DWORD flags = XTL::D3DTTFF_DISABLE;
    if(linearTexture != nullptr && linearTexture->dwWidth != 0 &&
       linearTexture->dwHeight != 0)
    {
        transform.m[0][0] = 1.0f / static_cast<float>(linearTexture->dwWidth);
        transform.m[1][1] = 1.0f / static_cast<float>(linearTexture->dwHeight);
        flags = XTL::D3DTTFF_COUNT2;
        linearStages[stage] = true;
    }
    else
    {
        linearStages[stage] = false;
    }

    g_pD3DDevice8->SetTransform(
        static_cast<XTL::D3DTRANSFORMSTATETYPE>(16 + stage), &transform);
    g_pD3DDevice8->SetTextureStageState(
        stage, XTL::D3DTSS_TEXTURETRANSFORMFLAGS, flags);
}

// Titles (guest D3DX in particular) also upload swizzled texels through
// GetSurfaceLevel + Surface::LockRect, which bypasses the texture-lock
// tracking above. Remember which host surfaces belong to a tracked swizzled
// texture so the surface-lock path can mark the level dirty too.
// Slice C: the link also records the GUEST texture pointer -- the stable
// identity SetRenderTarget resolves for the backend's RT/shadow keys.
struct EmuSwizzledSurfaceLink
{
    XTL::IDirect3DSurface8* pHostSurface;
    XTL::IDirect3DBaseTexture8* pHostTexture;
    DWORD dwLevel;
    void* pGuestTexture;
    XTL::X_D3DResource* retainedOwner;
};
static std::vector<EmuSwizzledSurfaceLink> g_EmuSwizzledSurfaceLinks;

static void EmuLinkSwizzledSurface(XTL::IDirect3DSurface8* pHostSurface,
                                   XTL::IDirect3DBaseTexture8* pHostTexture,
                                   DWORD dwLevel,
                                   void* pGuestTexture = nullptr)
{
    if(pHostSurface == nullptr || pHostTexture == nullptr)
        return;
    // Texture::GetSurfaceLevel creates a fresh native wrapper per call.
    // Native surfaces share level storage, but the emulator also needs
    // the parent wrapper to survive until the last surface reference.
    // Registered headers may be temporary guest memory. Only retain a
    // parent whose lifetime is managed by the emulator.
    auto* owner = static_cast<XTL::X_D3DResource*>(pGuestTexture);
    if(std::find(g_EmuOwnedGuestResources.begin(), g_EmuOwnedGuestResources.end(), owner) !=
       g_EmuOwnedGuestResources.end())
        pHostTexture->AddRef();
    else
        owner = nullptr;
    g_EmuSwizzledSurfaceLinks.push_back(
        { pHostSurface, pHostTexture, dwLevel, pGuestTexture, owner });
}

static const EmuSwizzledSurfaceLink* EmuFindSwizzledSurfaceLink(
    XTL::IDirect3DSurface8* pHostSurface)
{
    if(pHostSurface == nullptr)
        return nullptr;
    for(const auto& link : g_EmuSwizzledSurfaceLinks)
    {
        if(link.pHostSurface == pHostSurface)
            return &link;
    }
    return nullptr;
}

static void* EmuRenderTargetKey(XTL::X_D3DSurface* surface)
{
    // GetSurfaceLevel can return a fresh wrapper for every pass. Level zero
    // belongs to the texture and must survive the wrapper's final Release.
    const auto* link = EmuFindSwizzledSurfaceLink(surface->EmuSurface8);
    if(link && link->dwLevel == 0 && link->pGuestTexture)
    {
        return link->pGuestTexture;
    }
    return surface;
}

static void EmuCommitSwizzledTexture(XTL::IDirect3DBaseTexture8* pBaseTexture);

// CopyRects (or any host blit) into a texture's level surface updates the
// host texture behind the container's back. Bake the capture into the host
// texture and drop it so the bind pull falls back to the authoritative host
// texture -- unless a served lock is outstanding, in which case the container
// stays authoritative. Callers run this BEFORE the copy writes the level:
// the bake locks that very level, and baking afterwards would lay the stale
// snapshot over the copied region.
static void EmuInvalidateTextureContainerForSurface(
    XTL::IDirect3DSurface8* pLevelHostSurface)
{
    const EmuSwizzledSurfaceLink* pLink =
        EmuFindSwizzledSurfaceLink(pLevelHostSurface);
    if(pLink == nullptr)
    {
        return;
    }
    if(EmuFindTextureContainerLockByHost(pLink->pHostTexture) != nullptr)
    {
        return;
    }
    if(pLink->dwLevel == 0)
    {
        if(auto* info = EmuFindSwizzledTexture(pLink->pHostTexture);
           info != nullptr && info->bTiledGuestLevel)
        {
            EmuCommitSwizzledTexture(pLink->pHostTexture);
            info->bTiledGuestLevel = false;
        }
    }
    EmuBakeHostTextureFromContainer(pLink->pHostTexture);
    EmuForgetTextureContainerState(pLink->pHostTexture);
}

// Texel width of the host formats a registered linear texture can take.
static DWORD EmuHostFormatTexelBytes(XTL::D3DFORMAT format)
{
    switch(format)
    {
        case XTL::D3DFMT_A8R8G8B8:
        case XTL::D3DFMT_X8R8G8B8:
            return 4;
        case XTL::D3DFMT_R5G6B5:
        case XTL::D3DFMT_X1R5G5B5:
        case XTL::D3DFMT_A1R5G5B5:
        case XTL::D3DFMT_A4R4G4B4:
        case XTL::D3DFMT_A8L8:
        case XTL::D3DFMT_V8U8:
            return 2;
        case XTL::D3DFMT_P8:
        case XTL::D3DFMT_L8:
        case XTL::D3DFMT_A8:
            return 1;
        default:
            return 0; // not a plain linear texel format
    }
}

// CopyRects reached the host level 0 of a registered linear texture. The
// bind rebuilds that texture from the guest block (its live source), so the
// copied texels must reach the block as well or the next bind discards them.
// Only the copied rects are mirrored: texels the title streamed straight
// into the block since the last bind stay untouched. Locks serve the block
// directly (EmuServeLinearTrackedLock); a copy has no memory to hand out,
// so it writes the host level and this follows behind.
static void EmuMirrorCopiedRectsToTrackedLinear(
    XTL::IDirect3DSurface8* pHostSource, XTL::IDirect3DSurface8* pHostDestination,
    CONST RECT* pSourceRectsArray, UINT cRects, CONST POINT* pDestPointsArray)
{
    if(pHostSource == NULL || pHostDestination == NULL ||
       (cRects != 0 && (pSourceRectsArray == NULL || pDestPointsArray == NULL)))
    {
        return;
    }
    const EmuSwizzledSurfaceLink* pLink =
        EmuFindSwizzledSurfaceLink(pHostDestination);
    if(pLink == nullptr || pLink->dwLevel != 0)
    {
        return;
    }
    const EmuLinearTextureRefresh* entry =
        EmuLinearTrackedEntry(pLink->pHostTexture);
    if(entry == nullptr)
    {
        return;
    }

    // Only POD locals below: nothing may unwind through the __try.
    XTL::D3DSURFACE_DESC source = {};
    XTL::D3DSURFACE_DESC destination = {};
    XTL::D3DLOCKED_RECT locked = {};
    __try
    {
        if(pLink->pHostTexture->GetType() != XTL::D3DRTYPE_TEXTURE ||
           FAILED(pHostSource->GetDesc(&source)) ||
           FAILED(pHostDestination->GetDesc(&destination)) ||
           EmuHostFormatTexelBytes(destination.Format) != entry->dwBPP)
        {
            return;
        }
        if(!EmuLockSurfaceForRead(pHostDestination, &locked) ||
           locked.pBits == NULL)
        {
            return;
        }
        // NULL rects mean one whole-surface copy to (0, 0).
        const UINT count = cRects == 0 ? 1 : cRects;
        for(UINT i = 0; i < count; ++i)
        {
            RECT rect = { 0, 0, (LONG)source.Width, (LONG)source.Height };
            POINT point = { 0, 0 };
            if(cRects != 0)
            {
                rect = pSourceRectsArray[i];
                point = pDestPointsArray[i];
            }
            if(rect.left < 0 || rect.top < 0 || point.x < 0 || point.y < 0)
            {
                continue;
            }
            // Stay inside both the host level and the guest block.
            const LONG width = min(min(rect.right - rect.left,
                                       (LONG)entry->dwWidth - point.x),
                                   (LONG)destination.Width - point.x);
            const LONG rows = min(min(rect.bottom - rect.top,
                                      (LONG)entry->dwHeight - point.y),
                                  (LONG)destination.Height - point.y);
            if(width <= 0 || rows <= 0)
            {
                continue;
            }
            for(LONG y = 0; y < rows; ++y)
            {
                memcpy(const_cast<BYTE*>(entry->pGuestData) +
                           (static_cast<std::size_t>(point.y) + y) *
                               entry->dwPitch +
                           static_cast<std::size_t>(point.x) * entry->dwBPP,
                       static_cast<const BYTE*>(locked.pBits) +
                           (static_cast<std::size_t>(point.y) + y) * locked.Pitch +
                           static_cast<std::size_t>(point.x) * entry->dwBPP,
                       static_cast<std::size_t>(width) * entry->dwBPP);
            }
        }
        EmuSafeHostSurfaceUnlock(pHostDestination);
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

// Unswizzle every dirty level in place, while the host lock that received the
// title's Morton-order write is still held.
// One-shot upload of the guest's Data-pointer Morton block into host level 0,
// for textures whose texels arrived through the resource Data pointer (native
// guest D3DX / XGraphics) rather than a LockRect wrapper.
static void EmuCommitGuestSwizzledData(EmuSwizzledTextureInfo* info)
{
    if(info->pGuestData == nullptr || info->bGuestCommitted || info->bLockPathUsed)
        return;

    auto* texture = static_cast<XTL::IDirect3DTexture8*>(info->pHostTexture);
    XTL::D3DLOCKED_RECT lock;
    __try
    {
        if(FAILED(texture->LockRect(0, &lock, NULL, 0)))
            return;

        RECT sourceRect = { 0, 0, 0, 0 };
        POINT destinationPoint = { 0, 0 };
        XTL::EmuXGUnswizzleRect(info->pGuestData, info->dwWidth, info->dwHeight, 1,
                                lock.pBits, lock.Pitch, sourceRect,
                                destinationPoint, info->dwBPP);
        texture->UnlockRect(0);
        info->bGuestCommitted = true;

        // Level 0's linear rows are the container's capture domain.
        EmuRefreshTextureContainerFromLock(info->pHostTexture, lock.pBits,
                                           lock.Pitch, info->dwWidth,
                                           info->dwHeight);

        if(EmuD3DTexTraceEnabled())
        {
            printf("TEX| commit guest-data host=0x%.08lX %lux%lu bpp=%lu data=0x%.08lX\n",
                   reinterpret_cast<unsigned long>(info->pHostTexture),
                   static_cast<unsigned long>(info->dwWidth),
                   static_cast<unsigned long>(info->dwHeight),
                   static_cast<unsigned long>(info->dwBPP),
                   reinterpret_cast<unsigned long>(info->pGuestData));
        }
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

static void EmuCommitSwizzledTexture(XTL::IDirect3DBaseTexture8* pBaseTexture)
{
    EmuSwizzledTextureInfo* info = EmuFindSwizzledTexture(pBaseTexture);
    if(info == nullptr)
        return;

    EmuCommitGuestSwizzledData(info);

    if(info->dwDirtyLevels == 0)
        return;

    auto* texture = static_cast<XTL::IDirect3DTexture8*>(info->pHostTexture);
    for(DWORD level = 0; level < EMU_SWIZZLED_TEXTURE_MAX_LEVELS; ++level)
    {
        if((info->dwDirtyLevels & (1u << level)) == 0)
            continue;

        const EmuSwizzledTextureLevelLock& lock = info->Levels[level];
        XTL::D3DSURFACE_DESC description;
        if(lock.pBits == nullptr || FAILED(texture->GetLevelDesc(level, &description)))
            continue;

        const DWORD width = description.Width;
        const DWORD height = description.Height;
        const DWORD rowBytes = width * info->dwBPP;
        if(rowBytes == 0 || height == 0)
            continue;

        // The title wrote the contiguous Morton block through the row
        // pointers the host lock reports; gather it back before unswizzling
        // over the same memory.
        std::vector<BYTE> morton(static_cast<std::size_t>(rowBytes) * height);
        for(DWORD y = 0; y < height; ++y)
        {
            std::memcpy(&morton[static_cast<std::size_t>(y) * rowBytes],
                        static_cast<const BYTE*>(lock.pBits) +
                            static_cast<std::size_t>(y) * lock.Pitch,
                        rowBytes);
        }

        RECT sourceRect = { 0, 0, 0, 0 };
        POINT destinationPoint = { 0, 0 };
        XTL::EmuXGUnswizzleRect(morton.data(), width, height, 1, lock.pBits,
                                lock.Pitch, sourceRect, destinationPoint,
                                info->dwBPP);

        // Level 0's unswizzled rows are the container's capture domain.
        if(level == 0)
        {
            EmuRefreshTextureContainerFromLock(info->pHostTexture, lock.pBits,
                                               lock.Pitch, width, height);
        }

        if(EmuD3DTexTraceEnabled())
        {
            printf("TEX| commit swizzled host=0x%.08lX level=%lu %lux%lu pitch=%ld rowBytes=%lu bpp=%lu\n",
                   reinterpret_cast<unsigned long>(info->pHostTexture),
                   static_cast<unsigned long>(level),
                   static_cast<unsigned long>(width), static_cast<unsigned long>(height),
                   static_cast<long>(lock.Pitch), static_cast<unsigned long>(rowBytes),
                   static_cast<unsigned long>(info->dwBPP));

            char tempDir[MAX_PATH];
            char path[MAX_PATH];
            if(info->dwBPP == 4 && GetTempPathA(MAX_PATH, tempDir) != 0)
            {
                CreateDirectoryA((std::string(tempDir) + "cxbx_tex").c_str(), NULL);
                sprintf(path, "%scxbx_tex\\swz_%08lX_L%lu.bmp", tempDir,
                        reinterpret_cast<unsigned long>(info->pHostTexture),
                        static_cast<unsigned long>(level));
                EmuD3DWriteBmp(path, width, height, lock.Pitch, lock.pBits,
                               XTL::D3DFMT_A8R8G8B8);
            }
        }
    }

    info->dwDirtyLevels = 0;
}

// A full tiled write to a swizzled level and a subsequent read through
// either interface share the texture's Morton-order storage. Converting
// that storage to host rows is deferred until the next sampling operation.
static bool EmuMapTiledGuestLevel(XTL::IDirect3DBaseTexture8* texture,
                                  DWORD data, XTL::D3DLOCKED_RECT* locked, bool readOnly)
{
    auto* info = EmuFindSwizzledTexture(texture);
    if(info == nullptr || info->pGuestData == nullptr || locked == nullptr ||
       reinterpret_cast<DWORD>(info->pGuestData) != data ||
       info->bLockPathUsed || (readOnly && !info->bTiledGuestLevel))
    {
        return false;
    }
    const auto pitch = static_cast<std::uint64_t>(info->dwWidth) * info->dwBPP;
    if(pitch == 0 || info->dwHeight == 0 || pitch > info->dwGuestSize / info->dwHeight)
    {
        return false;
    }
    if(!readOnly)
    {
        info->bTiledGuestLevel = true;
        info->bGuestCommitted = false;
    }
    locked->Pitch = static_cast<LONG>(pitch);
    locked->pBits = info->pGuestData;
    return true;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_CreateTexture2
// ******************************************************************
XTL::X_D3DResource* WINAPI XTL::EmuIDirect3DDevice8_CreateTexture2(
    UINT Width,
    UINT Height,
    UINT Depth,
    UINT Levels,
    DWORD Usage,
    D3DFORMAT Format,
    D3DRESOURCETYPE D3DResource)
{
    D3D_TRACE("CreateTexture2");

    // The 5849 header inlines CreateCubeTexture/CreateVolumeTexture down to
    // this entry, so the resource type must be honoured here: a cube
    // request creates the host cube (and its guest wrapper with
    // EmuCubeTexture8) rather than a plain 2D texture.
    if(D3DResource == XTL::D3DRTYPE_CUBETEXTURE)
    {
        X_D3DCubeTexture* pCube = NULL;
        if(SUCCEEDED(EmuIDirect3DDevice8_CreateCubeTexture(
               Width, Levels, Usage, Format, D3DPOOL_MANAGED, &pCube)) &&
           pCube != NULL)
        {
            return pCube;
        }
        return NULL;
    }
    if(D3DResource == XTL::D3DRTYPE_VOLUMETEXTURE)
    {
        // 5849 inlines CreateVolumeTexture here the same way.
        X_D3DVolumeTexture* pVolume = NULL;
        if(SUCCEEDED(EmuIDirect3DDevice8_CreateVolumeTexture(
               Width, Height, Depth, Levels, Usage, Format, D3DPOOL_MANAGED,
               &pVolume)) &&
           pVolume != NULL)
        {
            return pVolume;
        }
        return NULL;
    }

    X_D3DTexture* pTexture;

    EmuIDirect3DDevice8_CreateTexture(Width, Height, Levels, Usage, Format, D3DPOOL_MANAGED, &pTexture);

    return pTexture;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_CreateTexture
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_CreateTexture(
    UINT Width,
    UINT Height,
    UINT Levels,
    DWORD Usage,
    D3DFORMAT Format,
    D3DPOOL Pool,
    X_D3DTexture** ppTexture)
{
    D3D_TRACE("CreateTexture");
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_CreateTexture\n"
               "(\n"
               "   Width               : 0x%.08X\n"
               "   Height              : 0x%.08X\n"
               "   Levels              : 0x%.08X\n"
               "   Usage               : 0x%.08X\n"
               "   Format              : 0x%.08X\n"
               "   Pool                : 0x%.08X\n"
               "   ppTexture           : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Width, Height, Levels, Usage, Format, Pool, ppTexture);
    }
#endif

    // Convert Format (Xbox->PC)
    D3DFORMAT PCFormat = EmuXB2PC_D3DFormat(Format);

    // On Xbox any surface can back a render target or depth buffer -- there is
    // no separate render-target resource class. A title that renders to a
    // texture (Turok Evolution's world passes create 512x512 RENDERTARGET
    // colour and DEPTHSTENCIL depth textures) hands that intent in through
    // Usage. Historically this wrapper discarded it, forced D3DPOOL_MANAGED,
    // and rewrote depth formats to X8R8G8B8; the resulting surface then failed
    // SetRenderTarget's host usage check and the world pass silently painted
    // the back buffer instead. Honour the usage for these resources: create
    // them with the matching host usage in D3DPOOL_DEFAULT and keep the real
    // depth format, so GetSurfaceLevel hands SetRenderTarget a surface the host
    // runtime accepts. Ordinary textures are untouched.
    // Runtime kill-switch for A/B diagnosis: CXBX_NO_RT_TEXTURES falls back to
    // the historical managed/usage-0/depth->X8R8G8B8 behavior so a regression
    // can be bisected without a rebuild.
    static int s_RenderResourceGate = -1;
    if(s_RenderResourceGate < 0)
        s_RenderResourceGate = EmuD3DEnvironmentEnabled("CXBX_NO_RT_TEXTURES") ? 0 : 1;
    // LIN_AL8 is uploaded through LockRect. A host render target would
    // reject the lock and the guest would lose access to its byte plane.
    // Big Mutha Truckers fills its one-level swizzled ARGB targets by CPU.
    // Keep those lockable without changing depth or other color formats.
    const bool cpuUpload = Format == 0x06 && Levels == 1 && cxbx::runtime::Current().profile.lockableArgbTargets;
    const bool bWantRenderTarget = s_RenderResourceGate && Format != 0x1B && !cpuUpload &&
                                   (Usage & static_cast<DWORD>(D3DUSAGE_RENDERTARGET)) != 0;
    const bool bWantDepthStencil = s_RenderResourceGate &&
                                   (Usage & static_cast<DWORD>(D3DUSAGE_DEPTHSTENCIL)) != 0;
    const bool bRenderResource = bWantRenderTarget || bWantDepthStencil;

    // TODO: HACK: Devices that don't support this should somehow emulate it!
    if(PCFormat == D3DFMT_D16 && !bRenderResource)
    {
        printf("*Warning* D3DFMT_16 is an unsupported texture format!\n");
        PCFormat = D3DFMT_X8R8G8B8;
    }
    else if(PCFormat == D3DFMT_D24S8 && !bRenderResource)
    {
        printf("*Warning* D3DFMT_D24S8 is an unsupported texture format!\n");
        PCFormat = D3DFMT_X8R8G8B8;
    }
    else if(PCFormat == D3DFMT_YUY2)
    {
        // cache the overlay size
        g_dwOverlayW = Width;
        g_dwOverlayH = Height;
    }

    HRESULT hRet;

    if(PCFormat != D3DFMT_YUY2 || g_bSupportsYUY2)
    {
        EmuAdjustPower2(&Width, &Height);

        *ppTexture = new X_D3DTexture();
        EmuRememberOwnedGuestResource(*ppTexture);

        const DWORD HostUsage = bWantDepthStencil   ? D3DUSAGE_DEPTHSTENCIL
                                : bWantRenderTarget ? D3DUSAGE_RENDERTARGET
                                                    : 0;
        const D3DPOOL HostPool = bRenderResource ? D3DPOOL_DEFAULT
                                                 : D3DPOOL_MANAGED;

        // ******************************************************************
        // * apply to the native device
        // ******************************************************************
        __try
        {
            hRet = g_pD3DDevice8->CreateTexture(
                Width, Height, Levels,
                HostUsage,
                PCFormat, HostPool, &((*ppTexture)->EmuTexture8));
        }
        __except(EXCEPTION_EXECUTE_HANDLER)
        {
            hRet = D3DERR_INVALIDCALL;
        }

        // A host device that cannot supply this depth/render-target format
        // falls back to the historical managed texture (blank, but present)
        // rather than leaving the title with an unbacked resource. The depth
        // format degrades to X8R8G8B8 as before; a colour render target keeps
        // its format and only loses the DEFAULT-pool render-target usage.
        if(bRenderResource && (FAILED(hRet) || (*ppTexture)->EmuTexture8 == NULL))
        {
            EmuWarning("CreateTexture: host rejected %s texture %ux%u fmt=%d (0x%.08X); "
                       "falling back to managed",
                       bWantDepthStencil ? "depth-stencil" : "render-target",
                       Width, Height, PCFormat, hRet);

            const D3DFORMAT FallbackFormat = bWantDepthStencil ? D3DFMT_X8R8G8B8 : PCFormat;
            (*ppTexture)->EmuTexture8 = NULL;
            __try
            {
                hRet = g_pD3DDevice8->CreateTexture(
                    Width, Height, Levels,
                    0,
                    FallbackFormat, D3DPOOL_MANAGED, &((*ppTexture)->EmuTexture8));
            }
            __except(EXCEPTION_EXECUTE_HANDLER)
            {
                hRet = D3DERR_INVALIDCALL;
            }
        }

        if(FAILED(hRet))
            printf("*Warning* CreateTexture FAILED\n");

        DWORD dwSwizzledBPP = 0;
        const bool bSwizzled =
            !bRenderResource &&
            SUCCEEDED(hRet) && (*ppTexture)->EmuTexture8 != NULL &&
            EmuXboxFormatIsSwizzled(static_cast<DWORD>(Format), &dwSwizzledBPP);
        if(bSwizzled)
        {
            // Build a guest-visible Xbox texture header. A title's native
            // D3DX/XGraphics upload reads the dimensions from Format and
            // writes its Morton-order texels through Data without any
            // LockRect; leaving these fields zero silently discards every
            // skin/menu image such a title loads (NestopiaX 1.3).
            DWORD dwLog2W = 0, dwLog2H = 0;
            while((1u << dwLog2W) < Width)
                dwLog2W++;
            while((1u << dwLog2H) < Height)
                dwLog2H++;

            DWORD dwLevelCount = Levels;
            if(dwLevelCount == 0)
            {
                dwLevelCount = 1;
                while((Width >> dwLevelCount) > 0 || (Height >> dwLevelCount) > 0)
                    dwLevelCount++;
            }

            DWORD dwGuestSize = 0;
            for(DWORD level = 0; level < dwLevelCount; ++level)
            {
                const DWORD w = max(1u, Width >> level);
                const DWORD h = max(1u, Height >> level);
                dwGuestSize += w * h * dwSwizzledBPP;
            }

            BYTE* pGuestData = static_cast<BYTE*>(_aligned_malloc(dwGuestSize, 128));
            if(pGuestData != NULL)
                ZeroMemory(pGuestData, dwGuestSize);

            (*ppTexture)->Common = X_D3DCOMMON_TYPE_TEXTURE | X_D3DCOMMON_D3DCREATED | 1;
            (*ppTexture)->Data = reinterpret_cast<DWORD>(pGuestData);
            (*ppTexture)->Format =
                X_D3DFORMAT_DMACHANNEL_A | (2u << X_D3DFORMAT_DIMENSION_SHIFT) |
                ((static_cast<DWORD>(Format) & 0xFF) << X_D3DFORMAT_FORMAT_SHIFT) |
                (dwLevelCount << X_D3DFORMAT_MIPMAP_SHIFT) |
                (dwLog2W << X_D3DFORMAT_USIZE_SHIFT) |
                (dwLog2H << X_D3DFORMAT_VSIZE_SHIFT);
            (*ppTexture)->Size = 0; // power-of-2 swizzled: dims live in Format

            g_EmuSwizzledTextures.push_back(
                { (*ppTexture)->EmuTexture8, dwSwizzledBPP, 0, {}, pGuestData, dwGuestSize, Width, Height, false, false });
        }

        DWORD linearBPP = 0;
        // The native D16 and D24S8 formats do not distinguish linear from
        // swizzled shadow maps. Keep the guest layout for projected sampling.
        if(bWantDepthStencil && SUCCEEDED(hRet) && (Format == 0x30 || Format == 0x2E))
        {
            linearBPP = Format == 0x30 ? 2 : 4; // LIN_D16 or LIN_D24S8
            EmuTrackLinearTexture((*ppTexture)->EmuTexture8, nullptr,
                                  Width * linearBPP, Width, Height, linearBPP, false, true);
        }
        else if(!bRenderResource && SUCCEEDED(hRet) && (*ppTexture)->EmuTexture8 != NULL &&
                EmuXboxFormatIsLinear(static_cast<DWORD>(Format), &linearBPP))
        {
            EmuTrackLinearTexture((*ppTexture)->EmuTexture8, nullptr,
                                  Width * linearBPP, Width, Height, linearBPP, Format == 0x1B);
        }

        if(SUCCEEDED(hRet))
        {
            if(bRenderResource)
                (*ppTexture)->Common = DWORD{X_D3DCOMMON_TYPE_TEXTURE} | DWORD{X_D3DCOMMON_D3DCREATED} | 1u;
            EmuRememberHostResource((*ppTexture)->EmuTexture8);
        }

        if(EmuD3DTexTraceEnabled())
        {
            printf("TEX| create host=0x%.08lX %ux%u levels=%u xfmt=0x%02lX swizzled=%d status=0x%.08lX\n",
                   reinterpret_cast<unsigned long>(
                       SUCCEEDED(hRet) ? (*ppTexture)->EmuTexture8 : NULL),
                   Width, Height, Levels, static_cast<unsigned long>(Format),
                   bSwizzled ? 1 : 0, static_cast<unsigned long>(hRet));
        }
    }
    else
    {
        // If YUY2 is not supported in hardware, we'll actually mark this as a special fake texture (set highest bit)
        *ppTexture = EmuCreateYuy2Texture(Width, Height);
        hRet = (*ppTexture != NULL) ? D3D_OK : E_OUTOFMEMORY;
    }

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_CreateVolumeTexture
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_CreateVolumeTexture(
    UINT Width,
    UINT Height,
    UINT Depth,
    UINT Levels,
    DWORD Usage,
    D3DFORMAT Format,
    D3DPOOL Pool,
    X_D3DVolumeTexture** ppVolumeTexture)
{
    D3D_TRACE("CreateVolumeTexture");
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_CreateVolumeTexture\n"
               "(\n"
               "   Width               : 0x%.08X\n"
               "   Height              : 0x%.08X\n"
               "   Depth               : 0x%.08X\n"
               "   Levels              : 0x%.08X\n"
               "   Usage               : 0x%.08X\n"
               "   Format              : 0x%.08X\n"
               "   Pool                : 0x%.08X\n"
               "   ppVolumeTexture     : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Width, Height, Depth, Levels, Usage, Format, Pool, ppVolumeTexture);
    }
#endif

    // Convert Format (Xbox->PC)
    D3DFORMAT PCFormat = EmuXB2PC_D3DFormat(Format);

    // TODO: HACK: Devices that don't support this should somehow emulate it!
    if(PCFormat == D3DFMT_D16)
    {
        printf("*Warning* D3DFMT_16 is an unsupported texture format!\n");
        PCFormat = D3DFMT_X8R8G8B8;
    }
    else if(PCFormat == D3DFMT_P8)
    {
        printf("*Warning* D3DFMT_P8 is an unsupported texture format!\n");
        PCFormat = D3DFMT_X8R8G8B8;
    }
    else if(PCFormat == D3DFMT_D24S8)
    {
        printf("*Warning* D3DFMT_D24S8 is an unsupported texture format!\n");
        PCFormat = D3DFMT_X8R8G8B8;
    }
    else if(PCFormat == D3DFMT_YUY2)
    {
        // cache the overlay size
        g_dwOverlayW = Width;
        g_dwOverlayH = Height;
    }

    HRESULT hRet;

    if(PCFormat != D3DFMT_YUY2 || g_bSupportsYUY2)
    {
        EmuAdjustPower2(&Width, &Height);

        *ppVolumeTexture = new X_D3DVolumeTexture();
        EmuRememberOwnedGuestResource(*ppVolumeTexture);

        // ******************************************************************
        // * apply to the native device
        // ******************************************************************
        hRet = g_pD3DDevice8->CreateVolumeTexture(
            Width, Height, Depth, Levels,
            0, // TODO: Xbox Allows a border to be drawn (maybe hack this in software ;[)
            PCFormat, D3DPOOL_MANAGED, &((*ppVolumeTexture)->EmuVolumeTexture8));

        if(SUCCEEDED(hRet) && (*ppVolumeTexture)->EmuVolumeTexture8 != NULL)
        {
            // SetTexture resolves the host object through the base-texture
            // member; without it a bound volume reads as an unbound stage.
            (*ppVolumeTexture)->EmuBaseTexture8 =
                (*ppVolumeTexture)->EmuVolumeTexture8;
        }

        if(FAILED(hRet))
            printf("*Warning* CreateVolumeTexture FAILED\n");
    }
    else
    {
        // If YUY2 is not supported in hardware, we'll actually mark this as a special fake texture (set highest bit)
        *ppVolumeTexture = (X_D3DVolumeTexture*)((uint32)(new uint08[g_dwOverlayW * g_dwOverlayH * 2]) | 0x80000000);

        hRet = D3D_OK;
    }

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_CreateCubeTexture
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_CreateCubeTexture(
    UINT EdgeLength,
    UINT Levels,
    DWORD Usage,
    D3DFORMAT Format,
    D3DPOOL Pool,
    X_D3DCubeTexture** ppCubeTexture)
{
    D3D_TRACE("CreateCubeTexture");
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_CreateCubeTexture\n"
               "(\n"
               "   EdgeLength          : 0x%.08X\n"
               "   Levels              : 0x%.08X\n"
               "   Usage               : 0x%.08X\n"
               "   Format              : 0x%.08X\n"
               "   Pool                : 0x%.08X\n"
               "   ppCubeTexture       : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), EdgeLength, Levels, Usage, Format, Pool, ppCubeTexture);
    }
#endif

    // Convert Format (Xbox->PC)
    D3DFORMAT PCFormat = EmuXB2PC_D3DFormat(Format);

    // TODO: HACK: Devices that don't support this should somehow emulate it!
    if(PCFormat == D3DFMT_D16)
    {
        printf("*Warning* D3DFMT_16 is an unsupported texture format!\n");
        PCFormat = D3DFMT_X8R8G8B8;
    }
    else if(PCFormat == D3DFMT_P8)
    {
        printf("*Warning* D3DFMT_P8 is an unsupported texture format!\n");
        PCFormat = D3DFMT_X8R8G8B8;
    }
    else if(PCFormat == D3DFMT_D24S8)
    {
        printf("*Warning* D3DFMT_D24S8 is an unsupported texture format!\n");
        PCFormat = D3DFMT_X8R8G8B8;
    }
    else if(PCFormat == D3DFMT_YUY2)
    {
        EmuCleanup("YUV not supported for cube textures");
    }

    *ppCubeTexture = new X_D3DCubeTexture();
    EmuRememberOwnedGuestResource(*ppCubeTexture);

    // ******************************************************************
    // * apply to the native device
    // ******************************************************************
    HRESULT hRet = g_pD3DDevice8->CreateCubeTexture(
        EdgeLength, Levels,
        0, // TODO: Xbox Allows a border to be drawn (maybe hack this in software ;[)
        PCFormat, D3DPOOL_MANAGED, &((*ppCubeTexture)->EmuCubeTexture8));

    if(SUCCEEDED(hRet) && (*ppCubeTexture)->EmuCubeTexture8 != NULL)
    {
        // SetTexture resolves the host object through the base-texture
        // member; without it a bound cube reads as an unbound stage.
        (*ppCubeTexture)->EmuBaseTexture8 =
            (*ppCubeTexture)->EmuCubeTexture8;
    }

    if(FAILED(hRet))
        printf("*Warning* CreateCubeTexture FAILED\n");

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_CreateIndexBuffer
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_CreateIndexBuffer(
    UINT Length,
    DWORD Usage,
    D3DFORMAT Format,
    D3DPOOL Pool,
    X_D3DIndexBuffer** ppIndexBuffer)
{
    D3D_TRACE("CreateIndexBuffer");
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_CreateIndexBuffer\n"
               "(\n"
               "   Length              : 0x%.08X\n"
               "   Usage               : 0x%.08X\n"
               "   Format              : 0x%.08X\n"
               "   Pool                : 0x%.08X\n"
               "   ppIndexBuffer       : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Length, Usage, Format, Pool, ppIndexBuffer);
    }
#endif

    *ppIndexBuffer = new(std::nothrow) X_D3DIndexBuffer();
    if(*ppIndexBuffer == NULL)
    {
        EmuSwapFS(); // Xbox FS
        return E_OUTOFMEMORY;
    }

    // ******************************************************************
    // * apply to the native device
    // ******************************************************************
    HRESULT hRet = g_pD3DDevice8->CreateIndexBuffer(
        Length, 0, D3DFMT_INDEX16, D3DPOOL_MANAGED, &((*ppIndexBuffer)->EmuIndexBuffer8));

    if(FAILED(hRet))
    {
        printf("*Warning* CreateIndexBuffer FAILED\n");
        delete *ppIndexBuffer;
        *ppIndexBuffer = NULL;
    }
    else
    {
        BYTE* guestData = new(std::nothrow) BYTE[Length];
        if(guestData == NULL ||
           !EmuTrackCreatedIndexBuffer(*ppIndexBuffer, guestData, Length))
        {
            delete[] guestData;
            (*ppIndexBuffer)->EmuIndexBuffer8->Release();
            delete *ppIndexBuffer;
            *ppIndexBuffer = NULL;
            hRet = E_OUTOFMEMORY;
        }
        else
        {
            memset(guestData, 0, Length);
            (*ppIndexBuffer)->Common = X_D3DCOMMON_TYPE_INDEXBUFFER |
                                       X_D3DCOMMON_D3DCREATED | 1;
            (*ppIndexBuffer)->Data = reinterpret_cast<DWORD>(guestData);
        }
    }

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_CreateIndexBuffer2
// ******************************************************************
XTL::X_D3DIndexBuffer* WINAPI XTL::EmuIDirect3DDevice8_CreateIndexBuffer2(
    UINT Length)
{
    D3D_TRACE("CreateIndexBuffer2");

    X_D3DIndexBuffer* IndexBuffer = NULL;
    const HRESULT Result = EmuIDirect3DDevice8_CreateIndexBuffer(
        Length, 0, D3DFMT_INDEX16, D3DPOOL_MANAGED, &IndexBuffer);
    if(FAILED(Result))
    {
        return NULL;
    }

    return IndexBuffer;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetIndices
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_SetIndices(
    X_D3DIndexBuffer* pIndexData,
    UINT BaseVertexIndex)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetIndices");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetIndices\n"
               "(\n"
               "   pIndexData          : 0x%.08X\n"
               "   BaseVertexIndex     : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pIndexData, BaseVertexIndex);
    }
#endif

    IDirect3DIndexBuffer8* pIndexBuffer = 0;

    if(pIndexData != 0)
    {
        EmuVerifyResourceIsRegistered(pIndexData);

        EmuCreatedIndexBuffer* created = EmuFindCreatedIndexBuffer(pIndexData);
        if(created != nullptr)
        {
            BYTE* hostData = nullptr;
            HRESULT uploadResult = pIndexData->EmuIndexBuffer8->Lock(
                0, created->byteSize, &hostData, 0);
            if(SUCCEEDED(uploadResult))
            {
                if(hostData != nullptr)
                {
                    memcpy(hostData, created->guestData, created->byteSize);
                }
                pIndexData->EmuIndexBuffer8->Unlock();
            }
            if(FAILED(uploadResult) || hostData == nullptr)
            {
                EmuWarning("SetIndices could not upload a created index buffer (0x%.08X)",
                           uploadResult);
            }
        }
        pIndexBuffer = pIndexData->EmuIndexBuffer8;
    }
    XTL::VshCpuDeviceState::SetIndexBuffer({ pIndexData, BaseVertexIndex });

    HRESULT hRet = D3D_OK;
    __try
    {
        hRet = g_pD3DDevice8->SetIndices(pIndexBuffer, BaseVertexIndex);
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        hRet = D3D_OK;
    }

    EmuSwapFS(); // XBox FS

    return hRet;
}

static void EmuFlushHostTextureLocks(XTL::IDirect3DBaseTexture8* baseTexture)
{
    if(baseTexture == nullptr)
    {
        return;
    }

    // Unswizzle pending Morton-order writes while their lock still holds.
    EmuCommitSwizzledTexture(baseTexture);

    constexpr DWORD maximumMipLevels = 32;
    __try
    {
        switch(baseTexture->GetType())
        {
            case XTL::D3DRTYPE_TEXTURE:
            {
                auto* texture = static_cast<XTL::IDirect3DTexture8*>(baseTexture);
                const DWORD levelCount = (std::min)(texture->GetLevelCount(), maximumMipLevels);
                for(DWORD level = 0; level < levelCount; ++level)
                {
                    texture->UnlockRect(level);
                }
                break;
            }
            case XTL::D3DRTYPE_CUBETEXTURE:
            {
                auto* texture = static_cast<XTL::IDirect3DCubeTexture8*>(baseTexture);
                const DWORD levelCount = (std::min)(texture->GetLevelCount(), maximumMipLevels);
                for(DWORD face = 0; face < 6; ++face)
                {
                    for(DWORD level = 0; level < levelCount; ++level)
                    {
                        texture->UnlockRect(static_cast<XTL::D3DCUBEMAP_FACES>(face), level);
                    }
                }
                break;
            }
            case XTL::D3DRTYPE_VOLUMETEXTURE:
            {
                auto* texture = static_cast<XTL::IDirect3DVolumeTexture8*>(baseTexture);
                const DWORD levelCount = (std::min)(texture->GetLevelCount(), maximumMipLevels);
                for(DWORD level = 0; level < levelCount; ++level)
                {
                    texture->UnlockBox(level);
                }
                break;
            }
            default:
                break;
        }
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

static XTL::IDirect3DBaseTexture8* g_EmuBoundHostTextures[EmuXboxTextureStageCount] = {};

// The texture bound on a stage. SetTexture keeps the binding here and stages
// the upload into the backend; the device object is never told.
static XTL::IDirect3DBaseTexture8* EmuBoundHostTexture(DWORD stage)
{
    return stage < EmuXboxTextureStageCount ? g_EmuBoundHostTextures[stage]
                                            : nullptr;
}

static void EmuVulkanStageTextureUpload(DWORD Stage,
                                        XTL::IDirect3DBaseTexture8* pBaseTexture8,
                                        void* pGuestKey);

static void EmuFlushBoundHostTextureLocks()
{
    for(DWORD stage = 0; stage < EmuXboxTextureStageCount; ++stage)
    {
        auto* texture = g_EmuBoundHostTextures[stage];
        if(texture == nullptr)
        {
            continue;
        }
        EmuFlushHostTextureLocks(texture);

        // A guest can bind once and keep writing through a level-zero
        // mapping across draws. Let the backend compare the live pixels
        // with its snapshot before sampling the device-created texture.
        const auto* linear = EmuLinearTextureLayout(texture);
        if(linear && !linear->pGuestData && linear->writableMapping)
        {
            EmuVulkanStageTextureUpload(stage, texture, g_EmuBoundGuestTextures[stage]);
        }
    }
}

static bool EmuHostTextureHasData(XTL::IDirect3DBaseTexture8* baseTexture)
{
    if(baseTexture == nullptr || baseTexture->GetType() != XTL::D3DRTYPE_TEXTURE)
    {
        return false;
    }

    auto* texture = static_cast<XTL::IDirect3DTexture8*>(baseTexture);
    XTL::D3DSURFACE_DESC description = {
        XTL::D3DFMT_UNKNOWN, XTL::D3DRTYPE_TEXTURE, 0,
        XTL::D3DPOOL_DEFAULT, 0, XTL::D3DMULTISAMPLE_NONE, 0, 0
    };
    XTL::D3DLOCKED_RECT locked = {};
    bool lockedTexture = false;
    bool hasData = false;
    __try
    {
        if(SUCCEEDED(texture->GetLevelDesc(0, &description)) && description.Height != 0 &&
           SUCCEEDED(texture->LockRect(0, &locked, nullptr, D3DLOCK_READONLY)) &&
           locked.pBits != nullptr && locked.Pitch != 0)
        {
            lockedTexture = true;
            const std::size_t pitch = static_cast<std::size_t>(
                locked.Pitch < 0 ? -static_cast<std::int64_t>(locked.Pitch) : locked.Pitch);
            const auto rowCount = cxbx::d3d::HostTextureStorageRows(
                description.Format, description.Height);
            const std::size_t sampleCount = (std::min<std::size_t>)(rowCount, 32);
            const std::size_t bytesPerSample = (std::min<std::size_t>)(pitch, 256);
            const auto* bytes = static_cast<const BYTE*>(locked.pBits);
            for(std::size_t sample = 0; sample < sampleCount && !hasData; ++sample)
            {
                const std::size_t row = sampleCount <= 1 ? 0 : sample * (rowCount - 1) / (sampleCount - 1);
                const BYTE* rowBytes = bytes + row * pitch;
                for(std::size_t byte = 0; byte < bytesPerSample; ++byte)
                {
                    if(rowBytes[byte] != 0)
                    {
                        hasData = true;
                        break;
                    }
                }
            }
        }
        if(lockedTexture)
        {
            texture->UnlockRect(0);
        }
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        if(lockedTexture)
        {
            texture->UnlockRect(0);
        }
        hasData = false;
    }
    return hasData;
}

// A registered texture may only have a metadata shell on the device.
// Prefer the bytes used by the renderer when a container supplied the bind.
static bool EmuDumpBoundContainer(XTL::IDirect3DBaseTexture8* texture, const char* path)
{
    const std::lock_guard lock(EmuSurfaceContainerMutex());
    const auto* entry = EmuNativeTextureFindForBind(
        texture, reinterpret_cast<XTL::X_D3DResource*>(g_EmuBoundGuestTextures[0]));
    if(!entry || !entry->Pitch || entry->Pitch > (std::numeric_limits<INT>::max)() ||
       entry->StorageRows() > entry->Pixels.size() / entry->Pitch)
        return false;
    return EmuD3DWriteBmp(path, entry->Width, entry->Height, static_cast<INT>(entry->Pitch),
                          entry->Pixels.data(), static_cast<XTL::D3DFORMAT>(entry->HostFormat));
}

static void EmuDumpBoundTextureAtDraw()
{
    static int dumpEnabled = -1;
    static DWORD targetFrame = 0;
    static DWORD targetDraw = 0;
    static bool dumpWholeFrame = false;
    static bool attempted = false;
    static std::vector<XTL::IDirect3DBaseTexture8*> dumpedTextures;
    if(dumpEnabled < 0)
    {
        char value[64] = {};
        char* separator = nullptr;
        char* end = nullptr;
        if(EmuD3DReadEnvironment(
               "CXBX_D3D_DUMP_BOUND_TEXTURE", value, sizeof(value)))
        {
            targetFrame = strtoul(value, &separator, 0);
            if(separator != nullptr && *separator == ':')
            {
                if(separator[1] == '*' && separator[2] == '\0')
                {
                    dumpWholeFrame = true;
                    dumpEnabled = 1;
                }
                else
                {
                    targetDraw = strtoul(separator + 1, &end, 0);
                    dumpEnabled =
                        end != separator + 1 && *end == '\0' ? 1 : 0;
                }
            }
        }
        if(dumpEnabled < 0)
        {
            dumpEnabled = 0;
        }
    }

    if(dumpEnabled != 1 || g_D3DDebugFrame != targetFrame ||
       (!dumpWholeFrame &&
        (attempted || g_D3DDebugDrawIndex != targetDraw)))
    {
        return;
    }

    XTL::IDirect3DBaseTexture8* baseTexture = g_EmuBoundHostTextures[0];
    if(baseTexture == nullptr || baseTexture->GetType() != XTL::D3DRTYPE_TEXTURE)
    {
        attempted = !dumpWholeFrame;
        return;
    }
    if(dumpWholeFrame)
    {
        if(std::find(
               dumpedTextures.begin(), dumpedTextures.end(), baseTexture) !=
           dumpedTextures.end())
        {
            return;
        }
        dumpedTextures.push_back(baseTexture);
    }
    else
    {
        attempted = true;
    }

    auto* texture = static_cast<XTL::IDirect3DTexture8*>(baseTexture);
    XTL::D3DSURFACE_DESC description = {};
    XTL::D3DLOCKED_RECT locked = {};
    bool lockedTexture = false;
    bool dumped = false;
    char fileName[64];
    snprintf(fileName, sizeof(fileName), "f%05lu_d%04lu.bmp",
             static_cast<unsigned long>(targetFrame),
             static_cast<unsigned long>(g_D3DDebugDrawIndex));
    char path[MAX_PATH * 2];
    EmuD3DDebugDumpPath(path, sizeof(path), "cxbx_bound_tex", fileName);
    if(EmuDumpBoundContainer(baseTexture, path))
    {
        printf("TEX| bound texture dumped frame=%lu draw=%lu source=container path=%s\n",
               targetFrame, g_D3DDebugDrawIndex, path);
        return;
    }
    __try
    {
        if(SUCCEEDED(texture->GetLevelDesc(0, &description)) &&
           SUCCEEDED(texture->LockRect(0, &locked, nullptr, D3DLOCK_READONLY)))
        {
            lockedTexture = true;
            dumped = EmuD3DWriteBmp(
                path, description.Width, description.Height, locked.Pitch,
                locked.pBits, description.Format);
            printf("TEX| bound texture %s frame=%lu draw=%lu host=0x%.08lX "
                   "%lux%lu format=0x%08lX path=%s\n",
                   dumped ? "dumped" : "dump failed",
                   static_cast<unsigned long>(targetFrame),
                   static_cast<unsigned long>(g_D3DDebugDrawIndex),
                   reinterpret_cast<unsigned long>(baseTexture),
                   static_cast<unsigned long>(description.Width),
                   static_cast<unsigned long>(description.Height),
                   static_cast<unsigned long>(description.Format), path);
        }
        if(lockedTexture)
        {
            texture->UnlockRect(0);
        }
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        if(lockedTexture)
        {
            texture->UnlockRect(0);
        }
        printf("TEX| bound texture dump fault frame=%lu draw=%lu\n",
               static_cast<unsigned long>(targetFrame),
               static_cast<unsigned long>(g_D3DDebugDrawIndex));
    }
}

static void EmuTraceBoundTextureAtDraw()
{
    static int traceEnabled = -1;
    static DWORD traceCount = 0;
    static bool stateTraced = false;
    if(traceEnabled < 0)
    {
        traceEnabled = EmuD3DEnvironmentEnabled("CXBX_TEX_TRACE") ? 1 : 0;
    }
    if(traceEnabled != 1 || traceCount >= 16)
    {
        return;
    }

    XTL::IDirect3DBaseTexture8* texture = g_EmuBoundHostTextures[0];
    const bool hasData = EmuHostTextureHasData(texture);
    printf("TEX| draw-bind frame=%lu stage=0 host=0x%.08lX has_data=%d\n",
           static_cast<unsigned long>(g_D3DDebugFrame),
           reinterpret_cast<unsigned long>(texture),
           hasData ? 1 : 0);
    ++traceCount;

    if(!hasData || stateTraced || g_pD3DDevice8 == nullptr)
    {
        return;
    }
    stateTraced = true;

    DWORD lighting = 0;
    DWORD cullMode = 0;
    DWORD zEnable = 0;
    DWORD colorOp = 0;
    DWORD colorArg1 = 0;
    DWORD colorArg2 = 0;
    DWORD alphaOp = 0;
    DWORD texCoordIndex = 0;
    XTL::D3DVIEWPORT8 viewport = {};
    XTL::D3DMATRIX world = {};
    XTL::D3DMATRIX view = {};
    XTL::D3DMATRIX projection = {};
    g_pD3DDevice8->GetRenderState(XTL::D3DRS_LIGHTING, &lighting);
    g_pD3DDevice8->GetRenderState(XTL::D3DRS_CULLMODE, &cullMode);
    g_pD3DDevice8->GetRenderState(XTL::D3DRS_ZENABLE, &zEnable);
    g_pD3DDevice8->GetTextureStageState(0, XTL::D3DTSS_COLOROP, &colorOp);
    g_pD3DDevice8->GetTextureStageState(0, XTL::D3DTSS_COLORARG1, &colorArg1);
    g_pD3DDevice8->GetTextureStageState(0, XTL::D3DTSS_COLORARG2, &colorArg2);
    g_pD3DDevice8->GetTextureStageState(0, XTL::D3DTSS_ALPHAOP, &alphaOp);
    g_pD3DDevice8->GetTextureStageState(0, XTL::D3DTSS_TEXCOORDINDEX,
                                        &texCoordIndex);
    g_pD3DDevice8->GetViewport(&viewport);
    using XTL::D3DTRANSFORMSTATETYPE;
    g_pD3DDevice8->GetTransform(D3DTS_WORLD, &world);
    g_pD3DDevice8->GetTransform(XTL::D3DTS_VIEW, &view);
    g_pD3DDevice8->GetTransform(XTL::D3DTS_PROJECTION, &projection);
    printf("TEX| draw-state lighting=%lu cull=%lu z=%lu color=%lu/%lu/%lu "
           "alpha=%lu texcoord=%lu viewport=%lu,%lu %lux%lu depth=%g:%g\n",
           static_cast<unsigned long>(lighting),
           static_cast<unsigned long>(cullMode),
           static_cast<unsigned long>(zEnable),
           static_cast<unsigned long>(colorOp),
           static_cast<unsigned long>(colorArg1),
           static_cast<unsigned long>(colorArg2),
           static_cast<unsigned long>(alphaOp),
           static_cast<unsigned long>(texCoordIndex),
           static_cast<unsigned long>(viewport.X),
           static_cast<unsigned long>(viewport.Y),
           static_cast<unsigned long>(viewport.Width),
           static_cast<unsigned long>(viewport.Height), viewport.MinZ,
           viewport.MaxZ);
    printf("TEX| draw-transform world_diag=%g,%g,%g,%g view_t=%g,%g,%g "
           "projection_diag=%g,%g,%g,%g\n",
           world.m[0][0], world.m[1][1], world.m[2][2], world.m[3][3],
           view.m[3][0], view.m[3][1], view.m[3][2], projection.m[0][0],
           projection.m[1][1], projection.m[2][2], projection.m[3][3]);

    XTL::IDirect3DVertexBuffer8* vertexBuffer = nullptr;
    UINT stride = 0;
    if(SUCCEEDED(g_pD3DDevice8->GetStreamSource(0, &vertexBuffer, &stride)) &&
       vertexBuffer != nullptr)
    {
        BYTE* bytes = nullptr;
        if(stride >= 24 && SUCCEEDED(vertexBuffer->Lock(0, stride * 4, &bytes, D3DLOCK_READONLY)) &&
           bytes != nullptr)
        {
            for(UINT vertex = 0; vertex < 4; ++vertex)
            {
                const BYTE* source = bytes + vertex * stride;
                float x = 0.0f;
                float y = 0.0f;
                float z = 0.0f;
                float u = 0.0f;
                float v = 0.0f;
                DWORD color = 0;
                memcpy(&x, source, sizeof(x));
                memcpy(&y, source + 4, sizeof(y));
                memcpy(&z, source + 8, sizeof(z));
                memcpy(&color, source + 12, sizeof(color));
                memcpy(&u, source + 16, sizeof(u));
                memcpy(&v, source + 20, sizeof(v));
                printf("TEX| draw-vertex index=%u xyz=%g,%g,%g color=0x%.08lX "
                       "uv=%g,%g stride=%u\n",
                       vertex, x, y, z, static_cast<unsigned long>(color), u,
                       v, stride);
            }
            vertexBuffer->Unlock();
        }
        vertexBuffer->Release();
    }
}

// Native-Vulkan migration P3: mirror the bound texture into the backend.
// The HLE has already converted formats and expanded palettes into the device
// texture, so the backend receives host bytes and host formats only. Data
// is re-pulled on every real bind.
// Slice C: the renderer cache is keyed by the GUEST resource pointer
// (pGuestKey), not the host texture pointer -- guest identity is stable for
// the resource's lifetime, so a host pointer recycled by a new texture can
// never alias a live cache entry, and state-block replays rebind the same
// key the bind recorded.
// P8 YUY2: converts a movie frame into a shared hash-cached BGRA buffer
// (no host texture, no host lock). The frame hash suppresses
// reconversion of unchanged frames. The buffer is shared by all consumers
// (stage binds, the overlay compositor): each consumer copies out
// synchronously, so no outstanding references survive the next conversion.
static const BYTE* EmuVulkanConvertYuy2Bgra(EmuYuy2TextureInfo* pInfo,
                                            DWORD* outW, DWORD* outH)
{
    DWORD w = pInfo->Width & ~1u, h = pInfo->Height;
    if(pInfo->pPixels == nullptr || w == 0 || h == 0)
    {
        return nullptr;
    }

    DWORD hash = 2166136261u;
    for(DWORD offset = 0; offset < pInfo->DataSize; ++offset)
    {
        hash = (hash ^ pInfo->pPixels[offset]) * 16777619u;
    }

    static std::vector<BYTE> s_Bgra;
    static EmuYuy2TextureInfo* s_CacheSource = nullptr;
    static DWORD s_CacheHash = 0;
    static DWORD s_CacheW = 0, s_CacheH = 0;
    if(!(s_CacheSource == pInfo && s_CacheHash == hash &&
         s_CacheW == w && s_CacheH == h))
    {
        s_Bgra.resize(static_cast<std::size_t>(w) * h * 4);
        if(!CxbxVideo::ConvertYuy2ToBgra(
               pInfo->pPixels, pInfo->Pitch, s_Bgra.data(), w * 4, w, h))
        {
            return nullptr;
        }
        s_CacheSource = pInfo;
        s_CacheHash = hash;
        s_CacheW = w;
        s_CacheH = h;
    }
    if(outW != nullptr)
    {
        *outW = w;
    }
    if(outH != nullptr)
    {
        *outH = h;
    }
    return s_Bgra.data();
}

static bool EmuVulkanStageYuy2Upload(DWORD Stage, EmuYuy2TextureInfo* pInfo,
                                     void* pGuestKey)
{
    if(pGuestKey == nullptr)
    {
        return false;
    }
    DWORD w = 0, h = 0;
    const BYTE* bgra = EmuVulkanConvertYuy2Bgra(pInfo, &w, &h);
    if(bgra == nullptr)
    {
        return false;
    }
    cxbx::d3d8::HostBackendSetTexture(Stage, pGuestKey, bgra, w * 4, w, h,
                                      21);
    return true;
}

struct EmuRtDataTargetKey
{
    DWORD surfaceData = 0;
    void* targetKey = nullptr;
};

static EmuRtDataTargetKey g_EmuRtDataTargetKeys[128];
static unsigned int g_EmuRtDataTargetNext = 0;

static void EmuRememberRtTargetKeyForData(DWORD surfaceData, void* targetKey)
{
    if(surfaceData == 0 || targetKey == nullptr)
    {
        return;
    }
    unsigned int freeSlot = 128;
    for(unsigned int i = 0; i < 128; ++i)
    {
        if(g_EmuRtDataTargetKeys[i].surfaceData == surfaceData)
        {
            g_EmuRtDataTargetKeys[i].targetKey = targetKey;
            return;
        }
        if(freeSlot == 128 && g_EmuRtDataTargetKeys[i].surfaceData == 0)
        {
            freeSlot = i;
        }
    }
    const unsigned int slot = freeSlot != 128 ? freeSlot
                                              : g_EmuRtDataTargetNext++ % 128;
    g_EmuRtDataTargetKeys[slot] = { surfaceData, targetKey };
}

static void* EmuFindRtTargetKeyForData(DWORD surfaceData)
{
    if(surfaceData == 0)
    {
        return nullptr;
    }
    for(unsigned int i = 0; i < 128; ++i)
    {
        if(g_EmuRtDataTargetKeys[i].surfaceData == surfaceData)
        {
            return g_EmuRtDataTargetKeys[i].targetKey;
        }
    }
    return nullptr;
}

static void EmuVulkanStageTextureUpload(DWORD Stage,
                                        XTL::IDirect3DBaseTexture8* pBaseTexture8,
                                        void* pGuestKey)
{
    EmuDrawTimer timer(g_FrameProfile.costs.stage);
    if(Stage < EmuXboxTextureStageCount && pGuestKey &&
       pGuestKey == g_EmuBoundGuestTextures[Stage] &&
       EmuIsBackbufferTexture(g_EmuBoundGuestTextureDescriptors[Stage]))
    {
        const auto format = (g_EmuBoundGuestTextureDescriptors[Stage].format >> 8u) & 0xFFu;
        if(!cxbx::d3d8::HostBackendSetBackbufferTexture(Stage, format == 0x1Eu))
            cxbx::d3d8::HostBackendSetTexture(Stage, nullptr, nullptr, 0, 0, 0, 0);
        return;
    }
    // P8 YUY2: the guest key identifies the movie frame (fake high-bit
    // handle or registered guest resource); convert straight into the
    // backend upload without a host texture.
    if(pGuestKey != nullptr)
    {
        if(EmuYuy2TextureInfo* pYuy2 =
               EmuFindYuy2Texture(reinterpret_cast<XTL::X_D3DResource*>(
                   pGuestKey)))
        {
            if(!EmuVulkanStageYuy2Upload(Stage, pYuy2, pGuestKey))
            {
                cxbx::d3d8::HostBackendSetTexture(Stage, nullptr, nullptr, 0,
                                                  0, 0, 0);
            }
            return;
        }
    }
    if(pBaseTexture8 != NULL &&
       pBaseTexture8->GetType() == XTL::D3DRTYPE_CUBETEXTURE)
    {
        // P8 cube mirroring: commit any pending Morton-order face writes
        // into the host cube, then pull all six level-0 faces face-major
        // into the backend's cube cache (4-byte and DXT host formats; DXT
        // faces stay block-compressed here and decode in the renderer).
        auto* pCube8 = static_cast<XTL::IDirect3DCubeTexture8*>(pBaseTexture8);
        EmuCommitSwizzledTexture(pBaseTexture8);
        XTL::D3DSURFACE_DESC faceDesc = {};
        if(FAILED(pCube8->GetLevelDesc(0, &faceDesc)) ||
           faceDesc.Width == 0 || faceDesc.Height == 0 ||
           faceDesc.Width != faceDesc.Height)
        {
            static bool s_CubeUnsupportedLogged = false;
            if(!s_CubeUnsupportedLogged)
            {
                s_CubeUnsupportedLogged = true;
                printf("VULKAN| cube texture (host format %u) not mirrored "
                       "yet; stage samples white\n",
                       static_cast<unsigned>(faceDesc.Format));
            }
            cxbx::d3d8::HostBackendSetTexture(Stage, nullptr, nullptr, 0, 0,
                                              0, 0);
            return;
        }
        const UINT faceSize = faceDesc.Width;
        const UINT hostFormat = static_cast<UINT>(faceDesc.Format);
        const bool dxtFace =
            hostFormat == 0x31545844 || hostFormat == 0x32545844 ||
            hostFormat == 0x33545844 || hostFormat == 0x34545844 ||
            hostFormat == 0x35545844;
        if(!dxtFace && hostFormat != 21 && hostFormat != 22)
        {
            static bool s_CubeFmtLogged = false;
            if(!s_CubeFmtLogged)
            {
                s_CubeFmtLogged = true;
                printf("VULKAN| cube texture (host format %u) not mirrored "
                       "yet; stage samples white\n",
                       static_cast<unsigned>(hostFormat));
            }
            cxbx::d3d8::HostBackendSetTexture(Stage, nullptr, nullptr, 0, 0,
                                              0, 0);
            return;
        }
        const UINT blockBytes =
            !dxtFace ? 0 : (hostFormat == 0x31545844 ? 8u : 16u);
        const UINT rowsPerFace = dxtFace ? faceSize / 4 : faceSize;
        const UINT tightRowBytes =
            dxtFace ? (faceSize / 4) * blockBytes : faceSize * 4;
        std::vector<BYTE> faces(
            static_cast<std::size_t>(tightRowBytes) * rowsPerFace * 6);
        bool facesOk = true;
        for(DWORD face = 0; face < 6 && facesOk; ++face)
        {
            XTL::D3DLOCKED_RECT locked = {};
            if(FAILED(pCube8->LockRect(
                   static_cast<XTL::D3DCUBEMAP_FACES>(face), 0, &locked,
                   NULL, D3DLOCK_READONLY)))
            {
                facesOk = false;
                break;
            }
            for(UINT y = 0; y < rowsPerFace; ++y)
            {
                memcpy(faces.data() +
                           (static_cast<std::size_t>(face) * rowsPerFace + y) *
                               tightRowBytes,
                       static_cast<const BYTE*>(locked.pBits) +
                           static_cast<std::size_t>(y) * locked.Pitch,
                       tightRowBytes);
            }
            pCube8->UnlockRect(static_cast<XTL::D3DCUBEMAP_FACES>(face), 0);
        }
        if(!facesOk ||
           !cxbx::d3d8::HostBackendSetCubeTexture(
               Stage, pGuestKey, faces.data(), tightRowBytes, faceSize,
               hostFormat))
        {
            cxbx::d3d8::HostBackendSetTexture(Stage, nullptr, nullptr, 0, 0,
                                              0, 0);
        }
        return;
    }
    if(pBaseTexture8 != NULL &&
       pBaseTexture8->GetType() == XTL::D3DRTYPE_VOLUMETEXTURE)
    {
        // P8 volume mirroring: pull level-0 slices slice-major into the
        // backend's 3D cache (4-byte host formats only).
        auto* pVolume8 =
            static_cast<XTL::IDirect3DVolumeTexture8*>(pBaseTexture8);
        XTL::D3DVOLUME_DESC volumeDesc = {};
        if(FAILED(pVolume8->GetLevelDesc(0, &volumeDesc)) ||
           volumeDesc.Width == 0 || volumeDesc.Height == 0 ||
           volumeDesc.Depth == 0 ||
           (volumeDesc.Format != 21 && volumeDesc.Format != 22))
        {
            static bool s_VolumeUnsupportedLogged = false;
            if(!s_VolumeUnsupportedLogged)
            {
                s_VolumeUnsupportedLogged = true;
                printf("VULKAN| volume texture (host format %u) not mirrored "
                       "yet; stage samples white\n",
                       static_cast<unsigned>(volumeDesc.Format));
            }
            cxbx::d3d8::HostBackendSetTexture(Stage, nullptr, nullptr, 0, 0,
                                              0, 0);
            return;
        }
        static int volumeTraceEnabled = -1;
        if(volumeTraceEnabled < 0)
        {
            volumeTraceEnabled =
                EmuD3DEnvironmentEnabled("CXBX_TEX_TRACE") ? 1 : 0;
        }
        if(volumeTraceEnabled == 1)
        {
            printf("TEX| volume-mirror stage=%lu host=0x%.08lX format=%u "
                   "%ux%ux%u\n",
                   static_cast<unsigned long>(Stage),
                   reinterpret_cast<unsigned long>(pBaseTexture8),
                   static_cast<unsigned>(volumeDesc.Format),
                   volumeDesc.Width, volumeDesc.Height, volumeDesc.Depth);
        }
        std::vector<BYTE> slices(
            static_cast<std::size_t>(volumeDesc.Width) * volumeDesc.Height *
            4 * volumeDesc.Depth);
        XTL::D3DLOCKED_BOX lockedBox = {};
        if(FAILED(pVolume8->LockBox(0, &lockedBox, NULL,
                                    D3DLOCK_READONLY)))
        {
            cxbx::d3d8::HostBackendSetTexture(Stage, nullptr, nullptr, 0, 0,
                                              0, 0);
            return;
        }
        const UINT rowBytes = volumeDesc.Width * 4;
        for(UINT slice = 0; slice < volumeDesc.Depth; ++slice)
        {
            for(UINT y = 0; y < volumeDesc.Height; ++y)
            {
                memcpy(slices.data() +
                           (static_cast<std::size_t>(slice) *
                                volumeDesc.Height +
                            y) *
                               rowBytes,
                       static_cast<const BYTE*>(lockedBox.pBits) +
                           static_cast<std::size_t>(slice) * lockedBox.SlicePitch +
                           static_cast<std::size_t>(y) * lockedBox.RowPitch,
                       rowBytes);
            }
        }
        pVolume8->UnlockBox(0);
        if(!cxbx::d3d8::HostBackendSetVolumeTexture(
               Stage, pGuestKey, slices.data(), rowBytes,
               volumeDesc.Width, volumeDesc.Height, volumeDesc.Depth,
               static_cast<unsigned>(volumeDesc.Format)))
        {
            cxbx::d3d8::HostBackendSetTexture(Stage, nullptr, nullptr, 0, 0,
                                              0, 0);
        }
        return;
    }
    if(pBaseTexture8 == NULL ||
       pBaseTexture8->GetType() != XTL::D3DRTYPE_TEXTURE)
    {
        // Unbound stages sample the backend's white dummy.
        cxbx::d3d8::HostBackendSetTexture(Stage, nullptr, nullptr, 0, 0, 0, 0);
        return;
    }
    XTL::IDirect3DTexture8* pTexture8 =
        static_cast<XTL::IDirect3DTexture8*>(pBaseTexture8);
    XTL::D3DSURFACE_DESC description = {};
    if(FAILED(pTexture8->GetLevelDesc(0, &description)) ||
       description.Width == 0 || description.Height == 0)
    {
        cxbx::d3d8::HostBackendSetTexture(Stage, nullptr, nullptr, 0, 0, 0, 0);
        return;
    }

    static int mirrorTraceEnabled = -1;
    if(mirrorTraceEnabled < 0)
    {
        mirrorTraceEnabled = EmuD3DEnvironmentEnabled("CXBX_TEX_TRACE") ? 1 : 0;
    }
    {
        // Diagnostic bypass: only an explicit 1 disables texture mirroring.
        // The generic presence-only trace helper also considers "0" enabled,
        // which makes backend comparisons accidentally render white textures.
        static int skipMirror = -1;
        if(skipMirror < 0)
        {
            char value[8] = {};
            skipMirror = EmuD3DReadEnvironment("CXBX_VULKAN_SKIP_MIRROR", value,
                                               sizeof(value)) &&
                                 strcmp(value, "1") == 0
                             ? 1
                             : 0;
        }
        if(skipMirror == 1)
        {
            cxbx::d3d8::HostBackendSetTexture(Stage, nullptr, nullptr, 0, 0, 0,
                                              0);
            return;
        }
    }
    if(mirrorTraceEnabled == 1)
    {
        printf("TEX| mirror stage=%lu host=0x%.08lX format=%u usage=0x%.08lX "
               "%ux%u\n",
               static_cast<unsigned long>(Stage),
               reinterpret_cast<unsigned long>(pBaseTexture8),
               static_cast<unsigned>(description.Format),
               static_cast<unsigned long>(description.Usage),
               static_cast<unsigned>(description.Width),
               static_cast<unsigned>(description.Height));
    }

    // Depth surfaces bound as textures are NV2A shadow-buffer sampling
    // (Turok Evolution arms SetRenderState_ShadowFunc right before the
    // bind): the depth content lives in the backend target's depth image,
    // registered under this texture's pointer at SetRenderTarget time. It
    // is sampled from there directly and never flows through a device
    // texture.
    {
        const XTL::D3DFORMAT format = description.Format;
        const bool depthFormat =
            format == XTL::D3DFMT_D16_LOCKABLE || format == XTL::D3DFMT_D32 ||
            format == XTL::D3DFMT_D15S1 || format == XTL::D3DFMT_D24S8 ||
            format == XTL::D3DFMT_D24X8 || format == XTL::D3DFMT_D24X4S4 ||
            format == XTL::D3DFMT_D16;
        if(depthFormat || (description.Usage & D3DUSAGE_DEPTHSTENCIL) != 0)
        {
            cxbx::d3d8::ShadowSampling sampling;
            if(format == XTL::D3DFMT_D16 || format == XTL::D3DFMT_D16_LOCKABLE)
            {
                sampling.depth = cxbx::d3d8::ShadowDepth::D16;
            }
            else if(format == XTL::D3DFMT_D24S8 || format == XTL::D3DFMT_D24X8 ||
                    format == XTL::D3DFMT_D24X4S4)
            {
                sampling.depth = cxbx::d3d8::ShadowDepth::D24;
            }
            // The CPU vertex path handles registered images with guest backing.
            const auto* linear = EmuLinearTextureLayout(pBaseTexture8);
            sampling.texelCoordinates = linear && linear->shadowMap;
            if(!cxbx::d3d8::HostBackendSetDepthStageTexture(Stage, pGuestKey, sampling))
            {
                static bool s_Reported = false;
                if(!s_Reported)
                {
                    s_Reported = true;
                    printf("VULKAN| depth texture 0x%.08lX bound on stage %lu "
                           "has no registered depth target; stage samples "
                           "white\n",
                           reinterpret_cast<unsigned long>(pBaseTexture8),
                           static_cast<unsigned long>(Stage));
                }
                cxbx::d3d8::HostBackendSetTexture(Stage, nullptr, nullptr, 0,
                                                  0, 0, 0);
            }
            return;
        }
    }

    // P5: a texture whose level-0 surface is a registered render target
    // samples that target directly (a CPU copy never sees the rendered
    // content). The override resolves by the texture's own guest key --
    // no surface query per bind.
    if(pGuestKey != nullptr &&
       cxbx::d3d8::HostBackendSetStageRenderTargetTexture(Stage, pGuestKey))
    {
        return;
    }
    {
        XTL::X_D3DPixelContainer header{};
        if(EmuD3DReadGuest(reinterpret_cast<const XTL::X_D3DResource*>(pGuestKey),
                           &header, sizeof(header), EmuReadKind::Texture))
        {
            void* rtTargetKey = EmuFindRtTargetKeyForData(header.Data);
            if(rtTargetKey != nullptr &&
               cxbx::d3d8::HostBackendSetStageRenderTargetTexture(Stage, rtTargetKey))
            {
                return;
            }
        }
    }
    XTL::D3DLOCKED_RECT locked = {};

    const auto* linear = EmuLinearTextureLayout(pBaseTexture8);
    // Keep byte texels intact for locks. P8 colors depend on the palette
    // bound to this stage, so expand the indices only at upload time.
    const auto upload = [&](const void* pixels, UINT pitch, UINT width, UINT height, UINT format)
    {
        const bool indexed = format == XTL::D3DFMT_P8 && Stage < EmuXboxTextureStageCount;
        if((format == XTL::D3DFMT_L8 || format == XTL::D3DFMT_A8 || indexed) && pitch >= width)
        {
            const size_t count = static_cast<size_t>(width) * height;
            if(g_FrameProfile.enabled)
            {
                ++g_FrameProfile.costs.byteBinds;
                g_FrameProfile.costs.paletteBinds += indexed;
                g_FrameProfile.costs.texels += count;
            }
            // Let the renderer compare tightly packed indices and the stage
            // palette before expanding them. Padded locks still use row copies.
            if(indexed && pitch == width && static_cast<std::uint64_t>(width) * height <= 65536u)
            {
                std::array<unsigned long, 256> colors{};
                std::copy_n(g_EmuPalettes[Stage].begin(), colors.size(), colors.begin());
                cxbx::d3d8::HostBackendSetTexture(Stage, pGuestKey, pixels, pitch, width, height,
                                                  format, colors.data(), nullptr, linear != nullptr);
                return;
            }
            std::vector<DWORD> expanded;
            {
                EmuDrawTimer expandTimer(g_FrameProfile.costs.expand);
                expanded.resize(count);
                for(UINT row = 0; row < height; ++row)
                {
                    const auto* source = static_cast<const BYTE*>(pixels) + row * pitch;
                    auto* destination = reinterpret_cast<BYTE*>(expanded.data() + row * width);
                    if(format == XTL::D3DFMT_A8)
                        cxbx::d3d::ExpandAlphaTexture(source, width, destination);
                    else
                        cxbx::d3d::ExpandByteTexture(source, width, destination,
                                                     linear && linear->alphaLuminance, indexed ? &g_EmuPalettes[Stage] : nullptr);
                }
            }
            cxbx::d3d8::HostBackendSetTexture(Stage, pGuestKey, expanded.data(),
                                              width * sizeof(DWORD), width, height, XTL::D3DFMT_A8R8G8B8,
                                              nullptr, nullptr, linear != nullptr);
            return;
        }
        cxbx::d3d8::HostBackendSetTexture(Stage, pGuestKey, pixels, pitch, width, height,
                                          format, nullptr, nullptr, linear != nullptr);
    };

    // A captured container serves the bind without touching the device
    // texture. Freshness is guaranteed by the capture paths: Register-time
    // population, the linear refresh, the swizzled commits, and served
    // level-0 locks write the container; CopyRects into levels and level-
    // surface locks invalidate it and fall back to the texture pull below.
    if(cxbx::d3d8::HostBackendRenders())
    {
        // The container pointer must stay valid through the synchronous
        // renderer upload, so the registry mutex is held across the call.
        bool staleGeometry = false;
        {
            std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
            EmuNativeTexture* native = EmuNativeTextureFindForBind(
                pBaseTexture8, reinterpret_cast<XTL::X_D3DResource*>(pGuestKey));
            if(native != nullptr)
            {
                if(native->Width == description.Width &&
                   native->Height == description.Height)
                {
                    native->RefreshSwizzledLevel();
                    if(EmuVkBindTraceEnabled())
                    {
                        printf("VKBIND| stage=%lu key=%p container served "
                               "%ux%u pitch=%u fmt=%u\n",
                               static_cast<unsigned long>(Stage), pGuestKey,
                               native->Width, native->Height, native->Pitch,
                               native->HostFormat);
                        fflush(stdout);
                    }
                    EmuTraceCompressedContainerBind(*native, pGuestKey);
                    if(!native->PaletteIndices.empty() && Stage < EmuXboxTextureStageCount &&
                       native->PaletteIndices.size() == native->Pixels.size() / sizeof(DWORD))
                    {
                        EmuDrawTimer paletteTimer(g_FrameProfile.costs.expand);
                        if(g_FrameProfile.enabled)
                        {
                            ++g_FrameProfile.costs.byteBinds;
                            ++g_FrameProfile.costs.paletteBinds;
                            g_FrameProfile.costs.texels += native->PaletteIndices.size();
                        }
                        cxbx::d3d::ExpandByteTexture(native->PaletteIndices.data(),
                                                     native->PaletteIndices.size(),
                                                     native->Pixels.data(), false, &g_EmuPalettes[Stage]);
                    }
                    upload(native->Pixels.data(), native->Pitch, native->Width, native->Height,
                           native->HostFormat);
                    return;
                }
                // Geometry drift: the capture is stale beyond repair.
                staleGeometry = true;
                if(EmuVkBindTraceEnabled())
                {
                    printf("VKBIND| stage=%lu key=%p container stale "
                           "%ux%u vs %ux%u\n",
                           static_cast<unsigned long>(Stage), pGuestKey,
                           native->Width, native->Height,
                           description.Width, description.Height);
                    fflush(stdout);
                }
            }
            else if(EmuVkBindTraceEnabled())
            {
                printf("VKBIND| stage=%lu key=%p no container\n", Stage,
                       pGuestKey);
                fflush(stdout);
            }
        }
        if(staleGeometry)
        {
            // Takes the registry mutex itself.
            EmuNativeTextureForget(pBaseTexture8, "bind stale geometry");
        }
    }

    if(FAILED(pTexture8->LockRect(0, &locked, NULL, D3DLOCK_READONLY)))
    {
        if(EmuVkBindTraceEnabled())
        {
            printf("VKBIND| stage=%lu key=%p LockRect failed\n",
                   static_cast<unsigned long>(Stage), pGuestKey);
            fflush(stdout);
        }
        cxbx::d3d8::HostBackendSetTexture(Stage, nullptr, nullptr, 0, 0, 0, 0);
        return;
    }
    if(EmuVkBindTraceEnabled())
    {
        printf("VKBIND| stage=%lu key=%p host pull %ux%u pitch=%u fmt=%u\n",
               static_cast<unsigned long>(Stage), pGuestKey,
               description.Width, description.Height,
               static_cast<unsigned>(locked.Pitch),
               static_cast<unsigned>(description.Format));
        fflush(stdout);
    }
    upload(locked.pBits, static_cast<unsigned>(locked.Pitch), description.Width,
           description.Height, static_cast<unsigned>(description.Format));
    pTexture8->UnlockRect(0);
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetTexture
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_SetTexture(
    DWORD Stage,
    X_D3DResource* pTexture)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetTexture");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetTexture\n"
               "(\n"
               "   Stage               : 0x%.08X\n"
               "   pTexture            : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Stage, pTexture);
    }
#endif

    IDirect3DBaseTexture8* pBaseTexture8 = NULL;
    BOOL bConvertedYuv = FALSE;

    cxbx::d3d::RecordedTextureDescriptor descriptor;
    if(!EmuReadTextureBinding(pTexture, descriptor))
    {
        EmuWarning("SetTexture rejected invalid texture header at %p", pTexture);
        EmuSwapFS();
        return D3DERR_INVALIDCALL;
    }

    if(pTexture != NULL && !EmuIsBackbufferTexture(descriptor))
    {
        EmuYuy2TextureInfo* pInfo = EmuResolveYuy2Texture(pTexture, &descriptor);
        if(pInfo != NULL)
        {
            // The d3d8 flavour converts to a real RGB host texture before
            // sampling; under the native flavour the bind pull converts
            // straight into the backend upload (no host texture involved).
            g_dwOverlayW = pInfo->Width;
            g_dwOverlayH = pInfo->Height;
            bConvertedYuv = TRUE;
        }
        else if((uint32)pTexture & 0x80000000)
        {
            EmuWarning("SetTexture ignored an unknown high-bit resource 0x%.08lX",
                       reinterpret_cast<unsigned long>(pTexture));
        }
        else
        {
            pBaseTexture8 = pTexture->EmuBaseTexture8;
        }
    }

    if(Stage == 0)
    {
        g_bStage0ConvertedYuv = bConvertedYuv;
    }

    // Xbox texture locks expose unified-memory mappings and have no matching
    // guest Unlock call. End any host lock before sampling the resource.
    EmuFlushHostTextureLocks(pBaseTexture8);

    // Linear textures stream from live guest memory; re-upload current pixels.
    EmuRefreshLinearTexture(pBaseTexture8);
    EmuConfigureLinearTextureCoordinates(Stage, pBaseTexture8);

    const HRESULT hRet = D3D_OK;

    if(Stage < EmuXboxTextureStageCount)
    {
        g_EmuBoundHostTextures[Stage] = pBaseTexture8;
        g_EmuBoundGuestTextures[Stage] = pTexture;
        g_EmuBoundGuestTextureDescriptors[Stage] = descriptor;
        EmuVulkanStageTextureUpload(Stage, pBaseTexture8, pTexture);
    }

    static int traceEnabled = -1;
    if(traceEnabled < 0)
    {
        traceEnabled = EmuD3DEnvironmentEnabled("CXBX_TEX_TRACE") ? 1 : 0;
    }
    if(traceEnabled == 1)
    {
        printf("TEX| bind stage=%lu guest=0x%.08lX host=0x%.08lX result=0x%.08lX\n",
               static_cast<unsigned long>(Stage),
               reinterpret_cast<unsigned long>(pTexture),
               reinterpret_cast<unsigned long>(pBaseTexture8),
               static_cast<unsigned long>(hRet));
    }

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SwitchTexture
// ******************************************************************
VOID __fastcall XTL::EmuIDirect3DDevice8_SwitchTexture(
    DWORD Method,
    DWORD Data,
    DWORD Format)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SwitchTexture\n"
               "(\n"
               "   Method              : 0x%.08X\n"
               "   Data                : 0x%.08X\n"
               "   Format              : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Method, Data, Format);
    }
#endif

    EmuCleanup("EmuIDirect3DDevice8_SwitchTexture is not implemented!");
    /***
        IDirect3DBaseTexture8 *pBaseTexture8 = pTexture->EmuBaseTexture8;
        IDirect3DBaseTexture8 *pPrevTexture8 = NULL;

        // Xbox SwitchTexture does not decrement the reference count on the
        // old texture, but SetTexture does, so we need to pre-increment
        g_pD3DDevice8->GetTexture(Stage, &pPrevTexture8);

        HRESULT hRet = g_pD3DDevice8->SetTexture(Stage, pBaseTexture8);

        // Xbox SwitchTexture does not increment reference count, but the
        // above SetTexture does, so we need to remove it.
        pBaseTexture8->Release();
    ***/
    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_GetDisplayMode
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_GetDisplayMode(
    X_D3DDISPLAYMODE* pMode)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("GetDisplayMode");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_GetDisplayMode\n"
               "(\n"
               "   pMode               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pMode);
    }
#endif

    HRESULT hRet;

    // ******************************************************************
    // * adjust the parameters between the Xbox and PC D3D8 conventions
    // ******************************************************************
    {
        D3DDISPLAYMODE* pPCMode = (D3DDISPLAYMODE*)pMode;

        hRet = g_pD3DDevice8->GetDisplayMode(pPCMode);

        // Convert Format (PC->Xbox)
        pMode->Format = EmuPC2XB_D3DFormat(pPCMode->Format);

        // TODO: Make this configurable in the future?
        pMode->Flags = 0x000000A1; // D3DPRESENTFLAG_FIELD | D3DPRESENTFLAG_INTERLACED | D3DPRESENTFLAG_LOCKABLE_BACKBUFFER
    }

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_GetDisplayFieldStatus
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_GetDisplayFieldStatus(
    X_D3DFIELD_STATUS* pFieldStatus)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("GetDisplayFieldStatus");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_GetDisplayFieldStatus\n"
               "(\n"
               "   pFieldStatus        : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pFieldStatus);
    }
#endif

    // On real hardware this reads the current display field parity and the
    // vblank tally straight from the NV2A CRTC.  Cxbx presents whole progressive
    // frames through the host GPU, so report D3DFIELD_PROGRESSIVE and synthesise
    // a 60 Hz vblank counter from the wall clock.  That is enough for callers
    // that pace themselves against the vblank count -- e.g. XMV video decode,
    // whose XMVDecoder_GetNextFrame samples this every frame and advances when
    // (VBlankCount - baseline) crosses the next frame's presentation time.
    if(pFieldStatus != NULL)
    {
        pFieldStatus->Field = 3; // D3DFIELD_PROGRESSIVE
        pFieldStatus->VBlankCount = static_cast<DWORD>(GetTickCount64() * 60 / 1000);

        static int s_FieldTraceEnabled = -1;
        static DWORD s_FieldTraceSequence = 0;
        if(s_FieldTraceEnabled < 0)
            s_FieldTraceEnabled = getenv("CXBX_FIELD_TRACE") != NULL ? 1 : 0;
        if(s_FieldTraceEnabled == 1)
        {
            const DWORD sequence = ++s_FieldTraceSequence;
            if(sequence <= 8 || sequence % 120 == 0)
            {
                printf("FIELD| seq=%lu type=%lu vblank=%lu tick=%lu\n",
                       static_cast<unsigned long>(sequence),
                       static_cast<unsigned long>(pFieldStatus->Field),
                       static_cast<unsigned long>(pFieldStatus->VBlankCount),
                       static_cast<unsigned long>(GetTickCount()));
            }
        }
    }

    EmuSwapFS(); // XBox FS
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_Clear
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_Clear(
    DWORD Count,
    CONST D3DRECT* pRects,
    DWORD Flags,
    D3DCOLOR Color,
    float Z,
    DWORD Stencil)
{
    D3D_TRACE("Clear");
    EmuSwapFS(); // Win2k/XP FS
    const std::uint32_t traceSequence = cxbx::trace::RecordD3dCall(
        cxbx::trace::D3dApi::Clear, static_cast<std::uint32_t>(Flags),
        static_cast<std::uint32_t>(g_D3DDebugMarker));

    EmuLocateD3DDebugGlobals();
    DWORD* pApiCounters = EmuD3DPerfApiCounters();
    if(pApiCounters != NULL)
    {
        pApiCounters[EMU_API_D3DDEVICE_CLEAR]++;
    }
    g_D3DPerfPushBufferBytesWritten += sizeof(DWORD);

    EmuFlushTiledSurfaceLocks();
    EmuCommitSurfaceContainerLocks();
    EmuCommitTextureContainerLocks();

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_Clear\n"
               "(\n"
               "   Count               : 0x%.08X\n"
               "   pRects              : 0x%.08X\n"
               "   Flags               : 0x%.08X\n"
               "   Color               : 0x%.08X\n"
               "   Z                   : %f\n"
               "   Stencil             : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Count, pRects, Flags,
               Color, Z, Stencil);
    }
#endif

    // ******************************************************************
    // * adjust the parameters between the Xbox and PC D3D8 conventions
    // ******************************************************************
    {
        // TODO: D3DCLEAR_TARGET_A, *R, *G, *B don't exist on windows
        DWORD newFlags = 0;

        if(Flags & 0x000000f0)
            newFlags |= D3DCLEAR_TARGET;

        if(Flags & 0x00000001)
            newFlags |= D3DCLEAR_ZBUFFER;

        if(Flags & 0x00000002)
            newFlags |= D3DCLEAR_STENCIL;

        // On Xbox a Clear never fails. Drop the depth and stencil flags when
        // the guest's cached depth surface cannot honor them; the device is
        // left unbound (the backend owns targets), so the cache is the
        // authority here.
        if(newFlags & (D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL))
        {
            IDirect3DSurface8* pDepth = NULL;
            bool HasDepth = false;
            if(cxbx::d3d8::HostBackendRenders())
            {
                HasDepth = (g_pCachedZStencilSurface != NULL);
                pDepth = HasDepth ? g_pCachedZStencilSurface->EmuSurface8 : NULL;
            }

            if(!HasDepth || pDepth == NULL)
            {
                newFlags &= ~(D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL);
            }
            else
            {
                D3DSURFACE_DESC Desc;
                if(SUCCEEDED(pDepth->GetDesc(&Desc)) &&
                   Desc.Format != D3DFMT_D24S8 && Desc.Format != D3DFMT_D24X4S4 &&
                   Desc.Format != D3DFMT_D15S1)
                    newFlags &= ~D3DCLEAR_STENCIL;
            }
        }

        Flags = newFlags;
    }

    HRESULT ret = D3D_OK;
    {
        // The backend render target replaces the host backbuffer; the
        // PC-flag subset carries the target/z/stencil bits with the
        // call's z and stencil values. A Clear with rectangles clears only
        // those rectangles; an unreadable rectangle list falls back to the
        // whole-target clear.
        unsigned int rectCount = 0;
        if(Count != 0 && pRects != NULL)
        {
            if(EmuD3DIsReadableRange(pRects,
                                     static_cast<DWORD>(Count) * sizeof(D3DRECT)))
            {
                rectCount = Count;
            }
            else
            {
                EmuWarning("Clear: unreadable rectangle list (%lu rectangles at 0x%.08lX); clearing the whole target",
                           static_cast<unsigned long>(Count),
                           reinterpret_cast<unsigned long>(pRects));
            }
        }
        cxbx::d3d8::HostBackendClear(Flags, Color, Z, Stencil,
                                     rectCount != 0
                                         ? reinterpret_cast<const int*>(pRects)
                                         : nullptr,
                                     rectCount);
        ret = D3D_OK;
    }

    // Advance the recording pushbuffer offset to reflect the bytes this call
    // would have consumed in a real NV2A command stream.
    if(g_pRecordingPushBuffer != NULL)
        g_pRecordingPushBuffer->Size += 4;

    if(FAILED(ret))
    {
        static LONG WarnCount = 0;
        if(InterlockedIncrement(&WarnCount) <= 5)
            EmuWarning("Clear failed (0x%.08X) host flags=0x%.08X", ret, Flags);
    }

    if(g_pD3DSingleStepPusher != NULL && (*g_pD3DSingleStepPusher & 1) != 0)
    {
        // A read lock is the D3D8 host-side synchronization primitive available
        // here: it cannot complete until rendering into the target has drained.
        XTL::IDirect3DSurface8* pRenderTarget = NULL;
        if(SUCCEEDED(g_pD3DDevice8->GetRenderTarget(&pRenderTarget)) &&
           pRenderTarget != NULL)
        {
            XTL::D3DLOCKED_RECT LockedRect;
            RECT Pixel = { 0, 0, 1, 1 };
            if(SUCCEEDED(pRenderTarget->LockRect(&LockedRect, &Pixel, D3DLOCK_READONLY)))
                pRenderTarget->UnlockRect();
            pRenderTarget->Release();
        }

        if(pApiCounters != NULL)
            pApiCounters[EMU_API_D3DDEVICE_BLOCKUNTILIDLE]++;

        cxbx::trace::RecordD3dWait(cxbx::trace::D3dWaitReason::SingleStep,
                                   traceSequence, 0, false);
    }

    cxbx::trace::RecordD3dReturn(cxbx::trace::D3dApi::Clear, traceSequence,
                                 static_cast<std::uint32_t>(ret));
    EmuSwapFS(); // XBox FS

    return ret;
}

DWORD WINAPI XTL::EmuIDirect3DDevice8_SetDebugMarker(DWORD Marker)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetDebugMarker");
    DWORD PreviousMarker = g_D3DDebugMarker;
    g_D3DDebugMarker = Marker;
    EmuSwapFS(); // XBox FS
    return PreviousMarker;
}

DWORD WINAPI XTL::EmuIDirect3DDevice8_GetDebugMarker()
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("GetDebugMarker");
    DWORD Marker = g_D3DDebugMarker;
    EmuSwapFS(); // XBox FS
    return Marker;
}

VOID WINAPI XTL::EmuD3DPERF_Reset()
{
    D3D_TRACE("D3DPERF_Reset");
    EmuSwapFS(); // Win2k/XP FS
    EmuLocateD3DDebugGlobals();
    if(g_pD3DPerfStatistics != NULL)
    {
        memset(g_pD3DPerfStatistics + EMU_D3DPERF_WAIT_COUNTER_OFFSET, 0,
               EMU_D3DPERF_WAIT_COUNTER_DWORDS * sizeof(DWORD));
        memset(g_pD3DPerfStatistics + EMU_D3DPERF_API_COUNTER_OFFSET, 0,
               EMU_D3DAPI_MAX * sizeof(DWORD));
        memset(g_pD3DPerfStatistics + EMU_D3DPERF_RENDER_COUNTER_OFFSET, 0,
               EMU_D3DPERF_RENDER_COUNTER_DWORDS * sizeof(DWORD));
        memset(g_pD3DPerfStatistics + EMU_D3DPERF_TEXTURE_COUNTER_OFFSET, 0,
               EMU_D3DPERF_TEXTURE_COUNTER_DWORDS * sizeof(DWORD));
    }
    g_D3DPerfPushBufferBytesWritten = 0;
    g_D3DPerfEventDepth = 0;
    EmuSwapFS(); // XBox FS
}

VOID WINAPI XTL::EmuD3DPERF_GetPushBufferInfo(PVOID pInfo)
{
    D3D_TRACE("D3DPERF_GetPushBufferInfo");
    EmuSwapFS(); // Win2k/XP FS

    EmuD3DPushBufferInfo* pPushBufferInfo =
        static_cast<EmuD3DPushBufferInfo*>(pInfo);
    if(pPushBufferInfo != NULL)
    {
        pPushBufferInfo->PushBufferSize = sizeof(g_D3DPerfPushBuffer);
        pPushBufferInfo->PushSegmentSize = sizeof(g_D3DPerfPushBuffer);
        pPushBufferInfo->PushSegmentCount = 1;
        pPushBufferInfo->pPushBase = g_D3DPerfPushBuffer.data();
        pPushBufferInfo->pPushLimit =
            g_D3DPerfPushBuffer.data() + g_D3DPerfPushBuffer.size();
        pPushBufferInfo->PushBufferBytesWritten =
            g_D3DPerfPushBufferBytesWritten;
    }

    EmuSwapFS(); // XBox FS
}

VOID __cdecl XTL::EmuD3DPERF_SetMarker(DWORD Color, const char* Name, ...)
{
    (void)Color;
    (void)Name;
    D3D_TRACE("D3DPERF_SetMarker");
    EmuSwapFS(); // Win2k/XP FS
    EmuSwapFS(); // XBox FS
}

INT __cdecl XTL::EmuD3DPERF_BeginEvent(DWORD Color, const char* Name, ...)
{
    (void)Color;
    (void)Name;
    D3D_TRACE("D3DPERF_BeginEvent");
    EmuSwapFS(); // Win2k/XP FS
    const INT EventLevel = g_D3DPerfEventDepth++;
    EmuSwapFS(); // XBox FS
    return EventLevel;
}

INT WINAPI XTL::EmuD3DPERF_EndEvent()
{
    D3D_TRACE("D3DPERF_EndEvent");
    EmuSwapFS(); // Win2k/XP FS
    if(g_D3DPerfEventDepth > 0)
    {
        --g_D3DPerfEventDepth;
    }
    const INT EventLevel = g_D3DPerfEventDepth;
    EmuSwapFS(); // XBox FS
    return EventLevel;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_Present
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_Present(
    CONST RECT* pSourceRect,
    CONST RECT* pDestRect,
    PVOID pDummy1,
    PVOID pDummy2)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("Present");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_Present\n"
               "(\n"
               "   pSourceRect         : 0x%.08X\n"
               "   pDestRect           : 0x%.08X\n"
               "   pDummy1             : 0x%.08X\n"
               "   pDummy2             : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pSourceRect, pDestRect, pDummy1, pDummy2);
    }
#endif

    EmuFlushTiledSurfaceLocks();
    EmuCommitSurfaceContainerLocks();
    EmuCommitTextureContainerLocks();

    const HRESULT hRet = EmuPresentHostDevice(
        pSourceRect, pDestRect, static_cast<HWND>(pDummy1),
        static_cast<const RGNDATA*>(pDummy2));

    g_D3DDebugMarker = 0;

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * EmuComposeOverlay
// ******************************************************************
// Composite the latest converted overlay frame over the backbuffer right
// before Present. The backend owns that composition, so the title's
// HLE-managed state is unaffected.
static void EmuComposeOverlay()
{
    // The converted frame lives in the shared CPU BGRA cache; the backend
    // composites it from there (no device texture involved).
    if(!cxbx::d3d8::HostBackendRenders())
    {
        return;
    }
    if(g_pOverlayFrameBgra == nullptr || g_dwOverlayFrameW == 0 ||
       g_dwOverlayFrameH == 0)
    {
        return;
    }
    static bool warned = false;
    if(!cxbx::d3d8::HostBackendComposeOverlay(
           g_pOverlayFrameBgra, g_dwOverlayFrameW, g_dwOverlayFrameH,
           g_dwOverlayFrameW * 4) &&
       !warned)
    {
        warned = true;
        EmuWarning("Vulkan movie overlay composition failed");
    }
}

static void EmuPacePresent(
    LARGE_INTEGER& NextDeadline,
    LONGLONG PeriodNumerator,
    LONGLONG PeriodDenominator)
{
    static LARGE_INTEGER Frequency = {};

    if(Frequency.QuadPart == 0 && !QueryPerformanceFrequency(&Frequency))
    {
        return;
    }

    LARGE_INTEGER Now = {};
    QueryPerformanceCounter(&Now);
    const LONGLONG Interval =
        Frequency.QuadPart * PeriodNumerator / PeriodDenominator;
    if(Interval <= 0)
    {
        return;
    }

    if(NextDeadline.QuadPart == 0 || Now.QuadPart >= NextDeadline.QuadPart)
    {
        // Skip periods that elapsed while the guest was decoding or blocked.
        // Never issue a burst of catch-up updates or presents.
        NextDeadline.QuadPart = cxbx::d3d::NextPresentDeadline(
            Now.QuadPart, NextDeadline.QuadPart, Interval);
        return;
    }

    const LONGLONG Target = NextDeadline.QuadPart;
    do
    {
        const LONGLONG RemainingMilliseconds =
            (Target - Now.QuadPart) * 1000 / Frequency.QuadPart;
        if(RemainingMilliseconds > 1)
        {
            Sleep(static_cast<DWORD>(RemainingMilliseconds - 1));
        }
        else
        {
            SwitchToThread();
        }
        QueryPerformanceCounter(&Now);
    } while(Now.QuadPart < Target);

    NextDeadline.QuadPart = Target + Interval;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_Swap
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_Swap(
    DWORD Flags)
{
    EmuSwapFS(); // XBox FS
    D3D_TRACE("Swap");

    EmuFrameProfileFrame();

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_Swap\n"
               "(\n"
               "   Flags               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Flags);
    }
#endif

    // 4627-era titles always pass 0; the 5849 library swaps with real flag
    // bits (0 means D3DSWAP default 5 inside the library). All of them still
    // reduce to presenting the frame on the host, so warn instead of killing
    // the emulation.
    if(Flags != 0)
        EmuWarning("EmuIDirect3DDevice8_Swap: Flags = 0x%.08X (ignored)", Flags);

    EmuFlushTiledSurfaceLocks();
    EmuCommitSurfaceContainerLocks();
    EmuCommitTextureContainerLocks();

    EmuComposeOverlay();
    g_OverlayAwaitingSwap.store(false, std::memory_order_relaxed);

    // Windowed host Present does not reliably block for the Xbox's 60 Hz
    // display cadence. Pace every Swap so frame-counted title animations and
    // attract-mode timeouts do not run at unrestricted host speed. If Present
    // already blocked, EmuPacePresent advances over that elapsed period without
    // adding another wait.
    cxbx::d3d8::PresentPacing pacing([] { EmuPacePresent(g_NextSwapPresent, 1, 60); });
    const HRESULT hRet = EmuPresentHostDevice(nullptr, nullptr, nullptr, nullptr, &pacing);

    if(g_pOverlayFrameBgra != nullptr &&
       cxbx::trace::IsEnabled(cxbx::trace::Channel::Media))
    {
        cxbx::trace::RecordBinary(
            cxbx::trace::Event::MediaPresent,
            g_OverlayFrameGeneration.load(std::memory_order_relaxed));
    }

    // The debug runtime scopes markers to one presented frame.
    g_D3DDebugMarker = 0;

    // Draw bisection/tracing counts draws per presented frame.
    g_D3DDebugFrame++;
    g_D3DDebugDrawIndex = 0;
    EmuD3DPerfFrameBoundary();

    if(g_D3DCallStatsEnabled == 1)
    {
        static DWORD s_dwSwapCount = 0;

        if((++s_dwSwapCount & 127) == 0)
            EmuD3DDumpCallStats();
    }

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * Immediate-mode drawing (D3DDevice_Begin / SetVertexData* / End)
// ******************************************************************
// * The Xbox immediate mode streams per-vertex attributes into the push
// * buffer; a vertex is emitted whenever the position register (0, or the
// * -1 "vertex" pseudo-register) is written. Collect the vertices host-side
// * and draw them with DrawPrimitiveUP on End -- pretransformed UI quads
// * (menus, text) are the main users of this path.
// ******************************************************************
struct EmuImVertex
{
    FLOAT x, y, z, rhw;
    DWORD Diffuse;
    FLOAT u, v;
};

#define EMU_IM_FVF      (D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1)
#define EMU_IM_MAXVERTS 8192

static EmuImVertex g_EmuImVerts[EMU_IM_MAXVERTS];
static EmuImVertex g_EmuImCur = { 0, 0, 0, 1.0f, 0xFFFFFFFF, 0, 0 };
static DWORD g_EmuImPrim = 0;
static int g_EmuImCount = 0;
static BOOL g_EmuImActive = FALSE;
static BOOL g_EmuImCustomShader = FALSE;
static BOOL g_EmuImConvertedYuv = FALSE;
static BOOL g_EmuCurrentVertexShaderIsCustom = FALSE;
// Raw FVF (low-bit handles) of the active vertex shader; the P2 render path
// uses it to interpret DrawVerticesUP vertex streams.
static DWORD g_EmuCurrentFvf = 0;
static cxbx::d3d::FixedFunctionSource g_EmuFixedLayout{};

VOID WINAPI XTL::EmuIDirect3DDevice8_Begin(
    X_D3DPRIMITIVETYPE PrimitiveType)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("Begin");

#ifdef _DEBUG_TRACE
    printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_Begin(%d)\n", GetCurrentThreadId(), PrimitiveType);
#endif

    g_EmuImPrim = (DWORD)PrimitiveType;
    g_EmuImCount = 0;
    g_EmuImActive = TRUE;
    g_EmuImCustomShader = g_EmuCurrentVertexShaderIsCustom;
    g_EmuImConvertedYuv = g_bStage0ConvertedYuv;
    g_EmuImCur.rhw = 1.0f;
    g_EmuImCur.Diffuse = 0xFFFFFFFF;

    EmuSwapFS(); // XBox FS
}

VOID WINAPI XTL::EmuIDirect3DDevice8_SetVertexData4f(
    INT Register,
    FLOAT a,
    FLOAT b,
    FLOAT c,
    FLOAT d)
{
    D3D_TRACE("SetVertexData4f");
    EmuSwapFS(); // Win2k/XP FS

    switch(Register)
    {
        case -1: // D3DVSDE_VERTEX: final position write, emits the vertex
        case 0:  // D3DVSDE_POSITION
            g_EmuImCur.x = a;
            g_EmuImCur.y = b;
            if(g_EmuImCustomShader)
            {
                // Xbox UI shaders commonly pack screen-space position in v0.xy
                // and texture coordinates in v0.zw (for example CXBFont).
                g_EmuImCur.z = 0.0f;
                g_EmuImCur.rhw = 1.0f;
                g_EmuImCur.u = c;
                g_EmuImCur.v = d;
            }
            else
            {
                g_EmuImCur.z = c;
                g_EmuImCur.rhw = (d == 0.0f) ? 1.0f : d;
            }
            if(g_EmuImActive && g_EmuImCount < EMU_IM_MAXVERTS)
                g_EmuImVerts[g_EmuImCount++] = g_EmuImCur;
            break;

        case 3: // D3DVSDE_DIFFUSE as floats
        {
            DWORD r = (DWORD)(a * 255.0f) & 0xFF;
            DWORD g = (DWORD)(b * 255.0f) & 0xFF;
            DWORD bl = (DWORD)(c * 255.0f) & 0xFF;
            DWORD al = (DWORD)(d * 255.0f) & 0xFF;
            g_EmuImCur.Diffuse = (al << 24) | (r << 16) | (g << 8) | bl;
            break;
        }

        case 9: // D3DVSDE_TEXCOORD0
            if(g_EmuImConvertedYuv && g_dwOverlayW != 0 && g_dwOverlayH != 0)
            {
                // Xbox linear textures use texel-space coordinates. The YUY2
                // fallback is a normal host RGB texture, so normalize its UVs.
                g_EmuImCur.u = a / (FLOAT)g_dwOverlayW;
                g_EmuImCur.v = b / (FLOAT)g_dwOverlayH;
            }
            else
            {
                g_EmuImCur.u = a;
                g_EmuImCur.v = b;
            }
            break;

        default:
            // other attribute registers (normal, specular, tex1..3) are not
            // part of the pretransformed-UI vertex; ignore
            break;
    }

    EmuSwapFS(); // XBox FS
}

VOID WINAPI XTL::EmuIDirect3DDevice8_SetVertexData2f(
    INT Register,
    FLOAT a,
    FLOAT b)
{
    D3D_TRACE("SetVertexData2f");
    // 2f writes to the position register leave z=0, w=1
    XTL::EmuIDirect3DDevice8_SetVertexData4f(Register, a, b, 0.0f, 1.0f);
}

VOID WINAPI XTL::EmuIDirect3DDevice8_SetVertexDataColor(
    INT Register,
    DWORD Color)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetVertexDataColor");

    if(Register == 3)
        g_EmuImCur.Diffuse = Color;

    EmuSwapFS(); // XBox FS
}

static void EmuUpdateDeferredStates();

VOID WINAPI XTL::EmuIDirect3DDevice8_End()
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("End");

#ifdef _DEBUG_TRACE
    printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_End() verts=%d\n", GetCurrentThreadId(), g_EmuImCount);
#endif

    if(g_EmuImActive && g_EmuImCount >= 3 && g_pD3DDevice8 != 0)
    {
        EmuUpdateDeferredStates();
        g_pD3DDevice8->SetVertexShader(EMU_IM_FVF);

        if(g_EmuImPrim == 8) // X_D3DPT_QUADLIST: expand each quad to two triangles
        {
            static EmuImVertex Tris[EMU_IM_MAXVERTS + (EMU_IM_MAXVERTS / 2)];
            int Quads = g_EmuImCount / 4;
            int n = 0;
            for(int q = 0; q < Quads; q++)
            {
                EmuImVertex* v = &g_EmuImVerts[q * 4];
                Tris[n++] = v[0];
                Tris[n++] = v[1];
                Tris[n++] = v[2];
                Tris[n++] = v[0];
                Tris[n++] = v[2];
                Tris[n++] = v[3];
            }
            if(EmuD3DDrawGate("End", D3DPT_TRIANGLELIST, n / 3))
            {
                __try
                {
                    cxbx::d3d8::HostBackendDrawUP(
                        D3DPT_TRIANGLELIST, n / 3, Tris,
                        sizeof(EmuImVertex), 16 /*D3DCOLOR after rhw*/,
                        20 /*u,v after diffuse*/, 0, 0xFFFFFFFFu);
                }
                __except(EXCEPTION_EXECUTE_HANDLER)
                {
                }
                EmuD3DDrawPost();
            }
        }
        else
        {
            D3DPRIMITIVETYPE PCPrim = EmuPrimitiveType((X_D3DPRIMITIVETYPE)g_EmuImPrim);
            UINT PrimCount = EmuD3DVertex2PrimitiveCount((X_D3DPRIMITIVETYPE)g_EmuImPrim, g_EmuImCount);
            if(EmuD3DDrawGate("End", PCPrim, PrimCount))
            {
                __try
                {
                    if(cxbx::d3d8::HostBackendRenders())
                    {
                        cxbx::d3d8::HostBackendDrawUP(
                            PCPrim, PrimCount, g_EmuImVerts,
                            sizeof(EmuImVertex), 16 /*D3DCOLOR after rhw*/,
                            20 /*u,v after diffuse*/, 0, 0xFFFFFFFFu);
                    }
                }
                __except(EXCEPTION_EXECUTE_HANDLER)
                {
                }
                EmuD3DDrawPost();
            }
        }
    }

    g_EmuImActive = FALSE;
    g_EmuImCount = 0;

    EmuSwapFS(); // XBox FS
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_MakeSpace
// ******************************************************************
DWORD* WINAPI XTL::EmuIDirect3DDevice8_MakeSpace()
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("MakeSpace");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_MakeSpace();\n", GetCurrentThreadId());
    }
#endif

    // Consume the preceding reservation before reusing its storage.
    EmuFlushInlineConstants();
    g_PushScratch[0] = 0;
    DWORD* const pushBuffer = g_PushScratch.data();
    if(g_InlinePushCursor != nullptr)
    {
        g_LastScratchPut = reinterpret_cast<DWORD>(pushBuffer);
        *g_InlinePushCursor = reinterpret_cast<DWORD>(pushBuffer);
        g_InlinePushCursor[1] = reinterpret_cast<DWORD>(pushBuffer + g_PushScratch.size());
    }

    EmuSwapFS(); // XBox FS

    return pushBuffer;
}

// ******************************************************************
// * func: EmuIDirect3DResource8_Register
// ******************************************************************
struct EmuRegisteredCubemapSurface
{
    XTL::X_D3DResource* Resource;
    XTL::IDirect3DCubeTexture8* HostTexture;
    DWORD Face;
};

struct EmuRegisteredCubemapGroup
{
    XTL::IDirect3DCubeTexture8* HostTexture;
    std::uintptr_t SourceBase;
    std::size_t FaceStride;
};

static std::vector<EmuRegisteredCubemapSurface>
    g_EmuRegisteredCubemapSurfaces;
static std::vector<EmuRegisteredCubemapGroup> g_EmuRegisteredCubemapGroups;

static void EmuRememberRegisteredCubemapSurface(
    XTL::X_D3DResource* resource,
    XTL::IDirect3DCubeTexture8* hostTexture,
    const void* source,
    std::size_t faceStride)
{
    if(resource == nullptr || hostTexture == nullptr ||
       source == nullptr || faceStride == 0)
    {
        return;
    }

    const std::uintptr_t sourceAddress =
        reinterpret_cast<std::uintptr_t>(source);
    DWORD face = 0;
    bool foundGroup = false;
    for(const EmuRegisteredCubemapGroup& group :
        g_EmuRegisteredCubemapGroups)
    {
        if(group.HostTexture != hostTexture ||
           group.FaceStride != faceStride ||
           sourceAddress < group.SourceBase)
        {
            continue;
        }

        const std::uintptr_t offset = sourceAddress - group.SourceBase;
        if(offset < faceStride * 6 && offset % faceStride == 0)
        {
            face = static_cast<DWORD>(offset / faceStride);
            foundGroup = true;
            break;
        }
    }

    if(!foundGroup)
    {
        g_EmuRegisteredCubemapGroups.push_back(
            { hostTexture, sourceAddress, faceStride });
    }

    for(EmuRegisteredCubemapSurface& surface :
        g_EmuRegisteredCubemapSurfaces)
    {
        if(surface.Resource == resource)
        {
            surface.HostTexture = hostTexture;
            surface.Face = face;
            return;
        }
    }

    g_EmuRegisteredCubemapSurfaces.push_back(
        { resource, hostTexture, face });
}

static DWORD EmuRegisteredCubemapSurfaceFace(
    const XTL::X_D3DResource* resource)
{
    for(const EmuRegisteredCubemapSurface& surface :
        g_EmuRegisteredCubemapSurfaces)
    {
        if(surface.Resource == resource)
        {
            return surface.Face;
        }
    }
    return 0;
}

// SEH body helper (C2712: EmuRegisterCubeTexture holds std::vector staging,
// and a function containing __try may declare no destructor-bearing object).
static HRESULT EmuCreateCubeTextureGuarded(
    XTL::X_D3DResource* pResource, DWORD EdgeLength, DWORD hostMipLevels,
    XTL::D3DFORMAT Format)
{
    HRESULT result = D3DERR_INVALIDCALL;
    __try
    {
        result = g_pD3DDevice8->CreateCubeTexture(
            EdgeLength, hostMipLevels, 0, Format, XTL::D3DPOOL_MANAGED,
            &pResource->EmuCubeTexture8);
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        result = D3DERR_INVALIDCALL;
    }
    return result;
}

// SEH body helper (C2712: the registration body holds std::vector staging,
// and a function containing __try may declare no destructor-bearing object).
static bool EmuMemcpyGuarded(void* destination, const void* source, DWORD size)
{
    __try
    {
        memcpy(destination, source, size);
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
    return true;
}

static HRESULT EmuRegisterCubeTexture(
    XTL::X_D3DResource* pResource,
    const void* pSource,
    const void* pAlternateSource,
    DWORD EdgeLength,
    DWORD MipLevels,
    XTL::D3DFORMAT Format,
    BOOL Swizzled,
    DWORD BytesPerPixel,
    BOOL Compressed,
    DWORD BytesPerBlock)
{
    constexpr std::uint64_t CubeFaceCount = 6;
    constexpr std::uint64_t CubeFaceAlignment = 128;

    if(pResource == NULL || EdgeLength == 0 || MipLevels == 0 ||
       (!Swizzled && !Compressed) ||
       (Swizzled && BytesPerPixel == 0) ||
       (Compressed && BytesPerBlock == 0))
    {
        return D3DERR_INVALIDCALL;
    }

    std::uint64_t faceBytes64 = 0;
    DWORD levelWidth = EdgeLength;
    DWORD levelHeight = EdgeLength;
    for(DWORD level = 0; level < MipLevels; ++level)
    {
        const std::uint64_t levelBytes =
            Compressed
                ? static_cast<std::uint64_t>((levelWidth + 3) / 4) *
                      ((levelHeight + 3) / 4) * BytesPerBlock
                : static_cast<std::uint64_t>(levelWidth) * levelHeight *
                      BytesPerPixel;
        faceBytes64 += levelBytes;
        levelWidth = levelWidth > 1 ? levelWidth / 2 : 1;
        levelHeight = levelHeight > 1 ? levelHeight / 2 : 1;
    }

    const std::uint64_t faceStride64 =
        ((faceBytes64 + CubeFaceAlignment - 1) / CubeFaceAlignment) *
        CubeFaceAlignment;
    const std::uint64_t sourceBytes64 = faceStride64 * CubeFaceCount;
    if(faceBytes64 == 0 ||
       faceBytes64 > (std::numeric_limits<std::size_t>::max)() ||
       sourceBytes64 > MAXDWORD)
    {
        return D3DERR_INVALIDCALL;
    }

    const std::size_t faceBytes =
        Compressed
            ? cxbx::d3d::CompressedTextureMipChainSize(
                  EdgeLength, EdgeLength, BytesPerBlock, MipLevels)
            : cxbx::d3d::TextureMipChainSize(
                  EdgeLength, EdgeLength, BytesPerPixel, MipLevels);
    const std::size_t faceStride =
        cxbx::d3d::AlignTextureSize(faceBytes, CubeFaceAlignment);
    if(faceBytes != faceBytes64 || faceStride != faceStride64)
    {
        return D3DERR_INVALIDCALL;
    }

    const DWORD hostMipLevels = static_cast<DWORD>(
        cxbx::d3d::HostTextureMipLevelCount(
            EdgeLength, EdgeLength, MipLevels));

    HRESULT result = EmuCreateCubeTextureGuarded(
        pResource, EdgeLength, hostMipLevels, Format);
    if(FAILED(result) || pResource->EmuCubeTexture8 == NULL)
    {
        EmuWarning("Resource_Register: CreateCubeTexture(%lu, %lu, format=0x%.08lX) "
                   "failed (0x%.08lX); using a blank placeholder",
                   static_cast<unsigned long>(EdgeLength),
                   static_cast<unsigned long>(hostMipLevels),
                   static_cast<unsigned long>(Format),
                   static_cast<unsigned long>(result));

        pResource->EmuCubeTexture8 = NULL;
        result = EmuCreateCubeTextureGuarded(
            pResource, 4, 1, XTL::D3DFMT_A8R8G8B8);

        if(FAILED(result) || pResource->EmuCubeTexture8 == NULL)
        {
            EmuWarning("Resource_Register: cubemap placeholder creation failed "
                       "(0x%.08lX); resource left unbacked",
                       static_cast<unsigned long>(result));
            return result;
        }

        EmuRememberHostResource(pResource->EmuCubeTexture8);
        return D3D_OK;
    }

    EmuRememberHostResource(pResource->EmuCubeTexture8);

    const DWORD sourceBytes = static_cast<DWORD>(sourceBytes64);
    std::vector<BYTE> sourceCopy;
    bool copiedSource = EmuD3DCopyReadableRange(
        pSource, sourceBytes, sourceCopy);
    if(!copiedSource && pAlternateSource != pSource)
    {
        copiedSource = EmuD3DCopyReadableRange(
            pAlternateSource, sourceBytes, sourceCopy);
    }
    if(!copiedSource)
    {
        EmuWarning("Resource_Register: cubemap source is unreadable "
                   "(edge=%lu levels=%lu bytes=0x%.08lX); texture left blank",
                   static_cast<unsigned long>(EdgeLength),
                   static_cast<unsigned long>(MipLevels),
                   static_cast<unsigned long>(sourceBytes));
        return D3D_OK;
    }

    const DWORD copyMipLevels = (std::min)(MipLevels, pResource->EmuCubeTexture8->GetLevelCount());
    for(DWORD face = 0; face < CubeFaceCount; ++face)
    {
        std::size_t sourceOffset = face * faceStride;
        levelWidth = EdgeLength;
        levelHeight = EdgeLength;

        for(DWORD level = 0; level < copyMipLevels; ++level)
        {
            const DWORD levelBytes =
                Compressed
                    ? static_cast<DWORD>(
                          cxbx::d3d::CompressedTextureLevelSize(
                              levelWidth, levelHeight, BytesPerBlock))
                    : levelWidth * levelHeight * BytesPerPixel;
            XTL::D3DLOCKED_RECT lockedRect = {};
            result = pResource->EmuCubeTexture8->LockRect(
                static_cast<XTL::D3DCUBEMAP_FACES>(face), level,
                &lockedRect, NULL, 0);
            if(FAILED(result))
            {
                EmuWarning("Resource_Register: cubemap face %lu level %lu lock "
                           "failed (0x%.08lX)",
                           static_cast<unsigned long>(face),
                           static_cast<unsigned long>(level),
                           static_cast<unsigned long>(result));
                return D3D_OK;
            }

            BYTE* levelSource = sourceCopy.data() + sourceOffset;
            if(Swizzled)
            {
                RECT sourceRect = { 0, 0, 0, 0 };
                POINT destinationPoint = { 0, 0 };
                XTL::EmuXGUnswizzleRect(
                    levelSource, levelWidth, levelHeight, 1,
                    lockedRect.pBits, lockedRect.Pitch,
                    sourceRect, destinationPoint, BytesPerPixel);
            }
            else
            {
                const DWORD rowBytes =
                    ((levelWidth + 3) / 4) * BytesPerBlock;
                const DWORD blockRows = (levelHeight + 3) / 4;
                BYTE* destination = static_cast<BYTE*>(lockedRect.pBits);
                const BYTE* source = levelSource;
                for(DWORD row = 0; row < blockRows; ++row)
                {
                    memcpy(destination, source, rowBytes);
                    destination += lockedRect.Pitch;
                    source += rowBytes;
                }
            }

            pResource->EmuCubeTexture8->UnlockRect(
                static_cast<XTL::D3DCUBEMAP_FACES>(face), level);
            sourceOffset += levelBytes;
            levelWidth = levelWidth > 1 ? levelWidth / 2 : 1;
            levelHeight = levelHeight > 1 ? levelHeight / 2 : 1;
        }
    }

    if(EmuD3DTexTraceEnabled())
    {
        printf("TEX| cubemap-registered resource=0x%.08lX host=0x%.08lX "
               "edge=%lu levels=%lu face_stride=0x%.08lX bytes=0x%.08lX\n",
               reinterpret_cast<unsigned long>(pResource),
               reinterpret_cast<unsigned long>(pResource->EmuCubeTexture8),
               static_cast<unsigned long>(EdgeLength),
               static_cast<unsigned long>(copyMipLevels),
               static_cast<unsigned long>(faceStride),
               static_cast<unsigned long>(sourceBytes));
    }

    return D3D_OK;
}

// SEH body helper (C2712: EmuRegisterVolumeTexture holds std::vector staging,
// and a function containing __try may declare no destructor-bearing object).
static HRESULT EmuCreateVolumeTextureGuarded(
    XTL::X_D3DResource* pResource, DWORD Width, DWORD Height, DWORD Depth,
    XTL::D3DFORMAT Format)
{
    HRESULT result = D3DERR_INVALIDCALL;
    __try
    {
        result = g_pD3DDevice8->CreateVolumeTexture(
            Width, Height, Depth, 1, 0, Format, XTL::D3DPOOL_MANAGED,
            &pResource->EmuVolumeTexture8);
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        result = D3DERR_INVALIDCALL;
    }
    return result;
}

// A registered swizzled volume texture: one Morton-ordered block holds every
// slice of level 0. Back the resource with a native volume carrying all of
// them, so the bind pull hands the backend a 3D image. (The flat texture path
// keeps slice 0 only and unswizzles depth*height rows into a one-slice
// container.) Returns the creation result; an unreadable source leaves the
// volume blank.
static HRESULT EmuRegisterVolumeTexture(
    XTL::X_D3DResource* pResource,
    const void* pSource,
    const void* pAlternateSource,
    DWORD Width,
    DWORD Height,
    DWORD Depth,
    XTL::D3DFORMAT Format,
    DWORD BytesPerPixel)
{
    if(pResource == NULL || Width == 0 || Height == 0 || Depth <= 1 ||
       BytesPerPixel == 0)
    {
        return D3DERR_INVALIDCALL;
    }

    const std::uint64_t sourceBytes64 =
        static_cast<std::uint64_t>(Width) * Height * Depth * BytesPerPixel;
    if(sourceBytes64 > MAXDWORD)
    {
        return D3DERR_INVALIDCALL;
    }
    const DWORD sourceBytes = static_cast<DWORD>(sourceBytes64);

    HRESULT result = EmuCreateVolumeTextureGuarded(
        pResource, Width, Height, Depth, Format);
    if(FAILED(result) || pResource->EmuVolumeTexture8 == NULL)
    {
        EmuWarning("Resource_Register: CreateVolumeTexture(%lu, %lu, %lu, format=0x%.08lX) "
                   "failed (0x%.08lX); resource left unbacked",
                   static_cast<unsigned long>(Width),
                   static_cast<unsigned long>(Height),
                   static_cast<unsigned long>(Depth),
                   static_cast<unsigned long>(Format),
                   static_cast<unsigned long>(result));

        pResource->EmuVolumeTexture8 = NULL;
        return result;
    }

    EmuRememberHostResource(pResource->EmuVolumeTexture8);

    std::vector<BYTE> sourceCopy;
    bool copiedSource = EmuD3DCopyReadableRange(
        pSource, sourceBytes, sourceCopy);
    if(!copiedSource && pAlternateSource != pSource)
    {
        copiedSource = EmuD3DCopyReadableRange(
            pAlternateSource, sourceBytes, sourceCopy);
    }
    if(!copiedSource)
    {
        EmuWarning("Resource_Register: volume source is unreadable "
                   "(%lux%lux%lu bytes=0x%.08lX); texture left blank",
                   static_cast<unsigned long>(Width),
                   static_cast<unsigned long>(Height),
                   static_cast<unsigned long>(Depth),
                   static_cast<unsigned long>(sourceBytes));
        return D3D_OK;
    }

    // The unswizzle writes tight slices back to back; the locked volume may
    // carry padded pitches, so it goes through a tight staging buffer first.
    const DWORD rowBytes = Width * BytesPerPixel;
    std::vector<BYTE> slices;
    try
    {
        slices.resize(sourceBytes);
    }
    catch(...)
    {
    }
    if(slices.empty())
    {
        EmuWarning("Resource_Register: volume %lux%lux%lu (bytes=0x%.08lX) "
                   "does not fit in host memory; texture left blank",
                   static_cast<unsigned long>(Width),
                   static_cast<unsigned long>(Height),
                   static_cast<unsigned long>(Depth),
                   static_cast<unsigned long>(sourceBytes));
        return D3D_OK;
    }

    RECT sourceRect = { 0, 0, 0, 0 };
    POINT destinationPoint = { 0, 0 };
    XTL::EmuXGUnswizzleRect(
        sourceCopy.data(), Width, Height, Depth, slices.data(), rowBytes,
        sourceRect, destinationPoint, BytesPerPixel);

    XTL::D3DLOCKED_BOX lockedBox = {};
    result = pResource->EmuVolumeTexture8->LockBox(0, &lockedBox, NULL, 0);
    if(FAILED(result) || lockedBox.pBits == NULL)
    {
        EmuWarning("Resource_Register: volume level 0 lock failed (0x%.08lX)",
                   static_cast<unsigned long>(result));
        return D3D_OK;
    }

    for(DWORD slice = 0; slice < Depth; ++slice)
    {
        for(DWORD row = 0; row < Height; ++row)
        {
            memcpy(static_cast<BYTE*>(lockedBox.pBits) +
                       static_cast<std::size_t>(slice) * lockedBox.SlicePitch +
                       static_cast<std::size_t>(row) * lockedBox.RowPitch,
                   slices.data() +
                       (static_cast<std::size_t>(slice) * Height + row) *
                           rowBytes,
                   rowBytes);
        }
    }
    pResource->EmuVolumeTexture8->UnlockBox(0);

    if(EmuD3DTexTraceEnabled())
    {
        printf("TEX| volume-registered resource=0x%.08lX host=0x%.08lX "
               "%lux%lux%lu bytes=0x%.08lX\n",
               reinterpret_cast<unsigned long>(pResource),
               reinterpret_cast<unsigned long>(pResource->EmuVolumeTexture8),
               static_cast<unsigned long>(Width),
               static_cast<unsigned long>(Height),
               static_cast<unsigned long>(Depth),
               static_cast<unsigned long>(sourceBytes));
    }

    return D3D_OK;
}

// The registration body. Guarded by the __try in
// EmuIDirect3DResource8_Register; kept in its own function because C2712
// bans destructor-bearing objects (the std::vector staging below) in any
// function containing __try.
namespace XTL
{

static HRESULT EmuResourceRegisterGuardedBody(
    X_D3DResource* pThis,
    PVOID pBase)
{
    HRESULT hRet = D3D_OK;
    {

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
        {
            printf("EmuD3D8 (0x%X): EmuIDirect3DResource8_Register\n"
                   "(\n"
                   "   pThis               : 0x%.08X\n"
                   "   pBase               : 0x%.08X\n"
                   ");\n",
                   GetCurrentThreadId(), pThis, pBase);
        }
#endif

        HRESULT hRet;

        X_D3DResource* pResource = (X_D3DResource*)pThis;

        DWORD dwCommonType = pResource->Common & X_D3DCOMMON_TYPE_MASK;

        const DWORD dwRegisterBase = reinterpret_cast<DWORD>(pBase);
        const DWORD dwDataOffset = pThis->Data;
        const DWORD dwUnmaskedDataAddress = dwRegisterBase + dwDataOffset;
        const bool isPushBuffer = dwCommonType == X_D3DCOMMON_TYPE_PUSHBUFFER;

        ULONG contiguousBlockSize = 0;
        const ULONG contiguousBlockBase =
            EmuContiguousBlockBase(dwUnmaskedDataAddress, &contiguousBlockSize);
        const bool hasTrackedBacking = contiguousBlockBase != 0;

        // Xbox D3DResource::Register adds the resource's Data offset to pBase and
        // masks non-push-buffer resources into the NV2A's 28-bit UMA address
        // window. Guest code can therefore pass a pointer-shaped alias which is
        // unreadable on the host even though its masked address names live title
        // memory. Match the XDK routine before inspecting or copying the resource.
        const DWORD dwResolvedDataAddress = cxbx::d3d::XboxResourceDataAddress(
            reinterpret_cast<std::uintptr_t>(pBase), pThis->Data, isPushBuffer);

        // The masked address names the memory for the NV2A only; the host
        // reads the title's own pointer. Take the unmasked address wherever it
        // is readable memory, whether or not the contiguous-allocation tracker
        // knows the block: titles keep resources in their own arenas above the
        // 256 MiB D3D resource window (Turok's level textures at 0x11xxxxxx,
        // Arx Fatalis' index buffers at 0x18xxxxxx), whose masked 0x0Nxxxxxx
        // alias maps nothing here.
        const bool hasUnmaskedBacking =
            hasTrackedBacking ||
            EmuD3DIsReadableRange(
                reinterpret_cast<const void*>(dwUnmaskedDataAddress), 1);
        const DWORD dwHostDataAddress = isPushBuffer
                                            ? dwResolvedDataAddress
                                            : cxbx::d3d::XboxResourceHostDataAddress(
                                                  dwRegisterBase, dwDataOffset,
                                                  hasUnmaskedBacking);

        // Preserve the XDK's masked guest/NV2A address semantics for whatever
        // is left: a pointer whose unmasked form is unreadable keeps the
        // masked address the XDK computes.
        pBase = reinterpret_cast<PVOID>(dwHostDataAddress);

        // ******************************************************************
        // * Determine the resource type, and initialize
        // ******************************************************************
        switch(dwCommonType)
        {
            case X_D3DCOMMON_TYPE_PALETTE:
            {
                // Packed palettes reference guest-owned ARGB entries. Lock is
                // not a COM interface and the backing belongs to the archive.
                const auto count = cxbx::d3d::PaletteEntries(pThis->Common);
                if(!EmuD3DIsReadableRange(pBase, count * sizeof(D3DCOLOR)))
                    return D3DERR_INVALIDCALL;
                pThis->Data = dwHostDataAddress;
                pThis->Lock = 0;
                return D3D_OK;
            }
            case X_D3DCOMMON_TYPE_VERTEXBUFFER:
            {
#ifdef _DEBUG_TRACE
                printf("EmuIDirect3DResource8_Register (0x%X) : Creating VertexBuffer...\n", GetCurrentThreadId());
#endif

                X_D3DVertexBuffer* pVertexBuffer = (X_D3DVertexBuffer*)pResource;

                // ******************************************************************
                // * Create the vertex buffer
                // ******************************************************************
                {
                    PVOID vertexData = reinterpret_cast<PVOID>(dwHostDataAddress);
                    const DWORD dwSize = hasTrackedBacking
                                             ? contiguousBlockSize -
                                                   (dwUnmaskedDataAddress - contiguousBlockBase)
                                             : EmuCheckAllocationSize(vertexData);

                    // Registered Xbox vertex buffers retain their title-owned UMA
                    // backing store. Preserve that source separately from the host
                    // D3D copy so CPU vertex-shader draws observe later guest writes.
                    EmuResetRegisteredVertexBuffer(pVertexBuffer, vertexData, dwSize);

                    // The allocation tracker supplies an upper bound, often
                    // the entire remaining arena. A copy per mesh exhausts
                    // the 32-bit address space. Locks and draw paths validate
                    // the live registration before consuming its bytes.
                    if(cxbx::d3d8::HostBackendRenders() &&
                       EmuFindRegisteredVertexBuffer(pVertexBuffer) != nullptr &&
                       EmuD3DIsReadableRange(vertexData, dwSize))
                    {
                        pResource->EmuVertexBuffer8 = static_cast<IDirect3DVertexBuffer8*>(
                            cxbx::d3d8::native::CreateRegisteredVertexBuffer(g_pNativeDevice, dwSize));
                        if(pResource->EmuVertexBuffer8 == nullptr)
                        {
                            EmuDiscardRegisteredVertexBuffer(pVertexBuffer);
                            return D3DERR_OUTOFVIDEOMEMORY;
                        }
                        pResource->Data = dwHostDataAddress;
                        break;
                    }

                    hRet = g_pD3DDevice8->CreateVertexBuffer(
                        dwSize, 0, 0, D3DPOOL_MANAGED,
                        &pResource->EmuVertexBuffer8);

                    // A zero / unknown allocation size (common when a partial-HLE
                    // title registers a resource whose backing size can't be
                    // determined) makes CreateVertexBuffer fail and leaves
                    // EmuVertexBuffer8 NULL; locking it then crashes the render
                    // thread. Warn and leave the resource unbacked instead.
                    if(FAILED(hRet) || pResource->EmuVertexBuffer8 == 0)
                    {
                        EmuWarning("EmuIDirect3DResource8_Register: CreateVertexBuffer(%u) failed (0x%.08X) -- resource left unbacked",
                                   dwSize, hRet);
                        pResource->EmuVertexBuffer8 = 0;
                        pResource->Data = 0;
                        EmuDiscardRegisteredVertexBuffer(pVertexBuffer);
                        break;
                    }

                    BYTE* pData = 0;

                    hRet = pResource->EmuVertexBuffer8->Lock(0, 0, &pData, 0);

                    if(FAILED(hRet) || pData == 0)
                    {
                        EmuWarning("EmuIDirect3DResource8_Register: VertexBuffer Lock failed -- resource left unbacked");
                        EmuDiscardRegisteredVertexBuffer(pVertexBuffer);
                        break;
                    }

                    // Guard the memcpy: a partially-HLE title may register a
                    // resource whose Data field points to invalid memory, causing
                    // an access violation in the copy. Catch it locally and leave
                    // the resource unbacked instead of crashing the process.
                    if(!EmuMemcpyGuarded(pData, vertexData, dwSize))
                    {
                        EmuWarning("EmuIDirect3DResource8_Register: VertexBuffer data copy fault at 0x%.08X -- resource left unbacked", (DWORD)vertexData);
                        pResource->EmuVertexBuffer8->Unlock();
                        pResource->EmuVertexBuffer8 = 0;
                        pResource->Data = 0;
                        EmuDiscardRegisteredVertexBuffer(pVertexBuffer);
                        break;
                    }

                    pResource->EmuVertexBuffer8->Unlock();

                    // A registered buffer is unified memory: Data names the
                    // title's backing store (Lock hands it out and the draws
                    // read it), not the container copy.
                    pResource->Data = cxbx::d3d8::HostBackendRenders()
                                          ? dwHostDataAddress
                                          : (ULONG)pData;
                }

#ifdef _DEBUG_TRACE
                printf("EmuIDirect3DResource8_Register (0x%X) : Successfully Created VertexBuffer\n", GetCurrentThreadId());
#endif
            }
            break;

            case X_D3DCOMMON_TYPE_INDEXBUFFER:
            {
#ifdef _DEBUG_TRACE
                printf("EmuIDirect3DResource8_Register :-> IndexBuffer...\n");
#endif

                X_D3DIndexBuffer* pIndexBuffer = (X_D3DIndexBuffer*)pResource;

                // A zero / unknown allocation size (hand-built resource
                // headers, or backing store that is not committed yet) leaves
                // nothing behind the registered resource's Data (it points at
                // the buffer lock), so use a realistic buffer size: an
                // undersized one is overrun by the title's own index reads
                // and writes.
                DWORD dwSize = EmuCheckAllocationSize(pBase);
                if(dwSize == 0)
                    dwSize = 0x10000;

                // A draw reads the registered backing store as it stands at
                // draw time; the container below is only a copy of it.
                EmuResetRegisteredIndexBuffer(pIndexBuffer, pBase, dwSize);

                // ******************************************************************
                // * Create the index buffer
                // ******************************************************************
                {
                    HRESULT hRet = g_pD3DDevice8->CreateIndexBuffer(
                        dwSize, 0, D3DFMT_INDEX16, D3DPOOL_MANAGED,
                        &pIndexBuffer->EmuIndexBuffer8);

                    // Same policy as the vertex-buffer branch: leave the
                    // resource unbacked instead of terminating the process.
                    if(FAILED(hRet) || pResource->EmuIndexBuffer8 == 0)
                    {
                        EmuWarning("EmuIDirect3DResource8_Register: CreateIndexBuffer(%u) failed (0x%.08X) -- resource left unbacked",
                                   dwSize, hRet);
                        pResource->EmuIndexBuffer8 = 0;
                        break;
                    }

                    BYTE* pData = 0;

                    hRet = pResource->EmuIndexBuffer8->Lock(0, dwSize, &pData, 0);

                    if(FAILED(hRet))
                    {
                        EmuWarning("EmuIDirect3DResource8_Register: IndexBuffer Lock failed (0x%.08X) -- resource left unbacked",
                                   hRet);
                        pResource->EmuIndexBuffer8->Release();
                        pResource->EmuIndexBuffer8 = 0;
                        break;
                    }

                    if(!EmuD3DIsReadableRange(pBase, dwSize))
                    {
                        EmuWarning("EmuIDirect3DResource8_Register: IndexBuffer data at 0x%.08X (%lu bytes) is not readable host memory -- resource left unbacked",
                                   (DWORD)pBase, dwSize);
                        pResource->EmuIndexBuffer8->Unlock();
                        pResource->EmuIndexBuffer8->Release();
                        pResource->EmuIndexBuffer8 = 0;
                        pResource->Data = 0;
                        EmuDiscardRegisteredIndexBuffer(pIndexBuffer);
                        break;
                    }

                    if(!EmuMemcpyGuarded(pData, (void*)pBase, dwSize))
                    {
                        EmuWarning("EmuIDirect3DResource8_Register: IndexBuffer data copy fault at 0x%.08X -- resource left unbacked", (DWORD)pBase);
                        pResource->EmuIndexBuffer8->Unlock();
                        pResource->EmuIndexBuffer8 = 0;
                        pResource->Data = 0;
                        EmuDiscardRegisteredIndexBuffer(pIndexBuffer);
                        break;
                    }

                    // Index-buffer locks can still consume the native mirror.
                    if(cxbx::d3d8::HostBackendRenders())
                    {
                        EmuNativeBufferAdopt(pResource->EmuIndexBuffer8,
                                             pData, dwSize);
                        EmuNativeBufferAttachGuest(pResource->EmuIndexBuffer8,
                                                   pResource);
                    }

                    pResource->EmuIndexBuffer8->Unlock();

                    // Same unified-memory rule as the vertex-buffer branch.
                    pResource->Data = cxbx::d3d8::HostBackendRenders()
                                          ? dwHostDataAddress
                                          : (ULONG)pData;
                }
            }
            break;

            case X_D3DCOMMON_TYPE_PUSHBUFFER:
            {
                // Static XDK pushbuffers store Data as an offset from the base passed
                // to Register. Preserve the resolved host span out-of-line: mutating
                // Data would change the guest resource ABI and make repeat Register
                // calls add the base twice.
                X_D3DPushBuffer* pPushBuffer = (X_D3DPushBuffer*)pResource;
                EmuRecordedPushBuffer* recording = EmuResetRecordedPushBuffer(pPushBuffer);
                if(recording != nullptr && pPushBuffer->AllocationSize != 0 &&
                   EmuD3DIsReadableRange(pBase, pPushBuffer->AllocationSize))
                {
                    recording->registeredData = static_cast<const DWORD*>(pBase);
                    recording->registeredBytes = pPushBuffer->AllocationSize;
                }
            }
            break;

            case X_D3DCOMMON_TYPE_SURFACE:
            case X_D3DCOMMON_TYPE_TEXTURE:
            {
#ifdef _DEBUG_TRACE
                if(dwCommonType == X_D3DCOMMON_TYPE_SURFACE)
                    printf("EmuIDirect3DResource8_Register :-> Surface...\n");
                else
                    printf("EmuIDirect3DResource8_Register :-> Texture...\n");
#endif

                X_D3DPixelContainer* pPixelContainer = (X_D3DPixelContainer*)pResource;

                X_D3DFORMAT X_Format = (X_D3DFORMAT)((pPixelContainer->Format & X_D3DFORMAT_FORMAT_MASK) >> X_D3DFORMAT_FORMAT_SHIFT);
                const bool texture2D = dwCommonType == X_D3DCOMMON_TYPE_TEXTURE &&
                    (pPixelContainer->Format & (DWORD{X_D3DFORMAT_CUBEMAP} | X_D3DFORMAT_PSIZE_MASK)) == 0;
                if(texture2D && dwRegisterBase == 0 && dwDataOffset == 0)
                {
                    if(auto* existing = EmuFindUnbackedTexture(pPixelContainer))
                    {
                        pResource->EmuBaseTexture8 = existing;
                        return D3D_OK;
                    }
                }
                // Keep A8 in its native one-byte layout until upload so locks see the original bytes.
                const bool alphaTexture = texture2D && X_Format == 0x19;
                const bool byteTexture = texture2D && (X_Format == 0x00 || X_Format == 0x01 || X_Format == 0x0B);
                // An uninitialized surface descriptor reserves a placeholder.
                // A populated descriptor with format code zero instead contains L8.
                const bool emptySurface = dwCommonType == X_D3DCOMMON_TYPE_SURFACE &&
                                          !pPixelContainer->Format && !pPixelContainer->Size &&
                                          !dwRegisterBase && !dwDataOffset;
                const bool luminanceSurface = dwCommonType == X_D3DCOMMON_TYPE_SURFACE &&
                                              !emptySurface && X_Format == 0;
                D3DFORMAT Format = byteTexture || emptySurface ? D3DFMT_A8R8G8B8 : luminanceSurface ? D3DFMT_L8
                                                                                                    : EmuXB2PC_D3DFormat(X_Format);

                // TODO: HACK: Temporary?
                if(X_Format == 0x2E)
                {
                    X_Format = 0x12;
                    Format = D3DFMT_A8R8G8B8;
                }

                DWORD dwWidth = 0, dwHeight = 0, dwBPP = 0;
                DWORD dwDepth = 1, dwPitch = 0, dwMipMapLevels = 1;
                DWORD dwCompressedSize = 0;
                DWORD dwCompressedBytesPerBlock = 0;
                BOOL bSwizzled = FALSE, bCompressed = FALSE;
                BOOL bCubemap = pPixelContainer->Format & X_D3DFORMAT_CUBEMAP;

                if(bCubemap && EmuD3DTexTraceEnabled())
                {
                    printf("TEX| cubemap-register resource=0x%.08lX common=0x%.08lX "
                           "format=0x%.08lX size=0x%.08lX data=0x%.08lX "
                           "base=0x%.08lX resolved=0x%.08lX\n",
                           reinterpret_cast<unsigned long>(pResource),
                           static_cast<unsigned long>(pResource->Common),
                           static_cast<unsigned long>(pPixelContainer->Format),
                           static_cast<unsigned long>(pPixelContainer->Size),
                           static_cast<unsigned long>(pResource->Data),
                           static_cast<unsigned long>(dwRegisterBase),
                           reinterpret_cast<unsigned long>(pBase));
                }

                // ******************************************************************
                // * Interpret Width/Height/BPP
                // ******************************************************************
                if(emptySurface || luminanceSurface || byteTexture || alphaTexture || X_Format == 0x07 /* X_D3DFMT_X8R8G8B8 */ || X_Format == 0x06 /* X_D3DFMT_A8R8G8B8 */)
                {
                    bSwizzled = TRUE;

                    // Swizzled byte or 32-bit texels
                    dwWidth = 1 << ((pPixelContainer->Format & X_D3DFORMAT_USIZE_MASK) >> X_D3DFORMAT_USIZE_SHIFT);
                    dwHeight = 1 << ((pPixelContainer->Format & X_D3DFORMAT_VSIZE_MASK) >> X_D3DFORMAT_VSIZE_SHIFT);
                    dwDepth = 1 << ((pPixelContainer->Format & X_D3DFORMAT_PSIZE_MASK) >> X_D3DFORMAT_PSIZE_SHIFT);
                    dwBPP = (byteTexture || alphaTexture || luminanceSurface) ? 1 : 4;
                    dwPitch = dwWidth * dwBPP;
                }
                else if(X_Format == 0x05 /* X_D3DFMT_R5G6B5 */ || X_Format == 0x04 /* X_D3DFMT_A4R4G4B4 */ ||
                        X_Format == 0x03 /* X_D3DFMT_X1R5G5B5 */ ||
                        X_Format == 0x02 /* X_D3DFMT_A1R5G5B5 */ ||
                        X_Format == 0x28 /* X_D3DFMT_G8B8 */ || X_Format == 0x1A /* X_D3DFMT_A8L8 */)
                {
                    bSwizzled = TRUE;

                    // Swizzled 16 Bit
                    dwWidth = 1 << ((pPixelContainer->Format & X_D3DFORMAT_USIZE_MASK) >> X_D3DFORMAT_USIZE_SHIFT);
                    dwHeight = 1 << ((pPixelContainer->Format & X_D3DFORMAT_VSIZE_MASK) >> X_D3DFORMAT_VSIZE_SHIFT);
                    dwDepth = 1 << ((pPixelContainer->Format & X_D3DFORMAT_PSIZE_MASK) >> X_D3DFORMAT_PSIZE_SHIFT);
                    dwPitch = dwWidth * 2;
                    dwBPP = 2;
                }
                else if(X_Format == 0x12 /* X_D3DFORMAT_A8R8G8B8 */ ||
                        X_Format == 0x1E /* X_D3DFMT_LIN_X8R8G8B8 */ ||
                        X_Format == 0x2E /* D3DFMT_LIN_D24S8 */)
                {
                    // Linear 32 Bit
                    dwWidth = (pPixelContainer->Size & X_D3DSIZE_WIDTH_MASK) + 1;
                    dwHeight = ((pPixelContainer->Size & X_D3DSIZE_HEIGHT_MASK) >> X_D3DSIZE_HEIGHT_SHIFT) + 1;
                    dwPitch = (((pPixelContainer->Size & X_D3DSIZE_PITCH_MASK) >> X_D3DSIZE_PITCH_SHIFT) + 1) * 64;
                    dwBPP = 4;
                }
                else if(X_Format == 0x11 /* D3DFMT_LIN_R5G6B5 */ ||
                        X_Format == 0x1C /* D3DFMT_LIN_X1R5G5B5 */ ||
                        X_Format == 0x10 /* D3DFMT_LIN_A1R5G5B5 */ ||
                        X_Format == 0x1D /* D3DFMT_LIN_A4R4G4B4 */ ||
                        X_Format == 0x30 /* D3DFMT_LIN_D16 */ ||
                        X_Format == 0x24 /* D3DFMT_YUY2 */)
                {
                    // Linear/packed 16 Bit
                    dwWidth = (pPixelContainer->Size & X_D3DSIZE_WIDTH_MASK) + 1;
                    dwHeight = ((pPixelContainer->Size & X_D3DSIZE_HEIGHT_MASK) >> X_D3DSIZE_HEIGHT_SHIFT) + 1;
                    dwPitch = (((pPixelContainer->Size & X_D3DSIZE_PITCH_MASK) >> X_D3DSIZE_PITCH_SHIFT) + 1) * 64;
                    dwBPP = 2;
                }
                else if(X_Format == 0x0C /* D3DFMT_DXT1 */ || X_Format == 0x0E /* D3DFMT_DXT2 */ || X_Format == 0x0F /* D3DFMT_DXT3 */)
                {
                    bCompressed = TRUE;

                    // Compressed
                    dwWidth = 1 << ((pPixelContainer->Format & X_D3DFORMAT_USIZE_MASK) >> X_D3DFORMAT_USIZE_SHIFT);
                    dwHeight = 1 << ((pPixelContainer->Format & X_D3DFORMAT_VSIZE_MASK) >> X_D3DFORMAT_VSIZE_SHIFT);
                    dwDepth = 1 << ((pPixelContainer->Format & X_D3DFORMAT_PSIZE_MASK) >> X_D3DFORMAT_PSIZE_SHIFT);

                    // DXT textures always occupy complete 4x4 blocks. This matters
                    // for Xbox UI textures smaller than one block: a 1x2 or 2x2
                    // DXT1 level still contains one full eight-byte block.
                    const std::size_t bytesPerBlock = X_Format == 0x0C ? 8u : 16u;
                    dwCompressedBytesPerBlock = static_cast<DWORD>(bytesPerBlock);
                    dwCompressedSize = static_cast<DWORD>(
                        cxbx::d3d::CompressedTextureLevelSize(
                            dwWidth, dwHeight, bytesPerBlock));

                    dwMipMapLevels = (pPixelContainer->Format & X_D3DFORMAT_MIPMAP_MASK) >> X_D3DFORMAT_MIPMAP_SHIFT;
                }
                else
                {
                    // Degrade instead of dying: create a swizzled-32-bit-sized
                    // texture and skip the pixel copy (the source interpretation
                    // is unknown). One wrong texture beats a dead process.
                    printf("*Warning* Register: unhandled format 0x%.08X, texture left blank\n", X_Format);

                    Format = D3DFMT_A8R8G8B8;
                    bSwizzled = TRUE;
                    dwWidth = 1 << ((pPixelContainer->Format & X_D3DFORMAT_USIZE_MASK) >> X_D3DFORMAT_USIZE_SHIFT);
                    dwHeight = 1 << ((pPixelContainer->Format & X_D3DFORMAT_VSIZE_MASK) >> X_D3DFORMAT_VSIZE_SHIFT);
                    dwDepth = 1 << ((pPixelContainer->Format & X_D3DFORMAT_PSIZE_MASK) >> X_D3DFORMAT_PSIZE_SHIFT);
                    dwPitch = dwWidth * 4;
                    dwBPP = 4;
                    pBase = NULL; // the source-validation guard below skips the copy
                }

                if(bCubemap)
                {
                    const DWORD encodedMipLevels =
                        (pPixelContainer->Format & X_D3DFORMAT_MIPMAP_MASK) >>
                        X_D3DFORMAT_MIPMAP_SHIFT;
                    dwMipMapLevels = (std::max)(1ul, encodedMipLevels);
                }

                const DWORD dwSourceWidth = dwWidth;
                const DWORD dwSourceHeight = dwHeight;
                const DWORD dwSourceMipMapLevels =
                    bCompressed && dwMipMapLevels != 0 ? dwMipMapLevels : 1;
                const DWORD dwCompressedMipChainSize = bCompressed
                                                           ? static_cast<DWORD>(cxbx::d3d::CompressedTextureMipChainSize(
                                                                 dwSourceWidth, dwSourceHeight, dwCompressedBytesPerBlock,
                                                                 dwSourceMipMapLevels))
                                                           : 0;

                static int s_TexTraceEnabled = -1;
                if(s_TexTraceEnabled < 0)
                    s_TexTraceEnabled = EmuD3DEnvironmentEnabled("CXBX_TEX_TRACE") ? 1 : 0;
                if(s_TexTraceEnabled == 1)
                {
                    printf("TEX| register %s=0x%08lX xfmt=0x%02lX host=0x%08lX %lux%lux%lu "
                           "pitch=%lu bpp=%lu layout=%s mips=%lu data=0x%08lX\n",
                           dwCommonType == X_D3DCOMMON_TYPE_SURFACE ? "surface" : "texture",
                           reinterpret_cast<unsigned long>(pResource),
                           static_cast<unsigned long>(X_Format),
                           static_cast<unsigned long>(Format),
                           static_cast<unsigned long>(dwWidth),
                           static_cast<unsigned long>(dwHeight),
                           static_cast<unsigned long>(dwDepth),
                           static_cast<unsigned long>(dwPitch),
                           // dwBPP stays uninitialized on the compressed path
                           static_cast<unsigned long>(bCompressed ? 0 : dwBPP),
                           bSwizzled ? "swizzled" : (bCompressed ? "compressed" : "linear"),
                           static_cast<unsigned long>(dwMipMapLevels),
                           reinterpret_cast<unsigned long>(pBase));
                }

                if(bCubemap)
                {
                    if(dwWidth != dwHeight)
                    {
                        EmuWarning("Resource_Register: cubemap faces are not square "
                                   "(%lux%lu); resource left unbacked",
                                   static_cast<unsigned long>(dwWidth),
                                   static_cast<unsigned long>(dwHeight));
                        hRet = D3DERR_INVALIDCALL;
                        break;
                    }

                    hRet = EmuRegisterCubeTexture(
                        pResource,
                        pBase,
                        reinterpret_cast<const void*>(dwUnmaskedDataAddress),
                        dwWidth,
                        dwMipMapLevels,
                        Format,
                        bSwizzled,
                        dwBPP,
                        bCompressed,
                        dwCompressedBytesPerBlock);
                    if(SUCCEEDED(hRet) &&
                       dwCommonType == X_D3DCOMMON_TYPE_SURFACE &&
                       pResource->EmuCubeTexture8 != NULL)
                    {
                        const std::size_t faceBytes =
                            bCompressed
                                ? cxbx::d3d::CompressedTextureMipChainSize(
                                      dwWidth, dwHeight,
                                      dwCompressedBytesPerBlock,
                                      dwMipMapLevels)
                                : cxbx::d3d::TextureMipChainSize(
                                      dwWidth, dwHeight, dwBPP,
                                      dwMipMapLevels);
                        const std::size_t faceStride =
                            cxbx::d3d::AlignTextureSize(faceBytes, 128);
                        EmuRememberRegisteredCubemapSurface(
                            pResource, pResource->EmuCubeTexture8,
                            pBase, faceStride);
                    }
                    break;
                }

                // A volume texture keeps the plain TEXTURE type; only its
                // Format word counts a third dimension. The XDK stores the
                // depth (PSIZE) for swizzled and compressed layouts only --
                // a linear header drops it, which the XDK's own GetSize
                // reads back as one slice. One-slice and compressed volumes
                // stay on the flat path: the former unswizzles whole there,
                // and the backend does not mirror DXT slices yet.
                if(dwCommonType == X_D3DCOMMON_TYPE_TEXTURE && bSwizzled &&
                   dwDepth > 1 &&
                   ((pPixelContainer->Format & X_D3DFORMAT_DIMENSION_MASK) >>
                    X_D3DFORMAT_DIMENSION_SHIFT) == X_D3DFORMAT_DIMENSION_VOLUME)
                {
                    hRet = EmuRegisterVolumeTexture(
                        pResource,
                        pBase,
                        reinterpret_cast<const void*>(dwUnmaskedDataAddress),
                        dwWidth,
                        dwHeight,
                        dwDepth,
                        Format,
                        dwBPP);
                    break;
                }

                if(X_Format == 0x24)
                {
                    hRet = EmuRegisterYuy2Texture(
                        pResource, static_cast<uint08*>(pBase),
                        dwWidth, dwHeight, dwPitch);
                    if(SUCCEEDED(hRet))
                    {
                        break;
                    }

                    EmuWarning("Resource_Register: invalid YUY2 resource %lux%lu pitch=%lu data=0x%.08lX (0x%.08lX); using a blank placeholder",
                               static_cast<unsigned long>(dwWidth),
                               static_cast<unsigned long>(dwHeight),
                               static_cast<unsigned long>(dwPitch),
                               reinterpret_cast<unsigned long>(pBase),
                               static_cast<unsigned long>(hRet));
                    Format = D3DFMT_A8R8G8B8;
                    dwPitch = dwWidth * sizeof(DWORD);
                    dwBPP = sizeof(DWORD);
                    pBase = NULL;
                }

                // ******************************************************************
                // * Create the happy little texture
                // ******************************************************************
                if(dwCommonType == X_D3DCOMMON_TYPE_SURFACE)
                {
                    // Depth surfaces have no image-surface lock. The guest
                    // keeps its original backing while the renderer owns depth.
                    const bool depth = Format == D3DFMT_D16;
                    if(depth)
                        hRet = g_pD3DDevice8->CreateDepthStencilSurface(dwWidth, dwHeight, Format, D3DMULTISAMPLE_NONE, &pResource->EmuSurface8);
                    else
                        hRet = g_pD3DDevice8->CreateImageSurface(dwWidth, dwHeight, Format, &pResource->EmuSurface8);
                    if(FAILED(hRet) || !pResource->EmuSurface8)
                        break;
                    EmuRememberHostResource(pResource->EmuSurface8);
                    if(depth)
                        break;
                }
                else
                {
                    // TODO: HACK: Figure out why this is necessary!
                    // TODO: This is necessary for DXT1 textures at least (4x4 blocks minimum)
                    if(dwWidth < 4)
                    {
                        printf("*Warning* expanding texture width (%d->4)\n", dwWidth);
                        dwWidth = 4;
                    }

                    if(dwHeight < 4)
                    {
                        printf("*Warning* expanding texture height (%d->4)\n", dwHeight);
                        dwHeight = 4;
                    }

                    // Xbox DXT resources can encode redundant sub-4x4 mip levels.
                    // Keep their complete source chain for copying, but never
                    // create levels beyond their legal dimensions.
                    const DWORD dwHostMipMapLevels = static_cast<DWORD>(
                        cxbx::d3d::HostTextureMipLevelCount(dwWidth, dwHeight,
                                                            dwMipMapLevels));

#ifdef _DEBUG_TRACE
                    printf("CreateTexture(%d, %d, %d, 0, %d, D3DPOOL_MANAGED, 0x%.08X)\n", dwWidth, dwHeight,
                           dwHostMipMapLevels, Format, &pResource->EmuTexture8);
#endif

                    hRet = g_pD3DDevice8->CreateTexture(
                        dwWidth, dwHeight, dwHostMipMapLevels, 0, Format,
                        D3DPOOL_MANAGED, &pResource->EmuTexture8);

                    if(SUCCEEDED(hRet))
                    {
                        EmuRememberHostResource(pResource->EmuTexture8);
                        // Register consumes the offset. A subsequent bind can
                        // rebuild the host resource with a null base, so keep
                        // the resolved backing address just as for buffers.
                        pResource->Data = dwHostDataAddress;
                    }

                    if(FAILED(hRet))
                    {
                        EmuWarning("Resource_Register: CreateTexture(%lu, %lu, %lu, format=0x%.08lX) failed (0x%.08lX); using a blank placeholder",
                                   dwWidth,
                                   dwHeight,
                                   dwHostMipMapLevels,
                                   Format,
                                   hRet);

                        pResource->EmuTexture8 = NULL;
                        hRet = g_pD3DDevice8->CreateTexture(
                            4,
                            4,
                            1,
                            0,
                            D3DFMT_A8R8G8B8,
                            D3DPOOL_MANAGED,
                            &pResource->EmuTexture8);
                        if(FAILED(hRet) || pResource->EmuTexture8 == NULL)
                        {
                            EmuWarning("Resource_Register: placeholder texture creation failed (0x%.08lX); resource left unbacked",
                                       hRet);
                            break;
                        }
                        EmuRememberHostResource(pResource->EmuTexture8);

                        dwWidth = 4;
                        dwHeight = 4;
                        dwMipMapLevels = 1;
                        dwPitch = 4 * sizeof(DWORD);
                        dwBPP = sizeof(DWORD);
                        bSwizzled = FALSE;
                        bCompressed = FALSE;
                        pBase = NULL;
                    }
                }

                D3DLOCKED_RECT LockedRect = {};

                // Stage 2: linear and swizzled textures fill their container
                // guest-direct (sourceCopy already holds the validated guest
                // bytes) and skip the host LockRect relay entirely -- the
                // host texture stays an empty metadata shell under the
                // native flavor, and level-0 locks serve the tracked guest
                // memory. CXBX_NO_GUEST_DIRECT_REG=1 restores the relay.
                const bool guestDirect =
                    dwCommonType == X_D3DCOMMON_TYPE_TEXTURE &&
                    X_Format != 0x24 &&
                    (byteTexture || !EmuD3DEnvironmentEnabled("CXBX_NO_GUEST_DIRECT_REG"));

                // ******************************************************************
                // * Copy over data (deswizzle if necessary)
                // ******************************************************************
                if(!guestDirect)
                {
                    if(dwCommonType == X_D3DCOMMON_TYPE_SURFACE)
                        hRet = pResource->EmuSurface8->LockRect(&LockedRect, NULL, 0);
                    else
                        hRet = pResource->EmuTexture8->LockRect(0, &LockedRect, NULL, 0);

                    if(FAILED(hRet))
                    {
                        EmuWarning("Resource_Register: texture level 0 lock failed (0x%.08lX)",
                                   hRet);
                        break;
                    }
                }

                RECT iRect = { 0, 0, 0, 0 };
                POINT iPoint = { 0, 0 };

                // Validate the source before copying: titles register the odd
                // degenerate resource whose data pointer/offset doesn't resolve
                // (Turok Evolution's frontend registers a 1x2 DXT1 whose source
                // lands in unmapped memory). A skipped copy leaves one texture
                // blank; an unguarded copy killed the process through the title's
                // last-resort exception handler.
                DWORD dwSourceSize = bCompressed ? dwCompressedMipChainSize
                                                 : (dwPitch != 0 ? dwPitch : dwSourceWidth * dwBPP) *
                                                       dwSourceHeight;

                std::vector<BYTE> sourceCopy;
                const bool hasSource = !emptySurface && (bCompressed || dwPitch >= dwSourceWidth * dwBPP);
                bool copiedSource = hasSource && EmuD3DCopyReadableRange(pBase, dwSourceSize, sourceCopy);
                if(!copiedSource && hasSource &&
                   dwUnmaskedDataAddress != reinterpret_cast<DWORD>(pBase))
                {
                    // Register may receive a directly readable host alias that does not
                    // belong to a tracked Xbox allocation. Preserve that exact alias
                    // before declaring its masked UMA address unreadable.
                    copiedSource = EmuD3DCopyReadableRange(
                        reinterpret_cast<const void*>(dwUnmaskedDataAddress), dwSourceSize,
                        sourceCopy);
                }
                if(emptySurface)
                {
                    // Preserve the one-pixel shell without reading a null guest address.
                    std::memset(LockedRect.pBits, 0, sizeof(DWORD));
                }
                else if(!copiedSource)
                {
                    printf("*Warning* Register skipped copying a texture with an unreadable source "
                           "(resource=0x%.08lX common=0x%.08lX base_arg=0x%.08lX data=0x%.08lX "
                           "resolved=0x%.08lX format=0x%.08lX size=0x%.08lX copy=0x%lX)\n",
                           reinterpret_cast<DWORD>(pThis), pResource->Common,
                           dwRegisterBase, dwDataOffset, reinterpret_cast<DWORD>(pBase),
                           pPixelContainer->Format, pPixelContainer->Size, dwSourceSize);
                }
                else if(guestDirect)
                {
                    // Stage 2: the container is filled GUEST-DIRECT -- the
                    // host texture stays an empty metadata shell under the
                    // native flavor (the bind pull serves the container;
                    // level-0 locks serve the tracked guest memory).
                    XTL::IDirect3DBaseTexture8* pHostTex = pResource->EmuTexture8;
                    const UINT tightPitch = bCompressed
                        ? ((dwSourceWidth + 3) / 4) * dwCompressedBytesPerBlock
                        : dwSourceWidth * (byteTexture ? 4 : dwBPP);
                    const UINT blockRows = bCompressed
                        ? (dwSourceHeight + 3) / 4
                        : dwSourceHeight;
                    EmuNativeTexture* pNative = EmuNativeTextureEnsureGuestContainer(
                        pHostTex, pThis, dwSourceWidth, dwSourceHeight,
                        tightPitch, static_cast<UINT>(Format));
                    if(pNative != nullptr && (!byteTexture ||
                       dwSourceSize == pNative->Pixels.size() / sizeof(DWORD)))
                    {
                        if(EmuVkBindTraceEnabled())
                        {
                            printf("VKFILL| key=%p %s fill %ux%u pitch=%u "
                                   "fmt=%u blocks=%lu registry=%p size=%zu\n",
                                   pThis,
                                   bSwizzled ? "swizzled" :
                                   bCompressed ? "compressed" : "linear",
                                   dwSourceWidth, dwSourceHeight,
                                   pNative->Pitch, static_cast<unsigned>(Format),
                                   static_cast<unsigned long>(blockRows),
                                   static_cast<const void*>(&g_EmuNativeTextures),
                                   g_EmuNativeTextures.size());
                            fflush(stdout);
                        }
                        pNative->PaletteIndices.clear();
                        if(byteTexture && bSwizzled)
                        {
                            std::vector<BYTE> values(dwSourceSize);
                            XTL::EmuXGUnswizzleRect(sourceCopy.data(), dwSourceWidth,
                                dwSourceHeight, 1, values.data(), dwSourceWidth, iRect, iPoint, 1);
                            if(X_Format == 0x0B)
                                pNative->PaletteIndices = std::move(values);
                            else
                                cxbx::d3d::ExpandByteTexture(values.data(), values.size(),
                                    pNative->Pixels.data(), X_Format == 0x01);
                        }
                        else if(bSwizzled)
                        {
                            if(dwDepth == 1 && (dwBPP == 2 || dwBPP == 4))
                                pNative->swizzledSource = static_cast<BYTE*>(pBase);
                            XTL::EmuXGUnswizzleRect(
                                sourceCopy.data(), dwSourceWidth, dwSourceHeight, dwDepth,
                                pNative->Pixels.data(), pNative->Pitch, iRect, iPoint, dwBPP);
                        }
                        else if(bCompressed)
                        {
                            const DWORD rowBytes =
                                ((dwSourceWidth + 3) / 4) * dwCompressedBytesPerBlock;
                            BYTE* dst = pNative->Pixels.data();
                            const BYTE* src = sourceCopy.data();
                            for(DWORD row = 0; row < blockRows; ++row)
                            {
                                memcpy(dst, src, rowBytes);
                                dst += pNative->Pitch;
                                src += rowBytes;
                            }
                            // Captured once: remember the guest block the
                            // payload came from.
                            const BYTE* sourceBytes =
                                EmuD3DIsReadableRange(pBase, dwSourceSize)
                                    ? static_cast<const BYTE*>(pBase)
                                    : reinterpret_cast<const BYTE*>(
                                          dwUnmaskedDataAddress);
                            pNative->pCompressedSource = sourceBytes;
                            pNative->CompressedSourceBytes =
                                static_cast<std::size_t>(pNative->Pitch) *
                                blockRows;
                            if(EmuD3DTexTraceEnabled())
                            {
                                printf("TEX| compressed-fill key=0x%.08lX %lux%lu "
                                       "mips=%lu pitch=%lu payload=%lu source=0x%.08lX "
                                       "source_nonzero=%lu\n",
                                       reinterpret_cast<unsigned long>(pThis),
                                       static_cast<unsigned long>(dwSourceWidth),
                                       static_cast<unsigned long>(dwSourceHeight),
                                       static_cast<unsigned long>(dwMipMapLevels),
                                       static_cast<unsigned long>(pNative->Pitch),
                                       static_cast<unsigned long>(
                                           pNative->CompressedSourceBytes),
                                       reinterpret_cast<unsigned long>(sourceBytes),
                                       static_cast<unsigned long>(EmuCountNonZeroBytes(
                                           sourceCopy.data(),
                                           pNative->CompressedSourceBytes)));
                                fflush(stdout);
                            }
                        }
                        else
                        {
                            const UINT rowBytes = min(pNative->Pitch, dwPitch);
                            for(DWORD v = 0; v < dwSourceHeight; ++v)
                            {
                                memcpy(pNative->Pixels.data() +
                                           static_cast<std::size_t>(v) * pNative->Pitch,
                                       sourceCopy.data() +
                                           static_cast<std::size_t>(v) * dwPitch,
                                       rowBytes);
                            }
                            // Linear textures keep a live guest backing the
                            // title streams into per frame; track the source
                            // so SetTexture re-uploads current pixels on bind.
                            if(dwCommonType == X_D3DCOMMON_TYPE_TEXTURE &&
                               pResource->EmuTexture8 != NULL)
                            {
                                const BYTE* LiveSource = copiedSource
                                                             ? reinterpret_cast<const BYTE*>(pBase)
                                                             : reinterpret_cast<const BYTE*>(dwUnmaskedDataAddress);
                                EmuTrackLinearTexture(pResource->EmuTexture8,
                                                      LiveSource, dwPitch,
                                                      dwSourceWidth,
                                                      dwSourceHeight, dwBPP, X_Format == 0x1B);
                            }
                        }
                    }
                }
                else if(bSwizzled)
                {
                    XTL::EmuXGUnswizzleRect(
                        sourceCopy.data(), dwSourceWidth, dwSourceHeight, dwDepth, LockedRect.pBits,
                        LockedRect.Pitch, iRect, iPoint, dwBPP);
                }
                else if(bCompressed)
                {
                    const DWORD rowBytes =
                        ((dwSourceWidth + 3) / 4) * dwCompressedBytesPerBlock;
                    const DWORD blockRows = (dwSourceHeight + 3) / 4;
                    BYTE* destination = static_cast<BYTE*>(LockedRect.pBits);
                    const BYTE* source = sourceCopy.data();
                    for(DWORD row = 0; row < blockRows; ++row)
                    {
                        memcpy(destination, source, rowBytes);
                        destination += LockedRect.Pitch;
                        source += rowBytes;
                    }
                }
                else
                {
                    BYTE* pDest = (BYTE*)LockedRect.pBits;
                    const BYTE* pSrc = sourceCopy.data();

                    if((DWORD)LockedRect.Pitch == dwPitch && dwPitch == dwSourceWidth * dwBPP)
                        memcpy(pDest, pSrc, dwSourceWidth * dwSourceHeight * dwBPP);
                    else
                    {
                        // TODO: Faster copy (maybe unnecessary)
                        for(DWORD v = 0; v < dwSourceHeight; v++)
                        {
                            memcpy(pDest, pSrc, dwSourceWidth * dwBPP);

                            pDest += LockedRect.Pitch;
                            pSrc += dwPitch;
                        }
                    }

                    // Linear textures keep a live guest backing the title streams
                    // into per frame (e.g. an emulator core's framebuffer); track
                    // the source so SetTexture re-uploads current pixels on bind.
                    if(dwCommonType == X_D3DCOMMON_TYPE_TEXTURE &&
                       pResource->EmuTexture8 != NULL)
                    {
                        const BYTE* LiveSource = copiedSource
                                                     ? reinterpret_cast<const BYTE*>(pBase)
                                                     : reinterpret_cast<const BYTE*>(dwUnmaskedDataAddress);
                        EmuTrackLinearTexture(pResource->EmuTexture8, LiveSource,
                                              dwPitch, dwSourceWidth, dwSourceHeight,
                                              dwBPP, X_Format == 0x1B);
                    }
                }

                // Hash-named dump of the CONVERTED level 0 -- exactly what the host
                // device will sample, after unswizzle/pitch adjustment.
                // (Guest-direct fills skip it: the host texture was never
                // locked, so there is nothing to dump from.)
                static int s_TextureDumpEnabled = -1;
                if(s_TextureDumpEnabled < 0)
                    s_TextureDumpEnabled =
                        EmuD3DEnvironmentEnabled("CXBX_D3D_TEXTURE_DUMP") ? 1 : 0;
                if(s_TextureDumpEnabled == 1 && !guestDirect)
                {
                    static LONG s_TextureDumpsRemaining = 256;
                    if(s_TextureDumpsRemaining > 0)
                    {
                        const DWORD sourceHash = sourceCopy.empty()
                                                     ? 0
                                                     : cxbx::d3d::ResourceContentHash(
                                                           sourceCopy.data(),
                                                           sourceCopy.size());
                        char fileName[96];
                        snprintf(fileName, sizeof(fileName), "%s_%08lX_x%02lX_%lux%lu.bmp",
                                 dwCommonType == X_D3DCOMMON_TYPE_SURFACE ? "surf" : "tex",
                                 static_cast<unsigned long>(sourceHash),
                                 static_cast<unsigned long>(X_Format),
                                 static_cast<unsigned long>(dwWidth),
                                 static_cast<unsigned long>(dwHeight));
                        char path[MAX_PATH * 2];
                        EmuD3DDebugDumpPath(path, sizeof(path), "cxbx_tex", fileName);
                        if(EmuD3DWriteBmp(path, dwWidth, dwHeight, LockedRect.Pitch,
                                          LockedRect.pBits, Format))
                        {
                            // The cap only counts written files, so a DXT-heavy
                            // title can't exhaust it with skipped dumps.
                            s_TextureDumpsRemaining--;
                            printf("TEX| dumped %s\n", path);
                        }
                        else
                        {
                            printf("TEX| dump skipped (host format 0x%08lX not BMP-expandable) %s\n",
                                   static_cast<unsigned long>(Format), fileName);
                        }
                    }
                }

                if(!guestDirect)
                {
                    if(dwCommonType == X_D3DCOMMON_TYPE_SURFACE)
                        pResource->EmuSurface8->UnlockRect();
                    else
                        pResource->EmuTexture8->UnlockRect(0);
                }

                // Compressed mip relay: under the Vulkan backend the host
                // texture is an empty shell and the renderer samples level
                // 0 only, so the mips are skipped.
                if(bCompressed && dwCommonType == X_D3DCOMMON_TYPE_TEXTURE &&
                   !sourceCopy.empty() && !guestDirect)
                {
                    const DWORD hostLevelCount = pResource->EmuTexture8->GetLevelCount();
                    const DWORD copyLevelCount =
                        (std::min)(dwSourceMipMapLevels, hostLevelCount);
                    DWORD sourceOffset = dwCompressedSize;
                    DWORD levelWidth = dwSourceWidth > 1 ? dwSourceWidth / 2 : 1;
                    DWORD levelHeight = dwSourceHeight > 1 ? dwSourceHeight / 2 : 1;
                    for(DWORD level = 1; level < copyLevelCount; ++level)
                    {
                        D3DLOCKED_RECT levelLock{};
                        const HRESULT levelResult =
                            pResource->EmuTexture8->LockRect(level, &levelLock, NULL, 0);
                        if(FAILED(levelResult))
                        {
                            EmuWarning("Resource_Register: compressed texture level %lu lock "
                                       "failed (0x%.08lX)",
                                       level, levelResult);
                            break;
                        }

                        const DWORD rowBytes =
                            ((levelWidth + 3) / 4) * dwCompressedBytesPerBlock;
                        const DWORD blockRows = (levelHeight + 3) / 4;
                        BYTE* destination = static_cast<BYTE*>(levelLock.pBits);
                        const BYTE* source = sourceCopy.data() + sourceOffset;
                        for(DWORD row = 0; row < blockRows; ++row)
                        {
                            memcpy(destination, source, rowBytes);
                            destination += levelLock.Pitch;
                            source += rowBytes;
                        }
                        pResource->EmuTexture8->UnlockRect(level);

                        sourceOffset += static_cast<DWORD>(
                            cxbx::d3d::CompressedTextureLevelSize(
                                levelWidth, levelHeight, dwCompressedBytesPerBlock));
                        levelWidth = levelWidth > 1 ? levelWidth / 2 : 1;
                        levelHeight = levelHeight > 1 ? levelHeight / 2 : 1;
                    }
                }
            }
            break;

            default:
                EmuCleanup("IDirect3DResource8::Register -> Common Type 0x%.08X not yet supported", dwCommonType);
        }
    }
    return hRet;
}

} // namespace XTL

HRESULT WINAPI XTL::EmuIDirect3DResource8_Register(
    X_D3DResource* pThis,
    PVOID pBase)
{
    D3D_TRACE("Resource_Register");
    EmuSwapFS(); // Win2k/XP FS

    // A partially-HLE title may pass a resource whose fields (Common, Data,
    // Lock) contain garbage from uninitialized guest memory, causing an
    // access violation somewhere in the host resource creation/copy below.
    // Guard the entire body so a bad resource is left unbacked instead of
    // crashing the process. The body lives in its own function so its C++
    // objects (std::vector staging) stay legal alongside the SEH scope.
    HRESULT hRet = D3D_OK;
    __try
    {
        hRet = EmuResourceRegisterGuardedBody(pThis, pBase);
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        EmuWarning("EmuIDirect3DResource8_Register: access violation (resource at 0x%.08X) -- left unbacked", (DWORD)pThis);
        hRet = D3D_OK;
    }

    // Slice C3: populate the native texture container at Register time so
    // the Vulkan backend's binds serve a deterministically populated store
    // instead of adopting lazily at the first bind. RT/DS textures adopt
    // empty content (their samples come through stage-override views).
    // Only a flat texture keeps a container: cubemaps and volumes are
    // pulled from the host object at bind.
    if(SUCCEEDED(hRet) &&
       (pThis->Common & X_D3DCOMMON_TYPE_MASK) == X_D3DCOMMON_TYPE_TEXTURE &&
       pThis->EmuTexture8 != NULL &&
       pThis->EmuTexture8->GetType() == XTL::D3DRTYPE_TEXTURE)
    {
        EmuNativeTextureEnsureThreadsafe(pThis->EmuTexture8);
        // Slice C: attach the guest identity so binds/releases resolve the
        // container by the stable guest pointer.
        EmuNativeTextureAttachGuest(pThis->EmuTexture8, pThis);
    }

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirect3DResource8_AddRef
// ******************************************************************
ULONG WINAPI XTL::EmuIDirect3DResource8_AddRef(
    X_D3DResource* pThis)
{
    D3D_TRACE("Resource_AddRef");
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DResource8_AddRef\n"
               "(\n"
               "   pThis               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis);
    }
#endif

    ULONG uRet = 0;

    EmuYuy2TextureInfo* pYuy2 = EmuFindYuy2Texture(pThis);
    if(pYuy2 != NULL)
    {
        uRet = ++pYuy2->RefCount;
        EmuSwapFS(); // XBox FS
        return uRet;
    }

    if((pThis->Common & X_D3DCOMMON_TYPE_MASK) == X_D3DCOMMON_TYPE_PALETTE ||
       ((pThis->Common & X_D3DCOMMON_TYPE_MASK) == X_D3DCOMMON_TYPE_PUSHBUFFER &&
        (pThis->Common & X_D3DCOMMON_D3DCREATED) != 0))
    {
        const ULONG referenceCount = pThis->Common & X_D3DCOMMON_REFCOUNT_MASK;
        if(referenceCount < X_D3DCOMMON_REFCOUNT_MASK)
        {
            uRet = referenceCount + 1;
            pThis->Common = (pThis->Common & ~X_D3DCOMMON_REFCOUNT_MASK) | uRet;
        }

        EmuSwapFS(); // XBox FS
        return uRet;
    }

    IDirect3DResource8* pResource8 = pThis->EmuResource8;

    if(pResource8 != 0)
        uRet = pResource8->AddRef();

    EmuSwapFS(); // XBox FS

    return uRet;
}

static ULONG EmuReleaseHostBackedResource(XTL::X_D3DResource* pThis);

// ******************************************************************
// * func: EmuIDirect3DResource8_Release
// ******************************************************************
ULONG WINAPI XTL::EmuIDirect3DResource8_Release(
    X_D3DResource* pThis)
{
    D3D_TRACE("Resource_Release");
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DResource8_Release\n"
               "(\n"
               "   pThis               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis);
    }
#endif

    ULONG uRet = 0;

    EmuYuy2TextureInfo* pYuy2 = EmuFindYuy2Texture(pThis);
    if(pYuy2 != NULL)
    {
        if(pYuy2->RefCount != 0)
        {
            uRet = --pYuy2->RefCount;
        }
        if(uRet == 0)
        {
            if(pYuy2->OwnsPixels)
            {
                // Report how far the decoder wrote past the nominal
                // Pitch*Height allocation owned by Cxbx.
                DWORD dwOverrun = 0;
                for(DWORD i = EMU_YUY2_TAIL_SLOP; i > 0; --i)
                {
                    if(pYuy2->pPixels[pYuy2->DataSize + i - 1] !=
                       EMU_YUY2_TAIL_FILL)
                    {
                        dwOverrun = i;
                        break;
                    }
                }

                if(dwOverrun != 0)
                {
                    printf("EmuD3D8 (0x%X): YUY2 texture %ux%u was overwritten 0x%X bytes past its %u-byte buffer.\n",
                           GetCurrentThreadId(), pYuy2->Width, pYuy2->Height,
                           dwOverrun, pYuy2->DataSize);
                }

                delete[] pYuy2->pPixels;
            }

            memset(pYuy2, 0, sizeof(*pYuy2));
        }

        EmuSwapFS(); // XBox FS
        return uRet;
    }

    if((pThis->Common & DWORD{X_D3DCOMMON_TYPE_MASK}) == X_D3DCOMMON_TYPE_PALETTE)
    {
        const ULONG count = pThis->Common & DWORD{X_D3DCOMMON_REFCOUNT_MASK};
        if(count != 0)
            --pThis->Common;
        if(count == 1 && (pThis->Common & DWORD{X_D3DCOMMON_D3DCREATED}) &&
           EmuForgetOwnedGuestResource(pThis))
        {
            delete[] reinterpret_cast<BYTE*>(pThis->Data);
            delete static_cast<X_D3DPalette*>(pThis);
        }
        EmuSwapFS();
        return count == 0 ? 0 : count - 1;
    }

    if((pThis->Common & X_D3DCOMMON_TYPE_MASK) == X_D3DCOMMON_TYPE_PUSHBUFFER &&
       (pThis->Common & X_D3DCOMMON_D3DCREATED) != 0)
    {
        X_D3DPushBuffer* pushBuffer = static_cast<X_D3DPushBuffer*>(pThis);
        const ULONG referenceCount = pThis->Common & X_D3DCOMMON_REFCOUNT_MASK;
        if(referenceCount > 1)
        {
            uRet = referenceCount - 1;
            pThis->Common = (pThis->Common & ~X_D3DCOMMON_REFCOUNT_MASK) | uRet;
        }
        else
        {
            EmuDiscardRecordedPushBuffer(pushBuffer);
            delete[] reinterpret_cast<BYTE*>(pushBuffer->Data);
            delete pushBuffer;
        }

        EmuSwapFS(); // XBox FS
        return uRet;
    }

    uRet = EmuReleaseHostBackedResource(pThis);

    EmuSwapFS(); // XBox FS

    return uRet;
}

static ULONG EmuReleaseHostBackedResource(XTL::X_D3DResource* pThis)
{
    using namespace XTL;
    ULONG uRet = 0;
    IDirect3DResource8* pResource8 = pThis->EmuResource8;

    if(pResource8 != 0)
    {
        uRet = pResource8->Release();
        if(EmuSurfaceContainerTraceEnabled() && (pThis == g_pCachedZStencilSurface || pThis == g_pCachedRenderTarget))
            printf("SURFACE| release bound=%p host=%p refs=%lu\n", pThis, pResource8, uRet);

        if(uRet == 0)
        {
            EmuForgetHostResource(pResource8);
            X_D3DResource* owner = nullptr;
            std::erase_if(g_EmuSwizzledSurfaceLinks, [&](const auto& link)
                          {
                if(static_cast<const void*>(link.pHostSurface) == pResource8)
                {
                    owner = link.retainedOwner;
                    return true;
                }
                return static_cast<const void*>(link.pHostTexture) == pResource8; });
            for(auto& mapping : g_EmuRtDataTargetKeys)
            {
                if(mapping.targetKey == pThis)
                    mapping = {};
            }
#ifdef _DEBUG_TRACE
            printf("EmuIDirect3DResource8_Release (0x%X): Cleaned up a Resource!\n", GetCurrentThreadId());
#endif
            if((pThis->Common & X_D3DCOMMON_TYPE_MASK) == X_D3DCOMMON_TYPE_VERTEXBUFFER)
            {
                EmuDiscardRegisteredVertexBuffer(static_cast<X_D3DVertexBuffer*>(pThis));
                // Resource-lifetime parity for the buffer container: drop it
                // by the GUEST wrapper identity (slice C) and by the host
                // pointer, so neither can be recycled into an alias.
                EmuNativeBufferForgetGuest(pThis);
                EmuNativeBufferForget(pResource8);
            }
            else if((pThis->Common & X_D3DCOMMON_TYPE_MASK) == X_D3DCOMMON_TYPE_INDEXBUFFER)
            {
                EmuDiscardCreatedIndexBuffer(static_cast<XTL::X_D3DIndexBuffer*>(pThis));
                EmuDiscardRegisteredIndexBuffer(static_cast<XTL::X_D3DIndexBuffer*>(pThis));
                EmuNativeBufferForgetGuest(pThis);
                EmuNativeBufferForget(pResource8);
            }
            EmuDiscardSwizzledTexture(
                reinterpret_cast<IDirect3DBaseTexture8*>(pResource8));
            EmuDiscardLinearTexture(
                reinterpret_cast<IDirect3DBaseTexture8*>(pResource8));
            // Resource-lifetime parity: the guest resource is dying, and
            // the backend's texture cache is keyed by the guest resource
            // pointer (slice C), so drop the entries under that key. The
            // host pointer is NOT used -- it can already have been recycled.
            if((pThis->Common & X_D3DCOMMON_TYPE_MASK) == X_D3DCOMMON_TYPE_TEXTURE)
            {
                cxbx::d3d8::HostBackendReleaseTexture(pThis);
                // The host texture pointer dies here; drop its native
                // container and any outstanding served lock with it.
                EmuForgetTextureContainerState(
                    reinterpret_cast<IDirect3DBaseTexture8*>(pResource8));
                // Slice C: also drop the HLE byte container by the guest
                // identity (containers attached at Register carry it).
                EmuNativeTextureForgetGuest(pThis);
            }
            else if((pThis->Common & X_D3DCOMMON_TYPE_MASK) == X_D3DCOMMON_TYPE_SURFACE)
            {
                // Slice C: the target registry is keyed by the guest
                // surface pointer.
                cxbx::d3d8::HostBackendReleaseRenderTarget(pThis);
                // The host surface pointer dies here; drop its native
                // container and any outstanding served lock with it.
                {
                    std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
                    if(EmuSurfaceContainerLock* pOpen =
                           EmuFindSurfaceContainerLockLocked(pThis))
                    {
                        // A slot mid-commit releases itself when its copy
                        // ends; clearing it here could drop whichever claim
                        // took the slot over in the meantime.
                        if(!pOpen->Committing)
                        {
                            EmuReleaseSurfaceContainerLockSlotLocked(pOpen);
                        }
                    }
                }
                EmuNativeSurfaceForget(pThis);
            }
            if(EmuForgetOwnedGuestResource(pThis))
            {
                delete pThis;
            }
            else if((pThis->Common & X_D3DCOMMON_TYPE_MASK) == X_D3DCOMMON_TYPE_TEXTURE)
            {
                // A registered header belongs to the title. Its Lock aliases
                // the released host interface, whose address can immediately
                // be reused for a different texture. Force a fresh Register
                // from the resolved Data address on the next bind.
                pThis->Lock = 0;
            }
            if(owner)
                EmuReleaseHostBackedResource(owner);
        }
    }

    return uRet;
}

// ******************************************************************
// * func: EmuIDirect3DResource8_IsBusy
// ******************************************************************
BOOL WINAPI XTL::EmuIDirect3DResource8_IsBusy(
    X_D3DResource* pThis)
{
    D3D_TRACE("Resource_IsBusy");
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DResource8_IsBusy\n"
               "(\n"
               "   pThis               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis);
    }
#endif

    // Nothing is pending for the device: the question is always "not busy".

    EmuSwapFS(); // XBox FS

    return FALSE;
}

// The host format does not encode the Xbox memory layout. Colour
// targets are read back as pitched rows, including non-power-of-two
// backbuffers. Reporting a Morton format makes D3DX unswizzle those rows.
static XTL::X_D3DFORMAT EmuSurfaceXboxFormat(const XTL::D3DSURFACE_DESC& desc)
{
    if((desc.Usage & D3DUSAGE_RENDERTARGET) != 0)
    {
        switch(desc.Format)
        {
            case XTL::D3DFMT_R5G6B5: return 0x11;
            case XTL::D3DFMT_A8R8G8B8: return 0x12;
            case XTL::D3DFMT_X8R8G8B8: return 0x1E;
            default: break;
        }
    }
    return XTL::EmuPC2XB_D3DFormat(desc.Format);
}

// ******************************************************************
// * func: EmuGet2DSurfaceDesc
// ******************************************************************
VOID WINAPI XTL::EmuGet2DSurfaceDesc(
    X_D3DPixelContainer* pPixelContainer,
    DWORD dwLevel,
    X_D3DSURFACE_DESC* pDesc)
{
    D3D_TRACE("Get2DSurfaceDesc");
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuGet2DSurfaceDesc\n"
               "(\n"
               "   pPixelContainer     : 0x%.08X\n"
               "   dwLevel             : 0x%.08X\n"
               "   pDesc               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pPixelContainer, dwLevel, pDesc);
    }
#endif

    EmuVerifyResourceIsRegistered(pPixelContainer);

    D3DSURFACE_DESC SurfaceDesc;

    ZeroMemory(&SurfaceDesc, sizeof(SurfaceDesc));

    if((pPixelContainer->Format & X_D3DFORMAT_CUBEMAP) != 0)
    {
        const DWORD cubeLevel = dwLevel == 0xFEFEFEFE ? 0 : dwLevel;
        pPixelContainer->EmuCubeTexture8->GetLevelDesc(cubeLevel, &SurfaceDesc);
    }
    else if(dwLevel == 0xFEFEFEFE)
    {
        pPixelContainer->EmuSurface8->GetDesc(&SurfaceDesc);
    }
    else
    {
        pPixelContainer->EmuTexture8->GetLevelDesc(dwLevel, &SurfaceDesc);
    }

    // ******************************************************************
    // * Rearrange into windows format (remove D3DPool)
    // ******************************************************************
    {
        // Convert Format (PC->Xbox)
        pDesc->Format = EmuSurfaceXboxFormat(SurfaceDesc);
        pDesc->Type = SurfaceDesc.Type;

        if(pDesc->Type > 7)
            EmuCleanup("EmuGet2DSurfaceDesc: pDesc->Type > 7");

        pDesc->Usage = SurfaceDesc.Usage;
        pDesc->Size = SurfaceDesc.Size;

        // TODO: Convert from Xbox to PC!!
        if(SurfaceDesc.MultiSampleType == D3DMULTISAMPLE_NONE)
            pDesc->MultiSampleType = (XTL::D3DMULTISAMPLE_TYPE)0x0011;
        else
            EmuCleanup("EmuGet2DSurfaceDesc Unknown Multisample format! (%d)", SurfaceDesc.MultiSampleType);

        pDesc->Width = SurfaceDesc.Width;
        pDesc->Height = SurfaceDesc.Height;
    }

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuGet2DSurfaceDescD
// ******************************************************************
VOID WINAPI XTL::EmuGet2DSurfaceDescD(
    X_D3DPixelContainer* pPixelContainer,
    X_D3DSURFACE_DESC* pDesc)
{
    D3D_TRACE("Get2DSurfaceDescD");
// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        EmuSwapFS(); // Win2k/XP FS
        printf("EmuD3D8 (0x%X): EmuGet2DSurfaceDescD\n"
               "(\n"
               "   pPixelContainer     : 0x%.08X\n"
               "   pDesc               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pPixelContainer, pDesc);
        EmuSwapFS(); // Xbox FS
    }
#endif

    EmuGet2DSurfaceDesc(pPixelContainer, 0xFEFEFEFE, pDesc);

    return;
}

extern "C" BYTE* EmuResolvePhysicalHostSpan(ULONG Address, ULONG Size); // emulation_runtime.cpp

// A guest library can pass a resource pointer through the 0x8xxxxxxx physical
// alias (Xbox D3D's CPU-visible AGP convention -- Turok's XMV movie player
// hands its overlay surface to LockRect/GetDesc this way). Guest code gets
// such reads trap-emulated; host wrapper code does not, so translate to the
// host-visible span before the first field access. Returns NULL when the
// alias resolves to nothing readable.
static bool EmuIsReadableResourceHeader(const void* Pointer)
{
    MEMORY_BASIC_INFORMATION Memory = {};
    return VirtualQuery(Pointer, &Memory, sizeof(Memory)) == sizeof(Memory) &&
           Memory.State == MEM_COMMIT &&
           (Memory.Protect & (PAGE_READONLY | PAGE_READWRITE |
                              PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                              PAGE_WRITECOPY | PAGE_EXECUTE_WRITECOPY)) != 0;
}

static XTL::X_D3DResource* EmuResolveAliasedResource(XTL::X_D3DResource* pThis)
{
    // A registered YUY2 handle IS an aliased value by design (the fake movie
    // texture is the host pixel buffer with the high bit set, and the
    // registry keys on exactly that value). Translating it before the lookup
    // made every YUY2 LockRect/GetDesc miss the registry and fall into the
    // host-surface path -- the movie decoder then never received its real
    // write pointer and the intro stayed a solid green (zeroed YUY2). Honor
    // the registry identity first; translate only unknown aliases.
    if(EmuFindYuy2Texture(pThis) != NULL)
        return pThis;

    // Physically-aliased pointers (Xbox D3D's CPU-visible AGP convention)
    // translate to their host span first.
    if((DWORD)(uintptr_t)pThis >= 0x80000000)
    {
        pThis = (XTL::X_D3DResource*)EmuResolvePhysicalHostSpan(
            (ULONG)(uintptr_t)pThis, sizeof(XTL::X_D3DPixelContainer));
        if(pThis == NULL)
        {
            EmuWarning("Aliased resource did not resolve to host memory");
            return NULL;
        }
    }

    // Require committed, readable memory before the wrapper dereferences the
    // header. Turok's XMV player builds its video surface header inside a
    // buffer whose guest address is not always host-committed (the value
    // shifts with module layout, so some builds crash and others do not);
    // refusing the pointer drops one call instead of killing the title.
    if(!EmuIsReadableResourceHeader(pThis))
    {
        EmuWarning("Resource header 0x%.08X is not readable host memory",
                   (DWORD)(uintptr_t)pThis);
        return NULL;
    }

    return pThis;
}

// ******************************************************************
// * func: EmuIDirect3DSurface8_GetDesc
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DSurface8_GetDesc(
    X_D3DResource* pThis,
    X_D3DSURFACE_DESC* pDesc)
{
    D3D_TRACE("Surface_GetDesc");
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DSurface8_GetDesc\n"
               "(\n"
               "   pThis               : 0x%.08X\n"
               "   pDesc               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, pDesc);
    }
#endif

    HRESULT hRet;

    // YUY2 movie handles are raw pixel pointers with the high bit set; the
    // registry lookup must run before any translation or header dereference
    // (EmuResolveYuy2Texture is deref-safe for them).
    EmuYuy2TextureInfo* pYuy2 = EmuResolveYuy2Texture(pThis);
    if(pYuy2 == NULL)
    {
        pThis = EmuResolveAliasedResource(pThis);
        if(pThis == NULL)
        {
            EmuSwapFS(); // XBox FS
            return D3DERR_INVALIDCALL;
        }
    }

    if(pYuy2 != NULL)
    {
        pDesc->Format = EmuPC2XB_D3DFormat(D3DFMT_YUY2);
        pDesc->Height = pYuy2->Height;
        pDesc->Width = pYuy2->Width;
        pDesc->MultiSampleType = (D3DMULTISAMPLE_TYPE)0;
        pDesc->Size = pYuy2->Pitch * pYuy2->Height;
        pDesc->Type = D3DRTYPE_SURFACE;
        pDesc->Usage = 0;

        hRet = D3D_OK;
    }
    else
    {
        D3DSURFACE_DESC SurfaceDesc;

        // The host-interface field is a union with the Xbox header's Lock
        // slot, which the title owns. A resource built by guest code that was
        // never (successfully) registered still carries the TITLE's value
        // there -- Turok's XMV player hands such a surface straight to
        // GetDesc, and calling through it is a wild vtable jump. Only
        // dereference interfaces this emulator actually created.
        X_D3DPixelContainer* pPixelContainer =
            reinterpret_cast<X_D3DPixelContainer*>(pThis);
        const bool bCubemap = (pPixelContainer->Format & X_D3DFORMAT_CUBEMAP) != 0;
        void* pHostInterface = bCubemap
                                   ? (void*)pPixelContainer->EmuCubeTexture8
                                   : (void*)pThis->EmuSurface8;
        if(!EmuIsKnownHostResource(pHostInterface))
        {
            EmuWarning("Surface_GetDesc on unregistered resource 0x%.08X "
                       "(host field 0x%.08X); refusing",
                       (DWORD)(uintptr_t)pThis, (DWORD)(uintptr_t)pHostInterface);
            EmuSwapFS(); // XBox FS
            return D3DERR_INVALIDCALL;
        }

        if(bCubemap)
        {
            hRet = pPixelContainer->EmuCubeTexture8->GetLevelDesc(
                0, &SurfaceDesc);
        }
        else
        {
            hRet = pThis->EmuSurface8->GetDesc(&SurfaceDesc);
        }

        // ******************************************************************
        // * Rearrange into windows format (remove D3DPool)
        // ******************************************************************
        {
            // Convert Format (PC->Xbox)
            pDesc->Format = EmuSurfaceXboxFormat(SurfaceDesc);
            pDesc->Type = SurfaceDesc.Type;

            if(pDesc->Type > 7)
                EmuCleanup("EmuIDirect3DSurface8_GetDesc: pDesc->Type > 7");

            pDesc->Usage = SurfaceDesc.Usage;
            pDesc->Size = SurfaceDesc.Size;

            // TODO: Convert from Xbox to PC!!
            if(SurfaceDesc.MultiSampleType == D3DMULTISAMPLE_NONE)
                pDesc->MultiSampleType = (XTL::D3DMULTISAMPLE_TYPE)0x0011;
            else
                EmuCleanup("EmuIDirect3DSurface8_GetDesc Unknown Multisample format! (%d)", SurfaceDesc.MultiSampleType);

            pDesc->Width = SurfaceDesc.Width;
            pDesc->Height = SurfaceDesc.Height;
        }
    }

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirect3DSurface8_LockRect
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DSurface8_LockRect(
    X_D3DResource* pThis,
    D3DLOCKED_RECT* pLockedRect,
    CONST RECT* pRect,
    DWORD Flags)
{
    D3D_TRACE("Surface_LockRect");
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DSurface8_LockRect\n"
               "(\n"
               "   pThis               : 0x%.08X\n"
               "   pLockedRect         : 0x%.08X\n"
               "   pRect               : 0x%.08X\n"
               "   Flags               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, pLockedRect, pRect, Flags);
    }
#endif

    HRESULT hRet = D3DERR_INVALIDCALL;

    if(pThis == NULL || pLockedRect == NULL)
    {
        EmuSwapFS(); // XBox FS
        return hRet;
    }

    // The YUY2 short-circuit MUST precede every header dereference: a movie
    // texture handle is a raw pixel pointer with the high bit set, not a
    // readable X_D3DResource (EmuResolveYuy2Texture itself is deref-safe).
    {
        EmuYuy2TextureInfo* pYuy2Early = EmuResolveYuy2Texture(pThis);
        if(pYuy2Early != NULL)
        {
            ZeroMemory(pLockedRect, sizeof(*pLockedRect));
            hRet = EmuLockYuy2Texture(pYuy2Early, pLockedRect, pRect);
            EmuSwapFS(); // XBox FS
            return hRet;
        }
    }

    pThis = EmuResolveAliasedResource(pThis);
    if(pThis == NULL)
    {
        EmuSwapFS(); // XBox FS
        return hRet;
    }

    const X_D3DPixelContainer* pPixelContainer =
        reinterpret_cast<const X_D3DPixelContainer*>(pThis);
    const bool isCubemapSurface =
        (pThis->Common & X_D3DCOMMON_TYPE_MASK) == X_D3DCOMMON_TYPE_SURFACE &&
        (pPixelContainer->Format & X_D3DFORMAT_CUBEMAP) != 0;

    if(isCubemapSurface && EmuD3DTexTraceEnabled())
    {
        printf("TEX| surface-lock resource=0x%.08lX common=0x%.08lX "
               "format=0x%.08lX data=0x%.08lX host=0x%.08lX "
               "face=%lu rect=0x%.08lX flags=0x%.08lX\n",
               reinterpret_cast<unsigned long>(pThis),
               static_cast<unsigned long>(pThis->Common),
               static_cast<unsigned long>(pPixelContainer->Format),
               static_cast<unsigned long>(pThis->Data),
               reinterpret_cast<unsigned long>(pThis->EmuSurface8),
               static_cast<unsigned long>(
                   EmuRegisteredCubemapSurfaceFace(pThis)),
               reinterpret_cast<unsigned long>(pRect),
               static_cast<unsigned long>(Flags));
    }

    ZeroMemory(pLockedRect, sizeof(*pLockedRect));

    // Native-Vulkan migration P2: the guest-visible backbuffer is the Vulkan
    // render target. Read-only locks are served from the readback shadow;
    // write locks have nowhere meaningful to land and fail explicitly.
    if(cxbx::d3d8::HostBackendRenders())
    {
        IDirect3DSurface8* pHostBackBuffer = NULL;
        bool isBackBuffer = false;
        __try
        {
            if(g_pD3DDevice8 != NULL &&
               SUCCEEDED(g_pD3DDevice8->GetBackBuffer(
                   0, XTL::D3DBACKBUFFER_TYPE_MONO, &pHostBackBuffer)) &&
               pHostBackBuffer != NULL)
            {
                isBackBuffer = (pHostBackBuffer == pThis->EmuSurface8);
                pHostBackBuffer->Release();
            }
        }
        __except(EXCEPTION_EXECUTE_HANDLER)
        {
            isBackBuffer = false;
        }
        if(isBackBuffer)
        {
            if((Flags & EMU_D3DLOCK_READONLY) == 0)
            {
                EmuWarning("Surface_LockRect rejected a write lock on the "
                           "Vulkan-rendered backbuffer");
                EmuSwapFS(); // XBox FS
                return D3DERR_INVALIDCALL;
            }
            if(EmuVulkanSyncBackbufferShadow())
            {
                const RECT fullRect = { 0, 0,
                                        (LONG)g_EmuVulkanShadowWidth,
                                        (LONG)g_EmuVulkanShadowHeight };
                const RECT& lockRect = pRect != NULL ? *pRect : fullRect;
                pLockedRect->pBits =
                    g_EmuVulkanShadow +
                    static_cast<std::size_t>(lockRect.top) *
                        g_EmuVulkanShadowPitch +
                    static_cast<std::size_t>(lockRect.left) * 4;
                pLockedRect->Pitch = (LONG)g_EmuVulkanShadowPitch;
                EmuSwapFS(); // XBox FS
                return D3D_OK;
            }
            EmuSwapFS(); // XBox FS
            return D3DERR_INVALIDCALL;
        }
    }

    EmuYuy2TextureInfo* pYuy2 = EmuResolveYuy2Texture(pThis);
    if(pYuy2 != NULL)
    {
        hRet = EmuLockYuy2Texture(pYuy2, pLockedRect, pRect);
    }
    else if(isCubemapSurface)
    {
        DWORD newFlags = 0;
        if((Flags & EMU_D3DLOCK_READONLY) != 0)
        {
            newFlags |= D3DLOCK_READONLY;
        }

        if((Flags & ~(EMU_D3DLOCK_READONLY | EMU_D3DLOCK_TILED)) != 0)
        {
            EmuCleanup(
                "EmuIDirect3DSurface8_LockRect: Unknown Flags! (0x%.08X)",
                Flags);
        }

        if((Flags & EMU_D3DLOCK_TILED) != 0)
        {
            EmuWarning(
                "Surface_LockRect rejected a tiled lock on registered cubemap "
                "0x%.08X",
                reinterpret_cast<DWORD>(pThis));
        }
        else
        {
            const XTL::D3DCUBEMAP_FACES face =
                static_cast<XTL::D3DCUBEMAP_FACES>(
                    EmuRegisteredCubemapSurfaceFace(pThis));
            __try
            {
                // A surface-tagged cubemap header exposes the first contiguous
                // face through the surface LockRect ABI. Release a previous
                // host lock just like the ordinary surface path, then map that
                // view to the host cube's positive-X face.
                pThis->EmuCubeTexture8->UnlockRect(face, 0);
                hRet = pThis->EmuCubeTexture8->LockRect(
                    face, 0, pLockedRect, pRect, newFlags);
            }
            __except(EXCEPTION_EXECUTE_HANDLER)
            {
                ZeroMemory(pLockedRect, sizeof(*pLockedRect));
                hRet = D3DERR_INVALIDCALL;
                EmuWarning(
                    "Surface_LockRect caught a host fault for registered "
                    "cubemap 0x%.08X",
                    reinterpret_cast<DWORD>(pThis));
            }
        }
    }
    else
    {
        IDirect3DSurface8* pSurface8 = pThis->EmuSurface8;
        if(pSurface8 == NULL)
        {
            EmuWarning("Surface_LockRect rejected an unbacked surface at 0x%.08X",
                       reinterpret_cast<DWORD>(pThis));
            EmuSwapFS(); // XBox FS
            return hRet;
        }

        DWORD NewFlags = 0;

        if(Flags & EMU_D3DLOCK_READONLY)
            NewFlags |= D3DLOCK_READONLY;

        if(Flags & !(EMU_D3DLOCK_READONLY | EMU_D3DLOCK_TILED))
            EmuCleanup("EmuIDirect3DSurface8_LockRect: Unknown Flags! (0x%.08X)", Flags);

        // The level surface of a registered linear texture serves its lock
        // exactly as the texture does: from the tracked guest memory, so the
        // title's writes reach the block the bind's live refresh reads
        // instead of a host copy the next bind discards. Tiled locks keep
        // the host path.
        if((Flags & EMU_D3DLOCK_TILED) == 0 && EmuLinearLockServesGuest())
        {
            const EmuSwizzledSurfaceLink* pLinearLink =
                EmuFindSwizzledSurfaceLink(pSurface8);
            if(pLinearLink != nullptr && pLinearLink->dwLevel == 0 &&
               pLinearLink->pHostTexture->GetType() == XTL::D3DRTYPE_TEXTURE &&
               EmuServeLinearTrackedLock(pLinearLink->pHostTexture, pRect,
                                         pLockedRect))
            {
                EmuSwapFS(); // XBox FS
                return D3D_OK;
            }
        }

        if(Flags & EMU_D3DLOCK_TILED)
        {
            const auto* link = EmuFindSwizzledSurfaceLink(pSurface8);
            if(pRect == nullptr && link != nullptr && link->dwLevel == 0 &&
               EmuMapTiledGuestLevel(link->pHostTexture, pThis->Data, pLockedRect,
                                     (Flags & EMU_D3DLOCK_READONLY) != 0))
            {
                EmuSwapFS();
                return D3D_OK;
            }
            hRet = EmuLockTiledSurface(pThis, pLockedRect, pRect, Flags);
            if(FAILED(hRet))
                printf("*Warning* D3DLOCK_TILED failed, falling back to linear LockRect\n");
        }
        else
        {
            hRet = E_FAIL;
        }

        // P8 C3-surface: a partial writable lock bypasses the container (the
        // host path below writes the host surface directly); the container
        // would diverge, so drop it and let a later full lock re-seed.
        // Read-only locks keep the host path throughout.
        if((Flags & EMU_D3DLOCK_TILED) == 0 &&
           (NewFlags & D3DLOCK_READONLY) == 0 && pRect != NULL)
        {
            EmuNativeSurfaceForget(pThis);
        }

        if(!(Flags & EMU_D3DLOCK_TILED) || FAILED(hRet))
        {
            // Host D3D can fault internally when a partially-HLE title hands
            // us a stale surface interface during streaming. Keep that host
            // failure inside the HLE boundary so the guest can observe an
            // ordinary failed lock instead of losing the entire process.
            __try
            {
                EmuFlushTiledSurfaceLock(pThis);
                EmuCommitSurfaceContainerLock(pThis);

                const EmuSwizzledSurfaceLink* pLink = EmuFindSwizzledSurfaceLink(pSurface8);

                // Commit any pending Morton-order write before re-locking.
                if(pLink != nullptr)
                    EmuCommitSwizzledTexture(pLink->pHostTexture);

                // Remove old lock(s)
                pSurface8->UnlockRect();

                // A writable full level-0 surface lock drops the container
                // below (the host lock becomes authoritative), but a
                // guest-direct Register left the host shell empty. Bake the
                // captured bytes in before taking the lock -- the guest lock
                // owns the resource while held, so the texture cannot be
                // locked here afterwards.
                if(pLink != nullptr && pLink->dwLevel == 0 && pRect == NULL &&
                   (NewFlags & D3DLOCK_READONLY) == 0 &&
                   EmuFindTextureContainerLockByHost(pLink->pHostTexture) ==
                       nullptr)
                {
                    EmuBakeHostTextureFromContainer(pLink->pHostTexture);
                }

                hRet = pSurface8->LockRect(pLockedRect, pRect, NewFlags);

                // A title that decodes video straight into a locked surface
                // copies Pitch*Height bytes as the GUEST understands them. If
                // the host surface is narrower or shorter, that memcpy runs
                // off the end of the host allocation and faults -- the frame
                // never lands and the surface stays blank. Report both
                // geometries so the mismatch is visible instead of appearing
                // as an unexplained access violation inside VCRUNTIME memcpy.
                if(SUCCEEDED(hRet) && EmuD3DTexTraceEnabled())
                {
                    D3DSURFACE_DESC HostDesc = {};
                    const bool GotHost = SUCCEEDED(pSurface8->GetDesc(&HostDesc));
                    const DWORD GuestWidth =
                        (pPixelContainer->Size & X_D3DSIZE_WIDTH_MASK) + 1;
                    const DWORD GuestHeight =
                        ((pPixelContainer->Size & X_D3DSIZE_HEIGHT_MASK) >>
                         X_D3DSIZE_HEIGHT_SHIFT) +
                        1;
                    const DWORD GuestPitch =
                        (((pPixelContainer->Size & X_D3DSIZE_PITCH_MASK) >>
                          X_D3DSIZE_PITCH_SHIFT) +
                         1) *
                        64;
                    printf("TEX| surface-lock resource=0x%.08lX format=0x%.08lX "
                           "size=0x%.08lX guest=%lux%lu pitch=%lu host=%lux%lu "
                           "hostfmt=%d lockpitch=%ld bits=0x%.08lX\n",
                           reinterpret_cast<unsigned long>(pThis),
                           static_cast<unsigned long>(pPixelContainer->Format),
                           static_cast<unsigned long>(pPixelContainer->Size),
                           GuestWidth, GuestHeight, GuestPitch,
                           GotHost ? (unsigned long)HostDesc.Width : 0ul,
                           GotHost ? (unsigned long)HostDesc.Height : 0ul,
                           GotHost ? (int)HostDesc.Format : -1,
                           (long)pLockedRect->Pitch,
                           reinterpret_cast<unsigned long>(pLockedRect->pBits));
                    fflush(stdout);
                }

                if(SUCCEEDED(hRet) && pLink && pLink->dwLevel == 0 &&
                   (NewFlags & D3DLOCK_READONLY) == 0)
                {
                    if(auto* linear = EmuLinearTextureLayout(pLink->pHostTexture))
                    {
                        linear->writableMapping = true;
                    }
                }

                // A writable full lock of a swizzled texture level receives the
                // title's Morton-order texels; mark it for unswizzling exactly
                // like the texture-lock path.
                if(SUCCEEDED(hRet) && pLink != nullptr && pRect == NULL &&
                   (NewFlags & D3DLOCK_READONLY) == 0)
                {
                    EmuSwizzledTextureInfo* pSwizzled =
                        EmuFindSwizzledTexture(pLink->pHostTexture);
                    if(pSwizzled != nullptr &&
                       pLink->dwLevel < EMU_SWIZZLED_TEXTURE_MAX_LEVELS)
                    {
                        pSwizzled->dwDirtyLevels |= 1u << pLink->dwLevel;
                        pSwizzled->bLockPathUsed = true;
                        pSwizzled->Levels[pLink->dwLevel].pBits = pLockedRect->pBits;
                        pSwizzled->Levels[pLink->dwLevel].Pitch = pLockedRect->Pitch;
                        if(EmuD3DTexTraceEnabled())
                            printf("TEX| surface-lock dirty host_tex=0x%.08lX level=%lu pitch=%ld\n",
                                   reinterpret_cast<unsigned long>(pLink->pHostTexture),
                                   static_cast<unsigned long>(pLink->dwLevel),
                                   static_cast<long>(pLockedRect->Pitch));
                    }
                }

                // A writable full lock through a level surface updates the
                // host texture behind the container's back: invalidate the
                // capture so the bind pull falls back to the host texture
                // (unless a served lock is outstanding).
                if(SUCCEEDED(hRet) && pLink != nullptr && pLink->dwLevel == 0 &&
                   pRect == NULL && (NewFlags & D3DLOCK_READONLY) == 0 &&
                   EmuFindTextureContainerLockByHost(pLink->pHostTexture) ==
                       nullptr)
                {
                    EmuForgetTextureContainerState(pLink->pHostTexture);
                }

                // P8 C3-surface: re-serve a granted writable full lock from
                // the container -- the guest edits native bytes and commits
                // push the rows back at the shared flush points. Only locks
                // the host granted reach this path, and UMA-aliased lock
                // bits (guest-RAM-backed surfaces) are excluded below the
                // seeding step. Swizzled levels keep their own commit path
                // above.
                // CXBX_NO_SURFACE_CONTAINER=1 restores the pure host path.
                if(SUCCEEDED(hRet) && pRect == NULL && pLink == nullptr &&
                   (NewFlags & D3DLOCK_READONLY) == 0 &&
                   !EmuD3DEnvironmentEnabled("CXBX_NO_SURFACE_CONTAINER"))
                {
                    if(EmuSurfaceContainerTraceEnabled())
                    {
                        printf("SURF| gate tid=%X res=0x%.08lX host=0x%.08lX "
                               "serving\n",
                               GetCurrentThreadId(),
                               reinterpret_cast<unsigned long>(pThis),
                               reinterpret_cast<unsigned long>(pThis->EmuSurface8));
                        fflush(stdout);
                    }
                    EmuServeSurfaceContainerFromLock(pThis, pSurface8,
                                                     pLockedRect, true);
                }
            }
            __except(EXCEPTION_EXECUTE_HANDLER)
            {
                ZeroMemory(pLockedRect, sizeof(*pLockedRect));
                hRet = D3DERR_INVALIDCALL;
                EmuWarning("Surface_LockRect caught a host fault for surface 0x%.08X",
                           reinterpret_cast<DWORD>(pThis));
            }

            if(FAILED(hRet))
                printf("*Warning* LockRect failed\n");
        }
    }

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirect3DBaseTexture8_GetLevelCount
// ******************************************************************
DWORD WINAPI XTL::EmuIDirect3DBaseTexture8_GetLevelCount(
    X_D3DBaseTexture* pThis)
{
    D3D_TRACE("BaseTexture_GetLevelCount");
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DBaseTexture8_GetLevelCount\n"
               "(\n"
               "   pThis               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis);
    }
#endif

    if(EmuResolveYuy2Texture(pThis) != NULL)
    {
        EmuSwapFS(); // XBox FS
        return 1;
    }

    IDirect3DBaseTexture8* pBaseTexture8 = pThis->EmuBaseTexture8;

    DWORD dwRet = pBaseTexture8->GetLevelCount();

    EmuSwapFS(); // XBox FS

    return dwRet;
}

// ******************************************************************
// * func: EmuIDirect3DTexture8_GetSurfaceLevel2
// ******************************************************************
XTL::X_D3DResource* WINAPI XTL::EmuIDirect3DTexture8_GetSurfaceLevel2(
    X_D3DTexture* pThis,
    UINT Level)
{
    D3D_TRACE("Texture_GetSurfaceLevel2");
    X_D3DSurface* pSurfaceLevel;

    // In a special situation, we are actually returning a memory ptr with high bit set
    if(EmuFindYuy2Texture(pThis) != NULL)
    {
        EmuIDirect3DResource8_AddRef(pThis);
        return pThis;
    }

    EmuIDirect3DTexture8_GetSurfaceLevel(pThis, Level, &pSurfaceLevel);

    return pSurfaceLevel;
}

static bool EmuMapRegisteredSwizzledLevel(XTL::X_D3DTexture* texture,
                                         XTL::D3DLOCKED_RECT* locked, bool readOnly)
{
    std::lock_guard<std::mutex> lock(EmuSurfaceContainerMutex());
    auto* entry = EmuNativeTextureFindForBind(texture->EmuTexture8, texture);
    if(!entry || !entry->swizzledSource || entry->pHostTexture != texture->EmuTexture8 ||
       reinterpret_cast<DWORD>(entry->swizzledSource) != texture->Data ||
       !EmuD3DIsReadableRange(entry->swizzledSource, entry->Pitch * entry->Height))
        return false;
    locked->pBits = entry->swizzledSource;
    locked->Pitch = static_cast<LONG>(entry->Pitch);
    entry->swizzledDirty |= !readOnly;
    return true;
}

// ******************************************************************
// * func: EmuIDirect3DTexture8_LockRect
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DTexture8_LockRect(
    X_D3DTexture* pThis,
    UINT Level,
    D3DLOCKED_RECT* pLockedRect,
    CONST RECT* pRect,
    DWORD Flags)
{
    D3D_TRACE("Texture_LockRect");
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DTexture8_LockRect\n"
               "(\n"
               "   pThis               : 0x%.08X\n"
               "   Level               : 0x%.08X\n"
               "   pLockedRect         : 0x%.08X\n"
               "   pRect               : 0x%.08X\n"
               "   Flags               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, Level, pLockedRect, pRect, Flags);
    }
#endif

    EmuYuy2TextureInfo* pYuy2 = EmuResolveYuy2Texture(pThis);
    if(pYuy2 != NULL)
    {
        HRESULT hRet = (Level == 0) ? EmuLockYuy2Texture(pYuy2, pLockedRect, pRect)
                                    : D3DERR_INVALIDCALL;
        EmuSwapFS(); // XBox FS
        return hRet;
    }

    IDirect3DTexture8* const pTexture8 = pThis != nullptr ? pThis->EmuTexture8 : nullptr;
    if(pTexture8 == nullptr || pLockedRect == nullptr)
    {
        EmuSwapFS();
        return D3DERR_INVALIDCALL;
    }
    // A P8 source can be locked repeatedly for XGSwizzleRect. Linearizing
    // its indices in place would permute them again on every subsequent lock.
    const bool readOnly = (Flags & DWORD{ EMU_D3DLOCK_READONLY }) != 0;
    const DWORD NewFlags = readOnly ? D3DLOCK_READONLY : 0;
    const DWORD format = (pThis->Format & DWORD{ X_D3DFORMAT_FORMAT_MASK }) >>
                         DWORD{ X_D3DFORMAT_FORMAT_SHIFT };
    const bool indexed = format == 0x0B;
    if(Level == 0 && pRect == nullptr &&
       EmuMapRegisteredSwizzledLevel(pThis, pLockedRect, readOnly))
    {
        EmuSwapFS();
        return D3D_OK;
    }
    if(Level == 0 && pRect == nullptr && (readOnly || indexed) &&
       EmuMapTiledGuestLevel(pTexture8, pThis->Data, pLockedRect, readOnly))
    {
        EmuSwapFS();
        return D3D_OK;
    }

    // Commit any pending Morton-order write before releasing its lock.
    EmuCommitSwizzledTexture(pTexture8);

    // A registered linear texture serves its level-0 locks from the tracked
    // guest UMA memory (hardware-accurate: on Xbox the lock returns the same
    // memory the title registered, and the bind's live refresh picks the
    // writes up). Full locks and sub-rects alike; deeper levels keep the
    // host path. The level-surface lock serves the same way.
    if(Level == 0 && EmuLinearLockServesGuest() &&
       EmuServeLinearTrackedLock(pTexture8, pRect, pLockedRect))
    {
        EmuSwapFS(); // XBox FS
        return D3D_OK;
    }

    // Remove old lock(s)
    pTexture8->UnlockRect(Level);

    HRESULT hRet = pTexture8->LockRect(Level, pLockedRect, pRect, NewFlags);

    // A writable full-level lock of a swizzled-format texture receives the
    // title's pre-swizzled (Morton-order) texels; remember the lock so the
    // block can be unswizzled in place when the lock is flushed.
    if(SUCCEEDED(hRet) && pRect == NULL && (NewFlags & D3DLOCK_READONLY) == 0)
    {
        EmuSwizzledTextureInfo* pSwizzled = EmuFindSwizzledTexture(pTexture8);
        if(pSwizzled != NULL && Level < EMU_SWIZZLED_TEXTURE_MAX_LEVELS)
        {
            pSwizzled->dwDirtyLevels |= 1u << Level;
            pSwizzled->bLockPathUsed = true;
            pSwizzled->Levels[Level].pBits = pLockedRect->pBits;
            pSwizzled->Levels[Level].Pitch = pLockedRect->Pitch;
        }
    }

    // Created linear textures already have stable CPU storage. A title can
    // keep writing through a lock across presents. Re-seeding a second copy
    // from the device on the next lock would erase those writes.
    auto* linear = EmuLinearTextureLayout(pTexture8);
    const bool createdLinear = linear != nullptr && linear->pGuestData == nullptr;
    if(SUCCEEDED(hRet) && Level == 0 && !readOnly && createdLinear)
    {
        linear->writableMapping = true;
    }
    if(SUCCEEDED(hRet) && Level == 0 && pRect == NULL &&
       !readOnly && !createdLinear &&
       !EmuD3DEnvironmentEnabled("CXBX_NO_TEXTURE_CONTAINER") &&
       EmuFindSwizzledTexture(pTexture8) == NULL)
    {
        EmuServeTextureContainerFromLock(pThis, pTexture8, pLockedRect);
    }

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirect3DTexture8_GetSurfaceLevel
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DTexture8_GetSurfaceLevel(
    X_D3DTexture* pThis,
    UINT Level,
    X_D3DSurface** ppSurfaceLevel)
{
    D3D_TRACE("Texture_GetSurfaceLevel");
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DTexture8_GetSurfaceLevel\n"
               "(\n"
               "   pThis               : 0x%.08X\n"
               "   Level               : 0x%.08X\n"
               "   ppSurfaceLevel      : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, Level, ppSurfaceLevel);
    }
#endif

    HRESULT hRet;

    // if highest bit is set, this is actually a raw memory pointer (for YUY2 simulation)
    if(EmuResolveYuy2Texture(pThis) != NULL)
    {
        *ppSurfaceLevel = (X_D3DSurface*)pThis;
        EmuIDirect3DResource8_AddRef(pThis);
        hRet = D3D_OK;
    }
    else
    {
        IDirect3DTexture8* pTexture8 = pThis->EmuTexture8;

        *ppSurfaceLevel = new X_D3DSurface();
        EmuRememberOwnedGuestResource(*ppSurfaceLevel);

        hRet = pTexture8->GetSurfaceLevel(Level, &((*ppSurfaceLevel)->EmuSurface8));
        if(SUCCEEDED(hRet))
            EmuRememberHostResource((*ppSurfaceLevel)->EmuSurface8);

        // Surface writes to a swizzled texture level must trigger the same
        // Morton-order commit as texture locks; remember the association.
        // Every level surface is linked (not only swizzled ones): the
        // container capture must know which surfaces belong to a texture so
        // level-surface writes route around (or invalidate) the capture.
        const EmuSwizzledTextureInfo* pSwizzled = EmuFindSwizzledTexture(pTexture8);
        if(SUCCEEDED(hRet) && pSwizzled != nullptr)
        {
            EmuLinkSwizzledSurface((*ppSurfaceLevel)->EmuSurface8, pTexture8,
                                   Level, pThis);

            // Give the surface the same guest-visible header a native upload
            // path (guest D3DX) expects: the parent's format and the level's
            // Morton block inside the parent's Data allocation.
            DWORD dwLevelOffset = 0;
            for(DWORD level = 0; level < Level; ++level)
            {
                const DWORD w = max(1u, pSwizzled->dwWidth >> level);
                const DWORD h = max(1u, pSwizzled->dwHeight >> level);
                dwLevelOffset += w * h * pSwizzled->dwBPP;
            }

            (*ppSurfaceLevel)->Common = X_D3DCOMMON_TYPE_SURFACE | 1;
            (*ppSurfaceLevel)->Data =
                (pSwizzled->pGuestData != nullptr && dwLevelOffset < pSwizzled->dwGuestSize)
                    ? reinterpret_cast<DWORD>(pSwizzled->pGuestData + dwLevelOffset)
                    : 0;
            (*ppSurfaceLevel)->Format = pThis->Format;
            (*ppSurfaceLevel)->Size = pThis->Size;

            if(EmuD3DTexTraceEnabled())
                printf("TEX| surface-link host_tex=0x%.08lX level=%u surface=0x%.08lX data=0x%.08lX\n",
                       reinterpret_cast<unsigned long>(pTexture8), Level,
                       reinterpret_cast<unsigned long>((*ppSurfaceLevel)->EmuSurface8),
                       static_cast<unsigned long>((*ppSurfaceLevel)->Data));
        }
        else if(SUCCEEDED(hRet))
        {
            // Plain texture: still linked, so level-surface locks invalidate
            // the texture capture instead of diverging from it. A
            // registered linear texture needs the link in particular: its
            // level-surface locks and CopyRects find its guest block through
            // it.
            EmuLinkSwizzledSurface((*ppSurfaceLevel)->EmuSurface8, pTexture8,
                                   Level, pThis);
        }
    }

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirect3DVolumeTexture8_LockBox
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DVolumeTexture8_LockBox(
    X_D3DVolumeTexture* pThis,
    UINT Level,
    D3DLOCKED_BOX* pLockedVolume,
    CONST D3DBOX* pBox,
    DWORD Flags)
{
    D3D_TRACE("VolumeTexture_LockBox");
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DVolumeTexture8_LockBox\n"
               "(\n"
               "   pThis               : 0x%.08X\n"
               "   Level               : 0x%.08X\n"
               "   pLockedVolume       : 0x%.08X\n"
               "   pBox                : 0x%.08X\n"
               "   Flags               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, Level, pLockedVolume, pBox, Flags);
    }
#endif

    EmuVerifyResourceIsRegistered(pThis);

    IDirect3DVolumeTexture8* pVolumeTexture8 = pThis->EmuVolumeTexture8;

    HRESULT hRet = pVolumeTexture8->LockBox(Level, pLockedVolume, pBox, Flags);

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirect3DCubeTexture8_LockRect
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DCubeTexture8_LockRect(
    X_D3DCubeTexture* pThis,
    D3DCUBEMAP_FACES FaceType,
    UINT Level,
    D3DLOCKED_RECT* pLockedBox,
    CONST RECT* pRect,
    DWORD Flags)
{
    D3D_TRACE("CubeTexture_LockRect");
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DCubeTexture8_LockRect\n"
               "(\n"
               "   pThis               : 0x%.08X\n"
               "   FaceType            : 0x%.08X\n"
               "   Level               : 0x%.08X\n"
               "   pLockedBox          : 0x%.08X\n"
               "   pRect               : 0x%.08X\n"
               "   Flags               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, FaceType, Level, pLockedBox, pRect, Flags);
    }
#endif

    EmuVerifyResourceIsRegistered(pThis);

    IDirect3DCubeTexture8* pCubeTexture8 = pThis->EmuCubeTexture8;
    if(pCubeTexture8 == NULL)
    {
        // The 5849 LockRect redirect sits on PixelJar's shared Lock2DSurface
        // internal (the cube export is a bare jmp thunk); a non-cube caller
        // that reaches it must fail gracefully rather than dereference a
        // missing host cube.
        return D3DERR_INVALIDCALL;
    }

    HRESULT hRet = pCubeTexture8->LockRect(FaceType, Level, pLockedBox, pRect, Flags);

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_Release
// ******************************************************************
ULONG WINAPI XTL::EmuIDirect3DDevice8_Release()
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("Release");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_Release();\n", GetCurrentThreadId());
    }
#endif

    EmuCleanup("Release should use proxy...");
    ULONG uRet = g_pD3DDevice8->Release();

    EmuSwapFS(); // XBox FS

    return uRet;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_CreateVertexBuffer
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_CreateVertexBuffer(
    UINT Length,
    DWORD Usage,
    DWORD FVF,
    D3DPOOL Pool,
    X_D3DVertexBuffer** ppVertexBuffer)
{
    D3D_TRACE("CreateVertexBuffer");
    *ppVertexBuffer = EmuIDirect3DDevice8_CreateVertexBuffer2(Length);

    return D3D_OK;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_CreateVertexBuffer2
// ******************************************************************
XTL::X_D3DVertexBuffer* WINAPI XTL::EmuIDirect3DDevice8_CreateVertexBuffer2(
    UINT Length)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("CreateVertexBuffer2");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_CreateVertexBuffer2\n"
               "(\n"
               "   Length              : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Length);
    }
#endif

    X_D3DVertexBuffer* pD3DVertexBuffer = new X_D3DVertexBuffer();
    EmuRememberOwnedGuestResource(pD3DVertexBuffer);

    g_pD3DDevice8->CreateVertexBuffer(
        Length,
        0,
        0,
        D3DPOOL_MANAGED,
        &pD3DVertexBuffer->EmuVertexBuffer8);

    EmuSwapFS(); // XBox FS

    return pD3DVertexBuffer;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_EnableOverlay
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_EnableOverlay(
    BOOL Enable)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("EnableOverlay");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_EnableOverlay\n"
               "(\n"
               "   Enable              : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Enable);
    }
#endif

    // Stop compositing the software-overlay frame once the title turns the
    // overlay off (end of a video).
    if(!Enable)
    {
        g_pOverlayFrameBgra = nullptr;
        g_dwOverlayFrameW = 0;
        g_dwOverlayFrameH = 0;
        g_OverlayFrameGeneration.store(0, std::memory_order_relaxed);
        g_OverlayAwaitingSwap.store(false, std::memory_order_relaxed);
        g_NextOverlayUpdate.QuadPart = 0;
        g_NextSwapPresent.QuadPart = 0;
    }

    if(g_bSupportsYUY2)
    {
        if(Enable)
        {
            // ******************************************************************
            // * Initialize Primary Surface
            // ******************************************************************
            {
                DDSURFACEDESC2 ddsd2;

                ZeroMemory(&ddsd2, sizeof(ddsd2));

                ddsd2.dwSize = sizeof(ddsd2);
                ddsd2.dwFlags = DDSD_CAPS;
                ddsd2.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_VIDEOMEMORY;

                HRESULT hRet = g_pDD7->CreateSurface(&ddsd2, &g_pDDSPrimary, 0);

                if(FAILED(hRet))
                    EmuCleanup("Could not create primary surface");
            }

            // ******************************************************************
            // * Initialize Overlay Surface
            // ******************************************************************
            {
                DDSURFACEDESC2 ddsd2;

                ZeroMemory(&ddsd2, sizeof(ddsd2));

                ddsd2.dwSize = sizeof(ddsd2);
                ddsd2.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
                ddsd2.ddsCaps.dwCaps = DDSCAPS_OVERLAY;
                ddsd2.dwWidth = g_dwOverlayW;
                ddsd2.dwHeight = g_dwOverlayH;
                ddsd2.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
                ddsd2.ddpfPixelFormat.dwFlags = DDPF_FOURCC;
                ddsd2.ddpfPixelFormat.dwFourCC = MAKEFOURCC('Y', 'U', 'Y', '2');

                HRESULT hRet = g_pDD7->CreateSurface(&ddsd2, &g_pDDSOverlay7, NULL);

                if(FAILED(hRet))
                    EmuCleanup("Could not create overlay surface");
            }
        }
        else
        {
            // Cleanup Primary/Overlay Surfaces
            if(g_pDDSOverlay7 != 0)
            {
                g_pDDSOverlay7->Release();
                g_pDDSOverlay7 = 0;
            }

            if(g_pDDSPrimary != 0)
            {
                g_pDDSPrimary->Release();
                g_pDDSPrimary = 0;
            }
        }
    }

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_UpdateOverlay
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_UpdateOverlay(
    X_D3DSurface* pSurface,
    CONST RECT* SrcRect,
    CONST RECT* DstRect,
    BOOL EnableColorKey,
    D3DCOLOR ColorKey)
{
    D3D_TRACE("UpdateOverlay");
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_UpdateOverlay\n"
               "(\n"
               "   pSurface            : 0x%.08X\n"
               "   SrcRect             : 0x%.08X\n"
               "   DstRect             : 0x%.08X\n"
               "   EnableColorKey      : 0x%.08X\n"
               "   ColorKey            : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pSurface, SrcRect, DstRect, EnableColorKey, ColorKey);
    }
#endif

    // ******************************************************************
    // * manually copy data over to overlay
    // ******************************************************************
    // UpdateOverlay reads the surface bytes directly, so it is a container
    // flush point: push any outstanding served lock's rows back into the
    // host surface first, or the overlay shows the seed frame forever.
    EmuCommitSurfaceContainerLocks();
    if(g_bSupportsYUY2)
    {
        D3DSURFACE_DESC SurfaceDesc;
        DDSURFACEDESC2 ddsd2;
        D3DLOCKED_RECT LockedRect;

        pSurface->EmuSurface8->GetDesc(&SurfaceDesc);

        ZeroMemory(&ddsd2, sizeof(ddsd2));

        ddsd2.dwSize = sizeof(ddsd2);

        g_pDDSOverlay7->Lock(NULL, &ddsd2, DDLOCK_SURFACEMEMORYPTR | DDLOCK_WAIT, NULL);
        pSurface->EmuSurface8->UnlockRect();

        pSurface->EmuSurface8->LockRect(&LockedRect, NULL, NULL);

        // Copy Data
        {
            char* pDest = (char*)ddsd2.lpSurface;
            char* pSour = (char*)LockedRect.pBits;

            int w = SurfaceDesc.Width;
            int h = SurfaceDesc.Height;

            // TODO: sucker the game into rendering directly to the overlay :]
            for(int y = 0; y < h; y++)
            {
                memcpy(pDest, pSour, w * 2);

                pDest += ddsd2.lPitch;
                pSour += LockedRect.Pitch;
            }
        }

        g_pDDSOverlay7->Unlock(NULL);
    }

    // ******************************************************************
    // * update overlay!
    // ******************************************************************
    if(g_bSupportsYUY2)
    {
        RECT SourRect = { 0, 0, (LONG)g_dwOverlayW, (LONG)g_dwOverlayH }, DestRect;

        int nTitleHeight = GetSystemMetrics(SM_CYCAPTION);
        int nBorderWidth = GetSystemMetrics(SM_CXSIZEFRAME);
        int nBorderHeight = GetSystemMetrics(SM_CYSIZEFRAME);

        GetWindowRect(g_hEmuWindow, &DestRect);

        DestRect.left += nBorderWidth;
        DestRect.right -= nBorderWidth;
        DestRect.top += nTitleHeight + nBorderHeight;
        DestRect.bottom -= nBorderHeight;

        g_pDDSOverlay7->UpdateOverlay(&SourRect, g_pDDSPrimary, &DestRect, DDOVER_SHOW, 0);
    }
    else
    {
        // No DirectDraw hardware overlays on modern hosts. Convert the YUY2
        // frame into the shared RGB texture and let Swap composite it over
        // the backbuffer every frame until EnableOverlay(FALSE). The old
        // fallback wrote the pixels straight into the backbuffer HERE, which
        // stayed invisible: the title clears the backbuffer at the top of
        // every frame, wiping the overlay before its Swap presented it.
        EmuYuy2TextureInfo* pInfo = EmuFindYuy2Texture((X_D3DResource*)pSurface);

        // XMV decodes 29.97/30 fps video ahead of its DirectSound master clock.
        // The Xbox overlay consumes those frames at video cadence; accepting
        // them at the 60 Hz display cadence makes the decoder run ahead and
        // then pause at each audio packet boundary. Rate-match software-overlay
        // updates while the latest frame continues to scan out at 60 Hz.
        EmuPacePresent(g_NextOverlayUpdate, 1001, 30000);
        if(cxbx::d3d8::HostBackendRenders())
        {
            // The frame converts into the shared CPU cache; the backend
            // composites it at Swap.
            g_pOverlayFrameBgra = nullptr;
            g_dwOverlayFrameW = 0;
            g_dwOverlayFrameH = 0;
            if(pInfo != NULL)
            {
                g_pOverlayFrameBgra = EmuVulkanConvertYuy2Bgra(
                    pInfo, &g_dwOverlayFrameW, &g_dwOverlayFrameH);
            }
        }
        if(g_pOverlayFrameBgra != nullptr)
        {
            const bool traceMedia = cxbx::trace::IsEnabled(cxbx::trace::Channel::Media);
            std::uint32_t frame = 0;
            if(traceMedia)
            {
                frame = g_OverlayFrameGeneration.fetch_add(1, std::memory_order_relaxed) + 1;
                cxbx::trace::RecordBinary(cxbx::trace::Event::MediaOverlayUpdate, frame);
            }

            // Hardware overlays scan out independently of the 3D backbuffer.
            // If another video frame arrived without a guest Swap, present
            // at the already paced video cadence without advancing guest draws.
            if(g_OverlayAwaitingSwap.exchange(true, std::memory_order_relaxed))
            {
                EmuComposeOverlay();
                const HRESULT result = EmuPresentHostDevice(nullptr, nullptr, nullptr, nullptr);
                if(SUCCEEDED(result) && traceMedia)
                    cxbx::trace::RecordBinary(cxbx::trace::Event::MediaPresent, frame);
            }
        }
    }

    EmuSwapFS(); // XBox FS

    return;
}
// ******************************************************************
// * func: EmuIDirect3DDevice8_GetOverlayUpdateStatus
// ******************************************************************
BOOL WINAPI XTL::EmuIDirect3DDevice8_GetOverlayUpdateStatus()
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("GetOverlayUpdateStatus");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_GetOverlayUpdateStatus();\n",
               GetCurrentThreadId());
    }
#endif

    EmuSwapFS(); // XBox FS

    // Overlay updates complete synchronously in the software path.
    return TRUE;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_BlockUntilVerticalBlank
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_BlockUntilVerticalBlank()
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("BlockUntilVerticalBlank");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_BlockUntilVerticalBlank();\n",
               GetCurrentThreadId());
    }
#endif

    if(g_XBVideo.GetVSync())
        g_pDD7->WaitForVerticalBlank(DDWAITVB_BLOCKBEGIN, 0);

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetVerticalBlankCallback
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_SetVerticalBlankCallback(PVOID pCallback)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetVerticalBlankCallback");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetVerticalBlankCallback\n"
               "(\n"
               "   pCallback           : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pCallback);
    }
#endif

    EmuSetVBlankCallback(pCallback);

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetTextureState_TexCoordIndex
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_SetTextureState_TexCoordIndex(
    DWORD Stage,
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetTextureState_TexCoordIndex");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetTextureState_TexCoordIndex\n"
               "(\n"
               "   Stage               : 0x%.08X\n"
               "   Value               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Stage, Value);
    }
#endif

    if(Value > 0x00030000)
        EmuCleanup("EmuIDirect3DDevice8_SetTextureState_TexCoordIndex: Unknown TexCoordIndex Value (0x%.08X)", Value);

    cxbx::d3d8::HostBackendRecordTextureStageState(
        Stage, D3DTSS_TEXCOORDINDEX, Value);

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetRenderState_NormalizeNormals
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_SetRenderState_NormalizeNormals(
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetRenderState_NormalizeNormals");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetRenderState_NormalizeNormals\n"
               "(\n"
               "   Value               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Value);
    }
#endif

    // Accepted and unused: the backend does not model this state.

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetRenderState_TextureFactor
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_SetRenderState_TextureFactor(
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetRenderState_TextureFactor");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetRenderState_TextureFactor\n"
               "(\n"
               "   Value               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Value);
    }
#endif

    cxbx::d3d8::HostBackendSetRasterState(D3DRS_TEXTUREFACTOR, Value);

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetRenderState_ZBias
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_SetRenderState_ZBias(
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetRenderState_ZBias");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetRenderState_ZBias\n"
               "(\n"
               "   Value               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Value);
    }
#endif

    // Accepted and unused: the backend does not model this state.

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetRenderState_EdgeAntiAlias
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_SetRenderState_EdgeAntiAlias(
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetRenderState_EdgeAntiAlias");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetRenderState_EdgeAntiAlias\n"
               "(\n"
               "   Value               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Value);
    }
#endif

    //  TODO: Analyze performance and compatibility (undefined behavior on PC with triangles or points)
    //  g_pD3DDevice8->SetRenderState(D3DRS_EDGEANTIALIAS, Value);

    //    printf("*Warning* SetRenderState_EdgeAntiAlias not implemented!\n");

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetRenderState_FillMode
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_SetRenderState_FillMode(
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetRenderState_FillMode");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetRenderState_FillMode\n"
               "(\n"
               "   Value               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Value);
    }
#endif

    // Accepted and unused: the backend does not model this state.

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetRenderState_FogColor
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_SetRenderState_FogColor(
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetRenderState_FogColor");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetRenderState_FogColor\n"
               "(\n"
               "   Value               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Value);
    }
#endif

    cxbx::d3d8::HostBackendSetFogColor(Value);

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetRenderState_Dxt1NoiseEnable
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_SetRenderState_Dxt1NoiseEnable(
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetRenderState_Dxt1NoiseEnable");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetRenderState_Dxt1NoiseEnable\n"
               "(\n"
               "   Value               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Value);
    }
#endif

    printf("*Warning* SetRenderState_Dxt1NoiseEnable not implemented!\n");

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetRenderState_Simple
// ******************************************************************
VOID __fastcall XTL::EmuIDirect3DDevice8_SetRenderState_Simple(
    DWORD Method,
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    const bool Nv2aTracked = EmuNv2aSetRenderState(Method, Value);

    // XDK 5849 D3DSIMPLERENDERSTATEENCODE entries for D3DRS_PSALPHAINPUTS0..56
    // carry individual D3DPIXELSHADERDEF words; PSTextureModes (dword 54) and
    // the unused 0x41D90 slots do not map to a pixel-shader definition dword.
    const int pixelShaderWord = cxbx::d3d::PixelShaderSimpleMethodWord(Method);
    if(pixelShaderWord >= 0)
    {
        g_EmuPixelShaderCombinerState[pixelShaderWord] = Value;
        if(g_EmuCurrentPixelShaderHandle != 0)
        {
            cxbx::d3d8::HostBackendSetPixelShader(
                g_EmuPixelShaderCombinerState.data());
        }
        EmuSwapFS(); // XBox FS
        return;
    }

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetRenderState_Simple\n"
               "(\n"
               "   Method              : 0x%.08X\n"
               "   Value               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Method, Value);
    }
#endif

    int State = -1;

    // Todo: make this faster and more elegant
    for(int v = 0; v < 174; v++)
    {
        if(EmuD3DRenderStateSimpleEncoded[v] == Method)
        {
            State = v;
            break;
        }
    }

    if(State == -1)
    {
        // The encoded D3DRS lookup binds to the 4627-era Xbox render-state
        // enumeration; newer XDKs (and the 5849 LTCG deferred ring) stream
        // methods it never listed. Only warn when the NV2A state model also
        // does not recognise the method -- tracked-but-unmapped state is
        // correct emulation, just without a host-D3D translation.
        if(!Nv2aTracked)
        {
            static volatile LONG WarningCount = 0;
            const LONG Count = InterlockedIncrement(&WarningCount);
            if(Count <= 16)
            {
                printf("*Warning* RenderState_Simple(0x%.08X, 0x%.08X) is unsupported\n", Method, Value);
            }
            else if(Count == 17)
            {
                printf("*Warning* further unsupported RenderState_Simple calls are suppressed\n");
            }
        }
    }
    else
    {
        switch(State)
        {
            case D3DRS_COLORWRITEENABLE:
            {
                DWORD OrigValue = Value;

                Value = 0;

                if(OrigValue & (1L << 16))
                    Value |= D3DCOLORWRITEENABLE_RED;
                if(OrigValue & (1L << 8))
                    Value |= D3DCOLORWRITEENABLE_GREEN;
                if(OrigValue & (1L << 0))
                    Value |= D3DCOLORWRITEENABLE_BLUE;
                if(OrigValue & (1L << 24))
                    Value |= D3DCOLORWRITEENABLE_ALPHA;
            }
            break;

            case D3DRS_SHADEMODE:
                Value = Value & 0x03;
                break;

            case D3DRS_BLENDOP:
                Value = EmuXB2PC_D3DBLENDOP(Value);
                break;

            case D3DRS_SRCBLEND:
            case D3DRS_DESTBLEND:
                Value = EmuXB2PC_D3DBLEND(Value);
                break;

            case D3DRS_STENCILFAIL:
            case D3DRS_STENCILZFAIL:
            case D3DRS_STENCILPASS:
                Value = cxbx::d3d8::HostStencilOp(Value);
                break;

            case D3DRS_STENCILFUNC:
            case D3DRS_ZFUNC:
            case D3DRS_ALPHAFUNC:
                Value = EmuXB2PC_D3DCMPFUNC(Value);
                break;
        };

        // State reads are mirror-served from the recording below.

        cxbx::d3d8::HostBackendSetRasterState(State, Value);

        // Depth-test state rides the render-state stream into the render
        // path (Value here is already translated to the host enumeration).
        if(State == D3DRS_ZENABLE)
        {
            cxbx::d3d8::HostBackendSetDepthState(0, Value);
        }
        else if(State == D3DRS_ZWRITEENABLE)
        {
            cxbx::d3d8::HostBackendSetDepthState(1, Value);
        }
        else if(State == D3DRS_ZFUNC)
        {
            cxbx::d3d8::HostBackendSetDepthState(2, Value);
        }
    }

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetRenderState_VertexBlend
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_SetRenderState_VertexBlend(
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetRenderState_VertexBlend");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetRenderState_VertexBlend\n"
               "(\n"
               "   Value               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Value);
    }
#endif

    // The backend does not model fixed-function vertex blending; only
    // the flag range is still checked (Xbox encodes 0, 1, 3, 5 weights).
    if(Value > 1 && Value != 3 && Value != 5)
    {
        EmuCleanup("Unsupported D3DVERTEXBLENDFLAGS (%d)", Value);
    }

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetRenderState_CullMode
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_SetRenderState_CullMode(
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetRenderState_CullMode");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetRenderState_CullMode\n"
               "(\n"
               "   Value               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Value);
    }
#endif

    // Deferred-state restore paths can pass the internal "not initialized"
    // marker before the title has selected a cull mode. Leave the current
    // state alone instead of reading the marker as an Xbox enumeration.
    if(Value == X_D3DRS_UNK)
    {
        EmuSwapFS(); // XBox FS
        return;
    }

    // ******************************************************************
    // * Convert from Xbox D3D to PC D3D enumeration
    // ******************************************************************
    // The title reads this value inline to suppress redundant changes.
    // Preserve the Xbox enumeration before translating it for the renderer.
    const DWORD guestMode = Value;
    switch(Value)
    {
        case 0:
            Value = D3DCULL_NONE;
            break;
        case 0x900:
            Value = D3DCULL_CW;
            break;
        case 0x901:
            Value = D3DCULL_CCW;
            break;
        default:
            EmuCleanup("EmuIDirect3DDevice8_SetRenderState_CullMode: Unknown Cullmode (%d)", Value);
    }

    if(EmuD3DGuestCullMode)
        *EmuD3DGuestCullMode = guestMode;
    cxbx::d3d8::HostBackendSetRasterState(D3DRS_CULLMODE, Value);

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetRenderState_ZEnable
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_SetRenderState_ZEnable(
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetRenderState_ZEnable");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetRenderState_ZEnable\n"
               "(\n"
               "   Value               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Value);
    }
#endif

    cxbx::d3d8::HostBackendSetDepthState(0, Value);

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetRenderState_StencilEnable
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_SetRenderState_StencilEnable(
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetRenderState_StencilEnable");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetRenderState_StencilEnable\n"
               "(\n"
               "   Value               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Value);
    }
#endif

    cxbx::d3d8::HostBackendSetRasterState(D3DRS_STENCILENABLE, Value);

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetRenderState_StencilFail
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_SetRenderState_StencilFail(
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetRenderState_StencilFail");

#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetRenderState_StencilFail\n"
               "(\n"
               "   Value               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Value);
    }
#endif

    cxbx::d3d8::HostBackendSetRasterState(D3DRS_STENCILFAIL, cxbx::d3d8::HostStencilOp(Value));

    EmuSwapFS(); // XBox FS
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetRenderState_MultiSampleAntiAlias
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_SetRenderState_MultiSampleAntiAlias(
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetRenderState_MultiSampleAntiAlias");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetRenderState_MultiSampleAntiAlias\n"
               "(\n"
               "   Value               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Value);
    }
#endif

    // Accepted and unused: the backend does not model this state.

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetRenderState_ShadowFunc
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_SetRenderState_ShadowFunc(
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetRenderState_ShadowFunc");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetRenderState_ShadowFunc\n"
               "(\n"
               "   Value               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Value);
    }
#endif

    // Xbox shadow-buffer compare function (NV2A hardware shadow mapping).
    // The native backend mirrors it: shadow-map stage binds compare the
    // depth texel with the texcoord r under this function. Xbox's D3DCMP_*
    // enumeration is 0x200..0x207; the backend takes the 1..8 form.
    cxbx::d3d8::HostBackendSetShadowFunc(
        Value >= 0x200 && Value <= 0x207 ? Value - 0x1FF : Value);

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetRenderState_YuvEnable
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_SetRenderState_YuvEnable(
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetRenderState_YuvEnable");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetRenderState_YuvEnable\n"
               "(\n"
               "   Value               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Value);
    }
#endif

    // D3DRS_YUVENABLE tells the NV2A to sample bound textures as YUY2 and
    // convert YUV->RGB in the texture unit (titles composite XMV video this
    // way). The host has no such texture-unit conversion, so we do the YUV->RGB
    // in software when the surface is bound: a YUY2 texture reaches SetTexture
    // either as a fake high-bit handle (converted via EmuConvertYuy2Texture) or,
    // on hardware that lacks YUY2 sampling, is handled there too. Here we just
    // latch the state (and stop spamming a per-frame warning).
    BOOL bEnable = Value != 0;
    static BOOL bLoggedYuvEnable = FALSE;
    if(bEnable && !bLoggedYuvEnable)
    {
        printf("EmuD3D8: YuvEnable ON (YUY2 textures convert to RGB on bind)\n");
        bLoggedYuvEnable = TRUE;
    }

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetRenderState_CullControl
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_SetRenderState_CullControl(DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetRenderState_CullControl");

    // The five 4627 entry points routed here select NV2A occlusion/stencil
    // packet-culling and ROP-Z read optimizations. They do not change the
    // rasterized result, and host Direct3D 8 exposes no matching controls.
    (void)Value;

    EmuSwapFS(); // Xbox FS
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetRenderState_FrontFace
// ******************************************************************
// Xbox extension render states have no PC D3DRS equivalent. We accept and
// discard the value (the NV2A-specific front-face winding is handled via
// CullMode on the host); patching the call prevents the guest from touching
// raw device fields.
VOID WINAPI XTL::EmuIDirect3DDevice8_SetRenderState_FrontFace(
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetRenderState_FrontFace");

#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetRenderState_FrontFace\n"
               "(\n"
               "   Value               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Value);
    }
#endif

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetRenderState_LineWidth
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_SetRenderState_LineWidth(
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetRenderState_LineWidth");

#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetRenderState_LineWidth\n"
               "(\n"
               "   Value               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Value);
    }
#endif

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetRenderState_LogicOp
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_SetRenderState_LogicOp(
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetRenderState_LogicOp");

#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetRenderState_LogicOp\n"
               "(\n"
               "   Value               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Value);
    }
#endif

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetRenderState_BackFillMode
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_SetRenderState_BackFillMode(
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetRenderState_BackFillMode");

#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetRenderState_BackFillMode\n"
               "(\n"
               "   Value               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Value);
    }
#endif

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetRenderState_TwoSidedLighting
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_SetRenderState_TwoSidedLighting(
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetRenderState_TwoSidedLighting");

#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetRenderState_TwoSidedLighting\n"
               "(\n"
               "   Value               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Value);
    }
#endif

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// The HLE device uses single-sample targets. The native helper would read
// hardware surfaces from the scratch device and rescale the viewport.
VOID __fastcall XTL::EmuD3DCommonSetMultiSampleModeAndScale(void*, const D3DVIEWPORT8*)
{
    EmuSwapFS();
    D3D_TRACE("CommonSetMultiSampleModeAndScale");
    EmuSwapFS();
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetRenderState_MultiSampleMode
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_SetRenderState_MultiSampleMode(
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetRenderState_MultiSampleMode");

#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetRenderState_MultiSampleMode\n"
               "(\n"
               "   Value               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Value);
    }
#endif

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetRenderState_MultiSampleRenderTargetMode
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_SetRenderState_MultiSampleRenderTargetMode(
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetRenderState_MultiSampleRenderTargetMode");

#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetRenderState_MultiSampleRenderTargetMode\n"
               "(\n"
               "   Value               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Value);
    }
#endif

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetRenderState_MultiSampleMask
// ******************************************************************
// Unlike the other Xbox multisample states, MultiSampleMask has a direct PC
// D3DRS equivalent.
VOID WINAPI XTL::EmuIDirect3DDevice8_SetRenderState_MultiSampleMask(
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetRenderState_MultiSampleMask");

#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetRenderState_MultiSampleMask\n"
               "(\n"
               "   Value               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Value);
    }
#endif

    // Accepted and unused: the backend does not model this state.

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetRenderState_SampleAlpha
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_SetRenderState_SampleAlpha(
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetRenderState_SampleAlpha");

#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetRenderState_SampleAlpha\n"
               "(\n"
               "   Value               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Value);
    }
#endif

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetRenderState_PSTextureModes
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_SetRenderState_PSTextureModes(
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetRenderState_PSTextureModes");

#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetRenderState_PSTextureModes\n"
               "(\n"
               "   Value               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Value);
    }
#endif

    // PSTextureModes is dword 54 of X_D3DPIXELSHADERDEF and is streamed by
    // its own render-state entry point rather than SetRenderState_Simple.
    g_EmuPixelShaderCombinerState[54] = Value;
    if(g_EmuCurrentPixelShaderHandle != 0)
    {
        cxbx::d3d8::HostBackendSetPixelShader(
            g_EmuPixelShaderCombinerState.data());
    }

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetRenderStateNotInline
// ******************************************************************
// The generic D3DDevice::SetRenderState(State, Value) dispatcher: the Xbox
// implementation is a switch that calls the dedicated SetRenderState_<Name>
// helper for each state ordinal. In the HLE model every dedicated helper is
// patched individually, so patching only the dispatcher would leave those
// direct-call sites unpatched. We patch the dispatcher to a no-op so that if
// a title calls it directly (rather than the dedicated helper) it does not
// touch raw NV2A deferred-state globals; the per-state helpers carry the
// real behaviour.
VOID WINAPI XTL::EmuIDirect3DDevice8_SetRenderStateNotInline(
    DWORD State,
    DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetRenderStateNotInline");

#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetRenderStateNotInline\n"
               "(\n"
               "   State               : 0x%.08X\n"
               "   Value               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), State, Value);
    }
#endif

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetTransform
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_SetTransform(
    D3DTRANSFORMSTATETYPE State,
    CONST D3DMATRIX* pMatrix)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetTransform");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetTransform\n"
               "(\n"
               "   State               : 0x%.08X\n"
               "   pMatrix             : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), State, pMatrix);
    }
#endif

    State = EmuXB2PC_D3DTS(State);

    // Record the transform into the backend mirror (PC transform indices;
    // the fixed-function draw path reads it back).
    if(pMatrix != NULL && State < 300)
    {
        cxbx::d3d8::HostBackendRecordTransform(
            State, reinterpret_cast<const float*>(pMatrix));
    }

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetGammaRamp
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_SetGammaRamp(
    DWORD Flags,
    CONST D3DGAMMARAMP* pRamp)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetGammaRamp");

#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetGammaRamp\n"
               "(\n"
               "   Flags               : 0x%.08X\n"
               "   pRamp               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Flags, pRamp);
    }
#endif

    // The Xbox implementation writes the console video DAC. Applying the
    // ramp to the display would alter the entire desktop, so it is accepted
    // as emulated display state until per-window gamma is available.
    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_GetTransform
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_GetTransform(
    D3DTRANSFORMSTATETYPE State,
    D3DMATRIX* pMatrix)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("GetTransform");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_GetTransform\n"
               "(\n"
               "   State               : 0x%.08X\n"
               "   pMatrix             : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), State, pMatrix);
    }
#endif

    State = EmuXB2PC_D3DTS(State);

    if(pMatrix == NULL ||
       !cxbx::d3d8::HostBackendGetTransform(State,
                                            reinterpret_cast<float*>(pMatrix)))
    {
        g_pD3DDevice8->GetTransform(State, pMatrix);
    }

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
static HRESULT EmuVshLockVertexBuffer(XTL::X_D3DVertexBuffer* resource,
                                      BYTE** data, UINT* byteSize);

// The title-owned backing store of a registered vertex buffer under the
// Vulkan render path, or null when there is none to hand out. A registered
// buffer is unified memory: the XDK's Lock returns Data-relative memory and
// the draws read the same bytes, so a lock hands out the registered block,
// never the container copy.
static BYTE* EmuRegisteredVertexBufferLockData(XTL::X_D3DVertexBuffer* vertexBuffer)
{
    if(!cxbx::d3d8::HostBackendRenders())
    {
        return nullptr;
    }
    const EmuRegisteredVertexBuffer* registration =
        EmuFindRegisteredVertexBuffer(vertexBuffer);
    if(registration == nullptr || registration->guestData == nullptr ||
       !EmuD3DIsReadableRange(registration->guestData,
                              registration->byteSize))
    {
        return nullptr;
    }
    return const_cast<BYTE*>(registration->guestData);
}

// * func: EmuIDirect3DVertexBuffer8_Lock
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DVertexBuffer8_Lock(
    X_D3DVertexBuffer* ppVertexBuffer,
    UINT OffsetToLock,
    UINT SizeToLock,
    BYTE** ppbData,
    DWORD Flags)
{
    D3D_TRACE("VertexBuffer_Lock");
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DVertexBuffer8_Lock\n"
               "(\n"
               "   ppVertexBuffer      : 0x%.08X\n"
               "   OffsetToLock        : 0x%.08X\n"
               "   SizeToLock          : 0x%.08X\n"
               "   ppbData             : 0x%.08X\n"
               "   Flags               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), ppVertexBuffer, OffsetToLock, SizeToLock, ppbData, Flags);
    }
#endif

    EmuVerifyResourceIsRegistered(ppVertexBuffer);
    IDirect3DVertexBuffer8* pVertexBuffer8 = ppVertexBuffer->EmuVertexBuffer8;
    if(!pVertexBuffer8)
    {
        *ppbData = nullptr;
        EmuSwapFS();
        return;
    }

    // A registered buffer locks its own backing store (the memory Data
    // names and the draws read).
    {
        BYTE* registeredBits = EmuRegisteredVertexBufferLockData(ppVertexBuffer);
        if(registeredBits != nullptr)
        {
            *ppbData = registeredBits + OffsetToLock;
            EmuSwapFS(); // XBox FS
            return;
        }
    }

    // Slice B: under the Vulkan backend the title locks the container in
    // place; the CPU-fallback reads read the same memory. The offset
    // semantics are preserved by returning base + OffsetToLock, and the
    // locked range must stay inside the container (a missing or oversized
    // range falls back to the host lock).
    if(cxbx::d3d8::HostBackendRenders())
    {
        BYTE* containerBits = nullptr;
        if(EmuServeNativeBufferLock(pVertexBuffer8, OffsetToLock, SizeToLock,
                                    &containerBits))
        {
            *ppbData = containerBits;
            EmuDiscardRegisteredVertexBuffer(ppVertexBuffer);
            EmuSwapFS(); // XBox FS
            return;
        }
        if(pVertexBuffer8 != nullptr)
        {
            __try
            {
                XTL::D3DVERTEXBUFFER_DESC description = {
                    XTL::D3DFMT_UNKNOWN, XTL::D3DRTYPE_VERTEXBUFFER, 0,
                    XTL::D3DPOOL_DEFAULT, 0, 0
                };
                if(SUCCEEDED(pVertexBuffer8->GetDesc(&description)))
                {
                    BYTE* birth = nullptr;
                    if(SUCCEEDED(pVertexBuffer8->Lock(0, 0, &birth,
                                                      D3DLOCK_READONLY)))
                    {
                        EmuNativeBufferAdopt(pVertexBuffer8, birth,
                                             description.Size);
                        pVertexBuffer8->Unlock();
                    }
                }
            }
            __except(EXCEPTION_EXECUTE_HANDLER)
            {
            }
            if(EmuServeNativeBufferLock(pVertexBuffer8, OffsetToLock,
                                        SizeToLock, &containerBits))
            {
                *ppbData = containerBits;
                EmuDiscardRegisteredVertexBuffer(ppVertexBuffer);
                EmuSwapFS(); // XBox FS
                return;
            }
        }
    }

    HRESULT hRet = pVertexBuffer8->Lock(OffsetToLock, SizeToLock, ppbData, Flags);
    if(SUCCEEDED(hRet))
    {
        // A title that locks a registered buffer is now updating the host D3D
        // copy. Stop preferring its original UMA registration span for CPU
        // vertex-shader draws so those writes remain visible.
        EmuDiscardRegisteredVertexBuffer(ppVertexBuffer);
    }

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DVertexBuffer8_Lock2
// ******************************************************************
BYTE* WINAPI XTL::EmuIDirect3DVertexBuffer8_Lock2(
    X_D3DVertexBuffer* ppVertexBuffer,
    DWORD Flags)
{
    D3D_TRACE("VertexBuffer_Lock2");
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DVertexBuffer8_Lock2\n"
               "(\n"
               "   ppVertexBuffer      : 0x%.08X\n"
               "   Flags               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), ppVertexBuffer, Flags);
    }
#endif

    // A guest-built header can be locked before its first SetStreamSource.
    EmuVerifyResourceIsRegistered(ppVertexBuffer);
    IDirect3DVertexBuffer8* pVertexBuffer8 = ppVertexBuffer->EmuVertexBuffer8;
    if(!pVertexBuffer8)
    {
        EmuSwapFS();
        return nullptr;
    }

    // Slice B: container write-in-place under the Vulkan backend (the Lock
    // wrapper above carries the birth logic). A registered buffer locks its
    // own backing store instead.
    {
        BYTE* registeredBits = EmuRegisteredVertexBufferLockData(ppVertexBuffer);
        if(registeredBits != nullptr)
        {
            EmuSwapFS(); // XBox FS
            return registeredBits;
        }
    }
    if(cxbx::d3d8::HostBackendRenders())
    {
        BYTE* lockBits = nullptr;
        UINT lockSize = 0;
        if(EmuVshLockVertexBuffer(ppVertexBuffer, &lockBits, &lockSize) ==
               D3D_OK &&
           lockBits != nullptr)
        {
            EmuDiscardRegisteredVertexBuffer(ppVertexBuffer);
            EmuSwapFS(); // XBox FS
            return lockBits;
        }
    }

    BYTE* pbData = NULL;

    HRESULT hRet = pVertexBuffer8->Lock(0, 0, &pbData, Flags);
    if(SUCCEEDED(hRet))
    {
        EmuDiscardRegisteredVertexBuffer(ppVertexBuffer);
    }

    EmuSwapFS(); // XBox FS

    return pbData;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetStreamSource
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_SetStreamSource(
    UINT StreamNumber,
    X_D3DVertexBuffer* pStreamData,
    UINT Stride)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetStreamSource");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetStreamSource\n"
               "(\n"
               "   StreamNumber        : 0x%.08X\n"
               "   pStreamData         : 0x%.08X\n"
               "   Stride              : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), StreamNumber, pStreamData, Stride);
    }
#endif

    IDirect3DVertexBuffer8* pVertexBuffer8 = NULL;

    if(pStreamData != NULL)
    {
        EmuVerifyResourceIsRegistered(pStreamData);

        pVertexBuffer8 = pStreamData->EmuVertexBuffer8;
        pVertexBuffer8->Unlock();
    }
    XTL::VshCpuDeviceState::SetStream(StreamNumber, { pStreamData, Stride });

    EmuSwapFS(); // XBox FS

    return D3D_OK;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetVertexShader
// ******************************************************************
// Texture binds follow the active shader's output-texcoord compaction: the
// game binds to the stage its (uncompacted) shader writes. Whenever the
// active shader's compaction changes, re-issue the host binds from the
// guest shadow state.
namespace
{
struct
{
    std::uint32_t count = 0;
    std::uint8_t from[4] = {};
    std::uint8_t to[4] = {};
} g_EmuActiveTexcoordRemap;
} // namespace

static void EmuApplyActiveTexcoordRemap(
    const XTL::VshShaderRegistry::CpuFallbackMetadata* metadata)
{
    const bool remapped = metadata != nullptr && metadata->texcoordRemapCount > 0;
    if(remapped)
    {
        g_EmuActiveTexcoordRemap.count = metadata->texcoordRemapCount;
        for(std::uint32_t entry = 0; entry < metadata->texcoordRemapCount; ++entry)
        {
            g_EmuActiveTexcoordRemap.from[entry] = metadata->texcoordRemapFrom[entry];
            g_EmuActiveTexcoordRemap.to[entry] = metadata->texcoordRemapTo[entry];
        }
    }
    else
    {
        g_EmuActiveTexcoordRemap.count = 0;
    }

    static bool s_HasPrevious = false;
    static std::uint32_t s_LastCount = 0;
    static std::uint8_t s_LastFrom[4] = {};
    static std::uint8_t s_LastTo[4] = {};
    bool changed = !s_HasPrevious || s_LastCount != g_EmuActiveTexcoordRemap.count;
    if(!changed)
    {
        for(std::uint32_t entry = 0; entry < g_EmuActiveTexcoordRemap.count; ++entry)
        {
            changed = changed ||
                      s_LastFrom[entry] != g_EmuActiveTexcoordRemap.from[entry] ||
                      s_LastTo[entry] != g_EmuActiveTexcoordRemap.to[entry];
        }
    }
    if(!changed) return;
    s_HasPrevious = true;
    s_LastCount = g_EmuActiveTexcoordRemap.count;
    for(std::uint32_t entry = 0; entry < g_EmuActiveTexcoordRemap.count; ++entry)
    {
        s_LastFrom[entry] = g_EmuActiveTexcoordRemap.from[entry];
        s_LastTo[entry] = g_EmuActiveTexcoordRemap.to[entry];
    }

    for(DWORD stage = 0; stage < EmuXboxTextureStageCount; ++stage)
    {
        XTL::IDirect3DBaseTexture8* bound = g_EmuBoundHostTextures[stage];
        if(bound == NULL) continue;
        DWORD hostStage = stage;
        for(std::uint32_t entry = 0; entry < g_EmuActiveTexcoordRemap.count; ++entry)
        {
            if(stage == g_EmuActiveTexcoordRemap.from[entry])
            {
                hostStage = g_EmuActiveTexcoordRemap.to[entry];
                break;
            }
        }
        g_pD3DDevice8->SetTexture(hostStage, bound);
    }
}

VOID WINAPI XTL::EmuIDirect3DDevice8_SetVertexShader(
    DWORD Handle)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetVertexShader");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetVertexShader\n"
               "(\n"
               "   Handle              : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Handle);
    }
#endif

    // A handle from EmuIDirect3DDevice8_CreateVertexShader is a pointer to our
    // X_D3DVertexShader wrapper (heap, >= 0x10000); raw FVF handles (small
    // bit patterns) pass through.
    XTL::VshShaderRegistry::CpuFallbackMetadata* metadata =
        Handle >= 0x00010000
            ? XTL::VshShaderRegistry::Find(reinterpret_cast<X_D3DVertexShader*>(Handle))
            : nullptr;
    const bool fixed = metadata && !metadata->instructionCount &&
        cxbx::d3d::FixedFunctionDeclaration(
            { metadata->declaration.data(), metadata->declarationTokenCount }, g_EmuFixedLayout);
    if(!fixed)
        g_EmuFixedLayout = {};
    g_EmuCurrentVertexShaderIsCustom = metadata && !fixed;
    g_EmuCurrentFvf = fixed ? D3DFVF_XYZ : (metadata ? 0 : Handle);
    XTL::VshShaderRegistry::SetCurrent(
        metadata != nullptr && metadata->enabled ? metadata : nullptr, "SetVertexShader");
    EmuApplyActiveTexcoordRemap(metadata);

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_LoadVertexShader
// ******************************************************************
// Xbox extension: loads an already-created vertex shader into NV2A vertex
// instruction memory at the given slot Address. Draws use the handle's CPU
// metadata, while RunVertexStateShader starts execution at a loaded slot.
template<typename Word>
static void EmuLoadShaderInstructions(const Word* function, DWORD address)
{
    if(!function || address >= EmuShaderSlots)
        return;
    const DWORD version = function[0] & 0xFFFFu;
    const DWORD count = function[0] >> 16;
    if((version != 0x2078 && version != EmuStateShaderVersion) || count > EmuShaderSlots - address)
        return;
    std::fill_n(&g_ShaderVersions[address], count, version);
    std::copy_n(function + 1, count * 4, &g_ShaderInstructions[address * 4]);
}

VOID WINAPI XTL::EmuIDirect3DDevice8_LoadVertexShaderProgram(const DWORD* function, DWORD address)
{
    EmuSwapFS();
    D3D_TRACE("LoadVertexShaderProgram");
    EmuLoadShaderInstructions(function, address);
    EmuSwapFS();
}

VOID WINAPI XTL::EmuIDirect3DDevice8_LoadVertexShader(
    DWORD Handle,
    DWORD Address)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("LoadVertexShader");

#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_LoadVertexShader\n"
               "(\n"
               "   Handle              : 0x%.08X\n"
               "   Address             : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Handle, Address);
    }
#endif

    const auto* shader = XTL::VshShaderRegistry::Find(reinterpret_cast<X_D3DVertexShader*>(Handle));
    if(EmuD3DDrawTraceEnabled() && shader)
        printf("VSH| load slot=%lu count=%zu version=%04X\n", Address, shader->instructionCount,
               shader->function[0] & 0xFFFFu);
    if(shader)
    {
        EmuLoadShaderInstructions(shader->function.data(), Address);
    }
    EmuSwapFS(); // XBox FS
}

VOID WINAPI XTL::EmuIDirect3DDevice8_RunVertexStateShader(DWORD Address, const float* pData)
{
    EmuSwapFS();
    D3D_TRACE("RunVertexStateShader");
    EmuFlushInlineConstants();

    if(EmuD3DDrawTraceEnabled())
        printf("VSH| state slot=%lu loaded=%d\n", Address, Address < EmuShaderSlots && g_ShaderVersions[Address] == EmuStateShaderVersion);
    for(std::size_t slot = Address; slot < EmuShaderSlots && g_ShaderVersions[slot] == EmuStateShaderVersion; ++slot)
    {
        if(!(g_ShaderInstructions[slot * 4 + 3] & 1u))
            continue;

        const auto program = std::span(g_ShaderInstructions).subspan(Address * 4, (slot + 1 - Address) * 4);
        const auto previous = VshCpuDeviceState::Constants();
        std::array<float, 192 * 4> constants{};
        std::copy(previous.begin(), previous.end(), constants.begin());
        std::array<float, 4> input{};
        if(pData)
            std::copy_n(pData, 4, input.begin());
        if(VshDiagnostics::ExecuteVertexStateShader(program, constants, input))
        {
            for(std::size_t i = 0; i < constants.size(); i += 4)
            {
                // Signed zero is observable through reciprocal instructions.
                if(std::ranges::equal(std::as_bytes(std::span(constants).subspan(i, 4)),
                                      std::as_bytes(previous.subspan(i, 4))))
                    continue;
                if(EmuD3DDrawTraceEnabled())
                    printf("VSH| state write c%zu=%g,%g,%g,%g\n", i / 4, constants[i],
                           constants[i + 1], constants[i + 2], constants[i + 3]);
                VshCpuDeviceState::SetConstant(i / 4, std::span<const float, 4>{ &constants[i], 4 });
                EmuNv2aSetTransformConstant(static_cast<ULONG>(i / 4), &constants[i]);
            }
        }
        break;
    }
    EmuSwapFS();
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SelectVertexShader
// ******************************************************************
// Xbox extension: selects the vertex shader resident at slot Address and binds
// Handle as the active declaration. The upload and declaration are independent.
VOID WINAPI XTL::EmuIDirect3DDevice8_SelectVertexShader(
    DWORD Handle,
    DWORD Address)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SelectVertexShader");

#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SelectVertexShader\n"
               "(\n"
               "   Handle              : 0x%.08X\n"
               "   Address             : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Handle, Address);
    }
#endif

    // A handle from EmuIDirect3DDevice8_CreateVertexShader is a pointer to our
    // X_D3DVertexShader wrapper (heap, >= 0x10000); raw FVF handles (small
    // bit patterns) pass through.
    XTL::VshShaderRegistry::CpuFallbackMetadata* metadata =
        Handle >= 0x00010000
            ? XTL::VshShaderRegistry::Find(reinterpret_cast<X_D3DVertexShader*>(Handle))
            : nullptr;
    static thread_local XTL::VshShaderRegistry::CpuFallbackMetadata vafMetadata{};
    if(metadata == nullptr && Handle >= 0x00010000 && (Handle & 1u) != 0)
    {
        const auto* records = reinterpret_cast<const uint08*>(Handle - 1) + 0x14;
        if(!IsBadReadPtr(records, 16 * 16))
        {
            vafMetadata = {};
            uint32 currentStream = UINT32_MAX;
            uint32 expectedOffset[16] = {};
            std::size_t tokenCount = 0;
            for(std::size_t index = 0; index < 16; ++index)
            {
                uint32 streamIndex = 0;
                uint32 offset = 0;
                uint32 format = 0;
                memcpy(&streamIndex, records + index * 16, sizeof(streamIndex));
                memcpy(&offset, records + index * 16 + 4, sizeof(offset));
                memcpy(&format, records + index * 16 + 8, sizeof(format));
                const bool knownFormat =
                    format == 0x11 || format == 0x12 || format == 0x14 || format == 0x15 ||
                    format == 0x16 || format == 0x21 || format == 0x22 || format == 0x24 ||
                    format == 0x25 || format == 0x31 || format == 0x32 || format == 0x34 ||
                    format == 0x35 || format == 0x40 || format == 0x41 || format == 0x42 ||
                    format == 0x44 || format == 0x45 || format == 0x72;
                if(format == 0 || format == 0x02 || !knownFormat || streamIndex >= 16)
                {
                    continue;
                }

                if(streamIndex != currentStream)
                {
                    vafMetadata.declaration[tokenCount++] = 0x20000000u | streamIndex;
                    currentStream = streamIndex;
                }
                if(offset > expectedOffset[streamIndex])
                {
                    const uint32 gap = offset - expectedOffset[streamIndex];
                    vafMetadata.declaration[tokenCount++] =
                        (gap % 4 == 0 ? 0x50000000u : 0x58000000u) | ((gap / (gap % 4 == 0 ? 4 : 1)) << 16);
                }
                vafMetadata.declaration[tokenCount++] =
                    0x40000000u | ((format & 0xFFu) << 16) | static_cast<uint32>(index);

                constexpr uint08 sizeClass[8] = { 1, 2, 4, 0, 1, 2, 4, 0 };
                constexpr uint08 sizeScale[8] = { 0, 1, 2, 3, 4, 0, 0, 3 };
                expectedOffset[streamIndex] = offset + sizeClass[format & 7u] * sizeScale[(format >> 4) & 7u];
            }
            if(tokenCount != 0)
            {
                vafMetadata.declaration[tokenCount++] = 0xFFFFFFFFu;
                vafMetadata.declarationTokenCount = tokenCount;
                vafMetadata.enabled = true;
                metadata = &vafMetadata;
            }
        }
    }
    g_EmuCurrentVertexShaderIsCustom = metadata != nullptr;
    g_EmuCurrentFvf = metadata != nullptr ? 0 : Handle;
    if(metadata && metadata->declarationTokenCount)
    {
        for(std::size_t slot = Address; slot < EmuShaderSlots && g_ShaderVersions[slot] == 0x2078; ++slot)
        {
            if(!(g_ShaderInstructions[slot * 4 + 3] & 1u))
                continue;
            const auto count = slot + 1 - Address;
            // Repeated uploads to the same address can alternate between
            // programs. Keep diagnostics and classification per program.
            static std::array<VshShaderRegistry::CpuFallbackMetadata, 64> cache{};
            static std::size_t next = 0;
            const auto* words = &g_ShaderInstructions[Address * 4];
            const auto found = std::ranges::find_if(cache, [&](const auto& entry) {
                return entry.instructionCount == count &&
                       std::equal(words, words + count * 4, entry.function.begin() + 1) &&
                       entry.declarationTokenCount == metadata->declarationTokenCount &&
                       std::equal(metadata->declaration.begin(),
                                  metadata->declaration.begin() + metadata->declarationTokenCount,
                                  entry.declaration.begin());
            });
            if(found != cache.end())
            {
                metadata = &*found;
                break;
            }
            auto& selected = cache[next++ % cache.size()];
            selected = {};
            selected.instructionCount = count;
            selected.function[0] = static_cast<std::uint32_t>(count << 16) | 0x2078;
            std::copy_n(words, count * 4, selected.function.begin() + 1);
            const auto program = std::span(selected.function).first(1 + count * 4);
            selected.hash = VshDiagnostics::HashXboxFunction(program);
            selected.screenPosition = VshDiagnostics::WritesScreenPosition(program);
            selected.declarationTokenCount = metadata->declarationTokenCount;
            std::copy_n(metadata->declaration.begin(), selected.declarationTokenCount, selected.declaration.begin());
            selected.enabled = true;
            metadata = &selected;
            break;
        }
    }
    g_EmuFixedLayout = {};
    XTL::VshShaderRegistry::SetCurrent(
        metadata != nullptr && metadata->enabled ? metadata : nullptr, "SelectVertexShader");
    EmuApplyActiveTexcoordRemap(metadata);

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_DeleteVertexShader
// ******************************************************************
// Frees a vertex shader created by CreateVertexShader. The Handle is our
// X_D3DVertexShader wrapper; release the host shader it wraps, then free the
// wrapper. Raw FVF handles have nothing to free.
VOID WINAPI XTL::EmuIDirect3DDevice8_DeleteVertexShader(
    DWORD Handle)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("DeleteVertexShader");

#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_DeleteVertexShader\n"
               "(\n"
               "   Handle              : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Handle);
    }
#endif

    if(Handle >= 0x00010000 &&
       XTL::VshShaderRegistry::Unregister((X_D3DVertexShader*)Handle))
    {
        X_D3DVertexShader* pShader = (X_D3DVertexShader*)Handle;
        if(pShader->Handle != 0)
        {
            g_pD3DDevice8->DeleteVertexShader(pShader->Handle);
        }
        delete pShader;
    }
    else if(Handle >= 0x00010000)
    {
        // Not (or no longer) a live wrapper: stale/double delete from the
        // title, or a handle we never created. Deleting it would corrupt the
        // host heap.
        printf("EmuD3D8 (0x%X): DeleteVertexShader skipped a non-live handle 0x%.08X.\n",
               GetCurrentThreadId(), Handle);
    }

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_GetVertexShaderSize
// ******************************************************************
// Titles use this count to allocate consecutive instruction slots for LoadVertexShader.
VOID WINAPI XTL::EmuIDirect3DDevice8_GetVertexShaderSize(
    DWORD Handle,
    UINT* pSize)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("GetVertexShaderSize");

#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_GetVertexShaderSize\n"
               "(\n"
               "   Handle              : 0x%.08X\n"
               "   pSize               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Handle, pSize);
    }
#endif

    if(pSize != NULL)
    {
        XTL::VshShaderRegistry::CpuFallbackMetadata* metadata =
            Handle >= 0x00010000
                ? XTL::VshShaderRegistry::Find(reinterpret_cast<X_D3DVertexShader*>(Handle))
                : nullptr;
        *pSize = metadata != nullptr
                     ? static_cast<UINT>(metadata->instructionCount)
                     : 0;
    }

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuUpdateDeferredStates
// ******************************************************************
static void EmuUpdateDeferredStates()
{
    EmuFlushInlineConstants();
    EmuDrawTimer timer(g_FrameProfile.costs.deferred);
    using namespace XTL;

    // Certain D3DRS values need to be checked on each Draw[Indexed]Vertices
    if(EmuD3DDeferredRenderState != 0)
    {
        // The native backend consumes the deferred pixel-fog block (Xbox
        // render states 92..96: FOGENABLE, FOGTABLEMODE, FOGSTART, FOGEND,
        // FOGDENSITY) directly; words the title never wrote keep the
        // D3D defaults. The Xbox D3DFOGMODE enum orders NONE=0, EXP=1,
        // EXP2=2, LINEAR=3 and is forwarded raw.
        if(cxbx::d3d8::HostBackendRenders())
        {
            static const DWORD kFogDefaults[5] = {
                0,          // FOGENABLE = FALSE
                0,          // FOGTABLEMODE = D3DFOG_NONE
                0x00000000, // FOGSTART = 0.0f
                0x3F800000, // FOGEND = 1.0f
                0x3F800000, // FOGDENSITY = 1.0f
            };
            DWORD fogWords[5];
            for(unsigned int fogWord = 0; fogWord < 5; ++fogWord)
            {
                fogWords[fogWord] =
                    XTL::EmuD3DDeferredRenderState[fogWord] != X_D3DRS_UNK
                        ? XTL::EmuD3DDeferredRenderState[fogWord]
                        : kFogDefaults[fogWord];
            }
            cxbx::d3d8::HostBackendSetFogState(
                fogWords[0], fogWords[1], fogWords[2], fogWords[3],
                fogWords[4]);
        }

        if(XTL::EmuD3DDeferredRenderState[10] != X_D3DRS_UNK)
        {
            cxbx::d3d8::HostBackendRecordRenderState(D3DRS_LIGHTING, XTL::EmuD3DDeferredRenderState[10]);
        }

        // Xbox D3DRS_SPECULARENABLE (103) relative to FOGENABLE (92).
        if(XTL::EmuD3DDeferredRenderState[11] != X_D3DRS_UNK)
        {
            cxbx::d3d8::HostBackendSetRasterState(D3DRS_SPECULARENABLE, XTL::EmuD3DDeferredRenderState[11]);
        }

        /** To check for unhandled RenderStates
        for(int v=0;v<117-82;v++)
        {
            if(XTL::EmuD3DDeferredRenderState[v] != X_D3DRS_UNK)
            {
                if(v != 0  && v != 1  && v != 6  && v != 10 && v != 11 && v != 20 && v != 23
                && v != 24 && v != 25 && v != 26 && v != 27 && v != 28 && v != 29 && v != 30
                && v != 33)
                    printf("*Warning* Unhandled RenderState Change @ %d (%d)\n", v, v + 82);
            }
        }
        //**/
    }

    // Certain D3DTS values need to be checked on each Draw[Indexed]Vertices
    if(EmuD3DDeferredTextureState != 0)
    {
        using cxbx::d3d8::TextureStageUpdate;
        using Target = cxbx::d3d8::TextureStateTarget;
        struct Binding
        {
            std::uint8_t word;
            std::uint8_t state;
            Target target;
            std::uint8_t slot;
        };
        // Preserve the original Xbox values for guest queries, including
        // words without a corresponding hardware sampler or combiner slot.
        static constexpr Binding bindings[] = {
            { 0, D3DTSS_ADDRESSU, Target::Sampler, 0 },
            { 1, D3DTSS_ADDRESSV, Target::Sampler, 1 },
            { 2, D3DTSS_ADDRESSW, Target::Mirror, 0 },
            { 3, D3DTSS_MAGFILTER, Target::Sampler, 2 },
            { 4, D3DTSS_MINFILTER, Target::Sampler, 3 },
            { 5, D3DTSS_MIPFILTER, Target::Mirror, 0 },
            { 6, D3DTSS_MIPMAPLODBIAS, Target::Mirror, 0 },
            { 7, D3DTSS_MAXMIPLEVEL, Target::Mirror, 0 },
            { 8, D3DTSS_MAXANISOTROPY, Target::Mirror, 0 },
            { 12, D3DTSS_COLOROP, Target::Combiner, 0 },
            { 13, D3DTSS_COLORARG0, Target::Combiner, 6 },
            { 14, D3DTSS_COLORARG1, Target::Combiner, 1 },
            { 15, D3DTSS_COLORARG2, Target::Combiner, 2 },
            { 16, D3DTSS_ALPHAOP, Target::Combiner, 3 },
            { 17, D3DTSS_ALPHAARG0, Target::Combiner, 7 },
            { 18, D3DTSS_ALPHAARG1, Target::Combiner, 4 },
            { 19, D3DTSS_ALPHAARG2, Target::Combiner, 5 },
            { 20, D3DTSS_RESULTARG, Target::Mirror, 0 },
            { 21, D3DTSS_TEXTURETRANSFORMFLAGS, Target::Mirror, 0 },
            { 29, D3DTSS_BORDERCOLOR, Target::Sampler, 4 },
        };
        TextureStageUpdate updates[EmuXboxTextureStageCount * std::size(bindings)];
        std::size_t count = 0;
        for(std::uint8_t stage = 0; stage < EmuXboxTextureStageCount; ++stage)
        {
            const auto* words = EmuD3DDeferredTextureState + stage * 32;
            for(const auto& binding : bindings)
            {
                const auto value = words[binding.word];
                if(value != X_D3DTSS_UNK)
                    updates[count++] = { stage, binding.state, binding.target, binding.slot, value };
            }
        }
        cxbx::d3d8::HostBackendApplyTextureStates({ updates, count });
    }
}

// ******************************************************************
// * Pushbuffer recording (CreatePushBuffer2 / BeginPushBuffer / EndPushBuffer)
// ******************************************************************
// Turok Evolution's frontend records every menu widget's draws into D3D
// pushbuffers and replays them with RunPushBuffer. The guest library's
// recording redirects the guest device's internal NV2A pusher, which does
// not exist under HLE, so un-hooked recording silently produced nothing and
// the frontend stayed black. The v1 semantics here are EXECUTE-AT-RECORD:
// every D3D wrapper called between Begin and End simply runs against the
// host device immediately, and the created pushbuffer stays permanently
// empty (Size == 0) -- RunPushBuffer treats that as a successful no-op, and
// a title that checks the recorded size re-records each frame instead of
// replaying stale content, which is exactly what immediate execution needs.
// (g_pRecordingPushBuffer is declared with the cached D3D state above.)

// ******************************************************************
// * func: EmuIDirect3DDevice8_CreatePushBuffer2
// ******************************************************************
XTL::X_D3DPushBuffer* WINAPI XTL::EmuIDirect3DDevice8_CreatePushBuffer2(
    DWORD Size,
    BOOL RunUsingCpuCopy)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("CreatePushBuffer2");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_CreatePushBuffer2\n"
               "(\n"
               "   Size                : 0x%.08X\n"
               "   RunUsingCpuCopy     : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Size, RunUsingCpuCopy);
    }
#endif

    X_D3DPushBuffer* pPushBuffer = new(std::nothrow) X_D3DPushBuffer();
    if(pPushBuffer == NULL)
    {
        EmuSwapFS(); // XBox FS
        return NULL;
    }

    BYTE* data = Size == 0 ? NULL : new(std::nothrow) BYTE[Size]();
    if(Size != 0 && data == NULL)
    {
        delete pPushBuffer;
        EmuSwapFS(); // XBox FS
        return NULL;
    }

    pPushBuffer->Common = X_D3DCOMMON_TYPE_PUSHBUFFER | X_D3DCOMMON_D3DCREATED | 1;
    if(RunUsingCpuCopy != FALSE)
    {
        pPushBuffer->Common |= cxbx::d3d::PushBufferCpuCopy;
    }
    pPushBuffer->Data = reinterpret_cast<ULONG>(data);
    pPushBuffer->Lock = 0;
    pPushBuffer->Size = 0;
    pPushBuffer->AllocationSize = Size;

    EmuSwapFS(); // XBox FS

    return pPushBuffer;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_BeginPushBuffer
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_BeginPushBuffer(
    X_D3DPushBuffer* pPushBuffer)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("BeginPushBuffer");

#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_BeginPushBuffer\n"
               "(\n"
               "   pPushBuffer         : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pPushBuffer);
    }
#endif

    static bool bLogged = false;
    if(!bLogged)
    {
        printf("EmuD3D8 (0x%X): BeginPushBuffer: recording runs against the host device immediately.\n",
               GetCurrentThreadId());
        bLogged = true;
    }

    g_pRecordingPushBuffer = pPushBuffer;

    if(pPushBuffer != NULL)
    {
        pPushBuffer->Size = 0;
        EmuResetRecordedPushBuffer(pPushBuffer);
    }

    EmuSwapFS(); // XBox FS

    return D3D_OK;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_EndPushBuffer
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_EndPushBuffer(VOID)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("EndPushBuffer");

#ifdef _DEBUG_TRACE
    printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_EndPushBuffer();\n", GetCurrentThreadId());
#endif

    if(g_pRecordingPushBuffer != NULL)
    {
        g_pRecordingPushBuffer->Size += 4;
    }

    g_pRecordingPushBuffer = NULL;

    EmuSwapFS(); // XBox FS

    return D3D_OK;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_GetPushBufferOffset
// ******************************************************************
DWORD WINAPI XTL::EmuIDirect3DDevice8_GetPushBufferOffset(
    DWORD* pOffset)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("GetPushBufferOffset");

    DWORD dwOffset = 0;

    if(g_pRecordingPushBuffer != NULL)
        dwOffset = g_pRecordingPushBuffer->Size;

    if(pOffset != NULL)
        *pOffset = dwOffset;

    EmuSwapFS(); // XBox FS;

    return dwOffset;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_InsertFence
// ******************************************************************
DWORD WINAPI XTL::EmuIDirect3DDevice8_InsertFence(VOID)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("InsertFence");

    // On real hardware, InsertFence inserts a fence token into the GPU command
    // stream and returns a handle. The host runtime has no equivalent fence
    // mechanism accessible through IDirect3DDevice8, so we return a monotonically
    // increasing handle that IsFencePending always reports as completed (not
    // pending). This is correct for titles that use fences only to wait for GPU
    // completion -- the host GPU processes commands synchronously within each
    // Present/Clear, so by the time InsertFence returns the prior work is done.
    static DWORD s_NextFence = 1;
    DWORD fence = s_NextFence++;

    EmuSwapFS(); // XBox FS

    return fence;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_IsFencePending
// ******************************************************************
BOOL WINAPI XTL::EmuIDirect3DDevice8_IsFencePending(DWORD Fence)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("IsFencePending");

    // The host GPU processes commands synchronously within each Present/Clear,
    // so by the time a title checks IsFencePending the prior work is already
    // complete. Report FALSE (not pending) for all fences.
    BOOL pending = FALSE;
    cxbx::trace::RecordD3dWait(cxbx::trace::D3dWaitReason::Fence, 0,
                               static_cast<std::uint32_t>(Fence), pending != FALSE);

    EmuSwapFS(); // XBox FS

    return pending;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_BlockOnFence
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_BlockOnFence(DWORD Fence)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("BlockOnFence");

    // The host GPU processes synchronously, so there is nothing to block on.
    cxbx::trace::RecordD3dWait(cxbx::trace::D3dWaitReason::Fence, 0,
                               static_cast<std::uint32_t>(Fence), false);

    EmuSwapFS(); // XBox FS

    return D3D_OK;
}

// Internal resource waits also pass flags. The callee must pop both words
// even though the synchronous host path has no pending work to wait for.
VOID WINAPI XTL::EmuD3D_BlockOnTime(DWORD time, DWORD /*flags*/)
{
    EmuIDirect3DDevice8_BlockOnFence(time);
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_KickPushBuffer
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_KickPushBuffer(VOID)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("KickPushBuffer");

    // KickPushBuffer tells the GPU to start processing the current push buffer.
    // The host runtime submits commands immediately, so this is a no-op.

    EmuSwapFS(); // XBox FS

    return D3D_OK;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_IsBusy
// ******************************************************************
BOOL WINAPI XTL::EmuIDirect3DDevice8_IsBusy(VOID)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("IsBusy");
    EmuSwapFS(); // XBox FS
    return FALSE;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_BlockUntilIdle
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_BlockUntilIdle(VOID)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("BlockUntilIdle");

    // BlockUntilIdle waits for the GPU to finish all pending work. The host
    // runtime processes synchronously, so use the D3D single-step pusher
    // idle barrier if available, otherwise this is a no-op.
    if(g_pD3DSingleStepPusher != NULL && (*g_pD3DSingleStepPusher & 1) != 0)
    {
        IDirect3DSurface8* pRT = NULL;
        if(SUCCEEDED(g_pD3DDevice8->GetRenderTarget(&pRT)) && pRT != NULL)
        {
            D3DLOCKED_RECT lr;
            RECT px = { 0, 0, 1, 1 };
            if(SUCCEEDED(pRT->LockRect(&lr, &px, D3DLOCK_READONLY)))
                pRT->UnlockRect();
            pRT->Release();
        }
    }

    cxbx::trace::RecordD3dWait(cxbx::trace::D3dWaitReason::Idle, 0, 0, false);

    EmuSwapFS(); // XBox FS

    return D3D_OK;
}

static bool EmuVshTryDrawCpuBound(bool quadList, XTL::D3DPRIMITIVETYPE primitiveType,
                                  UINT primitiveCount, UINT firstVertex, UINT vertexCount,
                                  const std::uint32_t* indices);
static void EmuVshLogCpuDraw(const char* api, XTL::X_D3DPRIMITIVETYPE primitiveType,
                             UINT vertexCount, bool rendered, const char* reason);

static void EmuRestoreRecordedGuestTextures(const EmuRecordedPushBufferDraw& draw)
{
    for(DWORD stage = 0; stage < EmuXboxTextureStageCount; ++stage)
    {
        XTL::X_D3DResource* guestTexture = draw.guestTextures[stage];
        XTL::IDirect3DBaseTexture8* hostTexture = nullptr;
        cxbx::d3d::RecordedTextureDescriptor currentDescriptor;
        if(!EmuReadTextureBinding(guestTexture, currentDescriptor))
        {
            guestTexture = nullptr;
        }
        if(guestTexture != nullptr)
        {
            if(EmuD3DIsReadableRange(guestTexture, sizeof(*guestTexture)))
            {
                if(draw.stateBlock != 0 &&
                   draw.guestTextureDescriptors[stage].valid &&
                   !cxbx::d3d::CanRefreshRecordedTexture(
                       draw.guestTextureDescriptors[stage], currentDescriptor))
                {
                    if(SUCCEEDED(g_pD3DDevice8->GetTexture(stage, &hostTexture)))
                    {
                        EmuFlushHostTextureLocks(hostTexture);
                        EmuRefreshLinearTexture(hostTexture);
                        EmuConfigureLinearTextureCoordinates(stage, hostTexture);
                        g_EmuBoundHostTextures[stage] = hostTexture;
                        if(hostTexture != nullptr)
                        {
                            hostTexture->Release();
                        }
                    }
                    else
                    {
                        g_EmuBoundHostTextures[stage] = nullptr;
                    }
                    g_EmuBoundGuestTextures[stage] = guestTexture;
                    g_EmuBoundGuestTextureDescriptors[stage] =
                        draw.guestTextureDescriptors[stage];
                    // Slice C: the recorded draw replays through the backend
                    // under the Vulkan backend; re-resolve its stage binding
                    // by the recorded GUEST key (YUY2 included).
                    if(cxbx::d3d8::HostBackendRenders())
                    {
                        EmuVulkanStageTextureUpload(stage, hostTexture,
                                                    guestTexture);
                    }
                    continue;
                }
                if(!EmuIsBackbufferTexture(currentDescriptor))
                {
                    if(EmuVerifyResourceIsRegistered(guestTexture))
                        currentDescriptor = EmuCaptureRecordedTextureDescriptor(guestTexture);
                    // The guest lock word now holds the registered interface.
                    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
                    hostTexture = guestTexture->EmuBaseTexture8;
                }
            }
        }

        EmuFlushHostTextureLocks(hostTexture);
        EmuRefreshLinearTexture(hostTexture);
        EmuConfigureLinearTextureCoordinates(stage, hostTexture);
        if(cxbx::d3d8::HostBackendRenders())
        {
            // The bind resolves by the guest key (YUY2 frames convert
            // straight into the upload).
            g_EmuBoundHostTextures[stage] = hostTexture;
            g_EmuBoundGuestTextures[stage] = guestTexture;
            g_EmuBoundGuestTextureDescriptors[stage] = currentDescriptor;
            EmuVulkanStageTextureUpload(stage, hostTexture, guestTexture);
        }
    }
}

static bool EmuVshTryDrawCpuUp(bool quadList, XTL::D3DPRIMITIVETYPE primitiveType,
                               UINT primitiveCount, UINT vertexCount, const void* data, UINT stride);

static bool EmuReplayHlePushBuffer(const DWORD* commandData, DWORD size,
                                   const EmuRecordedPushBuffer* recording)
{
    if(commandData == nullptr || size == 0)
    {
        return size == 0;
    }

    LARGE_INTEGER fpStart;
    EmuFrameProfileStart(fpStart);

    std::vector<std::uint32_t> indices;
    try
    {
        indices.reserve(4096);
    }
    catch(...)
    {
        EmuFrameProfileAccumulate(g_FrameProfile.replayNs, fpStart);
        return false;
    }

    std::uint32_t beginEndOperation = 0;
    std::vector<std::uint32_t> inlineWords;
    std::size_t drawIndex = 0;
    try
    {
        const bool walked = cxbx::d3d::WalkPushBuffer(
            size,
            [commandData](std::uint32_t offset, std::uint32_t& word)
            {
                std::memcpy(&word, reinterpret_cast<const BYTE*>(commandData) + offset,
                            sizeof(word));
                return true;
            },
            [&indices, &inlineWords, &beginEndOperation, &drawIndex, recording](
                std::uint32_t, std::uint32_t method, std::uint32_t data)
            {
                constexpr std::uint32_t setBeginEnd = 0x17FCu;
                constexpr std::uint32_t arrayElement16 = 0x1800u;
                constexpr std::uint32_t arrayElement32 = 0x1808u;
                constexpr std::size_t maximumIndices = 65536;

                if(method == setBeginEnd)
                {
                    if(data != 0)
                    {
                        beginEndOperation = data;
                        indices.clear();
                        inlineWords.clear();
                        return true;
                    }

                    UINT stride = 0;
                    UINT vertices = static_cast<UINT>(indices.size());
                    if(!inlineWords.empty())
                    {
                        const auto* shader = XTL::VshShaderRegistry::Current();
                        if(!shader || !indices.empty())
                            return false;
                        stride = static_cast<UINT>(XTL::VshDiagnostics::InlineVertexStride(
                            { shader->declaration.data(), shader->declarationTokenCount }));
                        const UINT bytes = static_cast<UINT>(inlineWords.size() * sizeof(DWORD));
                        if(!stride || bytes % stride)
                            return false;
                        vertices = bytes / stride;
                    }
                    const cxbx::d3d::IndexedBatch batch =
                        cxbx::d3d::ClassifyIndexedBatch(beginEndOperation, vertices);
                    XTL::D3DPRIMITIVETYPE primitiveType = XTL::D3DPT_FORCE_DWORD;
                    bool quadList = false;
                    switch(batch.topology)
                    {
                        case cxbx::d3d::IndexedBatchTopology::PointList:
                            primitiveType = XTL::D3DPT_POINTLIST;
                            break;
                        case cxbx::d3d::IndexedBatchTopology::LineList:
                            primitiveType = XTL::D3DPT_LINELIST;
                            break;
                        case cxbx::d3d::IndexedBatchTopology::LineStrip:
                            primitiveType = XTL::D3DPT_LINESTRIP;
                            break;
                        case cxbx::d3d::IndexedBatchTopology::TriangleList:
                            primitiveType = XTL::D3DPT_TRIANGLELIST;
                            break;
                        case cxbx::d3d::IndexedBatchTopology::TriangleStrip:
                            primitiveType = XTL::D3DPT_TRIANGLESTRIP;
                            break;
                        case cxbx::d3d::IndexedBatchTopology::TriangleFan:
                            primitiveType = XTL::D3DPT_TRIANGLEFAN;
                            break;
                        case cxbx::d3d::IndexedBatchTopology::QuadList:
                            primitiveType = XTL::D3DPT_TRIANGLELIST;
                            quadList = true;
                            break;
                        case cxbx::d3d::IndexedBatchTopology::Invalid:
                            break;
                    }

                    bool rendered = false;
                    const bool supported = primitiveType != XTL::D3DPT_FORCE_DWORD;
                    if(recording != nullptr && drawIndex < recording->draws.size())
                    {
                        const DWORD stateBlock = recording->draws[drawIndex].stateBlock;
                        if(stateBlock != 0)
                        {
                            LARGE_INTEGER fpApplyStart;
                            EmuFrameProfileStart(fpApplyStart);
                            const HRESULT fpApplied =
                                g_pD3DDevice8->ApplyStateBlock(stateBlock);
                            EmuFrameProfileAccumulate(g_FrameProfile.applyNs, fpApplyStart);
                            if(FAILED(fpApplied))
                            {
                                return false;
                            }
                            cxbx::d3d8::HostBackendStateBlockApply(stateBlock);
                        }
                        EmuRestoreRecordedGuestTextures(recording->draws[drawIndex]);
                    }
                    ++drawIndex;
                    if(supported && XTL::VshShaderRegistry::Current() != nullptr)
                    {
                        const bool drawEnabled = EmuD3DDrawGate(
                            "RunPushBuffer", primitiveType,
                            batch.primitiveCount);
                        if(drawEnabled)
                        {
                            const XTL::VshCpuDeviceState::IndexBinding indexBinding =
                                XTL::VshCpuDeviceState::IndexBuffer();
                            rendered = stride
                                ? EmuVshTryDrawCpuUp(quadList, primitiveType, batch.primitiveCount,
                                                     vertices, inlineWords.data(), stride)
                                : EmuVshTryDrawCpuBound(quadList, primitiveType, batch.primitiveCount,
                                                        indexBinding.baseVertex, vertices, indices.data());
                            EmuVshLogCpuDraw(
                                "RunPushBuffer", beginEndOperation,
                                vertices, rendered,
                                rendered ? "none" : "cpu_push_draw_failed");
                            if(rendered)
                            {
                                EmuD3DDrawPost();
                            }
                        }
                    }

                    beginEndOperation = 0;
                    indices.clear();
                    inlineWords.clear();
                    return true;
                }

                if(beginEndOperation != 0 && method == 0x1818u) // NV097_INLINE_ARRAY
                {
                    if(inlineWords.size() >= cxbx::d3d::PushBufferMaxBytes / sizeof(DWORD))
                        return false;
                    inlineWords.push_back(data);
                }
                else if(beginEndOperation != 0 && method == arrayElement16)
                {
                    const auto packedIndices = cxbx::d3d::DecodeArrayElement16(data);
                    if(indices.size() > maximumIndices - packedIndices.size())
                    {
                        return false;
                    }
                    indices.insert(indices.end(), packedIndices.begin(), packedIndices.end());
                }
                else if(beginEndOperation != 0 && method == arrayElement32)
                {
                    if(indices.size() >= maximumIndices)
                    {
                        return false;
                    }
                    indices.push_back(data);
                }
                return true;
            });
        EmuFrameProfileAccumulate(g_FrameProfile.replayNs, fpStart);
        return walked && beginEndOperation == 0;
    }
    catch(...)
    {
        return false;
    }
}

// ******************************************************************
// BeginPush reserves DWORDs for immediate submission. EndPush points one
// past the last written word and can finish short of the reservation.
static thread_local std::vector<DWORD> g_ImmediatePush;

DWORD* WINAPI XTL::EmuIDirect3DDevice8_BeginPush(DWORD count)
{
    EmuSwapFS();
    D3D_TRACE("BeginPush");
    DWORD* result = nullptr;
    if(count && count <= cxbx::d3d::PushBufferMaxBytes / sizeof(DWORD) &&
       g_ImmediatePush.empty())
    {
        try
        {
            g_ImmediatePush.resize(count);
            result = g_ImmediatePush.data();
        }
        catch(const std::bad_alloc&)
        {
            EmuWarning("BeginPush allocation failed");
        }
    }
    EmuSwapFS();
    return result;
}

VOID WINAPI XTL::EmuIDirect3DDevice8_EndPush(DWORD* end)
{
    EmuSwapFS();
    D3D_TRACE("EndPush");
    const auto bytes = reinterpret_cast<std::uintptr_t>(end) -
                       reinterpret_cast<std::uintptr_t>(g_ImmediatePush.data());
    if(g_ImmediatePush.empty() || bytes > g_ImmediatePush.size() * sizeof(DWORD) ||
       bytes % sizeof(DWORD))
    {
        EmuWarning("EndPush outside the active reservation");
    }
    else if(bytes)
    {
        EmuUpdateDeferredStates();
        bool ok = false;
        const auto count = bytes / sizeof(DWORD);
        auto* words = g_ImmediatePush.data();
        cxbx::d3d::FixedFunctionSource layout{};
        // A single BEGIN, non-incrementing INLINE_ARRAY and END uses the
        // current HLE vertex format. Raw PGRAPH has no matching array state.
        if(!g_EmuCurrentVertexShaderIsCustom && (g_EmuCurrentFvf & D3DFVF_XYZRHW) &&
           count > 5 && count - 5 <= 0x7FF && words[0] == 0x000417FC &&
           words[2] == (0x40001818u | ((count - 5) << 18)) &&
           words[count - 2] == 0x000417FC && words[count - 1] == 0 &&
           cxbx::d3d::FixedFunctionSourceLayout(g_EmuCurrentFvf, layout) &&
           ((count - 5) * sizeof(DWORD)) % layout.Stride == 0)
        {
            const auto vertices = static_cast<UINT>((count - 5) * sizeof(DWORD) / layout.Stride);
            EmuSwapFS();
            XTL::EmuIDirect3DDevice8_DrawVerticesUP(words[1], vertices, words + 3, layout.Stride);
            EmuSwapFS();
            ok = true;
        }
        else
        {
            ok = XTL::VshShaderRegistry::Current()
                ? EmuReplayHlePushBuffer(words, static_cast<DWORD>(bytes), nullptr)
                : EmuNv2aExecutePushBuffer(words, static_cast<DWORD>(bytes));
        }
        if(!ok)
            EmuWarning("EndPush rejected the immediate command stream");
    }
    g_ImmediatePush.clear();
    EmuSwapFS();
}

HRESULT WINAPI XTL::EmuIDirect3DDevice8_RunPushBuffer(
    X_D3DPushBuffer* pPushBuffer,
    PVOID pFixup)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("RunPushBuffer");

    HRESULT Result = D3D_OK;

    __try
    {
        if(pPushBuffer == NULL)
        {
            Result = D3DERR_INVALIDCALL;
        }
        else if(pFixup != NULL)
        {
            printf("*Warning* RunPushBuffer fixups are not yet implemented\n");
        }
        else
        {
            EmuRecordedPushBuffer* recording = EmuFindRecordedPushBuffer(pPushBuffer);
            const bool hasRegisteredData =
                recording != nullptr && recording->registeredData != nullptr &&
                pPushBuffer->Size <= recording->registeredBytes;
            const bool hasRecordedDraws = recording != nullptr && !recording->draws.empty();
            const cxbx::d3d::PushBufferReplay replay = cxbx::d3d::SelectPushBufferReplay(
                hasRegisteredData, hasRecordedDraws, pPushBuffer->Common,
                pPushBuffer->Data, pPushBuffer->Size, pPushBuffer->AllocationSize);
            if(replay == cxbx::d3d::PushBufferReplay::Invalid)
            {
                Result = D3DERR_INVALIDCALL;
            }
            else if(replay == cxbx::d3d::PushBufferReplay::Decode)
            {
                const DWORD* commandData = hasRegisteredData
                                               ? recording->registeredData
                                               : reinterpret_cast<const DWORD*>(
                                                     pPushBuffer->Data);
                if(hasRegisteredData && XTL::VshShaderRegistry::Current() != nullptr)
                {
                    if(!EmuReplayHlePushBuffer(commandData, pPushBuffer->Size, recording))
                    {
                        printf("*Warning* RunPushBuffer rejected an invalid HLE command stream\n");
                        Result = D3DERR_INVALIDCALL;
                    }
                }
                else
                {
                    if(hasRegisteredData)
                    {
                        EmuNv2aEnableHleRaster();
                    }
                    if(!EmuNv2aExecutePushBuffer(commandData, pPushBuffer->Size))
                    {
                        printf("*Warning* RunPushBuffer rejected an invalid command stream\n");
                        Result = D3DERR_INVALIDCALL;
                    }
                }
            }
            else if(replay == cxbx::d3d::PushBufferReplay::GuestDecode &&
                    !EmuNv2aExecuteGuestPushBuffer(pPushBuffer->Data, pPushBuffer->Size))
            {
                static LONG warningCount = 0;
                if(InterlockedIncrement(&warningCount) <= 4)
                {
                    printf("*Warning* RunPushBuffer could not map an in-place GPU command stream\n");
                }
            }

            if(SUCCEEDED(Result) && replay != cxbx::d3d::PushBufferReplay::Decode &&
               !EmuReplayRecordedPushBuffer(pPushBuffer))
            {
                printf("*Warning* RunPushBuffer failed to replay recorded host draws\n");
                Result = D3DERR_INVALIDCALL;
            }
        }
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        Result = D3DERR_INVALIDCALL;
    }

    EmuSwapFS(); // Xbox FS

    return Result;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_DrawVertices
// ******************************************************************
struct EmuVshCpuVertex
{
    float x;
    float y;
    float z;
    float rhw;
    float pointSize;
    DWORD diffuse;
    DWORD specular;
    float texCoords[4][4];
    float clipPosition[4];
    float diffuseComponents[4];
    float specularComponents[4];
    // o[FOG] and oD1.a are independent program outputs.
    float fogValue;
};

static_assert(offsetof(EmuVshCpuVertex, specular) == kEmuVshCpuVertexSpecularOffset);
static_assert(offsetof(EmuVshCpuVertex, fogValue) ==
                  kEmuVshCpuVertexFogOffset,
              "recorded draws replay with a baked-in fog offset");


static void EmuVshProjectCpuVertex(EmuVshCpuVertex& vertex,
                                   const XTL::D3DVIEWPORT8& viewport)
{
    const float w = vertex.clipPosition[3];
    const float inverseW = w > 1.0e-8f || w < -1.0e-8f ? 1.0f / w : 1.0f;
    vertex.x = static_cast<float>(viewport.X) +
               (vertex.clipPosition[0] * inverseW + 1.0f) *
                   static_cast<float>(viewport.Width) * 0.5f;
    vertex.y = static_cast<float>(viewport.Y) +
               (1.0f - vertex.clipPosition[1] * inverseW) *
                   static_cast<float>(viewport.Height) * 0.5f;
    vertex.z = viewport.MinZ + vertex.clipPosition[2] * inverseW *
                                   (viewport.MaxZ - viewport.MinZ);
    vertex.rhw = inverseW;
    vertex.diffuse = XTL::VshDiagnostics::PackD3DColor(vertex.diffuseComponents);
    vertex.specular = XTL::VshDiagnostics::PackD3DColor(vertex.specularComponents);
}

static float EmuVshClipDistance(const EmuVshCpuVertex& vertex, std::size_t plane)
{
    const float x = vertex.clipPosition[0];
    const float y = vertex.clipPosition[1];
    const float z = vertex.clipPosition[2];
    const float w = vertex.clipPosition[3];
    switch(plane)
    {
        case 0: return x + w;
        case 1: return w - x;
        case 2: return y + w;
        case 3: return w - y;
        case 4: return z;
        case 5: return w - z;
        default: return -1.0f;
    }
}

static EmuVshCpuVertex EmuVshInterpolateCpuVertex(const EmuVshCpuVertex& begin,
                                                  const EmuVshCpuVertex& end,
                                                  float amount)
{
    EmuVshCpuVertex result{};
    result.pointSize = begin.pointSize + (end.pointSize - begin.pointSize) * amount;
    for(std::size_t component = 0; component < 4; ++component)
    {
        result.clipPosition[component] = begin.clipPosition[component] +
                                         (end.clipPosition[component] -
                                          begin.clipPosition[component]) *
                                             amount;
        result.diffuseComponents[component] = begin.diffuseComponents[component] +
                                              (end.diffuseComponents[component] -
                                               begin.diffuseComponents[component]) *
                                                  amount;
        result.specularComponents[component] = begin.specularComponents[component] +
                                               (end.specularComponents[component] -
                                                begin.specularComponents[component]) *
                                                   amount;
        for(std::size_t coordinate = 0; coordinate < 4; ++coordinate)
        {
            result.texCoords[component][coordinate] =
                begin.texCoords[component][coordinate] +
                (end.texCoords[component][coordinate] -
                 begin.texCoords[component][coordinate]) *
                    amount;
        }
    }
    result.fogValue = begin.fogValue +
                      (end.fogValue - begin.fogValue) * amount;
    return result;
}

static bool EmuVshClipCpuTriangles(XTL::D3DPRIMITIVETYPE& primitiveType,
                                   UINT& primitiveCount,
                                   std::vector<EmuVshCpuVertex>& vertices)
{
    EmuDrawTimer timer(g_FrameProfile.costs.clip);
    if(primitiveType != XTL::D3DPT_TRIANGLELIST &&
       primitiveType != XTL::D3DPT_TRIANGLESTRIP &&
       primitiveType != XTL::D3DPT_TRIANGLEFAN)
    {
        return true;
    }

    XTL::D3DVIEWPORT8 viewport{};
    if(FAILED(EmuVshGetViewport(&viewport)))
    {
        return false;
    }

    const UINT requiredVertices = EmuRecordedDrawVertexCount(primitiveType, primitiveCount);
    if(requiredVertices > vertices.size())
    {
        return false;
    }

    // Positions are already projected. Most triangles require no clipping,
    // so classify each vertex once before copying any polygon attributes.
    const auto classify = [](const EmuVshCpuVertex& vertex)
    {
        std::uint8_t mask = 0;
        for(std::size_t plane = 0; plane < 6; ++plane)
        {
            const float distance = EmuVshClipDistance(vertex, plane);
            if(!std::isfinite(distance) || distance < 0.0f)
            {
                mask |= static_cast<std::uint8_t>(1u << plane);
            }
        }
        return mask;
    };
    // Defer allocating outcodes until a vertex actually needs clipping.
    // The inside prefix has all-zero masks and never needs a second scan.
    std::vector<std::uint8_t> outside;
    for(UINT i = 0; i < requiredVertices; ++i)
    {
        const auto mask = classify(vertices[i]);
        if(mask == 0)
        {
            continue;
        }
        try
        {
            outside.resize(requiredVertices);
        }
        catch(...)
        {
            return false;
        }
        outside[i] = mask;
        for(++i; i < requiredVertices; ++i)
        {
            outside[i] = classify(vertices[i]);
        }
        break;
    }
    if(outside.empty())
    {
        return true;
    }
    std::vector<EmuVshCpuVertex> clipped;
    try
    {
        clipped.reserve(static_cast<std::size_t>(primitiveCount) * 3);
    }
    catch(...)
    {
        return false;
    }

    for(UINT primitive = 0; primitive < primitiveCount; ++primitive)
    {
        UINT a, b, c;
        if(primitiveType == XTL::D3DPT_TRIANGLELIST)
        {
            a = primitive * 3;
            b = a + 1;
            c = a + 2;
        }
        else if(primitiveType == XTL::D3DPT_TRIANGLESTRIP)
        {
            a = primitive + (primitive & 1u);
            b = primitive + 1u - (primitive & 1u);
            c = primitive + 2;
        }
        else
        {
            a = 0;
            b = primitive + 1;
            c = primitive + 2;
        }

        const unsigned int maskA = outside[a];
        const unsigned int maskB = outside[b];
        const unsigned int maskC = outside[c];
        if((maskA & maskB & maskC) != 0)
        {
            continue;
        }
        if(clipped.size() > 262144 - 3)
        {
            return false;
        }
        if((maskA | maskB | maskC) == 0)
        {
            clipped.push_back(vertices[a]);
            clipped.push_back(vertices[b]);
            clipped.push_back(vertices[c]);
            continue;
        }

        // Only the active prefix is read. Swap buffers after each plane
        // instead of copying the entire clipped polygon back each time.
        constexpr std::size_t capacity = 12;
        EmuVshCpuVertex buffers[2][capacity];
        auto* polygon = buffers[0];
        auto* scratch = buffers[1];
        polygon[0] = vertices[a];
        polygon[1] = vertices[b];
        polygon[2] = vertices[c];
        std::size_t polygonSize = 3;
        for(std::size_t plane = 0; plane < 6 && polygonSize != 0; ++plane)
        {
            std::size_t scratchSize = 0;
            const auto* previous = &polygon[polygonSize - 1];
            float previousDistance = EmuVshClipDistance(*previous, plane);
            bool previousInside = std::isfinite(previousDistance) && previousDistance >= 0.0f;
            for(std::size_t vertexIndex = 0; vertexIndex < polygonSize; ++vertexIndex)
            {
                const EmuVshCpuVertex& current = polygon[vertexIndex];
                const float currentDistance = EmuVshClipDistance(current, plane);
                const bool currentInside =
                    std::isfinite(currentDistance) && currentDistance >= 0.0f;
                if(previousInside != currentInside)
                {
                    const float denominator = previousDistance - currentDistance;
                    const float amount = denominator == 0.0f
                                             ? 0.0f
                                             : previousDistance / denominator;
                    if(scratchSize >= capacity)
                    {
                        return false;
                    }
                    scratch[scratchSize++] =
                        EmuVshInterpolateCpuVertex(*previous, current, amount);
                }
                if(currentInside)
                {
                    if(scratchSize >= capacity)
                    {
                        return false;
                    }
                    scratch[scratchSize++] = current;
                }
                previous = &current;
                previousDistance = currentDistance;
                previousInside = currentInside;
            }
            std::swap(polygon, scratch);
            polygonSize = scratchSize;
        }

        for(std::size_t triangle = 1; triangle + 1 < polygonSize; ++triangle)
        {
            if(clipped.size() > 262144 - 3)
            {
                return false;
            }
            EmuVshCpuVertex triangleVertices[3] = {
                polygon[0], polygon[triangle], polygon[triangle + 1]
            };
            for(EmuVshCpuVertex& vertex : triangleVertices)
            {
                EmuVshProjectCpuVertex(vertex, viewport);
                clipped.push_back(vertex);
            }
        }
    }

    vertices.swap(clipped);
    primitiveType = XTL::D3DPT_TRIANGLELIST;
    primitiveCount = static_cast<UINT>(vertices.size() / 3);
    return true;
}

struct EmuVshLockedStream
{
    XTL::IDirect3DVertexBuffer8* buffer = nullptr;
    BYTE* data = nullptr;
    UINT byteSize = 0;
};

static HRESULT EmuVshLockVertexBuffer(XTL::X_D3DVertexBuffer* resource, BYTE** data, UINT* byteSize)
{
    // Slice B: the container is the authoritative byte store under the
    // Vulkan flavor; the host lock below doubles as its birth pull.
    if(cxbx::d3d8::HostBackendRenders())
    {
        BYTE* containerBits = nullptr;
        const UINT containerSize =
            EmuServeNativeBufferBytes(resource->EmuVertexBuffer8,
                                      &containerBits);
        if(containerSize != 0)
        {
            *data = containerBits;
            *byteSize = containerSize;
            return D3D_OK;
        }
    }
    __try
    {
        XTL::D3DVERTEXBUFFER_DESC description = {
            XTL::D3DFMT_UNKNOWN, XTL::D3DRTYPE_VERTEXBUFFER, 0, XTL::D3DPOOL_DEFAULT, 0, 0
        };
        HRESULT result = resource->EmuVertexBuffer8->GetDesc(&description);
        if(FAILED(result))
        {
            return result;
        }
        result = resource->EmuVertexBuffer8->Lock(0, 0, data, D3DLOCK_READONLY);
        if(SUCCEEDED(result))
        {
            *byteSize = description.Size;
        }
        return result;
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        return D3DERR_INVALIDCALL;
    }
}

static void EmuVshUnlockVertexBuffer(XTL::IDirect3DVertexBuffer8* buffer)
{
    if(buffer == nullptr)
    {
        return;
    }
    __try
    {
        buffer->Unlock();
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

struct EmuVshLockedStreamsGuard
{
    explicit EmuVshLockedStreamsGuard(std::array<EmuVshLockedStream, 16>& streams)
        : streams(streams)
    {
    }

    ~EmuVshLockedStreamsGuard()
    {
        Unlock();
    }

    void Unlock()
    {
        for(EmuVshLockedStream& stream : streams)
        {
            if(stream.data != nullptr)
            {
                EmuVshUnlockVertexBuffer(stream.buffer);
                stream.data = nullptr;
            }
        }
    }

    std::array<EmuVshLockedStream, 16>& streams;
};

static HRESULT EmuVshLockIndexBuffer(XTL::X_D3DIndexBuffer* resource, BYTE** data, UINT* byteSize)
{
    // Slice B: container-first under the Vulkan backend (mirror of the
    // vertex-buffer branch above).
    if(cxbx::d3d8::HostBackendRenders())
    {
        BYTE* containerBits = nullptr;
        const UINT containerSize =
            EmuServeNativeBufferBytes(resource->EmuIndexBuffer8,
                                      &containerBits);
        if(containerSize != 0)
        {
            *data = containerBits;
            *byteSize = containerSize;
            return D3D_OK;
        }
    }
    __try
    {
        XTL::D3DINDEXBUFFER_DESC description = {
            XTL::D3DFMT_UNKNOWN, XTL::D3DRTYPE_INDEXBUFFER, 0, XTL::D3DPOOL_DEFAULT, 0
        };
        HRESULT result = resource->EmuIndexBuffer8->GetDesc(&description);
        if(FAILED(result))
        {
            return result;
        }
        result = resource->EmuIndexBuffer8->Lock(0, 0, data, D3DLOCK_READONLY);
        if(SUCCEEDED(result))
        {
            *byteSize = description.Size;
        }
        return result;
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        return D3DERR_INVALIDCALL;
    }
}

static void EmuVshUnlockIndexBuffer(XTL::IDirect3DIndexBuffer8* buffer)
{
    if(buffer == nullptr)
    {
        return;
    }
    __try
    {
        buffer->Unlock();
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

// The index bytes one draw reads. A registered index buffer keeps its
// title-owned backing store (the title may fill or reuse the buffer after
// Register), so its live memory comes first; any other buffer is read from
// the container, which stays locked until Release.
struct EmuD3DIndexBytes
{
    const BYTE* data = nullptr;
    UINT byteSize = 0;
    XTL::IDirect3DIndexBuffer8* lockedBuffer = nullptr;

    bool Acquire(XTL::X_D3DIndexBuffer* resource)
    {
        if(resource == nullptr)
        {
            return false;
        }
        const EmuRegisteredIndexBuffer* registration =
            EmuFindRegisteredIndexBuffer(resource);
        if(registration != nullptr && registration->guestData != nullptr)
        {
            data = registration->guestData;
            byteSize = registration->byteSize;
            return true;
        }
        BYTE* containerData = nullptr;
        lockedBuffer = resource->EmuIndexBuffer8;
        if(lockedBuffer == nullptr ||
           FAILED(EmuVshLockIndexBuffer(resource, &containerData, &byteSize)))
        {
            lockedBuffer = nullptr;
            return false;
        }
        data = containerData;
        return data != nullptr;
    }

    // Without SetIndices, DrawIndexedVertices takes a guest pointer.
    // With a bound buffer the same parameter is a byte offset.
    bool AcquireDraw(XTL::X_D3DIndexBuffer* resource, const WORD* indices, UINT count)
    {
        if(!count || count > (std::numeric_limits<UINT>::max)() / sizeof(WORD))
            return false;
        const UINT bytes = count * sizeof(WORD);
        if(resource)
        {
            const auto offset = reinterpret_cast<std::size_t>(indices);
            if(!Acquire(resource) || offset > byteSize || bytes > byteSize - offset)
                return false;
            data += offset;
        }
        else
        {
            data = reinterpret_cast<const BYTE*>(indices);
        }
        byteSize = bytes;
        return data && EmuD3DIsReadableRange(data, bytes);
    }

    void Release()
    {
        if(lockedBuffer != nullptr)
        {
            EmuVshUnlockIndexBuffer(lockedBuffer);
            lockedBuffer = nullptr;
        }
        data = nullptr;
        byteSize = 0;
    }
};

static HRESULT EmuVshGetViewport(XTL::D3DVIEWPORT8* viewport)
{
    // Backend mirror first (records every guest SetViewport); the host
    // d3d8 shadow remains the fallback for a never-programmed viewport.
    float recorded[6] = {};
    if(viewport != NULL &&
       cxbx::d3d8::HostBackendGetViewport(recorded))
    {
        viewport->X = static_cast<DWORD>(recorded[0]);
        viewport->Y = static_cast<DWORD>(recorded[1]);
        viewport->Width = static_cast<DWORD>(recorded[2]);
        viewport->Height = static_cast<DWORD>(recorded[3]);
        viewport->MinZ = recorded[4];
        viewport->MaxZ = recorded[5];
        return D3D_OK;
    }
    __try
    {
        return g_pD3DDevice8->GetViewport(viewport);
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        return D3DERR_INVALIDCALL;
    }
}

static HRESULT EmuVshDrawPrimitiveUp(XTL::D3DPRIMITIVETYPE primitiveType, UINT primitiveCount,
                                     EmuVshCpuVertex* vertices)
{
    LARGE_INTEGER fpStart;
    EmuFrameProfileStart(fpStart);
    XTL::VshShaderRegistry::CpuFallbackMetadata* metadata =
        XTL::VshShaderRegistry::Current();
    if(metadata != nullptr && !metadata->geometryLogged && vertices != nullptr)
    {
        const UINT vertexCount = EmuRecordedDrawVertexCount(primitiveType, primitiveCount);
        if(vertexCount != 0)
        {
            float minX = vertices[0].x;
            float maxX = vertices[0].x;
            float minY = vertices[0].y;
            float maxY = vertices[0].y;
            UINT visibleColors = 0;
            UINT visibleAlpha = 0;
            float minZ = vertices[0].z;
            float maxZ = vertices[0].z;
            float minU = vertices[0].texCoords[0][0];
            float maxU = vertices[0].texCoords[0][0];
            float minV = vertices[0].texCoords[0][1];
            float maxV = vertices[0].texCoords[0][1];
            for(UINT index = 0; index < vertexCount; ++index)
            {
                minX = (std::min)(minX, vertices[index].x);
                maxX = (std::max)(maxX, vertices[index].x);
                minY = (std::min)(minY, vertices[index].y);
                maxY = (std::max)(maxY, vertices[index].y);
                minZ = (std::min)(minZ, vertices[index].z);
                maxZ = (std::max)(maxZ, vertices[index].z);
                minU = (std::min)(minU, vertices[index].texCoords[0][0]);
                maxU = (std::max)(maxU, vertices[index].texCoords[0][0]);
                minV = (std::min)(minV, vertices[index].texCoords[0][1]);
                maxV = (std::max)(maxV, vertices[index].texCoords[0][1]);
                if((vertices[index].diffuse & 0x00FFFFFF) != 0)
                {
                    ++visibleColors;
                }
                if((vertices[index].diffuse & 0xFF000000) != 0)
                {
                    ++visibleAlpha;
                }
            }
            printf("VSH| cpu_geometry hash=%08X vertices=%u bounds=%.3f,%.3f,%.3f,%.3f "
                   "depth=%.6f,%.6f tex0=%.6f,%.6f,%.6f,%.6f "
                   "visible_colors=%u visible_alpha=%u diffuse=%08X\n",
                   static_cast<unsigned int>(metadata->hash), vertexCount,
                   minX, minY, maxX, maxY, minZ, maxZ, minU, minV, maxU, maxV,
                   visibleColors, visibleAlpha,
                   static_cast<unsigned int>(vertices[0].diffuse));
            DWORD zEnable = 0;
            DWORD zFunction = 0;
            DWORD cullMode = 0;
            DWORD alphaBlend = 0;
            DWORD alphaTest = 0;
            DWORD colorWrite = 0;
            UINT renderTargetWidth = 0;
            UINT renderTargetHeight = 0;
            bool drawsToBackBuffer = false;
            __try
            {
                // Backend mirror first; the device's state store is the
                // fallback for a state nothing has recorded yet.
                if(!cxbx::d3d8::HostBackendGetRenderState(XTL::D3DRS_ZENABLE, &zEnable))
                    g_pD3DDevice8->GetRenderState(XTL::D3DRS_ZENABLE, &zEnable);
                if(!cxbx::d3d8::HostBackendGetRenderState(XTL::D3DRS_ZFUNC, &zFunction))
                    g_pD3DDevice8->GetRenderState(XTL::D3DRS_ZFUNC, &zFunction);
                if(!cxbx::d3d8::HostBackendGetRenderState(XTL::D3DRS_CULLMODE, &cullMode))
                    g_pD3DDevice8->GetRenderState(XTL::D3DRS_CULLMODE, &cullMode);
                if(!cxbx::d3d8::HostBackendGetRenderState(XTL::D3DRS_ALPHABLENDENABLE, &alphaBlend))
                    g_pD3DDevice8->GetRenderState(XTL::D3DRS_ALPHABLENDENABLE, &alphaBlend);
                if(!cxbx::d3d8::HostBackendGetRenderState(XTL::D3DRS_ALPHATESTENABLE, &alphaTest))
                    g_pD3DDevice8->GetRenderState(XTL::D3DRS_ALPHATESTENABLE, &alphaTest);
                if(!cxbx::d3d8::HostBackendGetRenderState(XTL::D3DRS_COLORWRITEENABLE, &colorWrite))
                    g_pD3DDevice8->GetRenderState(XTL::D3DRS_COLORWRITEENABLE, &colorWrite);
                XTL::IDirect3DSurface8* renderTarget = nullptr;
                XTL::IDirect3DSurface8* backBuffer = nullptr;
                if(SUCCEEDED(g_pD3DDevice8->GetRenderTarget(&renderTarget)) &&
                   renderTarget != nullptr)
                {
                    XTL::D3DSURFACE_DESC description = {
                        XTL::D3DFMT_UNKNOWN, XTL::D3DRTYPE_SURFACE, 0,
                        XTL::D3DPOOL_DEFAULT, 0, XTL::D3DMULTISAMPLE_NONE, 0, 0
                    };
                    if(SUCCEEDED(renderTarget->GetDesc(&description)))
                    {
                        renderTargetWidth = description.Width;
                        renderTargetHeight = description.Height;
                    }
                    if(SUCCEEDED(g_pD3DDevice8->GetBackBuffer(
                           0, XTL::D3DBACKBUFFER_TYPE_MONO, &backBuffer)))
                    {
                        drawsToBackBuffer = renderTarget == backBuffer;
                    }
                }
                if(backBuffer != nullptr)
                {
                    backBuffer->Release();
                }
                if(renderTarget != nullptr)
                {
                    renderTarget->Release();
                }
            }
            __except(EXCEPTION_EXECUTE_HANDLER)
            {
            }
            printf("VSH| cpu_raster_state hash=%08X z=%lu zfunc=%lu cull=%lu blend=%lu "
                   "alpha_test=%lu color_write=%08lX rt=%ux%u backbuffer=%u\n",
                   static_cast<unsigned int>(metadata->hash), zEnable,
                   zFunction, cullMode, alphaBlend, alphaTest, colorWrite,
                   renderTargetWidth,
                   renderTargetHeight, drawsToBackBuffer ? 1u : 0u);
            fflush(stdout);
            metadata->geometryLogged = true;
        }
    }

    HRESULT result = D3DERR_INVALIDCALL;
    __try
    {
        if(metadata != nullptr && !metadata->materialLogged)
        {
            // The bindings live in the HLE (the device object is never told);
            // the references taken here are released below.
            XTL::IDirect3DBaseTexture8* stage0Texture = EmuBoundHostTexture(0);
            if(stage0Texture != nullptr)
            {
                stage0Texture->AddRef();
            }
            const bool stage0TextureBound = stage0Texture != nullptr;
            const bool stage0TextureHasData = EmuHostTextureHasData(stage0Texture);
            DWORD stage0TextureType = 0;
            DWORD stage0TextureFormat = 0;
            UINT stage0TextureWidth = 0;
            UINT stage0TextureHeight = 0;
            if(stage0Texture != nullptr)
            {
                stage0TextureType = static_cast<DWORD>(stage0Texture->GetType());
                if(stage0TextureType == XTL::D3DRTYPE_TEXTURE)
                {
                    XTL::D3DSURFACE_DESC description{};
                    if(SUCCEEDED(static_cast<XTL::IDirect3DTexture8*>(stage0Texture)
                                     ->GetLevelDesc(0, &description)))
                    {
                        stage0TextureFormat = static_cast<DWORD>(description.Format);
                        stage0TextureWidth = description.Width;
                        stage0TextureHeight = description.Height;
                    }
                }
            }
            DWORD stage3TextureType = 0;
            DWORD stage3TextureFormat = 0;
            UINT stage3TextureWidth = 0;
            UINT stage3TextureHeight = 0;
            XTL::IDirect3DBaseTexture8* stage3Texture = EmuBoundHostTexture(3);
            if(stage3Texture != nullptr)
            {
                stage3Texture->AddRef();
            }
            const bool stage3TextureBound = stage3Texture != nullptr;
            const bool stage3TextureHasData = EmuHostTextureHasData(stage3Texture);
            if(stage3Texture != nullptr)
            {
                stage3TextureType = static_cast<DWORD>(stage3Texture->GetType());
                if(stage3TextureType == XTL::D3DRTYPE_TEXTURE)
                {
                    XTL::D3DSURFACE_DESC description{};
                    if(SUCCEEDED(static_cast<XTL::IDirect3DTexture8*>(stage3Texture)
                                     ->GetLevelDesc(0, &description)))
                    {
                        stage3TextureFormat = static_cast<DWORD>(description.Format);
                        stage3TextureWidth = description.Width;
                        stage3TextureHeight = description.Height;
                    }
                }
                stage3Texture->Release();
            }
            if(stage0Texture != nullptr)
            {
                stage0Texture->Release();
            }
            DWORD texCoordIndexState = 0;
            const HRESULT texCoordIndexResult =
                cxbx::d3d8::HostBackendGetTextureStageState(
                    0, XTL::D3DTSS_TEXCOORDINDEX,
                    reinterpret_cast<unsigned long*>(&texCoordIndexState))
                    ? D3D_OK
                    : g_pD3DDevice8->GetTextureStageState(
                          0, XTL::D3DTSS_TEXCOORDINDEX, &texCoordIndexState);
            const DWORD texCoordIndex = texCoordIndexState & 0xFFFFu;
            bool texCoordsFinite = SUCCEEDED(texCoordIndexResult) && texCoordIndex < 4;
            bool texCoordsVary = false;
            const UINT vertexCount = EmuRecordedDrawVertexCount(primitiveType, primitiveCount);
            if(texCoordsFinite && vertices != nullptr && vertexCount != 0)
            {
                const float firstU = vertices[0].texCoords[texCoordIndex][0];
                const float firstV = vertices[0].texCoords[texCoordIndex][1];
                texCoordsFinite = std::isfinite(firstU) && std::isfinite(firstV);
                for(UINT index = 1; index < vertexCount && texCoordsFinite; ++index)
                {
                    const float u = vertices[index].texCoords[texCoordIndex][0];
                    const float v = vertices[index].texCoords[texCoordIndex][1];
                    texCoordsFinite = std::isfinite(u) && std::isfinite(v);
                    texCoordsVary = texCoordsVary || u != firstU || v != firstV;
                }
            }
            const bool stage0TextureUsable = cxbx::d3d::CpuFallbackTextureUsable(
                stage0TextureBound, static_cast<unsigned int>(texCoordIndex),
                texCoordsFinite, texCoordsVary, stage0TextureHasData);
            const cxbx::d3d::CpuFallbackMaterial material =
                cxbx::d3d::SelectCpuFallbackMaterial(false,
                                                     g_EmuCurrentPixelShaderHandle != 0,
                                                     stage0TextureUsable);
            printf("VSH| cpu_material hash=%08X pixel=%08lX stage0_texture=%u texcoord=%lu "
                   "texture_type=%lu texture_format=%lu texture_size=%ux%u "
                   "stage3_texture=%u stage3_type=%lu stage3_format=%lu "
                   "stage3_size=%ux%u stage3_data=%u "
                   "finite=%u varies=%u texture_data=%u mode=%s "
                   "combiner=%s\n",
                   static_cast<unsigned int>(metadata->hash),
                   g_EmuCurrentPixelShaderHandle, stage0TextureBound ? 1u : 0u, texCoordIndex,
                   stage0TextureType, stage0TextureFormat, stage0TextureWidth,
                   stage0TextureHeight,
                   stage3TextureBound ? 1u : 0u, stage3TextureType,
                   stage3TextureFormat, stage3TextureWidth, stage3TextureHeight,
                   stage3TextureHasData ? 1u : 0u,
                   texCoordsFinite ? 1u : 0u, texCoordsVary ? 1u : 0u,
                   stage0TextureHasData ? 1u : 0u,
                   material == cxbx::d3d::CpuFallbackMaterial::PreservePixelShader
                       ? "preserve_pixel_shader"
                   : material == cxbx::d3d::CpuFallbackMaterial::TextureModulate
                       ? "texture_modulate"
                       : "diffuse",
                   cxbx::d3d::PixelShaderFallbackName(EmuCurrentPixelShaderFallback()));
            fflush(stdout);
            metadata->materialLogged = true;
        }

        result = D3D_OK;
        if(cxbx::d3d8::HostBackendRenders())
        {
            // Programmable output bypasses the fixed-function texture
            // matrix. Registered linear images and AL8 font atlases use
            // texel coordinates. Keep q intact for projected sampling.
            for(UINT stage = 0; stage < EmuXboxTextureStageCount; ++stage)
            {
                const auto* linear = EmuLinearTextureLayout(g_EmuBoundHostTextures[stage]);
                if(!linear || (!linear->pGuestData && !linear->alphaLuminance) ||
                   !linear->dwWidth || !linear->dwHeight)
                    continue;
                const UINT count = EmuRecordedDrawVertexCount(primitiveType, primitiveCount);
                for(UINT i = 0; i < count; ++i)
                {
                    vertices[i].texCoords[stage][0] /= static_cast<float>(linear->dwWidth);
                    vertices[i].texCoords[stage][1] /= static_cast<float>(linear->dwHeight);
                }
            }
            // Vulkan divides PROJECT2D/3D coordinates after interpolation.
            // Keep the original q for live draws and push-buffer replay.
            cxbx::d3d8::HostBackendDrawUP(
                primitiveType, primitiveCount, vertices,
                sizeof(EmuVshCpuVertex), 20, 28 /*texCoords[0]*/, 4,
                offsetof(EmuVshCpuVertex, fogValue), offsetof(EmuVshCpuVertex, specular));
            result = D3D_OK;
        }
        if(SUCCEEDED(result))
        {
            // This draw is submitted to the current backbuffer immediately. Static
            // push-buffer recording keeps its own copy for future RunPushBuffer calls;
            // replaying every CPU fallback draw again at Present would move it after
            // later UI draws and cover title logos or text.
            EmuRecordPushBufferDraw(primitiveType, primitiveCount, vertices,
                                    sizeof(EmuVshCpuVertex));

            // Diagnostic (CXBX_D3D_DUMP_DRAWS): dump the render target this
            // CPU-fallback draw landed in. Render-to-texture world passes go
            // through this path, so the currently bound target here is the
            // title's 512x512 RT (not the swap back buffer the standard
            // EmuD3DDrawPost hook sees) -- this tells a black RT (world never
            // rendered) from a black sample (RT has the world but the later
            // sampling pass reads the wrong/stale host texture).
            static int s_CpuRtDumpEnabled = -1;
            if(s_CpuRtDumpEnabled < 0)
            {
                char value[8] = {};
                s_CpuRtDumpEnabled =
                    EmuD3DReadEnvironment("CXBX_D3D_DUMP_DRAWS", value, sizeof(value)) ? 1 : 0;
            }
            static LONG s_CpuRtDumpIndex = 0;
            if(s_CpuRtDumpEnabled == 1 && s_CpuRtDumpIndex < 128)
            {
                char file[64];
                snprintf(file, sizeof(file), "cpu_f%05lu_%04ld_rt.bmp",
                         static_cast<unsigned long>(g_D3DDebugFrame),
                         static_cast<long>(s_CpuRtDumpIndex));
                char rtPath[MAX_PATH * 2];
                EmuD3DDebugDumpPath(rtPath, sizeof(rtPath), "cxbx_rt", file);
                if(EmuD3DDumpCurrentRenderTarget(rtPath))
                {
                    printf("VSH| cpu_rt_dump %s\n", rtPath);
                    fflush(stdout);
                }
                s_CpuRtDumpIndex++;
            }
        }
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        result = D3DERR_INVALIDCALL;
    }

    double elapsed = 0;
    EmuFrameProfileAccumulate(elapsed, fpStart);
    g_FrameProfile.cpuDrawNs += elapsed;
    g_FrameProfile.costs.submitNs += elapsed;
    return result;
}

static float EmuVshGetDefaultPointSize()
{
    DWORD encodedPointSize = 0;
    __try
    {
        g_pD3DDevice8->GetRenderState(XTL::D3DRS_POINTSIZE, &encodedPointSize);
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        encodedPointSize = 0;
    }
    float pointSize = 1.0f;
    std::memcpy(&pointSize, &encodedPointSize, sizeof(pointSize));
    return XTL::VshDiagnostics::ClampPointSize(pointSize, 1.0f, g_D3DCaps.MaxPointSize);
}

static void EmuVshLogCpuDraw(const char* api, XTL::X_D3DPRIMITIVETYPE primitiveType,
                             UINT vertexCount, bool rendered, const char* reason)
{
    XTL::VshShaderRegistry::CpuFallbackMetadata* metadata =
        XTL::VshShaderRegistry::Current();
    if(metadata == nullptr)
    {
        return;
    }
    bool& logged = rendered ? metadata->drawLogged : metadata->rejectionLogged;
    if(logged)
    {
        return;
    }
    if(!rendered && EmuD3DDrawTraceEnabled() && g_D3DDebugDrawIndex &&
       std::strcmp(reason, "invalid_primitive") != 0)
        printf("DRAWFAIL| frame=%lu draw=%lu api=%s reason=%s hash=%08X\n",
               g_D3DDebugFrame, g_D3DDebugDrawIndex - 1, api, reason, metadata->hash);
    printf("VSH| cpu_draw hash=%08X api=%s vertices=%u primitive=%lu result=%s reason=%s\n",
           static_cast<unsigned int>(metadata->hash), api, vertexCount,
           static_cast<unsigned long>(primitiveType), rendered ? "success" : "rejected", reason);
    fflush(stdout);
    logged = true;
}

static bool EmuVshTransformCpuVertices(const XTL::VshDiagnostics::VertexStreamView* streams,
                                       std::size_t streamCount, const std::uint32_t* indices,
                                       UINT indexBase, UINT vertexCount,
                                       std::vector<EmuVshCpuVertex>& output)
{
    LARGE_INTEGER transformStart;
    EmuFrameProfileStart(transformStart);
    XTL::VshShaderRegistry::CpuFallbackMetadata* metadata =
        XTL::VshShaderRegistry::Current();
    if(metadata == nullptr || vertexCount == 0 || vertexCount > 65536)
    {
        return false;
    }

    XTL::D3DVIEWPORT8 viewport{};
    if(FAILED(EmuVshGetViewport(&viewport)))
    {
        return false;
    }

    const float defaultPointSize = EmuVshGetDefaultPointSize();
    const XTL::VshDiagnostics::ShaderWordView xboxDeclaration = {
        metadata->declaration.data(),
        metadata->declarationTokenCount,
    };

    const XTL::VshDiagnostics::ShaderWordView xboxFunction = {
        metadata->function.data(),
        1 + metadata->instructionCount * 4,
    };
    std::array<float, 192 * 4> shaderConstants{};
    const std::span<const float> constants = XTL::VshCpuDeviceState::Constants();
    if(!XTL::VshDiagnostics::ApplyXboxDeclarationConstants(
           xboxDeclaration, constants.data(),
           shaderConstants.data(), shaderConstants.size()))
    {
        return false;
    }
    XTL::VshDiagnostics::VertexDecoder decoder;
    if(!decoder.Prepare(xboxDeclaration, { streams, streamCount }))
        return false;
    output.resize(vertexCount);

    // Indexed draws repeat vertices across adjacent triangles. The CPU fallback
    // must still emit the original index order for clipping and rasterization,
    // but decoding and executing the vertex program once per source vertex
    // avoids multiplying its cost by the triangle count.
    constexpr UINT EmuVshCpuIndexCacheSize = 65536;
    static thread_local std::vector<UINT> firstOutput(EmuVshCpuIndexCacheSize);
    static thread_local std::vector<ULONG> transformedVertexGenerations(EmuVshCpuIndexCacheSize);
    static thread_local ULONG transformedVertexGeneration = 0;
    if(indices != nullptr)
    {
        ++transformedVertexGeneration;
        if(transformedVertexGeneration == 0)
        {
            std::fill(transformedVertexGenerations.begin(), transformedVertexGenerations.end(), 0);
            transformedVertexGeneration = 1;
        }
    }

    using Input = std::array<float, 16 * 4>;
    const float maxPointSize = g_D3DCaps.MaxPointSize;
    using ShaderOutput = XTL::VshDiagnostics::VertexShaderOutput;
    const auto project = [&](const ShaderOutput& result, UINT outputIndex)
    {
        const auto& position = result.position;
        const auto& colors = result.colors;
        const auto& texCoords = result.texCoords;
        const auto& rasterOutputs = result.raster;
        EmuVshCpuVertex& vertex = output[outputIndex];
        std::copy(std::begin(position), std::end(position), vertex.clipPosition);
        if(metadata->screenPosition && viewport.Width && viewport.Height)
        {
            XTL::VshDiagnostics::ScreenToClipPosition(
                vertex.clipPosition, static_cast<float>(viewport.X), static_cast<float>(viewport.Y),
                static_cast<float>(viewport.Width), static_cast<float>(viewport.Height),
                viewport.MinZ, viewport.MaxZ);
        }
        std::copy(&colors[0], &colors[4], vertex.diffuseComponents);
        std::copy(&colors[4], &colors[8], vertex.specularComponents);
        vertex.fogValue = XTL::VshDiagnostics::SelectRasterOutput(
            rasterOutputs.fog, rasterOutputs.fogWriteMask, 1.0f);
        const float pointSize = XTL::VshDiagnostics::SelectRasterOutput(
            rasterOutputs.pointSize, rasterOutputs.pointSizeWriteMask, defaultPointSize);
        vertex.pointSize = XTL::VshDiagnostics::ClampPointSize(
            pointSize, defaultPointSize, maxPointSize);
        for(std::size_t texCoord = 0; texCoord < 4; ++texCoord)
        {
            std::copy(&texCoords[texCoord * 4], &texCoords[texCoord * 4 + 4],
                      vertex.texCoords[texCoord]);
        }
        EmuVshProjectCpuVertex(vertex, viewport);
    };

    // Decode guest memory on the submitting thread. Workers receive only
    // host-owned inputs. Each group writes to distinct original draw indices.
    struct Invocation
    {
        Input input;
        UINT outputIndex;
    };
    struct Group
    {
        Invocation vertices[8];
        UINT count;
    };
    constexpr UINT batchSize = 1024;
    constexpr UINT parallelThreshold = 256;
    static const bool scalar = EmuD3DEnvironmentEnabled("CXBX_VSH_SCALAR");
    static const UINT width = !scalar && XTL::VshDiagnostics::WideVertexGroupsEnabled() ? 8u : 4u;
    static thread_local std::vector<Group> batch(batchSize / width);
    UINT pending = 0;
    UINT executed = 0;
    double executeNs = 0;
    const auto flush = [&]()
    {
        const auto run = [&](const Group& item) noexcept
        {
            // Classification can allocate on a worker's first use.
            try
            {
                const auto& group = item.vertices;
                const auto count = item.count;
                if(!scalar && count >= 2)
                {
                    const auto execute = [&]<UINT lanes>()
                    {
                        const float* inputs[lanes]{};
                        for(UINT i = 0; i < count; ++i)
                            inputs[i] = group[i].input.data();
                        // Repeat a valid input for inactive lanes. Only the
                        // active prefix has an output index or is projected.
                        for(UINT i = count; i < lanes; ++i)
                            inputs[i] = inputs[0];
                        ShaderOutput results[lanes];
                        if(!XTL::VshDiagnostics::ExecuteXboxVertexShaderGroup(
                               xboxFunction, shaderConstants.data(), inputs, results))
                            return false;
                        for(UINT i = 0; i < count; ++i)
                            project(results[i], group[i].outputIndex);
                        return true;
                    };
                    return count > 4 ? execute.operator()<8>() : execute.operator()<4>();
                }
                else
                {
                    for(UINT i = 0; i < count; ++i)
                    {
                        ShaderOutput result;
                        if(!XTL::VshDiagnostics::ExecuteXboxVertexShader(
                               xboxFunction, shaderConstants.data(), group[i].input.data(),
                               result.position, result.colors, 8, result.texCoords, 16, &result.raster))
                            return false;
                        project(result, group[i].outputIndex);
                    }
                }
                return true;
            }
            catch(...)
            {
                return false;
            }
        };
        const auto end = batch.cbegin() + static_cast<std::ptrdiff_t>((pending + width - 1) / width);
        LARGE_INTEGER start;
        if(g_FrameProfile.enabled)
        {
            QueryPerformanceCounter(&start);
            executed += pending;
        }
        const bool ok = pending < parallelThreshold
                            ? std::all_of(batch.cbegin(), end, run)
                            : std::all_of(std::execution::par, batch.cbegin(), end, run);
        if(g_FrameProfile.enabled)
            EmuFrameProfileAccumulate(executeNs, start);
        pending = 0;
        return ok;
    };

    Input firstInputs{};
    for(UINT outputIndex = 0; outputIndex < vertexCount; ++outputIndex)
    {
        const UINT relativeIndex = indices == nullptr ? outputIndex : indices[outputIndex];
        if(relativeIndex < indexBase)
        {
            return false;
        }
        if(indices != nullptr && relativeIndex < EmuVshCpuIndexCacheSize)
        {
            if(transformedVertexGenerations[relativeIndex] == transformedVertexGeneration)
            {
                continue;
            }
            firstOutput[relativeIndex] = outputIndex;
            transformedVertexGenerations[relativeIndex] = transformedVertexGeneration;
        }

        auto& group = batch[pending / width];
        group.count = pending % width + 1;
        Invocation& invocation = group.vertices[pending % width];
        ++pending;
        invocation.outputIndex = outputIndex;
        if(!decoder.Decode(relativeIndex - indexBase, invocation.input))
        {
            return false;
        }
        if(outputIndex == 0)
        {
            firstInputs = invocation.input;
        }
        if(pending == batchSize && !flush())
        {
            return false;
        }
    }
    if(!flush())
    {
        return false;
    }
    if(indices != nullptr)
    {
        for(UINT i = 0; i < vertexCount; ++i)
        {
            const UINT index = indices[i];
            if(index < EmuVshCpuIndexCacheSize && firstOutput[index] != i)
            {
                output[i] = output[firstOutput[index]];
            }
        }
    }

    if(vertexCount >= 3 &&
       !metadata->collapseCaptureLogged)
    {
        float minX = output[0].x;
        float maxX = output[0].x;
        float minY = output[0].y;
        float maxY = output[0].y;
        for(UINT index = 1; index < vertexCount; ++index)
        {
            minX = (std::min)(minX, output[index].x);
            maxX = (std::max)(maxX, output[index].x);
            minY = (std::min)(minY, output[index].y);
            maxY = (std::max)(maxY, output[index].y);
        }
        // A non-degenerate shader can still put the entire mesh outside
        // the clip volume. Capture its inputs before clipping loses them.
        static const bool captureFirstDraw = EmuD3DEnvironmentEnabled("CXBX_VSH_DRAW_CAPTURE");
        const bool collapsed = maxX - minX <= 1.0e-4f && maxY - minY <= 1.0e-4f;
        if(collapsed || (captureFirstDraw && !metadata->drawLogged))
        {
            try
            {
                const XTL::VshDiagnostics::TranslationCapture capture = {
                    xboxFunction,
                    {},
                    xboxDeclaration,
                    {},
                    collapsed ? "collapsed_geometry" : "first_draw",
                    shaderConstants.data(),
                    shaderConstants.size(),
                    firstInputs.data(),
                    firstInputs.size(),
                    "decoded_vertex_0",
                };
                XTL::VshDiagnostics::DumpReplayCapture(stdout, capture);
            }
            catch(...)
            {
                EmuWarning("VshDecoder: draw capture raised a host exception");
            }
            metadata->collapseCaptureLogged = collapsed;
        }
    }
    if(g_FrameProfile.enabled)
    {
        double elapsed = 0;
        EmuFrameProfileAccumulate(elapsed, transformStart);
        g_FrameProfile.shaderVertices += executed;
        auto& shaders = g_FrameProfile.shaders;
        auto slot = std::find_if(shaders.begin(), shaders.end(), [&](const EmuShaderCosts& entry)
                                 { return !entry.draws || entry.hash == metadata->hash; });
        if(slot != shaders.end())
        {
            slot->hash = metadata->hash;
            ++slot->draws;
            slot->changes += g_FrameProfile.lastShader != metadata->hash;
            slot->vertices += executed;
            slot->tail += executed % 4;
            slot->transformNs += elapsed;
            slot->executeNs += executeNs;
        }
        else
            ++g_FrameProfile.otherShaders;
        g_FrameProfile.lastShader = metadata->hash;
        g_FrameProfile.transformNs += elapsed;
        g_FrameProfile.swapTransformNs += elapsed;
        if(elapsed > g_FrameProfile.longestTransformNs)
        {
            g_FrameProfile.longestTransformNs = elapsed;
            g_FrameProfile.longestShader = metadata->hash;
        }
    }
    return true;
}

static bool EmuVshExpandCpuQuadTopology(bool quadList, XTL::D3DPRIMITIVETYPE& primitiveType,
                                        UINT& primitiveCount, UINT& vertexCount,
                                        const std::uint32_t*& indices,
                                        std::vector<std::uint32_t>& expandedIndices)
{
    if(!quadList)
    {
        return true;
    }
    if(!XTL::VshDiagnostics::ExpandQuadListIndices(indices, vertexCount, expandedIndices) ||
       expandedIndices.size() > 65536)
    {
        return false;
    }
    indices = expandedIndices.data();
    vertexCount = static_cast<UINT>(expandedIndices.size());
    primitiveType = XTL::D3DPT_TRIANGLELIST;
    primitiveCount = vertexCount / 3;
    return true;
}

// streamZeroData, when given, replaces the stream-0 device binding with the
// caller's user-memory block (DrawIndexedVerticesUP); streams 1..15 keep
// their bindings.
static bool EmuVshDrawCpuBound(bool quadList, XTL::D3DPRIMITIVETYPE primitiveType,
                               UINT primitiveCount, UINT firstVertex, UINT vertexCount,
                               const std::uint32_t* indices,
                               const void* streamZeroData = nullptr,
                               std::size_t streamZeroBytes = 0,
                               UINT streamZeroStride = 0)
{
    XTL::VshDiagnostics::VertexDrawRange range{};
    if(!XTL::VshDiagnostics::GetVertexDrawRange(firstVertex, vertexCount, indices, range))
        return false;
    std::vector<std::uint32_t> expandedIndices;
    if(!EmuVshExpandCpuQuadTopology(quadList, primitiveType, primitiveCount, vertexCount,
                                    indices, expandedIndices))
    {
        return false;
    }
    const auto* metadata = XTL::VshShaderRegistry::Current();
    std::array<std::size_t, 16> widths{};
    if(!metadata || !vertexCount || vertexCount > 65536 ||
       !XTL::VshDiagnostics::VertexStreamWidths(
           { metadata->declaration.data(), metadata->declarationTokenCount }, widths))
        return false;

    // All streams use the same source range. Keep small guest copies alive
    // through projection and retain the original indices for clipping.
    std::array<std::vector<BYTE>, 16> copies;
    std::array<EmuVshLockedStream, 16> locked{};
    EmuVshLockedStreamsGuard lockedStreamsGuard(locked);
    std::array<XTL::VshDiagnostics::VertexStreamView, 16> streams{};
    bool lockedAll = true;
    for(std::size_t stream = 0; stream < streams.size(); ++stream)
    {
        if(!widths[stream])
            continue;
        if(stream == 0 && streamZeroData != nullptr)
        {
            streams[0] = { streamZeroData, streamZeroBytes, streamZeroStride };
            if(!XTL::VshDiagnostics::SelectVertexWindow(streams[0], range.first, range.count, widths[0]))
                return false;
            continue;
        }
        const XTL::VshCpuDeviceState::StreamBinding binding =
            XTL::VshCpuDeviceState::Stream(stream);
        XTL::X_D3DVertexBuffer* resource = binding.resource;
        if(resource == nullptr || binding.stride == 0)
        {
            continue;
        }
        const EmuRegisteredVertexBuffer* registration =
            EmuFindRegisteredVertexBuffer(resource);
        if(registration && registration->guestData)
        {
            auto& view = streams[stream];
            view = { registration->guestData, registration->byteSize, binding.stride };
            if(!XTL::VshDiagnostics::SelectVertexWindow(
                   view, range.first, range.count, widths[stream]))
                return false;
            if(view.byteSize <= 64 * 1024)
            {
                auto& copy = copies[stream];
                copy.resize(view.byteSize);
                if(!EmuD3DReadGuest(view.data, copy.data(), view.byteSize, EmuReadKind::Vertices))
                    return false;
                view.data = copy.data();
                continue;
            }
            if(EmuD3DIsReadableRange(view.data, static_cast<DWORD>(view.byteSize)))
                continue;
        }
        locked[stream].buffer = resource->EmuVertexBuffer8;
        if(locked[stream].buffer == nullptr ||
           FAILED(EmuVshLockVertexBuffer(resource, &locked[stream].data, &locked[stream].byteSize)))
        {
            lockedAll = false;
            break;
        }
        streams[stream] = {
            locked[stream].data,
            locked[stream].byteSize,
            binding.stride,
        };
        if(!XTL::VshDiagnostics::SelectVertexWindow(
               streams[stream], range.first, range.count, widths[stream]))
            return false;
    }

    std::vector<EmuVshCpuVertex> vertices;
    bool transformed = false;
    if(lockedAll)
    {
        transformed = EmuVshTransformCpuVertices(streams.data(), streams.size(), indices,
                                                 range.indexBase, vertexCount, vertices);
    }
    lockedStreamsGuard.Unlock();
    if(!transformed || !EmuVshClipCpuTriangles(primitiveType, primitiveCount, vertices))
    {
        return false;
    }
    return vertices.empty() ||
           SUCCEEDED(EmuVshDrawPrimitiveUp(primitiveType, primitiveCount, vertices.data()));
}

static bool EmuVshDrawCpuUp(bool quadList, XTL::D3DPRIMITIVETYPE primitiveType,
                            UINT primitiveCount, UINT vertexCount, const void* data, UINT stride)
{
    const UINT sourceVertexCount = vertexCount;
    if(data == nullptr || stride == 0 ||
       sourceVertexCount > (std::numeric_limits<std::size_t>::max)() / stride)
    {
        return false;
    }
    const std::uint32_t* indices = nullptr;
    std::vector<std::uint32_t> expandedIndices;
    if(!EmuVshExpandCpuQuadTopology(quadList, primitiveType, primitiveCount, vertexCount,
                                    indices, expandedIndices))
    {
        return false;
    }
    std::array<XTL::VshDiagnostics::VertexStreamView, 16> streams{};
    streams[0] = { data, static_cast<std::size_t>(sourceVertexCount) * stride, stride };
    std::vector<EmuVshCpuVertex> vertices;
    if(!EmuVshTransformCpuVertices(streams.data(), streams.size(), indices, 0, vertexCount,
                                   vertices) ||
       !EmuVshClipCpuTriangles(primitiveType, primitiveCount, vertices))
    {
        return false;
    }
    return vertices.empty() ||
           SUCCEEDED(EmuVshDrawPrimitiveUp(primitiveType, primitiveCount, vertices.data()));
}

static bool EmuVshTryDrawCpuBound(bool quadList, XTL::D3DPRIMITIVETYPE primitiveType,
                                  UINT primitiveCount, UINT firstVertex, UINT vertexCount,
                                  const std::uint32_t* indices)
{
    EmuDrawTimer timer(g_FrameProfile.costs.draws);
    try
    {
        return EmuVshDrawCpuBound(quadList, primitiveType, primitiveCount,
                                  firstVertex, vertexCount, indices);
    }
    catch(...)
    {
        return false;
    }
}

static bool EmuVshTryDrawCpuUp(bool quadList, XTL::D3DPRIMITIVETYPE primitiveType,
                               UINT primitiveCount, UINT vertexCount, const void* data, UINT stride)
{
    EmuDrawTimer timer(g_FrameProfile.costs.draws);
    try
    {
        return EmuVshDrawCpuUp(quadList, primitiveType, primitiveCount, vertexCount, data, stride);
    }
    catch(...)
    {
        return false;
    }
}

static bool EmuVshTryDrawCpuIndexed(bool quadList, XTL::D3DPRIMITIVETYPE primitiveType,
                                    UINT primitiveCount, UINT vertexCount, const WORD* indexData)
{
    EmuDrawTimer timer(g_FrameProfile.costs.draws);
    EmuD3DIndexBytes indexBytes;
    try
    {
        const XTL::VshCpuDeviceState::IndexBinding binding =
            XTL::VshCpuDeviceState::IndexBuffer();
        if(vertexCount > 65536 || !indexBytes.AcquireDraw(binding.resource, indexData, vertexCount))
        {
            indexBytes.Release();
            return false;
        }
        std::vector<std::uint32_t> indices(vertexCount);
        for(UINT index = 0; index < vertexCount; ++index)
        {
            WORD value = 0;
            std::memcpy(&value, indexBytes.data + index * sizeof(WORD), sizeof(value));
            indices[index] = value;
        }
        // Released before the draw, as the container lock always was.
        indexBytes.Release();
        return EmuVshDrawCpuBound(quadList, primitiveType, primitiveCount,
                                  binding.baseVertex, vertexCount, indices.data());
    }
    catch(...)
    {
        indexBytes.Release();
        return false;
    }
}

// DrawIndexedVerticesUP under the CPU vertex-shader fallback: the indices
// and stream 0 come from the caller's user memory instead of the bound
// buffers. The Xbox call carries no vertex range, so the stream-0 span is
// derived from the largest index drawn.
static bool EmuVshTryDrawCpuIndexedUp(bool quadList, XTL::D3DPRIMITIVETYPE primitiveType,
                                      UINT primitiveCount, UINT indexCount,
                                      const void* indexData, const void* data, UINT stride)
{
    EmuDrawTimer timer(g_FrameProfile.costs.draws);
    if(indexData == nullptr || data == nullptr || stride == 0)
    {
        return false;
    }
    if(indexCount == 0)
    {
        return true;
    }
    const std::size_t indexBytes =
        static_cast<std::size_t>(indexCount) * sizeof(WORD);
    if(indexBytes > (std::numeric_limits<DWORD>::max)() ||
       !EmuD3DIsReadableRange(indexData, static_cast<DWORD>(indexBytes)))
    {
        return false;
    }
    std::vector<std::uint32_t> indices(indexCount);
    std::size_t maxIndex = 0;
    for(UINT index = 0; index < indexCount; ++index)
    {
        WORD value = 0;
        std::memcpy(&value, static_cast<const BYTE*>(indexData) + index * sizeof(WORD),
                    sizeof(value));
        indices[index] = value;
        if(value > maxIndex)
        {
            maxIndex = value;
        }
    }
    const std::size_t streamZeroBytes = (maxIndex + 1) * stride;
    if(streamZeroBytes > (std::numeric_limits<DWORD>::max)() ||
       !EmuD3DIsReadableRange(data, static_cast<DWORD>(streamZeroBytes)))
    {
        return false;
    }
    try
    {
        return EmuVshDrawCpuBound(quadList, primitiveType, primitiveCount, 0, indexCount,
                                  indices.data(), data, streamZeroBytes, stride);
    }
    catch(...)
    {
        return false;
    }
}

static bool EmuVshIsValidPrimitiveType(XTL::X_D3DPRIMITIVETYPE primitiveType)
{
    return static_cast<DWORD>(primitiveType) < 11;
}

// The CPU vertex block one fixed-function draw hands the backend, in its
// vertex layout (see HostBackendDrawUP): position (x, y, z, rhw) at 0, the
// diffuse colour, then texcoord set 0.
struct EmuD3DDrawBlock
{
    const BYTE* data = nullptr;
    UINT stride = 0;
    unsigned int diffuseOffset = 0xFFFFFFFFu;
    unsigned int texCoordOffset = 0xFFFFFFFFu;
    unsigned int texCoordSets = 0;
    unsigned int spriteSizeOffset = 0xFFFFFFFFu;
};

// Why a draw reached the fixed-function branch with nothing to draw: the
// bound vertex shader has no executor (the FVF is 0 then), or the FVF
// carries no position this path takes.
static const char* EmuD3DFixedFunctionRefusal()
{
    return g_EmuCurrentVertexShaderIsCustom
               ? "needs an executor for the bound vertex shader"
               : "requires XYZ or XYZRHW";
}

// The block of a pretransformed (XYZRHW) FVF stream, handed over as it
// stands.
static bool EmuD3DPretransformedBlock(const BYTE* data, UINT stride, EmuD3DDrawBlock& block)
{
    cxbx::d3d::FixedFunctionSource source{};
    if(!cxbx::d3d::FixedFunctionSourceLayout(g_EmuCurrentFvf, source) || source.Stride > stride)
    {
        EmuD3DReportRefusedDraw("Pretransformed draw", "invalid FVF or stride",
                                g_EmuCurrentFvf, 0, 0);
        return false;
    }
    block.data = data;
    block.stride = stride;
    block.diffuseOffset = source.DiffuseOffset;
    block.texCoordOffset = source.TexCoordOffset;
    block.texCoordSets = cxbx::d3d::FixedFunctionOutputStream(source).TexCoordSets;
    return true;
}

// Transforms vertexCount unlit fixed-function XYZ vertices (stride bytes
// apart) into the block the backend draws, through the composite
// WORLD*VIEW*PROJECTION and the live viewport. Xbox starts with
// fixed-function lighting disabled; a lit draw has no model yet. apiPath
// names the draw in refusals ("<call> under the Vulkan render path").
// False when the draw cannot be transformed -- every refusal is reported.
static bool EmuD3DTransformFixedFunction(const char* apiPath,
                                         const BYTE* vertices, UINT stride,
                                         UINT vertexCount,
                                         EmuD3DDrawBlock& block, bool pointList = false)
{
    // Position, diffuse, a four-float texcoord set and optional point diameter.
    static BYTE s_TransformedVertices[EMU_IM_MAXVERTS * 40];

    cxbx::d3d::FixedFunctionSource source = g_EmuFixedLayout;
    if(g_EmuCurrentVertexShaderIsCustom || g_pD3DDevice8 == NULL ||
       (!source.Stride && !cxbx::d3d::FixedFunctionUnlitSource(g_EmuCurrentFvf, source)))
    {
        EmuD3DReportRefusedDraw(apiPath, EmuD3DFixedFunctionRefusal(),
                                g_EmuCurrentFvf, 0, vertexCount);
        return false;
    }

    DWORD lighting = 0;
    if(!cxbx::d3d8::HostBackendGetRenderState(XTL::D3DRS_LIGHTING,
                                              &lighting))
    {
        g_pD3DDevice8->GetRenderState(XTL::D3DRS_LIGHTING, &lighting);
    }
    if(lighting != 0)
    {
        static LONG litWarned = 0;
        if(InterlockedIncrement(&litWarned) <= 5)
        {
            EmuWarning("%s: fixed-function lighting is not modeled (fvf=0x%.08lX); "
                       "draw dropped",
                       apiPath, g_EmuCurrentFvf);
        }
        return false;
    }
    if(vertexCount > EMU_IM_MAXVERTS)
    {
        static LONG countWarned = 0;
        if(InterlockedIncrement(&countWarned) <= 5)
        {
            EmuWarning("%s: fixed-function transform rejected (count=%lu > %d)",
                       apiPath, static_cast<unsigned long>(vertexCount),
                       EMU_IM_MAXVERTS);
        }
        return false;
    }
    if(stride < source.Stride)
    {
        static LONG strideWarned = 0;
        if(InterlockedIncrement(&strideWarned) <= 5)
        {
            EmuWarning("%s: fixed-function vertex stride %lu is below the "
                       "FVF's %lu bytes; draw dropped",
                       apiPath, static_cast<unsigned long>(stride),
                       static_cast<unsigned long>(source.Stride));
        }
        return false;
    }
    const std::size_t sourceBytes =
        static_cast<std::size_t>(stride) * (vertexCount - 1) + source.Stride;
    if(sourceBytes > (std::numeric_limits<DWORD>::max)() ||
       !EmuD3DIsReadableRange(vertices, static_cast<DWORD>(sourceBytes)))
    {
        static LONG rangeWarned = 0;
        if(InterlockedIncrement(&rangeWarned) <= 5)
        {
            EmuWarning("%s: fixed-function vertex range at 0x%.08lX is not "
                       "readable; draw dropped",
                       apiPath, reinterpret_cast<unsigned long>(vertices));
        }
        return false;
    }

    // The host shadow carries the live guest transform and viewport state
    // (both forwarded on write). Backend mirror first (the
    // SetTransform/SetViewport forwards record); the device's state store
    // is the fallback.
    XTL::D3DMATRIX world = {};
    XTL::D3DMATRIX view = {};
    XTL::D3DMATRIX projection = {};
    XTL::D3DVIEWPORT8 viewport = {};
    constexpr DWORD WorldMatrix0 = 256; // PC D3DTS_WORLDMATRIX(0)
    if(!cxbx::d3d8::HostBackendGetTransform(
           WorldMatrix0, reinterpret_cast<float*>(&world)))
    {
        g_pD3DDevice8->GetTransform(
            static_cast<XTL::D3DTRANSFORMSTATETYPE>(WorldMatrix0), &world);
    }
    if(!cxbx::d3d8::HostBackendGetTransform(
           XTL::D3DTS_VIEW, reinterpret_cast<float*>(&view)))
    {
        g_pD3DDevice8->GetTransform(XTL::D3DTS_VIEW, &view);
    }
    if(!cxbx::d3d8::HostBackendGetTransform(
           XTL::D3DTS_PROJECTION, reinterpret_cast<float*>(&projection)))
    {
        g_pD3DDevice8->GetTransform(XTL::D3DTS_PROJECTION, &projection);
    }
    {
        float recordedViewport[6] = {};
        if(cxbx::d3d8::HostBackendGetViewport(recordedViewport))
        {
            viewport.X = static_cast<DWORD>(recordedViewport[0]);
            viewport.Y = static_cast<DWORD>(recordedViewport[1]);
            viewport.Width = static_cast<DWORD>(recordedViewport[2]);
            viewport.Height = static_cast<DWORD>(recordedViewport[3]);
            viewport.MinZ = recordedViewport[4];
            viewport.MaxZ = recordedViewport[5];
        }
        else
        {
            g_pD3DDevice8->GetViewport(&viewport);
        }
    }

    cxbx::d3d::FixedFunctionMatrix fixedWorld = {};
    cxbx::d3d::FixedFunctionMatrix fixedView = {};
    cxbx::d3d::FixedFunctionMatrix fixedProjection = {};
    memcpy(fixedWorld.M, world.m, sizeof(fixedWorld.M));
    memcpy(fixedView.M, view.m, sizeof(fixedView.M));
    memcpy(fixedProjection.M, projection.m, sizeof(fixedProjection.M));
    const cxbx::d3d::FixedFunctionMatrix composite =
        cxbx::d3d::FixedFunctionComposite(fixedWorld, fixedView,
                                          fixedProjection);
    const cxbx::d3d::FixedFunctionViewport fixedViewport = {
        static_cast<float>(viewport.X), static_cast<float>(viewport.Y),
        static_cast<float>(viewport.Width),
        static_cast<float>(viewport.Height), viewport.MinZ, viewport.MaxZ
    };

    const DWORD* states = XTL::EmuD3DDeferredRenderState;
    const bool sprites = pointList && states && states[26] == TRUE;
    cxbx::d3d::FixedFunctionPointSprite sprite;
    if(sprites)
    {
        // Deferred states 116..123 relative to FOGENABLE (92).
        const auto value = [states](unsigned int index, float fallback)
        {
            return states[index] == X_D3DRS_UNK ? fallback : std::bit_cast<float>(states[index]);
        };
        sprite.Size = value(24, 1.0f);
        sprite.Minimum = value(25, 1.0f);
        sprite.Maximum = value(31, 64.0f);
        sprite.Scale = states[27] == TRUE;
        sprite.A = value(28, 1.0f);
        sprite.B = value(29, 0.0f);
        sprite.C = value(30, 0.0f);
        const cxbx::d3d::FixedFunctionMatrix identity = {
            { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 }, { 0, 0, 0, 1 } }
        };
        sprite.WorldView = cxbx::d3d::FixedFunctionComposite(fixedWorld, fixedView, identity);
    }

    cxbx::d3d::FixedFunctionTransformResult result = {};
    if(!cxbx::d3d::FixedFunctionTransformVertices(
           composite, fixedViewport, source, stride, vertices, vertexCount,
           s_TransformedVertices, sizeof(s_TransformedVertices), result, sprites ? &sprite : nullptr))
    {
        return false;
    }
    if(result.Unusable != 0)
    {
        static LONG unusableWarned = 0;
        if(InterlockedIncrement(&unusableWarned) <= 5)
        {
            EmuWarning("%s: fixed-function transform parked %lu of %lu "
                       "vertices off screen (non-finite clip w)",
                       apiPath, static_cast<unsigned long>(result.Unusable),
                       static_cast<unsigned long>(vertexCount));
        }
    }

    if(sprites)
    {
        block.spriteSizeOffset = result.Stream.Stride - sizeof(float);
    }
    block.data = s_TransformedVertices;
    block.stride = result.Stream.Stride;
    block.diffuseOffset = result.Stream.DiffuseOffset;
    block.texCoordOffset = result.Stream.TexCoordOffset;
    block.texCoordSets = result.Stream.TexCoordSets;
    return true;
}

VOID WINAPI XTL::EmuIDirect3DDevice8_DrawVertices(
    X_D3DPRIMITIVETYPE PrimitiveType,
    UINT StartVertex,
    UINT VertexCount)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("DrawVertices");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_DrawVertices\n"
               "(\n"
               "   PrimitiveType       : 0x%.08X\n"
               "   StartVertex         : 0x%.08X\n"
               "   VertexCount         : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), PrimitiveType, StartVertex, VertexCount);
    }
#endif

    EmuUpdateDeferredStates();

    // A staged depth fill is ordinary memory on the Xbox: this draw must
    // see it.
    EmuApplyStagedDepthLocks();
    if(!EmuVshIsValidPrimitiveType(PrimitiveType))
    {
        EmuVshLogCpuDraw("DrawVertices", PrimitiveType, VertexCount, false, "invalid_primitive");
        EmuWarning("DrawVertices rejected invalid primitive type %lu", static_cast<unsigned long>(PrimitiveType));
        EmuSwapFS(); // XBox FS
        return;
    }

    if((DWORD)PrimitiveType == 0x03 || (DWORD)PrimitiveType == 0x09 || (DWORD)PrimitiveType == 0x10)
        printf("*Warning* unsupported PrimitiveType! (%d)\n", (DWORD)PrimitiveType);

    UINT PrimitiveCount = EmuD3DVertex2PrimitiveCount(PrimitiveType, VertexCount);

    // Convert from Xbox to PC enumeration
    D3DPRIMITIVETYPE PCPrimitiveType = EmuPrimitiveType(PrimitiveType);

    if(!EmuD3DDrawGate("DrawVertices", PCPrimitiveType, PrimitiveCount))
    {
        EmuSwapFS(); // XBox FS
        return;
    }

    if(XTL::VshShaderRegistry::Current() != nullptr)
    {
        const bool quadList = PrimitiveType == 8;
        const bool rendered = EmuVshTryDrawCpuBound(quadList, PCPrimitiveType, PrimitiveCount,
                                                    StartVertex, VertexCount, nullptr);
        if(!rendered)
        {
            EmuVshLogCpuDraw("DrawVertices", PrimitiveType, VertexCount, false,
                             quadList && VertexCount % 4 != 0
                                 ? "incomplete_quad_list"
                                 : "execution_failed");
            static LONG warningCount = 0;
            if(InterlockedIncrement(&warningCount) <= 5)
            {
                EmuWarning("VSH CPU fallback could not render DrawVertices");
            }
        }
        else
        {
            EmuVshLogCpuDraw("DrawVertices", PrimitiveType, VertexCount, true, "none");
            EmuD3DDrawPost();
        }
        EmuSwapFS(); // XBox FS
        return;
    }

    if(cxbx::d3d8::HostBackendRenders())
    {
        // Non-indexed VB draws: pull the stream-0 bytes (the Register
        // container first, the buffer lock as fallback) and hand the block
        // to the backend, mirroring DrawVerticesUP. An XYZRHW FVF is
        // already screen space; a fixed-function XYZ FVF is transformed
        // first.
        if(g_EmuCurrentVertexShaderIsCustom ||
           (g_EmuCurrentFvf & (D3DFVF_XYZ | D3DFVF_XYZRHW)) == 0)
        {
            EmuD3DReportRefusedDraw("DrawVertices under the Vulkan render path",
                                    EmuD3DFixedFunctionRefusal(),
                                    g_EmuCurrentFvf, (DWORD)PrimitiveType,
                                    VertexCount);
            EmuSwapFS(); // XBox FS
            return;
        }
        const XTL::VshCpuDeviceState::StreamBinding streamBinding =
            XTL::VshCpuDeviceState::Stream(0);
        if(streamBinding.resource == nullptr || streamBinding.stride == 0)
        {
            static LONG bindWarned = 0;
            if(InterlockedIncrement(&bindWarned) <= 5)
            {
                EmuWarning("DrawVertices under the Vulkan render path "
                           "requires a bound stream-0 vertex buffer");
            }
            EmuSwapFS(); // XBox FS
            return;
        }

        const EmuRegisteredVertexBuffer* registration =
            EmuFindRegisteredVertexBuffer(streamBinding.resource);
        const BYTE* vertexBytes = nullptr;
        UINT vertexByteSize = 0;
        XTL::IDirect3DVertexBuffer8* lockedVertexBuffer = nullptr;
        BYTE* lockedVertexData = nullptr;
        if(registration != nullptr && registration->guestData != nullptr &&
           EmuD3DIsReadableRange(registration->guestData,
                                 registration->byteSize))
        {
            vertexBytes = registration->guestData;
            vertexByteSize = registration->byteSize;
        }
        else
        {
            UINT lockSize = 0;
            if(FAILED(EmuVshLockVertexBuffer(streamBinding.resource,
                                             &lockedVertexData, &lockSize)))
            {
                EmuWarning("DrawVertices could not lock stream 0 under the "
                           "Vulkan render path");
                EmuSwapFS(); // XBox FS
                return;
            }
            lockedVertexBuffer = streamBinding.resource->EmuVertexBuffer8;
            vertexBytes = lockedVertexData;
            vertexByteSize = lockSize;
        }

        bool ready =
            StartVertex <= vertexByteSize / streamBinding.stride &&
            static_cast<std::size_t>(StartVertex) +
                    static_cast<std::size_t>(VertexCount) <=
                vertexByteSize / streamBinding.stride;

        // The drawn vertices as the backend takes them: as they stand, or
        // transformed from StartVertex into their own block.
        EmuD3DDrawBlock block;
        if(ready && (g_EmuCurrentFvf & D3DFVF_XYZRHW) != 0)
        {
            ready = EmuD3DPretransformedBlock(vertexBytes, streamBinding.stride, block);
        }
        UINT drawVertex = StartVertex;
        if(ready && (g_EmuCurrentFvf & D3DFVF_XYZRHW) == 0)
        {
            if(!EmuD3DTransformFixedFunction(
                   "DrawVertices under the Vulkan render path",
                   vertexBytes +
                       static_cast<std::size_t>(StartVertex) *
                           streamBinding.stride,
                   streamBinding.stride, VertexCount, block, PCPrimitiveType == D3DPT_POINTLIST))
            {
                if(lockedVertexData != nullptr)
                {
                    EmuVshUnlockVertexBuffer(lockedVertexBuffer);
                }
                EmuSwapFS(); // XBox FS
                return;
            }
            drawVertex = 0;
        }

        const BYTE* source =
            ready ? block.data + static_cast<std::size_t>(drawVertex) * block.stride : nullptr;
        const BYTE* drawData = nullptr;
        D3DPRIMITIVETYPE drawPrimitiveType = PCPrimitiveType;
        UINT drawPrimitiveCount = PrimitiveCount;
        if(ready && (DWORD)PrimitiveType == 8) // Quad list: expand to tris
        {
            if(VertexCount % 4 != 0 || VertexCount > EMU_IM_MAXVERTS ||
               block.stride > 64)
            {
                EmuWarning("DrawVertices quad expansion rejected "
                           "(stride=%lu count=%lu)",
                           static_cast<unsigned long>(block.stride),
                           static_cast<unsigned long>(VertexCount));
                if(lockedVertexData != nullptr)
                {
                    EmuVshUnlockVertexBuffer(lockedVertexBuffer);
                }
                EmuSwapFS(); // XBox FS
                return;
            }
            static BYTE s_VBQuadExpand[EMU_IM_MAXVERTS * 3 / 2 * 64];
            BYTE* dst = s_VBQuadExpand;
            static const UINT quadIndices[6] = { 0, 1, 2, 0, 2, 3 };
            for(UINT quad = 0; quad < VertexCount / 4; ++quad)
            {
                for(UINT k = 0; k < 6; ++k)
                {
                    memcpy(dst,
                           source + static_cast<std::size_t>(
                                        quad * 4 + quadIndices[k]) *
                                        block.stride,
                           block.stride);
                    dst += block.stride;
                }
            }
            drawData = s_VBQuadExpand;
            drawPrimitiveType = D3DPT_TRIANGLELIST;
            drawPrimitiveCount = VertexCount / 2;
        }
        else if(ready)
        {
            drawData = source;
        }

        if(drawData != nullptr)
        {
            cxbx::d3d8::HostBackendDrawUP(
                drawPrimitiveType, drawPrimitiveCount, drawData,
                block.stride, block.diffuseOffset, block.texCoordOffset,
                block.texCoordSets, 0xFFFFFFFFu, 0xFFFFFFFFu, block.spriteSizeOffset);
            EmuD3DDrawPost();
        }
        else
        {
            static LONG dropWarned = 0;
            if(InterlockedIncrement(&dropWarned) <= 5)
            {
                EmuWarning("DrawVertices dropped under the Vulkan render "
                           "path (unreadable vertex range)");
            }
        }

        if(lockedVertexData != nullptr)
        {
            EmuVshUnlockVertexBuffer(lockedVertexBuffer);
        }
        EmuSwapFS(); // XBox FS
        return;
    }

    // Nothing can consume the draw without the renderer.
    EmuD3DReportNoRenderer("DrawVertices");

    EmuSwapFS(); // XBox FS
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_DrawVerticesUP
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_DrawVerticesUP(
    X_D3DPRIMITIVETYPE PrimitiveType,
    UINT VertexCount,
    CONST PVOID pVertexStreamZeroData,
    UINT VertexStreamZeroStride)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("DrawVerticesUP");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_DrawVerticesUP\n"
               "(\n"
               "   PrimitiveType            : 0x%.08X\n"
               "   VertexCount              : 0x%.08X\n"
               "   pVertexStreamZeroData    : 0x%.08X\n"
               "   VertexStreamZeroStride   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), PrimitiveType, VertexCount, pVertexStreamZeroData,
               VertexStreamZeroStride);
    }
#endif

    EmuUpdateDeferredStates();

    // A staged depth fill is ordinary memory on the Xbox: this draw must
    // see it.
    EmuApplyStagedDepthLocks();
    if(!EmuVshIsValidPrimitiveType(PrimitiveType))
    {
        EmuVshLogCpuDraw("DrawVerticesUP", PrimitiveType, VertexCount, false, "invalid_primitive");
        EmuWarning("DrawVerticesUP rejected invalid primitive type %lu",
                   static_cast<unsigned long>(PrimitiveType));
        EmuSwapFS(); // XBox FS
        return;
    }

    if((DWORD)PrimitiveType == 0x03 || (DWORD)PrimitiveType == 0x09 || (DWORD)PrimitiveType == 0x10)
        printf("Unsupported PrimitiveType! (%d)\n", (DWORD)PrimitiveType);

    UINT PrimitiveCount = EmuD3DVertex2PrimitiveCount(PrimitiveType, VertexCount);

    // Convert from Xbox to PC enumeration
    D3DPRIMITIVETYPE PCPrimitiveType = EmuPrimitiveType(PrimitiveType);

    if(!EmuD3DDrawGate("DrawVerticesUP", PCPrimitiveType, PrimitiveCount))
    {
        EmuSwapFS(); // XBox FS
        return;
    }

    if(XTL::VshShaderRegistry::Current() != nullptr)
    {
        const bool quadList = PrimitiveType == 8;
        const bool rendered = EmuVshTryDrawCpuUp(quadList, PCPrimitiveType, PrimitiveCount,
                                                 VertexCount, pVertexStreamZeroData,
                                                 VertexStreamZeroStride);
        if(!rendered)
        {
            EmuVshLogCpuDraw("DrawVerticesUP", PrimitiveType, VertexCount, false,
                             quadList && VertexCount % 4 != 0
                                 ? "incomplete_quad_list"
                                 : "execution_failed");
            static LONG warningCount = 0;
            if(InterlockedIncrement(&warningCount) <= 5)
            {
                EmuWarning("VSH CPU fallback could not render DrawVerticesUP");
            }
        }
        else
        {
            EmuVshLogCpuDraw("DrawVerticesUP", PrimitiveType, VertexCount, true, "none");
            EmuD3DDrawPost();
        }
        EmuSwapFS(); // XBox FS
        return;
    }

    if(cxbx::d3d8::HostBackendRenders())
    {
        // P2 render path: FVF draws go into the backend target. XYZRHW
        // streams (optional diffuse) feed the backend directly.
        // Fixed-function XYZ streams transform CPU-side through the
        // composite WORLD*VIEW*PROJECTION and the live viewport (Xbox
        // starts with fixed-function lighting disabled; lit FVF draws keep
        // the drop until lighting is modeled).
        if(g_EmuCurrentVertexShaderIsCustom ||
           (g_EmuCurrentFvf & (D3DFVF_XYZ | D3DFVF_XYZRHW)) == 0)
        {
            EmuD3DReportRefusedDraw("DrawVerticesUP under the Vulkan render path",
                                    EmuD3DFixedFunctionRefusal(),
                                    g_EmuCurrentFvf, (DWORD)PrimitiveType,
                                    VertexCount);
            EmuSwapFS(); // XBox FS
            return;
        }
        EmuD3DDrawBlock block;
        if((g_EmuCurrentFvf & D3DFVF_XYZRHW) != 0)
        {
            if(!EmuD3DPretransformedBlock(static_cast<const BYTE*>(pVertexStreamZeroData),
                                         VertexStreamZeroStride, block))
            {
                EmuSwapFS();
                return;
            }
        }
        else if(!EmuD3DTransformFixedFunction(
                    "DrawVerticesUP under the Vulkan render path",
                    static_cast<const BYTE*>(pVertexStreamZeroData),
                    VertexStreamZeroStride, VertexCount, block, PCPrimitiveType == D3DPT_POINTLIST))
        {
            EmuSwapFS(); // XBox FS
            return;
        }

        UINT DrawPrimitiveCount = PrimitiveCount;
        const void* DrawData = block.data;
        if(PrimitiveType == 8) // quad list: expand each quad to two triangles
        {
            static unsigned char s_QuadExpand[EMU_IM_MAXVERTS * 3 / 2 * 64];
            if(block.stride > 64 ||
               VertexCount > EMU_IM_MAXVERTS ||
               VertexCount % 4 != 0)
            {
                EmuWarning("DrawVerticesUP quad expansion rejected "
                           "(stride=%lu count=%lu)",
                           static_cast<unsigned long>(block.stride),
                           static_cast<unsigned long>(VertexCount));
                EmuSwapFS(); // XBox FS
                return;
            }
            const unsigned char* src =
                static_cast<const unsigned char*>(DrawData);
            unsigned char* dst = s_QuadExpand;
            for(UINT quad = 0; quad < VertexCount / 4; ++quad)
            {
                static const UINT quadIndices[6] = { 0, 1, 2, 0, 2, 3 };
                for(UINT k = 0; k < 6; ++k)
                {
                    memcpy(dst, src + static_cast<size_t>(quad * 4 + quadIndices[k]) * block.stride,
                           block.stride);
                    dst += block.stride;
                }
            }
            DrawPrimitiveCount = VertexCount / 2; // 6 verts per quad -> 2 tris
            DrawData = s_QuadExpand;
        }
        cxbx::d3d8::HostBackendDrawUP(PCPrimitiveType, DrawPrimitiveCount,
                                      DrawData, block.stride,
                                      block.diffuseOffset,
                                      block.texCoordOffset,
                                      block.texCoordSets, 0xFFFFFFFFu, 0xFFFFFFFFu, block.spriteSizeOffset);
        EmuD3DDrawPost();
        EmuSwapFS(); // XBox FS
        return;
    }

    // Nothing can consume the draw without the renderer.
    EmuD3DReportNoRenderer("DrawVerticesUP");

    EmuSwapFS(); // XBox FS
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_DrawIndexedVerticesUP
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_DrawIndexedVerticesUP(
    X_D3DPRIMITIVETYPE PrimitiveType,
    UINT VertexCount,
    CONST PVOID pIndexData,
    CONST PVOID pVertexStreamZeroData,
    UINT VertexStreamZeroStride)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("DrawIndexedVerticesUP");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_DrawIndexedVerticesUP\n"
               "(\n"
               "   PrimitiveType            : 0x%.08X\n"
               "   VertexCount              : 0x%.08X\n"
               "   pIndexData               : 0x%.08X\n"
               "   pVertexStreamZeroData    : 0x%.08X\n"
               "   VertexStreamZeroStride   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), PrimitiveType, VertexCount, pIndexData,
               pVertexStreamZeroData, VertexStreamZeroStride);
    }
#endif

    EmuUpdateDeferredStates();

    // A staged depth fill is ordinary memory on the Xbox: this draw must
    // see it.
    EmuApplyStagedDepthLocks();
    if(!EmuVshIsValidPrimitiveType(PrimitiveType))
    {
        EmuWarning("DrawIndexedVerticesUP rejected invalid primitive type %lu",
                   static_cast<unsigned long>(PrimitiveType));
        EmuSwapFS(); // XBox FS
        return;
    }

    UINT PrimitiveCount = EmuD3DVertex2PrimitiveCount(PrimitiveType, VertexCount);
    D3DPRIMITIVETYPE PCPrimitiveType = EmuPrimitiveType(PrimitiveType);

    if(!EmuD3DDrawGate("DrawIndexedVerticesUP", PCPrimitiveType, PrimitiveCount))
    {
        EmuSwapFS(); // XBox FS
        return;
    }

    if(XTL::VshShaderRegistry::Current() != nullptr)
    {
        // CPU vertex-shader fallback: stream 0 is the caller's block and the
        // indices come from user memory rather than the bound index buffer.
        const bool rendered = EmuVshTryDrawCpuIndexedUp(
            PrimitiveType == 8, PCPrimitiveType, PrimitiveCount, VertexCount,
            pIndexData, pVertexStreamZeroData, VertexStreamZeroStride);
        EmuVshLogCpuDraw("DrawIndexedVerticesUP", PrimitiveType, VertexCount, rendered,
                         rendered ? "none" : "execution_failed");
        if(!rendered)
        {
            static LONG warningCount = 0;
            if(InterlockedIncrement(&warningCount) <= 5)
            {
                EmuWarning("VSH CPU fallback could not render DrawIndexedVerticesUP");
            }
        }
        else
        {
            EmuD3DDrawPost();
        }
        EmuSwapFS(); // XBox FS
        return;
    }

    if(VertexStreamZeroStride == 0)
    {
        EmuD3DReportRefusedDraw("DrawIndexedVerticesUP under the Vulkan render path",
                                "requires a vertex stride", g_EmuCurrentFvf,
                                (DWORD)PrimitiveType, VertexCount);
        EmuSwapFS(); // XBox FS
        return;
    }
    if(g_EmuCurrentVertexShaderIsCustom ||
       (g_EmuCurrentFvf & (D3DFVF_XYZ | D3DFVF_XYZRHW)) == 0)
    {
        EmuD3DReportRefusedDraw("DrawIndexedVerticesUP under the Vulkan render path",
                                EmuD3DFixedFunctionRefusal(), g_EmuCurrentFvf,
                                (DWORD)PrimitiveType, VertexCount);
        EmuSwapFS(); // XBox FS
        return;
    }

    // The indices and the stream-0 vertices are the caller's guest memory.
    // The Xbox call carries no vertex range: the span ends at the largest
    // index drawn.
    const std::size_t indexBytes =
        static_cast<std::size_t>(VertexCount) * sizeof(WORD);
    bool ready = VertexCount != 0 &&
                 indexBytes <= (std::numeric_limits<DWORD>::max)() &&
                 EmuD3DIsReadableRange(pIndexData,
                                       static_cast<DWORD>(indexBytes));
    const WORD* sourceIndices = static_cast<const WORD*>(pIndexData);
    UINT spanVertexCount = 0;
    if(ready)
    {
        for(UINT i = 0; i < VertexCount; ++i)
        {
            if(sourceIndices[i] + 1 > spanVertexCount)
            {
                spanVertexCount = sourceIndices[i] + 1;
            }
        }
        const std::size_t vertexBytes =
            static_cast<std::size_t>(spanVertexCount) * VertexStreamZeroStride;
        ready = vertexBytes <= (std::numeric_limits<DWORD>::max)() &&
                EmuD3DIsReadableRange(pVertexStreamZeroData,
                                      static_cast<DWORD>(vertexBytes));
    }

    // Quad list: expand each quad's four indices to two triangles.
    static WORD s_IndexedUpQuadExpand[EMU_IM_MAXVERTS * 3 / 2];
    const WORD* drawIndices = sourceIndices;
    UINT indexCount = VertexCount;
    UINT drawPrimitiveCount = PrimitiveCount;
    D3DPRIMITIVETYPE drawPrimitiveType = PCPrimitiveType;
    if(ready && (DWORD)PrimitiveType == 8)
    {
        if(VertexCount % 4 != 0 || VertexCount > EMU_IM_MAXVERTS)
        {
            ready = false;
        }
        else
        {
            static const WORD quadOrder[6] = { 0, 1, 2, 0, 2, 3 };
            for(UINT quad = 0; quad < VertexCount / 4; ++quad)
            {
                for(UINT k = 0; k < 6; ++k)
                {
                    s_IndexedUpQuadExpand[quad * 6 + k] =
                        sourceIndices[quad * 4 + quadOrder[k]];
                }
            }
            drawIndices = s_IndexedUpQuadExpand;
            indexCount = VertexCount / 4 * 6;
            drawPrimitiveCount = VertexCount / 2;
            drawPrimitiveType = D3DPT_TRIANGLELIST;
        }
    }

    if(!ready)
    {
        static LONG dropWarned = 0;
        if(InterlockedIncrement(&dropWarned) <= 5)
        {
            EmuWarning("DrawIndexedVerticesUP dropped (unreadable index or "
                       "vertex range, or an oversized quad list)");
        }
        EmuSwapFS(); // XBox FS
        return;
    }

    if(cxbx::d3d8::HostBackendRenders())
    {
        // Indexed user-pointer draws: the caller's vertex block, as it
        // stands when pretransformed or transformed first when it is a
        // fixed-function XYZ stream (the layout DrawIndexedVertices takes).
        EmuD3DDrawBlock block;
        if((g_EmuCurrentFvf & D3DFVF_XYZRHW) != 0)
        {
            if(!EmuD3DPretransformedBlock(static_cast<const BYTE*>(pVertexStreamZeroData),
                                         VertexStreamZeroStride, block))
            {
                EmuSwapFS();
                return;
            }
        }
        else if(!EmuD3DTransformFixedFunction(
               "DrawIndexedVerticesUP under the Vulkan render path",
               static_cast<const BYTE*>(pVertexStreamZeroData),
               VertexStreamZeroStride, spanVertexCount, block))
        {
            EmuSwapFS(); // XBox FS
            return;
        }
        cxbx::d3d8::HostBackendDrawIndexed(
            drawPrimitiveType, drawPrimitiveCount, block.data,
            spanVertexCount, block.stride, block.diffuseOffset,
            block.texCoordOffset, drawIndices, indexCount, 0,
            block.texCoordSets, 0xFFFFFFFFu);
        EmuD3DDrawPost();
        EmuSwapFS(); // XBox FS
        return;
    }

    // Nothing can consume the draw without the renderer.
    EmuD3DReportNoRenderer("DrawIndexedVerticesUP");

    EmuSwapFS(); // XBox FS
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_DrawIndexedVertices
// ******************************************************************
VOID WINAPI XTL::EmuIDirect3DDevice8_DrawIndexedVertices(
    X_D3DPRIMITIVETYPE PrimitiveType,
    UINT VertexCount,
    CONST PWORD pIndexData)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("DrawIndexedVertices");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_DrawIndexedVertices\n"
               "(\n"
               "   PrimitiveType       : 0x%.08X\n"
               "   VertexCount         : 0x%.08X\n"
               "   pIndexData          : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), PrimitiveType, VertexCount, pIndexData);
    }
#endif

    EmuUpdateDeferredStates();

    // A staged depth fill is ordinary memory on the Xbox: this draw must
    // see it.
    EmuApplyStagedDepthLocks();
    if(!EmuVshIsValidPrimitiveType(PrimitiveType))
    {
        EmuVshLogCpuDraw("DrawIndexedVertices", PrimitiveType, VertexCount, false, "invalid_primitive");
        EmuWarning("DrawIndexedVertices rejected invalid primitive type %lu",
                   static_cast<unsigned long>(PrimitiveType));
        EmuSwapFS(); // XBox FS
        return;
    }

    if((DWORD)PrimitiveType == 0x03 || (DWORD)PrimitiveType == 0x08 || (DWORD)PrimitiveType == 0x09 || (DWORD)PrimitiveType == 0x10)
        printf("*Warning* unsupported PrimitiveType! (%d)\n", (DWORD)PrimitiveType);

    UINT PrimitiveCount = EmuD3DVertex2PrimitiveCount(PrimitiveType, VertexCount);

    // Convert from Xbox to PC enumeration
    D3DPRIMITIVETYPE PCPrimitiveType = EmuPrimitiveType(PrimitiveType);

    if(!EmuD3DDrawGate("DrawIndexedVertices", PCPrimitiveType, PrimitiveCount))
    {
        EmuSwapFS(); // XBox FS
        return;
    }

    if(XTL::VshShaderRegistry::Current() != nullptr)
    {
        const bool quadList = PrimitiveType == 8;
        const bool rendered = EmuVshTryDrawCpuIndexed(quadList, PCPrimitiveType, PrimitiveCount,
                                                      VertexCount, pIndexData);
        if(!rendered)
        {
            EmuVshLogCpuDraw("DrawIndexedVertices", PrimitiveType, VertexCount, false,
                             quadList && VertexCount % 4 != 0
                                 ? "incomplete_quad_list"
                                 : "execution_failed");
            static LONG warningCount = 0;
            if(InterlockedIncrement(&warningCount) <= 5)
            {
                EmuWarning("VSH CPU fallback could not render DrawIndexedVertices");
            }
        }
        else
        {
            EmuVshLogCpuDraw("DrawIndexedVertices", PrimitiveType, VertexCount, true, "none");
            EmuD3DDrawPost();
        }
        EmuSwapFS(); // XBox FS
        return;
    }

    if(cxbx::d3d8::HostBackendRenders())
    {
        // Indexed draws under the Vulkan render path: pull the current
        // stream-0 and index-buffer bytes and hand the staging blocks to
        // the backend, mirroring DrawVerticesUP. An XYZRHW FVF is already
        // screen space; a fixed-function XYZ FVF is transformed first.
        if(g_EmuCurrentVertexShaderIsCustom ||
           (g_EmuCurrentFvf & (D3DFVF_XYZ | D3DFVF_XYZRHW)) == 0)
        {
            EmuD3DReportRefusedDraw("DrawIndexedVertices under the Vulkan render path",
                                    EmuD3DFixedFunctionRefusal(), g_EmuCurrentFvf,
                                    (DWORD)PrimitiveType, VertexCount);
            EmuSwapFS(); // XBox FS
            return;
        }
        const XTL::VshCpuDeviceState::StreamBinding streamBinding =
            XTL::VshCpuDeviceState::Stream(0);
        const XTL::VshCpuDeviceState::IndexBinding indexBinding =
            XTL::VshCpuDeviceState::IndexBuffer();
        if(streamBinding.resource == nullptr || streamBinding.stride == 0)
        {
            static LONG bindWarned = 0;
            if(InterlockedIncrement(&bindWarned) <= 5)
            {
                EmuWarning("DrawIndexedVertices under the Vulkan render path "
                           "requires a bound stream-0 vertex buffer");
            }
            EmuSwapFS(); // XBox FS
            return;
        }

        const EmuRegisteredVertexBuffer* registration =
            EmuFindRegisteredVertexBuffer(streamBinding.resource);
        const BYTE* vertexBytes = nullptr;
        UINT vertexByteSize = 0;
        XTL::IDirect3DVertexBuffer8* lockedVertexBuffer = nullptr;
        BYTE* lockedVertexData = nullptr;
        if(registration != nullptr && registration->guestData != nullptr &&
           EmuD3DIsReadableRange(registration->guestData,
                                 registration->byteSize))
        {
            vertexBytes = registration->guestData;
            vertexByteSize = registration->byteSize;
        }
        else
        {
            UINT lockSize = 0;
            if(FAILED(EmuVshLockVertexBuffer(streamBinding.resource,
                                             &lockedVertexData, &lockSize)))
            {
                EmuWarning("DrawIndexedVertices could not lock stream 0 "
                           "under the Vulkan render path");
                EmuSwapFS(); // XBox FS
                return;
            }
            lockedVertexBuffer = streamBinding.resource->EmuVertexBuffer8;
            vertexBytes = lockedVertexData;
            vertexByteSize = lockSize;
        }

        EmuD3DIndexBytes indexBytes;
        bool ready = indexBytes.AcquireDraw(indexBinding.resource, pIndexData, VertexCount);

        // Quad list: expand each quad's four indices to two triangles.
        static WORD s_IndexQuadExpand[EMU_IM_MAXVERTS * 3 / 2];
        const WORD* drawIndices = nullptr;
        UINT indexCount = VertexCount;
        UINT drawPrimitiveCount = PrimitiveCount;
        D3DPRIMITIVETYPE drawPrimitiveType = PCPrimitiveType;
        if(ready && (DWORD)PrimitiveType == 8)
        {
            if(VertexCount % 4 != 0 || VertexCount > EMU_IM_MAXVERTS)
            {
                ready = false;
            }
            else
            {
                for(UINT quad = 0; quad < VertexCount / 4; ++quad)
                {
                    static const WORD quadOrder[6] = { 0, 1, 2, 0, 2, 3 };
                    for(UINT k = 0; k < 6; ++k)
                    {
                        s_IndexQuadExpand[quad * 6 + k] = reinterpret_cast<const WORD*>(
                            indexBytes.data)[quad * 4 + quadOrder[k]];
                    }
                }
                drawIndices = s_IndexQuadExpand;
                indexCount = VertexCount / 4 * 6;
                drawPrimitiveCount = VertexCount / 2;
                drawPrimitiveType = D3DPT_TRIANGLELIST;
            }
        }
        else if(ready)
        {
            drawIndices =
                reinterpret_cast<const WORD*>(indexBytes.data);
        }

        unsigned int drawVertexCount = 0;
        if(ready)
        {
            WORD maxIndex = 0;
            for(UINT i = 0; i < indexCount; ++i)
            {
                if(drawIndices[i] > maxIndex)
                {
                    maxIndex = drawIndices[i];
                }
            }
            const unsigned int spanVertexCount =
                indexBinding.baseVertex + maxIndex + 1;
            if(spanVertexCount <= vertexByteSize / streamBinding.stride)
            {
                drawVertexCount = spanVertexCount;
            }
            else
            {
                ready = false;
            }
        }

        // The vertices as the backend takes them: the buffer as it stands
        // from its start (the SetIndices base vertex offsets the indices),
        // or the indexed span transformed into its own block.
        EmuD3DDrawBlock block;
        if(ready && (g_EmuCurrentFvf & D3DFVF_XYZRHW) != 0)
        {
            ready = EmuD3DPretransformedBlock(vertexBytes, streamBinding.stride, block);
        }
        int drawVertexOffset = static_cast<int>(indexBinding.baseVertex);
        if(ready && (g_EmuCurrentFvf & D3DFVF_XYZRHW) == 0)
        {
            if(EmuD3DTransformFixedFunction(
                   "DrawIndexedVertices under the Vulkan render path",
                   vertexBytes, streamBinding.stride, drawVertexCount, block))
            {
                drawVertexOffset = 0;
            }
            else
            {
                if(lockedVertexData != nullptr)
                {
                    EmuVshUnlockVertexBuffer(lockedVertexBuffer);
                }
                indexBytes.Release();
                EmuSwapFS(); // XBox FS
                return;
            }
        }

        if(ready)
        {
            cxbx::d3d8::HostBackendDrawIndexed(
                drawPrimitiveType, drawPrimitiveCount, block.data,
                drawVertexCount, block.stride, block.diffuseOffset,
                block.texCoordOffset, drawIndices, indexCount,
                drawVertexOffset, block.texCoordSets, 0xFFFFFFFFu);
            EmuD3DDrawPost();
        }
        else
        {
            static LONG dropWarned = 0;
            if(InterlockedIncrement(&dropWarned) <= 5)
            {
                EmuWarning("DrawIndexedVertices dropped under the Vulkan "
                           "render path (unreadable index or vertex range)");
            }
        }

        if(lockedVertexData != nullptr)
        {
            EmuVshUnlockVertexBuffer(lockedVertexBuffer);
        }
        indexBytes.Release();
        EmuSwapFS(); // XBox FS
        return;
    }

    // Nothing can consume the draw without the renderer.
    EmuD3DReportNoRenderer("DrawIndexedVertices");

    EmuSwapFS(); // XBox FS
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetLight
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_SetLight(
    DWORD Index,
    CONST D3DLIGHT8* pLight)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetLight");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetLight\n"
               "(\n"
               "   Index               : 0x%.08X\n"
               "   pLight              : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Index, pLight);
    }
#endif

    HRESULT hRet = D3D_OK;
    __try
    {
        hRet = g_pD3DDevice8->SetLight(Index, pLight);
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        hRet = D3D_OK;
    }

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetMaterial
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_SetMaterial(
    CONST D3DMATERIAL8* pMaterial)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetMaterial");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetMaterial\n"
               "(\n"
               "   pMaterial           : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pMaterial);
    }
#endif

    HRESULT hRet = D3D_OK;
    __try
    {
        hRet = g_pD3DDevice8->SetMaterial(pMaterial);
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        hRet = D3D_OK;
    }

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_LightEnable
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_LightEnable(
    DWORD Index,
    BOOL bEnable)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("LightEnable");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_LightEnable\n"
               "(\n"
               "   Index               : 0x%.08X\n"
               "   bEnable             : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Index, bEnable);
    }
#endif

    HRESULT hRet = D3D_OK;
    __try
    {
        hRet = g_pD3DDevice8->LightEnable(Index, bEnable);
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        hRet = D3D_OK;
    }

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetRenderTarget
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_SetRenderTarget(
    X_D3DSurface* pRenderTarget,
    X_D3DSurface* pNewZStencil)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetRenderTarget");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetRenderTarget\n"
               "(\n"
               "   pRenderTarget       : 0x%.08X\n"
               "   pNewZStencil        : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pRenderTarget, pNewZStencil);
    }
#endif

    IDirect3DSurface8* pPCRenderTarget = 0;
    IDirect3DSurface8* pPCNewZStencil = 0;

    if(pRenderTarget != 0)
    {
        EmuVerifyResourceIsRegistered(pRenderTarget);
        pPCRenderTarget = pRenderTarget->EmuSurface8;
    }

    if(pNewZStencil != 0)
    {
        EmuVerifyResourceIsRegistered(pNewZStencil);
        pPCNewZStencil = pNewZStencil->EmuSurface8;
    }

    // On Xbox any surface can become the render target or depth buffer --
    // there is no D3DUSAGE_RENDERTARGET/DEPTHSTENCIL distinction. The
    // backend takes any surface too, so the call succeeds, as hardware
    // would have accepted it.
    D3DSURFACE_DESC RTDesc = {};
    const bool GotRTDesc =
        (pPCRenderTarget != 0 && SUCCEEDED(pPCRenderTarget->GetDesc(&RTDesc)));

    if(EmuSurfaceContainerTraceEnabled())
        printf("SURFACE| bind color=%p depth=%p host=%p\n", pRenderTarget, pNewZStencil, pPCNewZStencil);
    // The native device does not own these bindings. Hold a reference
    // through the backend switch, even if the caller releases its copy.
    X_D3DSurface* oldColor = g_pCachedRenderTarget;
    X_D3DSurface* oldDepth = g_pCachedZStencilSurface;
    if(pPCRenderTarget != nullptr && pRenderTarget != oldColor)
    {
        pPCRenderTarget->AddRef();
        g_pCachedRenderTarget = pRenderTarget;
    }
    if(pPCNewZStencil != nullptr && pNewZStencil != oldDepth)
        pPCNewZStencil->AddRef();
    g_pCachedZStencilSurface = pPCNewZStencil != nullptr ? pNewZStencil : nullptr;

    // The backend's target, switched here and created on demand from the
    // resolved dimensions. The backbuffer resolves to the main target; the
    // depth-stencil surface supplies the depth key (shadow binds).
    {
        IDirect3DSurface8* pHostBackBuffer = NULL;
        bool isBackBuffer = false;
        __try
        {
            if(pRenderTarget != 0 && g_pD3DDevice8 != NULL &&
               SUCCEEDED(g_pD3DDevice8->GetBackBuffer(
                   0, XTL::D3DBACKBUFFER_TYPE_MONO, &pHostBackBuffer)) &&
               pHostBackBuffer != NULL)
            {
                isBackBuffer =
                    (pHostBackBuffer == pRenderTarget->EmuSurface8);
                pHostBackBuffer->Release();
            }
        }
        __except(EXCEPTION_EXECUTE_HANDLER)
        {
            isBackBuffer = false;
        }

        // The level-surface links identify the owning guest textures for
        // sampling colour and depth targets.
        void* pDepthKey = nullptr;
        if(pPCNewZStencil != NULL)
        {
            // A plain depth surface can be shared by multiple colour targets
            // even when it has no owning texture.
            pDepthKey = pNewZStencil;
            if(const EmuSwizzledSurfaceLink* pDepthLink =
                   EmuFindSwizzledSurfaceLink(pPCNewZStencil))
            {
                pDepthKey = pDepthLink->pGuestTexture;
            }
        }
        void* pTextureKey = nullptr;
        if(pPCRenderTarget != NULL)
        {
            if(const EmuSwizzledSurfaceLink* pColourLink =
                   EmuFindSwizzledSurfaceLink(pPCRenderTarget))
            {
                pTextureKey = pColourLink->pGuestTexture;
            }
        }

        if(pRenderTarget == 0 || isBackBuffer)
        {
            cxbx::d3d8::HostBackendSetRenderTarget(nullptr, 0, 0, pDepthKey,
                                                   nullptr);
        }
        else if(GotRTDesc)
        {
            void* targetKey = EmuRenderTargetKey(pRenderTarget);
            cxbx::d3d8::HostBackendSetRenderTarget(
                targetKey, RTDesc.Width, RTDesc.Height, pDepthKey,
                pTextureKey);
            XTL::X_D3DPixelContainer surfaceHeader{};
            if(EmuD3DReadGuest(pRenderTarget, &surfaceHeader, sizeof(surfaceHeader),
                              EmuReadKind::Texture))
            {
                EmuRememberRtTargetKeyForData(surfaceHeader.Data, targetKey);
            }
            // The surface's pixels now live in that backend target; the
            // native device serves its copies and clears through it.
            cxbx::d3d8::native::SetSurfaceBackendTarget(pPCRenderTarget, targetKey);
        }
    }

    if(oldColor != nullptr && oldColor != g_pCachedRenderTarget)
        EmuReleaseHostBackedResource(oldColor);
    if(oldDepth != nullptr && oldDepth != g_pCachedZStencilSurface)
        EmuReleaseHostBackedResource(oldDepth);

    EmuSwapFS(); // XBox FS

    return D3D_OK;
}

// ******************************************************************
// * Retail palette entry points return the resource or mapping directly.
// ******************************************************************
XTL::X_D3DPalette* WINAPI XTL::EmuIDirect3DDevice8_CreatePalette2(X_D3DPALETTESIZE Size)
{
    X_D3DPalette* palette = nullptr;
    EmuIDirect3DDevice8_CreatePalette(Size, &palette);
    return palette;
}

XTL::D3DCOLOR* WINAPI XTL::EmuIDirect3DPalette8_Lock2(X_D3DPalette* pThis, DWORD Flags)
{
    D3DCOLOR* colors = nullptr;
    EmuIDirect3DPalette8_Lock(pThis, &colors, Flags);
    return colors;
}

HRESULT WINAPI XTL::EmuIDirect3DDevice8_CreatePalette(
    X_D3DPALETTESIZE Size,
    X_D3DPalette** ppPalette)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("CreatePalette");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_CreatePalette\n"
               "(\n"
               "   Size                : 0x%.08X\n"
               "   ppPalette           : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Size, ppPalette);
    }
#endif

    if(!ppPalette || static_cast<DWORD>(Size) >= D3DPALETTE_MAX)
    {
        EmuSwapFS();
        return D3DERR_INVALIDCALL;
    }
    *ppPalette = new X_D3DPalette();
    EmuRememberOwnedGuestResource(*ppPalette);
    (*ppPalette)->Common = (static_cast<DWORD>(Size) << 30u) |
        DWORD{X_D3DCOMMON_TYPE_PALETTE} | DWORD{X_D3DCOMMON_D3DCREATED} | 1u;
    const auto entries = cxbx::d3d::PaletteEntries((*ppPalette)->Common);
    (*ppPalette)->Data = reinterpret_cast<DWORD>(new BYTE[entries * sizeof(D3DCOLOR)]{});

    EmuSwapFS(); // XBox FS

    return D3D_OK;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetPalette
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DDevice8_SetPalette(
    DWORD Stage,
    X_D3DPalette* pPalette)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetPalette");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetPalette\n"
               "(\n"
               "   Stage               : 0x%.08X\n"
               "   pPalette            : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Stage, pPalette);
    }
#endif

    if(Stage >= EmuXboxTextureStageCount)
    {
        EmuSwapFS();
        return D3DERR_INVALIDCALL;
    }
    cxbx::d3d::TexturePalette palette{};
    if(pPalette != nullptr)
    {
        X_D3DPalette header{};
        if(!EmuD3DReadGuest(pPalette, &header, sizeof(header), EmuReadKind::Palette))
        {
            EmuSwapFS();
            return D3DERR_INVALIDCALL;
        }
        const auto size = cxbx::d3d::PaletteEntries(header.Common) * sizeof(D3DCOLOR);
        const auto* colors = reinterpret_cast<const void*>(header.Data);
        if(!EmuD3DReadGuest(colors, palette.data(), size, EmuReadKind::Palette))
        {
            EmuSwapFS();
            return D3DERR_INVALIDCALL;
        }
    }
    if(g_EmuPalettes[Stage] != palette)
    {
        g_EmuPalettes[Stage] = palette;
        auto* texture = g_EmuBoundHostTextures[Stage];
        bool indexed = false;
        if(texture != nullptr)
        {
            const std::lock_guard lock(EmuSurfaceContainerMutex());
            const auto* entry = EmuNativeTextureFind(texture);
            indexed = entry != nullptr &&
                      (entry->HostFormat == D3DFMT_P8 || !entry->PaletteIndices.empty());
        }
        if(indexed)
        {
            EmuVulkanStageTextureUpload(Stage, texture, g_EmuBoundGuestTextures[Stage]);
        }
    }

    EmuSwapFS(); // XBox FS

    return D3D_OK;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetFlickerFilter
// ******************************************************************
void WINAPI XTL::EmuIDirect3DDevice8_SetFlickerFilter(
    DWORD Filter)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetFlickerFilter");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetFlickerFilter\n"
               "(\n"
               "   Filter              : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Filter);
    }
#endif

    EmuWarning("Not setting flicker filter");

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DDevice8_SetSoftDisplayFilter
// ******************************************************************
void WINAPI XTL::EmuIDirect3DDevice8_SetSoftDisplayFilter(
    BOOL Enable)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("SetSoftDisplayFilter");

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DDevice8_SetSoftDisplayFilter\n"
               "(\n"
               "   Enable              : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Enable);
    }
#endif

    EmuWarning("Not setting soft display filter");

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuIDirect3DPalette8_Lock
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirect3DPalette8_Lock(
    X_D3DPalette* pThis,
    D3DCOLOR** ppColors,
    DWORD Flags)
{
    D3D_TRACE("Palette_Lock");
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuD3D8 (0x%X): EmuIDirect3DPalette8_Lock\n"
               "(\n"
               "   pThis               : 0x%.08X\n"
               "   ppColors            : 0x%.08X\n"
               "   Flags               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, ppColors, Flags);
    }
#endif

    if(pThis == nullptr || ppColors == nullptr)
    {
        EmuSwapFS();
        return D3DERR_INVALIDCALL;
    }
    *ppColors = reinterpret_cast<D3DCOLOR*>(pThis->Data);

    EmuSwapFS(); // XBox FS

    return D3D_OK;
}

// ******************************************************************
// * func: EmuD3D_MakeRequestedSpace
// ******************************************************************
// D3D::MakeRequestedSpace(RequestedSpace, RequestedSpaceEnd) is the pushbuffer
// reservation the inlined/un-hooked title paths call directly. Un-hooked it
// walks the guest CDevice fields that this HLE never initialises and faults
// (NFS Underground died in it right after SetTexture). Hand back discardable
// per-thread storage, exactly as EmuIDirect3DDevice8_MakeSpace does: callers
// still emit packets through the returned cursor, and the HLE renders through
// the host device instead of the emitted stream.
DWORD* WINAPI XTL::EmuD3D_MakeRequestedSpace(DWORD RequestedSpace, DWORD RequestedSpaceEnd)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("D3D_MakeRequestedSpace");

    alignas(64) static thread_local std::array<DWORD, 16 * 1024> requestedScratch{};
    DWORD* const pushBuffer = requestedScratch.data();

    EmuSwapFS(); // XBox FS

    return pushBuffer;
}

// ******************************************************************
// * func: EmuD3D_SetFence
// ******************************************************************
// Writes a fence token into the pushbuffer and hands it to the GPU. With no
// guest-visible pushbuffer there is nothing to write and nothing to kick.
VOID WINAPI XTL::EmuD3D_SetFence(DWORD Value)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("D3D_SetFence");
    EmuSwapFS(); // XBox FS
}

// ******************************************************************
// * func: EmuCDevice_KickOff
// ******************************************************************
// Submits the accumulated pushbuffer to the NV2A. The HLE has already issued
// the equivalent work through the host device, so completing immediately is
// correct; running the guest body instead dereferences the emulator-owned
// device through guest CDevice offsets and faults.
VOID WINAPI XTL::EmuCDevice_KickOff(VOID)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("CDevice_KickOff");
    EmuSwapFS(); // XBox FS
}

// ******************************************************************
// * func: EmuD3DResource8_BlockUntilNotBusy
// ******************************************************************
// Waits until the GPU has stopped reading a resource. Host D3D owns resource
// lifetime and has already serialised the access, so nothing is ever busy.
VOID WINAPI XTL::EmuD3DResource8_BlockUntilNotBusy(XTL::X_D3DResource* pThis)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("D3DResource_BlockUntilNotBusy");
    EmuSwapFS(); // XBox FS
}

// ******************************************************************
// * func: EmuCMiniport_IsFlipPending
// ******************************************************************
// Reports whether a queued flip is still outstanding. The host present path is
// synchronous by the time it returns, so a flip is never pending -- reporting
// otherwise is what leaves a title spinning on its own idle poll.
BOOL WINAPI XTL::EmuCMiniport_IsFlipPending(VOID)
{
    EmuSwapFS(); // Win2k/XP FS
    D3D_TRACE("CMiniport_IsFlipPending");
    EmuSwapFS(); // XBox FS

    return FALSE;
}
