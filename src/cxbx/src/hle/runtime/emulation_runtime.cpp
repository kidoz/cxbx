// ******************************************************************
// *
// *    .,-:::::    .,::      .::::::::.    .,::      .:
// *  ,;;;'````'    `;;;,  .,;;  ;;;'';;'   `;;;,  .,;;
// *  [[[             '[[,,[['   [[[__[[\.    '[[,,[['
// *  $$$              Y$$$P     $$""""Y$$     Y$$$P
// *  `88bo,__,o,    oP"``"Yo,  _88o,,od8P   oP"``"Yo,
// *    "YUMMMMMP",m"       "Mm,""YUMMMP" ,m"       "Mm,
// *
// *   cxbx->win32->cxbxkrnl->emulation_runtime.cpp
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
#include "../d3d8/host_backend.h"
#include "fs_emulation.h"
#include "seh_chain_policy.h"
#include "nv2a_logging.h"
#include "core/d3d_push_buffer.h"
#include "core/d3d_texture.h"
#include "core/nv2a_capture.h"
#include "core/nv2a_raster.h"
#include "core/nvnet.h"
#include "core/title_profiles.h"
#include "core/vertex_shader_translator.h"
#include "core/yuy2_converter.h"
#include "core/trace.h"
#include "hw/nv2a_device_state.h"
#include "hw/nv2a_pfifo.h"
#include "hw/nv2a_pgraph_combiner_state.h"
#include "hw/nv2a_pgraph_draw_state.h"
#include "hw/nv2a_pgraph_flip_state.h"
#include "hw/nv2a_pgraph_render_state.h"
#include "hw/nv2a_pgraph_semaphore_state.h"
#include "hw/nv2a_pgraph_surface.h"
#include "hw/nv2a_pgraph_texture_state.h"
#include "hw/nv2a_pgraph_transform_state.h"
#include "hw/nv2a_pgraph_vertex_state.h"
#include "hw/nv2a_pgraph_vertex_submission_state.h"
#include "shared_runtime_state.h"
#include "../../platform/win32/disc_image.h"

// ******************************************************************
// * prevent name collisions
// ******************************************************************
namespace XTL
{
#include "xapi_emulation.h"
#include "d3d8_emulation.h"
}; // namespace XTL

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <clocale>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <io.h>
#include <limits>
#include <tlhelp32.h>
#include <vector>
#ifdef _DEBUG
#include <crtdbg.h>
#endif

#include <emmintrin.h>
#include <intrin.h>

#include "hle_database.h"
#include "D3D8.1.0.5849.h"

extern SOOVPA<12> XOnlineStartup_1_0_5849;

// Forward-declare HostInput::Initialize to avoid pulling STL headers into the
// XTL namespace scope (host_input.h includes <array>/<cstdint> which conflict
// with the Xbox declarations inside namespace XTL).
namespace HostInput
{
bool Initialize();
}

// ******************************************************************
// * global / static
// ******************************************************************
Xbe::TLS* g_pTLS = NULL;
void* g_pTLSData = NULL;
Xbe::Header* g_pXbeHeader = NULL;

// defined in kernel_emulation.cpp (host PE-header repair for self-relocating titles)
extern "C" BYTE g_EmuHostPeHeaderStash[0x104];
extern "C" ULONG g_EmuHostPeHeaderBase;
HANDLE g_hCurDir = NULL;
HANDLE g_hTDrive = NULL;
HANDLE g_hUDrive = NULL;
HANDLE g_hXDrive = NULL;
HANDLE g_hYDrive = NULL;
HANDLE g_hZDrive = NULL;

// ******************************************************************
// * static
// ******************************************************************
static void* EmuLocateFunction(OOVPA* Oovpa, uint32 lower, uint32 upper);
static void EmuInstallWrappers(OOVPATable* OovpaTable, uint32 OovpaTableSize, void (*Entry)(), Xbe::Header* pXbeHeader,
                               bool nativeHeap);
static void EmuInstallNestopiaX13Bootstrap(Xbe::Header* pXbeHeader);
static bool EmuIsNestopiaX13(Xbe::Header* pXbeHeader);
static void EmuInstallFceultraBootstrap(Xbe::Header* pXbeHeader);
static void EmuInstallCdxLaunchBootstrap(Xbe::Header* pXbeHeader, bool nativeGraphics);
static void EmuInstallCallTrace(Xbe::Header* pXbeHeader);
static void EmuInstallDsoundDspMailboxPatch(Xbe::Header* pXbeHeader, bool soulCalibur);
static void EmuInstallDsoundApuAccountingPatch(Xbe::Header* pXbeHeader);
static void EmuInstallDsoundApuContextReleasePatch(Xbe::Header* pXbeHeader);
static void EmuInstallDsoundApuDestructorPatch(Xbe::Header* pXbeHeader);
static void EmuInstallXapiRdtscQpcPatch(Xbe::Header* pXbeHeader);
extern "C" void EmuAciStartDmaThread();                       // kernel_emulation.cpp: AC97 DMA delivery thread
extern "C" void EmuApuStartVoiceThread(bool EnableByDefault); // kernel_emulation.cpp: APU voice-event delivery thread
extern "C" void EmuStartTimerDpcThread();                     // kernel_emulation.cpp: due-time KeSetTimer DPC dispatch
extern "C" PVOID EmuAllocateContiguousMemoryHost(ULONG NumberOfBytes, ULONG Alignment);
extern "C" bool g_EmuUseContiguousAlias;
extern "C" bool g_EmuNativeVblank;
extern "C" ULONG g_EmuDsoundApuContextTable;
static bool EmuBytesMatch(uint32 Address, const uint08* Bytes, uint32 Count, Xbe::Header* pXbeHeader);
static void EmuWriteBytes(uint32 Address, const uint08* Bytes, uint32 Count);
static bool EmuLooksLikeReturnAddress(ULONG Address);
static const char* EmuHostAddressToModuleOffset(ULONG Address, char* Buffer, size_t BufferSize);
static bool EmuIsReadableRange(ULONG Address, ULONG Bytes);
// Optional D3D wrapper entry trace (d3d8_emulation.cpp); NULL when the trace is off.
extern "C" const char* EmuGetLastD3DCall(void);
static void EmuInstallAutoBootLaunchData(Xbe::Header* pXbeHeader);
static void EmuInstallFakeKernelImage();
static void EmuXRefFailure();
static int ExitException(LPEXCEPTION_POINTERS e);
static void EmuConfigureLogFile();

static bool EmuGetLogFile(char* szLogFile, DWORD dwLogFileSize)
{
    DWORD dwLogFile = GetEnvironmentVariable("CXBX_LOG_FILE", szLogFile, dwLogFileSize);

    return dwLogFile != 0 && dwLogFile < dwLogFileSize;
}

static void EmuRedirectStdStream(DWORD StdHandle, int FileDescriptor, FILE* Stream, const char* Path, DWORD CreationDisposition)
{
    HANDLE hFile = CreateFile(Path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CreationDisposition, FILE_ATTRIBUTE_NORMAL, NULL);

    if(hFile == INVALID_HANDLE_VALUE)
    {
        return;
    }

    if(CreationDisposition == OPEN_ALWAYS)
    {
        SetFilePointer(hFile, 0, NULL, FILE_END);
    }

    int NewDescriptor = _open_osfhandle((intptr_t)hFile, _O_TEXT);

    if(NewDescriptor < 0)
    {
        CloseHandle(hFile);
        return;
    }

    if(_dup2(NewDescriptor, FileDescriptor) == 0)
    {
        SetStdHandle(StdHandle, (HANDLE)_get_osfhandle(FileDescriptor));
        if(getenv("CXBX_LOG_UNBUFFERED") != NULL)
        {
            setvbuf(Stream, NULL, _IONBF, 0);
        }
        else
        {
            setvbuf(Stream, NULL, _IOFBF, 64 * 1024);
        }
    }

    if(NewDescriptor != FileDescriptor)
    {
        _close(NewDescriptor);
    }
}

static void EmuConfigureLogFile()
{
    char szLogFile[260];

    if(EmuGetLogFile(szLogFile, sizeof(szLogFile)))
    {
        EmuRedirectStdStream(STD_OUTPUT_HANDLE, 1, stdout, szLogFile, OPEN_ALWAYS);
        EmuRedirectStdStream(STD_ERROR_HANDLE, 2, stderr, szLogFile, OPEN_ALWAYS);
        return;
    }

    EmuRedirectStdStream(STD_OUTPUT_HANDLE, 1, stdout, "NUL", OPEN_EXISTING);
    EmuRedirectStdStream(STD_ERROR_HANDLE, 2, stderr, "NUL", OPEN_EXISTING);
}

static bool EmuTryEmulateRdmsr(LPEXCEPTION_POINTERS e)
{
    if(e->ExceptionRecord->ExceptionCode != EXCEPTION_PRIV_INSTRUCTION)
        return false;

    __try
    {
        BYTE* Instruction = (BYTE*)e->ContextRecord->Eip;

        if(Instruction[0] == 0x0F && Instruction[1] == 0x32 && e->ContextRecord->Ecx == 0x2A)
        {
            e->ContextRecord->Eax = 0;
            e->ContextRecord->Edx = 0;
            e->ContextRecord->Eip += 2;

            printf("Emu (0x%lX): Emulated RDMSR 0x0000002A.\n", GetCurrentThreadId());
            fflush(stdout);

            return true;
        }

        if(Instruction[0] == 0x0F && Instruction[1] == 0x09)
        {
            e->ContextRecord->Eip += 2;

            printf("Emu (0x%lX): Emulated WBINVD.\n", GetCurrentThreadId());
            fflush(stdout);

            return true;
        }
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
    }

    return false;
}

static bool EmuReadPhysicalMap(ULONG Address, ULONG Size, ULONG* Value);

static ULONG EmuContextRegister(const CONTEXT* ContextRecord, ULONG RegisterIndex)
{
    switch(RegisterIndex & 0x07)
    {
        case 0: return ContextRecord->Eax;
        case 1: return ContextRecord->Ecx;
        case 2: return ContextRecord->Edx;
        case 3: return ContextRecord->Ebx;
        case 4: return ContextRecord->Esp;
        case 5: return ContextRecord->Ebp;
        case 6: return ContextRecord->Esi;
        case 7: return ContextRecord->Edi;
    }

    return 0;
}

static void EmuSetContextRegister(CONTEXT* ContextRecord, ULONG RegisterIndex, ULONG Value)
{
    switch(RegisterIndex & 0x07)
    {
        case 0: ContextRecord->Eax = Value; break;
        case 1: ContextRecord->Ecx = Value; break;
        case 2: ContextRecord->Edx = Value; break;
        case 3: ContextRecord->Ebx = Value; break;
        case 4: ContextRecord->Esp = Value; break;
        case 5: ContextRecord->Ebp = Value; break;
        case 6: ContextRecord->Esi = Value; break;
        case 7: ContextRecord->Edi = Value; break;
    }
}

static WORD EmuContextWordRegister(const CONTEXT* ContextRecord, ULONG RegisterIndex)
{
    return (WORD)EmuContextRegister(ContextRecord, RegisterIndex);
}

static void EmuSetContextWordRegister(CONTEXT* ContextRecord, ULONG RegisterIndex, WORD Value)
{
    ULONG OldValue = EmuContextRegister(ContextRecord, RegisterIndex);
    EmuSetContextRegister(ContextRecord, RegisterIndex, (OldValue & 0xFFFF0000) | Value);
}

static BYTE EmuContextByteRegister(const CONTEXT* ContextRecord, ULONG RegisterIndex)
{
    switch(RegisterIndex & 0x07)
    {
        case 0: return (BYTE)ContextRecord->Eax;
        case 1: return (BYTE)ContextRecord->Ecx;
        case 2: return (BYTE)ContextRecord->Edx;
        case 3: return (BYTE)ContextRecord->Ebx;
        case 4: return (BYTE)(ContextRecord->Eax >> 8);
        case 5: return (BYTE)(ContextRecord->Ecx >> 8);
        case 6: return (BYTE)(ContextRecord->Edx >> 8);
        case 7: return (BYTE)(ContextRecord->Ebx >> 8);
    }

    return 0;
}

static void EmuSetContextByteRegister(CONTEXT* ContextRecord, ULONG RegisterIndex, BYTE Value)
{
    switch(RegisterIndex & 0x07)
    {
        case 0: ContextRecord->Eax = (ContextRecord->Eax & 0xFFFFFF00) | Value; break;
        case 1: ContextRecord->Ecx = (ContextRecord->Ecx & 0xFFFFFF00) | Value; break;
        case 2: ContextRecord->Edx = (ContextRecord->Edx & 0xFFFFFF00) | Value; break;
        case 3: ContextRecord->Ebx = (ContextRecord->Ebx & 0xFFFFFF00) | Value; break;
        case 4: ContextRecord->Eax = (ContextRecord->Eax & 0xFFFF00FF) | ((ULONG)Value << 8); break;
        case 5: ContextRecord->Ecx = (ContextRecord->Ecx & 0xFFFF00FF) | ((ULONG)Value << 8); break;
        case 6: ContextRecord->Edx = (ContextRecord->Edx & 0xFFFF00FF) | ((ULONG)Value << 8); break;
        case 7: ContextRecord->Ebx = (ContextRecord->Ebx & 0xFFFF00FF) | ((ULONG)Value << 8); break;
    }
}

static bool EmuReadContextXmmRegister(const CONTEXT* ContextRecord, ULONG RegisterIndex, BYTE Value[16])
{
#if defined(_X86_) || defined(_M_IX86) || defined(__i386__)
    static const ULONG EmuFxSaveXmmBase = 160;
    static const ULONG EmuFxSaveXmmRegisterSize = 16;

    if(ContextRecord == NULL || Value == NULL || RegisterIndex >= 8 ||
       EmuFxSaveXmmBase + ((RegisterIndex + 1) * EmuFxSaveXmmRegisterSize) > MAXIMUM_SUPPORTED_EXTENSION)
    {
        return false;
    }

    CopyMemory(Value,
               &ContextRecord->ExtendedRegisters[EmuFxSaveXmmBase + (RegisterIndex * EmuFxSaveXmmRegisterSize)],
               EmuFxSaveXmmRegisterSize);
    return true;
#else
    (void)ContextRecord;
    (void)RegisterIndex;
    (void)Value;
    return false;
#endif
}

static void EmuFloat32ToExtended(ULONG Value, BYTE Extended[10], WORD* Tag)
{
    const ULONGLONG Sign = (ULONGLONG)(Value >> 31) << 15;
    const ULONG Exponent = (Value >> 23) & 0xFF;
    const ULONG Fraction = Value & 0x7FFFFF;
    ULONGLONG Significand = 0;
    WORD ExtendedExponent = 0;

    if(Exponent == 0)
    {
        if(Fraction == 0)
        {
            *Tag = 1; // zero
        }
        else
        {
            ULONG HighestBit = 22;
            while((Fraction & (1UL << HighestBit)) == 0)
                HighestBit--;

            ExtendedExponent = (WORD)(16383 - 149 + HighestBit);
            Significand = (ULONGLONG)Fraction << (63 - HighestBit);
            *Tag = 0; // valid
        }
    }
    else if(Exponent == 0xFF)
    {
        ExtendedExponent = 0x7FFF;
        Significand = 0x8000000000000000ULL | ((ULONGLONG)Fraction << 40);
        if(Fraction != 0)
            Significand |= 0x4000000000000000ULL;
        *Tag = 2; // special
    }
    else
    {
        ExtendedExponent = (WORD)(Exponent - 127 + 16383);
        Significand = 0x8000000000000000ULL | ((ULONGLONG)Fraction << 40);
        *Tag = 0; // valid
    }

    CopyMemory(Extended, &Significand, sizeof(Significand));
    const WORD SignAndExponent = (WORD)(Sign | ExtendedExponent);
    CopyMemory(Extended + sizeof(Significand), &SignAndExponent, sizeof(SignAndExponent));
}

static bool EmuPushContextFloat32(CONTEXT* ContextRecord, ULONG Value)
{
    if(ContextRecord == NULL)
        return false;

    BYTE Extended[10];
    WORD Tag = 0;
    EmuFloat32ToExtended(Value, Extended, &Tag);

    WORD StatusWord = (WORD)ContextRecord->FloatSave.StatusWord;
    const WORD Top = (WORD)(((StatusWord >> 11) - 1) & 0x07);
    StatusWord = (WORD)((StatusWord & ~(0x07 << 11)) | (Top << 11));
    ContextRecord->FloatSave.StatusWord = StatusWord;

    WORD TagWord = (WORD)ContextRecord->FloatSave.TagWord;
    TagWord = (WORD)((TagWord & ~(0x03 << (Top * 2))) | (Tag << (Top * 2)));
    ContextRecord->FloatSave.TagWord = TagWord;
    MoveMemory(ContextRecord->FloatSave.RegisterArea + 10,
               ContextRecord->FloatSave.RegisterArea, 70);
    CopyMemory(ContextRecord->FloatSave.RegisterArea, Extended, sizeof(Extended));

#if defined(_X86_) || defined(_M_IX86) || defined(__i386__)
    if((ContextRecord->ContextFlags & CONTEXT_EXTENDED_REGISTERS) != 0)
    {
        BYTE* FxSave = ContextRecord->ExtendedRegisters;
        CopyMemory(FxSave + 2, &StatusWord, sizeof(StatusWord));
        FxSave[4] |= (BYTE)(1 << Top);
        MoveMemory(FxSave + 48, FxSave + 32, 7 * 16);
        ZeroMemory(FxSave + 32, 16);
        CopyMemory(FxSave + 32, Extended, sizeof(Extended));
    }
#endif

    return true;
}

static bool EmuHasEvenParity(BYTE Value)
{
    bool Even = true;

    while(Value != 0)
    {
        Even = !Even;
        Value &= Value - 1;
    }

    return Even;
}

static void EmuSetTestFlags(CONTEXT* ContextRecord, ULONG Result, ULONG SignFlagMask)
{
    static const ULONG CarryFlag = 0x00000001;
    static const ULONG ParityFlag = 0x00000004;
    static const ULONG AdjustFlag = 0x00000010;
    static const ULONG ZeroFlag = 0x00000040;
    static const ULONG SignFlag = 0x00000080;
    static const ULONG OverflowFlag = 0x00000800;

    ULONG EFlags = ContextRecord->EFlags;
    EFlags &= ~(CarryFlag | ParityFlag | AdjustFlag | ZeroFlag | SignFlag | OverflowFlag);

    if(Result == 0)
        EFlags |= ZeroFlag;

    if((Result & SignFlagMask) != 0)
        EFlags |= SignFlag;

    if(EmuHasEvenParity((BYTE)Result))
        EFlags |= ParityFlag;

    ContextRecord->EFlags = EFlags;
}

static void EmuSetSubtractFlags(CONTEXT* ContextRecord, ULONG Left, ULONG Right, ULONG Result, ULONG SignFlagMask)
{
    static const ULONG CarryFlag = 0x00000001;
    static const ULONG ParityFlag = 0x00000004;
    static const ULONG AdjustFlag = 0x00000010;
    static const ULONG ZeroFlag = 0x00000040;
    static const ULONG SignFlag = 0x00000080;
    static const ULONG OverflowFlag = 0x00000800;
    ULONG Mask = SignFlagMask | (SignFlagMask - 1);
    Left &= Mask;
    Right &= Mask;
    Result &= Mask;

    ULONG EFlags = ContextRecord->EFlags;
    EFlags &= ~(CarryFlag | ParityFlag | AdjustFlag | ZeroFlag | SignFlag | OverflowFlag);

    if(Left < Right)
        EFlags |= CarryFlag;

    if(Result == 0)
        EFlags |= ZeroFlag;

    if((Result & SignFlagMask) != 0)
        EFlags |= SignFlag;

    if(EmuHasEvenParity((BYTE)Result))
        EFlags |= ParityFlag;

    if(((Left ^ Right ^ Result) & 0x10) != 0)
        EFlags |= AdjustFlag;

    if(((Left ^ Right) & (Left ^ Result) & SignFlagMask) != 0)
        EFlags |= OverflowFlag;

    ContextRecord->EFlags = EFlags;
}

static bool EmuDecodeModRmAddress(const CONTEXT* ContextRecord, const BYTE* Instruction, ULONG* Address, ULONG* Length)
{
    BYTE ModRm = Instruction[1];
    ULONG Mod = (ModRm >> 6) & 0x03;
    ULONG Rm = ModRm & 0x07;
    ULONG Offset = 2;
    ULONG Result = 0;

    if(Mod == 3)
        return false;

    if(Rm == 4)
    {
        BYTE Sib = Instruction[Offset++];
        ULONG Scale = 1 << ((Sib >> 6) & 0x03);
        ULONG Index = (Sib >> 3) & 0x07;
        ULONG Base = Sib & 0x07;

        if(Mod == 0 && Base == 5)
        {
            Result = *(ULONG*)&Instruction[Offset];
            Offset += 4;
        }
        else
        {
            Result = EmuContextRegister(ContextRecord, Base);
        }

        if(Index != 4)
            Result += EmuContextRegister(ContextRecord, Index) * Scale;
    }
    else if(Mod == 0 && Rm == 5)
    {
        Result = *(ULONG*)&Instruction[Offset];
        Offset += 4;
    }
    else
    {
        Result = EmuContextRegister(ContextRecord, Rm);
    }

    if(Mod == 1)
        Result += (LONG)(CHAR)Instruction[Offset++];
    else if(Mod == 2)
    {
        Result += *(ULONG*)&Instruction[Offset];
        Offset += 4;
    }

    *Address = Result;
    *Length = Offset;
    return true;
}

static const ULONG EmuMmioRegisterSlotCount = 65536;

struct EmuMmioRegister
{
    ULONG Address;
    ULONG Value;
    bool Used;
};

static EmuMmioRegister g_EmuMmioRegisters[EmuMmioRegisterSlotCount] = {};

// PFIFO and PGRAPH touch many distinct registers in one packet. Keep a
// direct-mapped hint for each word in a PGRAPH method page. A collision
// only costs a table probe: always check the live register address.
static constexpr ULONG EmuMmioMemoCount = 2048;
static std::atomic<ULONG> g_EmuMmioMemoSlot[EmuMmioMemoCount] = {};

static auto& EmuMmioMemoEntry(ULONG Address)
{
    const ULONG Index = ((Address >> 2) ^ (Address >> 13)) & (EmuMmioMemoCount - 1);
    return g_EmuMmioMemoSlot[Index];
}

static ULONG EmuMmioMemoFind(ULONG Address, ULONG HashSlot)
{
    auto& Entry = EmuMmioMemoEntry(Address);
    const ULONG MemoSlot = Entry.load(std::memory_order_relaxed);
    if(g_EmuMmioRegisters[MemoSlot].Used && g_EmuMmioRegisters[MemoSlot].Address == Address)
    {
        return MemoSlot;
    }

    ULONG Index = HashSlot;
    for(ULONG i = 0; i < EmuMmioRegisterSlotCount; i++)
    {
        // The probe stops at the first empty slot, like the original walk:
        // entries are only ever appended, so an empty slot proves the address
        // is absent.
        if(!g_EmuMmioRegisters[Index].Used)
        {
            break;
        }
        if(g_EmuMmioRegisters[Index].Address == Address)
        {
            Entry.store(Index, std::memory_order_relaxed);
            break;
        }
        Index = (Index + 1) & (EmuMmioRegisterSlotCount - 1);
    }
    return Index;
}

static bool EmuLookupMmioRegister(ULONG Address, ULONG* Value)
{
    const ULONG Slot = (Address >> 2) & (EmuMmioRegisterSlotCount - 1);
    const ULONG Index = EmuMmioMemoFind(Address, Slot);

    if(g_EmuMmioRegisters[Index].Used && g_EmuMmioRegisters[Index].Address == Address)
    {
        if(Value != NULL)
            *Value = g_EmuMmioRegisters[Index].Value;

        return true;
    }

    return false;
}

static void EmuStoreMmioRegister(ULONG Address, ULONG Value)
{
    const ULONG Slot = (Address >> 2) & (EmuMmioRegisterSlotCount - 1);
    const ULONG Index = EmuMmioMemoFind(Address, Slot);

    if(g_EmuMmioRegisters[Index].Used && g_EmuMmioRegisters[Index].Address == Address)
    {
        g_EmuMmioRegisters[Index].Value = Value;
        return;
    }

    if(!g_EmuMmioRegisters[Index].Used)
    {
        g_EmuMmioRegisters[Index].Address = Address;
        g_EmuMmioRegisters[Index].Value = Value;
        g_EmuMmioRegisters[Index].Used = true;
        EmuMmioMemoEntry(Address).store(Index, std::memory_order_relaxed);
        return;
    }

    printf("Emu (0x%lX): MMIO register cache exhausted at 0x%.08lX.\n",
           GetCurrentThreadId(), Address);
    fflush(stdout);
}

static const ULONG EmuNv2aMmioBase = NV2A_XBOX_MMIO_BASE;
static const ULONG EmuNv2aMmioEnd = NV2A_XBOX_MMIO_BASE + NV2A_MMIO_SIZE - 1;
static const ULONG EmuNv2aPmcIntrPfifo = 0x00000100;
static const ULONG EmuNv2aPmcIntrPgraph = 0x00001000;
static const ULONG EmuNv2aPmcIntrPcrtc = 0x01000000;
static const ULONG EmuNv2aPmcEnablePfifo = 0x00000100;
static const ULONG EmuNv2aPmcEnablePgraph = 0x00001000;
static const ULONG NV_PCRTC_INTR_EN_0 = 0x600140;
static const ULONG EmuNv2aPcrtcStart = 0x600800; // CRTC scanout base (display flip)
static const ULONG EmuNv2aPcrtcIntrVblank = 0x00000001;
static const ULONG EmuNv2aPfifoIntrDmaPusher = 0x00001000;
static const ULONG EmuNv2aPfifoDmaPushSuspended = 0x00001000;
static const ULONG EmuNv2aPgraphFifoAccess = 0x00000001;
static const ULONG EmuNv2aPfifoRunoutStatus = 0x002400;
static const ULONG EmuNv2aPfifoCache1Push1 = 0x003204;
static const ULONG EmuNv2aPfifoCache1Status = 0x003214;
static const ULONG EmuNv2aPvideoBuffer = NV_PVIDEO + 0x700;
static const ULONG EmuNv2aPvideoStop = NV_PVIDEO + 0x704;
static const ULONG EmuNv2aPfbWbc = 0x100410;
static const ULONG EmuNv2aUserChannel0Put = 0x800040;
static const ULONG EmuNv2aUserChannel0Get = 0x800044;
static const ULONG EmuUsb0MmioBase = PCI_USB0_REGISTER_BASE;
static const ULONG EmuUsb0MmioEnd = PCI_USB0_REGISTER_BASE + 0x00000FFF;
static const ULONG EmuUsbOhciRevision = 0x00000010;
// OHCI host-controller registers the root-hub model reacts to (offsets from the
// USB0 MMIO base). HcCommandStatus's reset bit self-clears; the four
// HcRhPortStatus registers implement real read/write-to-clear semantics so the
// guest's port poll terminates instead of spinning on stale change bits.
static const ULONG EmuUsbHcCommandStatus = 0x00000008;
static const ULONG EmuUsbHcCommandStatusReset = 0x00000001; // HCR (self-clearing)
static const ULONG EmuUsbHcRhDescriptorA = 0x00000048;
static const ULONG EmuUsbHcRhPortStatus0 = 0x00000054;
static const ULONG EmuUsbPortCount = 4;
// HcRhDescriptorA carries the downstream-port count in its low byte. The field
// is read-only on real hardware, but this model only had a write-through cache
// behind the offset, so it read back as 0 -- and a driver that does
// "ports = roothub_a & RH_A_NDP" (the stock OHCI hub scan) then believes the
// controller has no ports and never looks at HcRhPortStatus again. Report the
// port count this model actually implements. NPS/NOCP advertise always-on power
// and no over-current reporting, and POTPGT stays 0 so the driver's
// power-on-to-power-good delay is a no-op.
static const ULONG EmuUsbRhDescriptorANdpMask = 0x000000FF;
static const ULONG EmuUsbRhDescriptorANps = 1u << 9;   // NoPowerSwitching
static const ULONG EmuUsbRhDescriptorANocp = 1u << 12; // NoOverCurrentProtection
// HcRhPortStatus bit fields.
static const ULONG EmuUsbPortCCS = 1u << 0;   // CurrentConnectStatus
static const ULONG EmuUsbPortPES = 1u << 1;   // PortEnableStatus
static const ULONG EmuUsbPortPRS = 1u << 4;   // PortResetStatus
static const ULONG EmuUsbPortPPS = 1u << 8;   // PortPowerStatus
static const ULONG EmuUsbPortCSC = 1u << 16;  // ConnectStatusChange
static const ULONG EmuUsbPortPESC = 1u << 17; // PortEnableStatusChange
static const ULONG EmuUsbPortPSSC = 1u << 18; // PortSuspendStatusChange
static const ULONG EmuUsbPortOCIC = 1u << 19; // OverCurrentIndicatorChange
static const ULONG EmuUsbPortPRSC = 1u << 20; // PortResetStatusChange
static const ULONG EmuUsbPortChangeMask =
    EmuUsbPortCSC | EmuUsbPortPESC | EmuUsbPortPSSC | EmuUsbPortOCIC | EmuUsbPortPRSC;
static ULONG g_EmuUsb0PortStatus[EmuUsbPortCount] = { 0, 0, 0, 0 };
// Ticks/polls remaining before an in-progress port reset (PRS high) completes.
static ULONG g_EmuUsb0PortResetTicks[EmuUsbPortCount] = { 0, 0, 0, 0 };
// HcInterruptStatus (write-1-to-clear) + the frame counter, so a synthesized SOF
// interrupt can be raised for the guest USB ISR and acknowledged by it.
static const ULONG EmuUsbHcInterruptStatus = 0x0000000C;
static const ULONG EmuUsbHcInterruptEnable = 0x00000010;
static const ULONG EmuUsbHcInterruptDisable = 0x00000014;
static const ULONG EmuUsbHcFmNumber = 0x0000003C;
static const ULONG EmuUsbIntStatusSF = 1u << 2;   // StartOfFrame
static const ULONG EmuUsbIntStatusRHSC = 1u << 6; // RootHubStatusChange
static const ULONG EmuUsbIntMIE = 1u << 31;       // MasterInterruptEnable
static ULONG g_EmuUsb0IntStatus = 0;
static ULONG g_EmuUsb0IntEnable = 0;
static ULONG g_EmuUsb0FmNumber = 0;
// Registers and bits the transfer-descriptor engine reacts to. HcControl gates
// list processing (functional state + per-list enables); HcCommandStatus's
// list-filled bits are consumed when the engine services the lists; the HCCA
// receives the per-frame number and the retired-TD done head.
static const ULONG EmuUsbHcControl = 0x00000004;
static const ULONG EmuUsbHcControlPle = 1u << 2;
static const ULONG EmuUsbHcControlCle = 1u << 4;
static const ULONG EmuUsbHcControlBle = 1u << 5;
static const ULONG EmuUsbHcControlHcfsMask = 3u << 6;
static const ULONG EmuUsbHcControlHcfsOperational = 2u << 6;
static const ULONG EmuUsbHcCommandStatusClf = 1u << 1;
static const ULONG EmuUsbHcCommandStatusBlf = 1u << 2;
static const ULONG EmuUsbHcHcca = 0x00000018;
static const ULONG EmuUsbHcControlHeadEd = 0x00000020;
static const ULONG EmuUsbHcBulkHeadEd = 0x00000028;
static const ULONG EmuUsbIntStatusWDH = 1u << 1; // WritebackDoneHead
static const ULONG EmuUsbHccaFrameNumberOffset = 0x80;
static const ULONG EmuUsbHccaDoneHeadOffset = 0x84;

static void EmuUsb0RunTransferEngine(void);

// Defined in xid_input_report.cpp: 20-byte XID input reports built from host
// input (or the CXBX_INPUT_STATE injection variables). The full refresh calls
// into the host XInput backend and only runs on the USB delivery thread (host
// FS); the injected-state refresh never touches the backend and is safe from
// guest threads servicing MMIO inside the exception handler; the getter is a
// locked byte copy, safe from any thread.
static const ULONG EmuUsbXidReportSize = 20;
extern "C" void EmuXidRefreshInputReports(ULONG PortCount);
extern "C" void EmuXidRefreshInjectedReports(ULONG PortCount);
extern "C" void EmuXidGetInputReport(ULONG Port, UCHAR Report[20]);

// An OHCI interrupt is asserted only for sources the driver has UNMASKED (and
// only while the master enable is set). Raising a masked source livelocks the
// guest: its ISR reads HcInterruptStatus & HcInterruptEnable, finds nothing it
// owns, returns "not mine" WITHOUT acknowledging -- so the source stays
// pending and the next delivery repeats it forever. EvolutionX enables RHSC
// only (0x40, it is waiting for a controller to be plugged in) and spun ~2600
// times per run against an unconditional start-of-frame.
extern "C" bool EmuUsb0InterruptPending()
{
    if((g_EmuUsb0IntEnable & EmuUsbIntMIE) == 0)
        return false;

    return (g_EmuUsb0IntStatus & g_EmuUsb0IntEnable & ~EmuUsbIntMIE) != 0;
}

// Synthetic root-hub connect (opt-in via CXBX_USB_CONNECT=<n>): report the
// first <n> ports as carrying a connected, powered device -- CCS with its CSC
// change bit, plus PPS since HcRhDescriptorA advertises always-on power. A
// title parked on the controller-hotplug interrupt (EvolutionX unmasks RHSC
// only) then runs its connect -> port-reset -> enumerate path against the
// existing HcRhPortStatus write semantics. There is no transfer-descriptor
// engine behind the port yet, so enumeration's control transfers are the next
// wall; this stage only completes the hotplug wait.
static LONG EmuUsb0ConfiguredConnectPorts(void)
{
    static LONG s_ConfiguredPorts = -1;
    if(s_ConfiguredPorts < 0)
    {
        char Value[8] = { 0 };
        ULONG Ports = 0;
        if(GetEnvironmentVariableA("CXBX_USB_CONNECT", Value, sizeof(Value)) != 0)
        {
            Ports = strtoul(Value, NULL, 0);
            if(Ports > EmuUsbPortCount)
            {
                Ports = EmuUsbPortCount;
            }
        }
        s_ConfiguredPorts = (LONG)Ports;
    }
    return s_ConfiguredPorts;
}

static void EmuUsb0MaybeSyntheticConnect(void)
{
    const LONG ConfiguredPorts = EmuUsb0ConfiguredConnectPorts();

    for(LONG Port = 0; Port < ConfiguredPorts; ++Port)
    {
        if((g_EmuUsb0PortStatus[Port] & EmuUsbPortCCS) == 0)
        {
            g_EmuUsb0PortStatus[Port] |= EmuUsbPortCCS | EmuUsbPortCSC | EmuUsbPortPPS;
            printf("Emu (0x%lX): USB0 synthetic connect on port %ld (CCS+CSC set).\n",
                   GetCurrentThreadId(), Port);
            fflush(stdout);
        }
    }
}

// RHSC is a level source: the root hub keeps requesting attention while any
// port change bit is uncleared, so re-assert it until the guest's write-1-to-
// clear handshake empties the change bits. This is what walks the driver's
// state machine forward (connect CSC -> its port reset completes with PRSC ->
// second interrupt -> reset handling) without any timer of its own.
static void EmuUsb0UpdateRhscSource(void)
{
    for(ULONG Port = 0; Port < EmuUsbPortCount; ++Port)
    {
        if((g_EmuUsb0PortStatus[Port] & EmuUsbPortChangeMask) != 0)
        {
            g_EmuUsb0IntStatus |= EmuUsbIntStatusRHSC;
            break;
        }
    }
}

// A bus reset takes ~10 ms on real hardware, during which the port reads as
// disabled with PRS high; the completion then ENABLES the port and raises
// PRSC. Model that as PRS held for a couple of ticks/polls before completing.
// Completing instantly inside the SetPortReset write broke EvolutionX: its
// init wiggles reset+disable write pairs (no reads in between), so an instant
// completion let the trailing ClearPortEnable land after the reset and its ISR
// then found PRSC on a DISABLED port -- a dead port to its hub logic. On
// hardware the disable write is a no-op while the reset is still running.
static void EmuUsb0AdvancePortResets(void)
{
    for(ULONG Port = 0; Port < EmuUsbPortCount; ++Port)
    {
        if((g_EmuUsb0PortStatus[Port] & EmuUsbPortPRS) == 0)
        {
            continue;
        }
        if(g_EmuUsb0PortResetTicks[Port] > 0)
        {
            --g_EmuUsb0PortResetTicks[Port];
            continue;
        }
        g_EmuUsb0PortStatus[Port] =
            (g_EmuUsb0PortStatus[Port] | EmuUsbPortPES | EmuUsbPortPRSC) &
            ~EmuUsbPortPRS;
        printf("Emu (0x%lX): USB0 port %lu reset complete (PES+PRSC).\n",
               GetCurrentThreadId(), Port);
        fflush(stdout);
    }
}

// Raise a USB start-of-frame interrupt source (called from the USB delivery
// thread just before it invokes the connected level-1 ISR). The frame counter
// advances regardless -- it is a free-running counter on hardware, readable
// whether or not SOF interrupts are enabled.
extern "C" void EmuUsb0SignalInterrupt()
{
    g_EmuUsb0FmNumber = (g_EmuUsb0FmNumber + 1) & 0xFFFF;

    if((g_EmuUsb0IntEnable & EmuUsbIntStatusSF) != 0)
        g_EmuUsb0IntStatus |= EmuUsbIntStatusSF;

    // This tick is the one host-FS context the transfer engine reliably runs
    // from, so it is where the stub gamepad's input reports are refreshed
    // (polling the host XInput backend is not safe from a guest thread's MMIO
    // exception path).
    const LONG ConnectedPorts = EmuUsb0ConfiguredConnectPorts();
    if(ConnectedPorts > 0)
    {
        EmuXidRefreshInputReports((ULONG)ConnectedPorts);
    }

    EmuUsb0MaybeSyntheticConnect();
    EmuUsb0AdvancePortResets();
    EmuUsb0UpdateRhscSource();
    EmuUsb0RunTransferEngine();
}
static const ULONG EmuApuMmioBase = 0xFE800000;
static const ULONG EmuApuMmioEnd = EmuApuMmioBase + 0x0007FFFF;
static const ULONG EmuApuXgscnt = 0x0000200C;
static const ULONG EmuApuVpBase = 0x00020000;
static const ULONG EmuApuVpPioFree = EmuApuVpBase + 0x00000010;
static const ULONG EmuApuVpPioFreeQueueEmpty = 0x00000080;
static const ULONG EmuAciMmioBase = 0xFEC00000;
static const ULONG EmuAciMmioEnd = EmuAciMmioBase + 0x00000FFF;
static const ULONG EmuNvnetMmioBase = 0xFEF00000;
static const ULONG EmuNvnetMmioEnd = EmuNvnetMmioBase + 0x00000FFF;
static const ULONG EmuAciBusMasterBase = 0x00000100;
static const ULONG EmuAciGlobCnt = EmuAciBusMasterBase + 0x0000002C;
static const ULONG EmuAciGlobSta = EmuAciBusMasterBase + 0x00000030;
static const ULONG EmuAciCas = EmuAciBusMasterBase + 0x00000034;
static const ULONG EmuAciGlobStaCodec0Ready = 0x00000100;
static const ULONG EmuAciStatusDmaHalted = 0x00000001;
static const ULONG EmuAciBusMasterStatusOffset = 0x00000006;
static const ULONG EmuAciBusMasterControlOffset = 0x0000000B;
static const ULONG EmuAciBusMasterControlRun = 0x00000001;
static const ULONG EmuAciBusMasterControlReset = 0x00000002;

static cxbx::nv2a::DeviceState g_EmuNv2aDeviceState{};
static cxbx::nv2a::PgraphDrawState g_EmuNv2aDrawState{};
static cxbx::nv2a::PgraphFlipState g_EmuNv2aFlipState{};
static cxbx::nv2a::PgraphRenderState g_EmuNv2aRenderState{};
static cxbx::nv2a::PgraphSemaphoreState g_EmuNv2aSemaphoreState{};
static cxbx::nv2a::PgraphReportState g_EmuNv2aReportState{};
static void EmuNv2aWriteReport(const cxbx::nv2a::PgraphReport& request);
static cxbx::nv2a::PgraphSurfaceState g_EmuNv2aSurfaceState{};
static cxbx::nv2a::PgraphTextureState g_EmuNv2aTextureState{};
static cxbx::nv2a::PgraphCombinerState g_EmuNv2aCombinerState{};
static cxbx::nv2a::PgraphTransformState g_EmuNv2aTransformState{};
static cxbx::nv2a::PgraphVertexState g_EmuNv2aVertexState{};
static cxbx::nv2a::PgraphVertexSubmissionState
    g_EmuNv2aVertexSubmissionState{};
static ULONG g_EmuNv2aSubchannelClass[8] = {};

static bool EmuNv2aIsMmioAddress(ULONG Address)
{
    return Address >= EmuNv2aMmioBase && Address <= EmuNv2aMmioEnd;
}

static bool EmuUsb0IsMmioAddress(ULONG Address)
{
    return Address >= EmuUsb0MmioBase && Address <= EmuUsb0MmioEnd;
}

static bool EmuApuIsMmioAddress(ULONG Address)
{
    return Address >= EmuApuMmioBase && Address <= EmuApuMmioEnd;
}

static bool EmuAciIsMmioAddress(ULONG Address)
{
    return Address >= EmuAciMmioBase && Address <= EmuAciMmioEnd;
}

static bool EmuNvnetIsMmioAddress(ULONG Address)
{
    return Address >= EmuNvnetMmioBase && Address <= EmuNvnetMmioEnd;
}

static bool EmuIsMmioAddress(ULONG Address)
{
    return EmuNv2aIsMmioAddress(Address) || EmuUsb0IsMmioAddress(Address) ||
           EmuApuIsMmioAddress(Address) || EmuAciIsMmioAddress(Address) ||
           EmuNvnetIsMmioAddress(Address);
}

static ULONG EmuNv2aOffset(ULONG Address)
{
    return Address - EmuNv2aMmioBase;
}

static bool EmuNv2aIsRaminOffset(ULONG Offset)
{
    return g_EmuNv2aDeviceState.IsRaminOffset(Offset);
}

static ULONG EmuNv2aRegisterAddress(ULONG Offset)
{
    return EmuNv2aMmioBase + Offset;
}

static ULONG EmuNv2aCachedRegister(ULONG Offset, ULONG DefaultValue)
{
    ULONG Value = DefaultValue;
    EmuLookupMmioRegister(EmuNv2aRegisterAddress(Offset), &Value);
    return Value;
}

static void EmuNv2aStoreRegister(ULONG Offset, ULONG Value)
{
    EmuStoreMmioRegister(EmuNv2aRegisterAddress(Offset), Value);
}

static ULONG EmuUsb0Offset(ULONG Address)
{
    return Address - EmuUsb0MmioBase;
}

static ULONG EmuUsb0CachedRegister(ULONG Address, ULONG DefaultValue)
{
    ULONG Value = DefaultValue;
    EmuLookupMmioRegister(Address, &Value);
    return Value;
}

static ULONG EmuApuOffset(ULONG Address)
{
    return Address - EmuApuMmioBase;
}

static ULONG EmuApuCachedRegister(ULONG Address, ULONG DefaultValue)
{
    ULONG Value = DefaultValue;
    EmuLookupMmioRegister(Address, &Value);
    return Value;
}

static ULONG EmuAciOffset(ULONG Address)
{
    return Address - EmuAciMmioBase;
}

static ULONG EmuAciCachedRegister(ULONG Address, ULONG DefaultValue)
{
    ULONG Value = DefaultValue;
    EmuLookupMmioRegister(Address, &Value);
    return Value;
}

// Per-access NVNET MMIO trace, opt-in (CXBX_NVNET_MMIO_TRACE=1). Default off:
// once the synthesized NIC ISR fires on its timer, every fire runs the title's
// handler mask -> status-read -> unmask cycle forever, which is steady state
// and flooded the run log with hundreds of lines per second.
static bool EmuNvnetMmioTraceEnabled(void)
{
    static LONG s_Enabled = -1;
    if(s_Enabled < 0)
    {
        char Value[8] = { 0 };
        s_Enabled =
            GetEnvironmentVariableA("CXBX_NVNET_MMIO_TRACE", Value, sizeof(Value)) != 0 ? 1 : 0;
    }
    return s_Enabled != 0;
}

static ULONG EmuNvnetReadRegister32(ULONG Address)
{
    ULONG Value = 0;
    EmuLookupMmioRegister(Address, &Value);

    if(EmuNvnetMmioTraceEnabled())
    {
        printf("Emu (0x%lX): NVNET MMIO read 0x%.08lX = 0x%.08lX.\n",
               GetCurrentThreadId(), Address, Value);
        fflush(stdout);
    }
    return Value;
}

static void EmuNvnetWriteRegister32(ULONG Address, ULONG Value)
{
    const ULONG Offset = Address - EmuNvnetMmioBase;
    EmuStoreMmioRegister(
        Address, cxbx::nvnet::RegisterValueAfterWrite(Offset, Value));

    if(EmuNvnetMmioTraceEnabled())
    {
        printf("Emu (0x%lX): NVNET MMIO write 0x%.08lX = 0x%.08lX.\n",
               GetCurrentThreadId(), Address, Value);
        fflush(stdout);
    }
}

static bool EmuAciIsBusMasterStatus(ULONG Offset)
{
    if(Offset < EmuAciBusMasterBase)
        return false;

    ULONG BusMasterOffset = Offset - EmuAciBusMasterBase;
    ULONG RegisterOffset = BusMasterOffset & 0x0F;

    return RegisterOffset == EmuAciBusMasterStatusOffset;
}

static void EmuAciClearCas()
{
    EmuStoreMmioRegister(EmuAciMmioBase + EmuAciCas, 0);
}

static void EmuAciStorePartialRegister(ULONG Address, ULONG Size, ULONG Value)
{
    ULONG AlignedAddress = Address & ~3;
    ULONG OldValue = EmuAciCachedRegister(AlignedAddress, 0);
    ULONG Shift = (Address & 3) * 8;
    ULONG Mask = (Size == 1 ? 0xFF : 0xFFFF) << Shift;

    EmuStoreMmioRegister(AlignedAddress,
                         (OldValue & ~Mask) | ((Value & (Size == 1 ? 0xFF : 0xFFFF)) << Shift));
}

static void EmuAciSetBusMasterStatus(ULONG StreamBase, ULONG Status)
{
    EmuAciStorePartialRegister(EmuAciMmioBase + StreamBase + EmuAciBusMasterStatusOffset, 2, Status);
}

static bool EmuUsb0IsPortStatus(ULONG Offset, ULONG* PortIndex)
{
    if(Offset < EmuUsbHcRhPortStatus0 ||
       Offset >= EmuUsbHcRhPortStatus0 + EmuUsbPortCount * 4 || (Offset & 3) != 0)
        return false;
    *PortIndex = (Offset - EmuUsbHcRhPortStatus0) / 4;
    return true;
}

static bool EmuMmioTraceEnabled()
{
    static bool Enabled = getenv("CXBX_MMIO_TRACE") != NULL;
    return Enabled;
}

// ---------------------------------------------------------------------------
// Minimal OHCI transfer-descriptor engine. Active only when CXBX_USB_CONNECT
// reports a synthetic device, so the default path is untouched. It walks the
// control/bulk ED lists in guest RAM, answers endpoint-0 requests as a stub
// Xbox (XID) gamepad, retires TDs with condition codes onto the done queue and
// writes HccaDoneHead + the WDH interrupt -- enough for a driver's enumeration
// path (GET_DESCRIPTOR / SET_ADDRESS / SET_CONFIGURATION) to complete.
// Non-control endpoints are left pending (a permanent NAK: the gamepad simply
// never produces an input report yet), isochronous EDs are skipped, and a TD
// data buffer is assumed linear (the two-physical-page split real OHCI allows
// is not modeled; guest allocations here are contiguous).
// ---------------------------------------------------------------------------

// Defined in kernel_emulation.cpp (also declared later for the NV2A model).
extern "C" ULONG EmuContiguousBlockBase(ULONG HostAddress, ULONG* BlockSize);
extern "C" ULONG EmuContiguousHostFromPhysical(ULONG PhysicalAddress);

static const ULONG EmuUsbEdSkip = 1u << 14;
static const ULONG EmuUsbEdIsochronous = 1u << 15;
static const ULONG EmuUsbEdHeadHalted = 1u << 0;
static const ULONG EmuUsbEdHeadToggleCarry = 1u << 1;
static const ULONG EmuUsbTdCcNoError = 0;
static const ULONG EmuUsbTdCcStall = 4;

// Defined in kernel_emulation.cpp: reverse-map a physical address into a
// buffer window the guest pinned with MmLockUnlockBufferPages. This is the
// only way back to a DMA buffer whose virtual address sits above the 128MB
// physical size -- MmGetPhysicalAddress masks those (VA 0x097700C2 reports
// physical 0x017700C2), so identity translation would land in unrelated (or
// unmapped) memory.
extern "C" ULONG EmuLockedBufferHostFromPhysical(ULONG Physical);

// The driver programs the controller with physical addresses. A fake physical
// handed out by MmGetPhysicalAddress reverse-maps to its contiguous host
// block; a masked physical of a locked DMA buffer reverse-maps through the
// lock registry; anything else (guest low-window RAM, an untranslated host
// pointer) is directly addressable in this process and the SEH-guarded
// accessors below validate it. The 0x80000000 kernel window is a cached alias
// of physical memory, so strip it first.
static ULONG EmuUsb0HostFromPhysical(ULONG Physical)
{
    ULONG Address = Physical;
    if((Address & 0xF8000000) == 0x80000000)
    {
        Address &= 0x07FFFFFF;
    }

    if(Address == 0)
    {
        return 0;
    }

    ULONG Host = EmuContiguousHostFromPhysical(Address);
    if(Host != 0)
    {
        return Host;
    }

    Host = EmuLockedBufferHostFromPhysical(Address);
    if(Host != 0)
    {
        return Host;
    }

    return Address;
}

static bool EmuUsb0ReadGuest(ULONG Physical, void* Dst, ULONG Size)
{
    ULONG Host = EmuUsb0HostFromPhysical(Physical);
    if(Host == 0 || Dst == NULL || Size == 0)
    {
        return false;
    }

    __try
    {
        memcpy(Dst, (const void*)Host, Size);
        return true;
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

static bool EmuUsb0WriteGuest(ULONG Physical, const void* Src, ULONG Size)
{
    ULONG Host = EmuUsb0HostFromPhysical(Physical);
    if(Host == 0 || Src == NULL || Size == 0)
    {
        return false;
    }

    __try
    {
        memcpy((void*)Host, Src, Size);
        return true;
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

static bool EmuUsb0ReadGuestDword(ULONG Physical, ULONG* Value)
{
    return EmuUsb0ReadGuest(Physical, Value, sizeof(*Value));
}

static bool EmuUsb0WriteGuestDword(ULONG Physical, ULONG Value)
{
    return EmuUsb0WriteGuest(Physical, &Value, sizeof(Value));
}

// The stub device: an original Xbox "Duke" gamepad. XID gamepads are
// vendor-specific (interface class 0x58, subclass 0x42), full-speed, with an
// interrupt IN (0x81) and interrupt OUT (0x02) endpoint of 32 bytes each.
static const UCHAR g_EmuUsb0DeviceDescriptor[18] = {
    0x12, 0x01, 0x10, 0x01, 0x00, 0x00, 0x00, 0x08, // USB 1.10, MPS0 = 8
    0x5E, 0x04, 0x02, 0x02, 0x00, 0x01, 0x00, 0x00, // 045E:0202 (Duke)
    0x00, 0x01
};
static const UCHAR g_EmuUsb0ConfigDescriptor[32] = {
    0x09, 0x02, 0x20, 0x00, 0x01, 0x01, 0x00, 0x80, 0x32, // config, 32 bytes total
    0x09, 0x04, 0x00, 0x00, 0x02, 0x58, 0x42, 0x00, 0x00, // interface: XID gamepad
    0x07, 0x05, 0x81, 0x03, 0x20, 0x00, 0x04,             // interrupt IN, 32 bytes
    0x07, 0x05, 0x02, 0x03, 0x20, 0x00, 0x04              // interrupt OUT, 32 bytes
};
// XID descriptor (vendor GET_DESCRIPTOR 0xC1/0x06, wValue 0x4200): bcdXid 1.00,
// bType 1 (game controller), bSubType 1 (Duke), 20-byte input / 6-byte output
// reports, no alternate product ids.
static const UCHAR g_EmuUsb0XidDescriptor[16] = {
    0x10, 0x42, 0x00, 0x01, 0x01, 0x01, 0x14, 0x06,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF
};

struct EmuUsb0StubDeviceState
{
    UCHAR Address;
    UCHAR Configuration;
};
static EmuUsb0StubDeviceState g_EmuUsb0StubDevices[EmuUsbPortCount];

// In-flight control-transfer state, one slot per endpoint descriptor. A SETUP
// stage parks the request and its precomputed response here; the following
// data/status TDs on the same ED consume it.
struct EmuUsb0ControlSlot
{
    ULONG EdPhys;
    bool Active;
    bool Stalled;
    UCHAR Setup[8];
    UCHAR Response[64];
    ULONG ResponseLength;
    ULONG ResponseOffset;
};
static EmuUsb0ControlSlot g_EmuUsb0ControlSlots[8];

static EmuUsb0ControlSlot* EmuUsb0SlotForEd(ULONG EdPhys)
{
    for(ULONG i = 0; i < sizeof(g_EmuUsb0ControlSlots) / sizeof(g_EmuUsb0ControlSlots[0]); ++i)
    {
        if(g_EmuUsb0ControlSlots[i].Active && g_EmuUsb0ControlSlots[i].EdPhys == EdPhys)
        {
            return &g_EmuUsb0ControlSlots[i];
        }
    }
    for(ULONG i = 0; i < sizeof(g_EmuUsb0ControlSlots) / sizeof(g_EmuUsb0ControlSlots[0]); ++i)
    {
        if(!g_EmuUsb0ControlSlots[i].Active)
        {
            memset(&g_EmuUsb0ControlSlots[i], 0, sizeof(g_EmuUsb0ControlSlots[i]));
            g_EmuUsb0ControlSlots[i].EdPhys = EdPhys;
            return &g_EmuUsb0ControlSlots[i];
        }
    }

    // All slots busy (should not happen with one device): recycle the first.
    memset(&g_EmuUsb0ControlSlots[0], 0, sizeof(g_EmuUsb0ControlSlots[0]));
    g_EmuUsb0ControlSlots[0].EdPhys = EdPhys;
    return &g_EmuUsb0ControlSlots[0];
}

// Match an ED's function address to a stub device. Address 0 (the default
// address, used before SET_ADDRESS completes) routes to the first device still
// unaddressed, falling back to the first device.
static EmuUsb0StubDeviceState* EmuUsb0StubDeviceForFunction(ULONG FunctionAddress)
{
    const LONG Ports = EmuUsb0ConfiguredConnectPorts();

    if(FunctionAddress != 0)
    {
        for(LONG Port = 0; Port < Ports; ++Port)
        {
            if(g_EmuUsb0StubDevices[Port].Address == FunctionAddress)
            {
                return &g_EmuUsb0StubDevices[Port];
            }
        }
        return NULL;
    }

    for(LONG Port = 0; Port < Ports; ++Port)
    {
        if(g_EmuUsb0StubDevices[Port].Address == 0)
        {
            return &g_EmuUsb0StubDevices[Port];
        }
    }
    return Ports > 0 ? &g_EmuUsb0StubDevices[0] : NULL;
}

static void EmuUsb0SlotSetResponse(EmuUsb0ControlSlot* Slot, const UCHAR* Data,
                                   ULONG Length, ULONG RequestedLength)
{
    if(Length > RequestedLength)
    {
        Length = RequestedLength;
    }
    if(Length > sizeof(Slot->Response))
    {
        Length = sizeof(Slot->Response);
    }
    if(Data != NULL && Length != 0)
    {
        memcpy(Slot->Response, Data, Length);
    }
    Slot->ResponseLength = Length;
    Slot->ResponseOffset = 0;
}

// Service a SETUP packet against the stub gamepad. Returns false to stall the
// transfer's remaining stages (the reply real hardware gives to a request it
// does not implement).
static bool EmuUsb0StubHandleSetup(EmuUsb0ControlSlot* Slot, ULONG FunctionAddress)
{
    const UCHAR RequestType = Slot->Setup[0];
    const UCHAR Request = Slot->Setup[1];
    const ULONG ValueW = Slot->Setup[2] | ((ULONG)Slot->Setup[3] << 8);
    const ULONG LengthW = Slot->Setup[6] | ((ULONG)Slot->Setup[7] << 8);

    Slot->ResponseLength = 0;
    Slot->ResponseOffset = 0;

    EmuUsb0StubDeviceState* Device = EmuUsb0StubDeviceForFunction(FunctionAddress);
    if(Device == NULL)
    {
        return false;
    }

    if(RequestType == 0x80 && Request == 6) // GET_DESCRIPTOR
    {
        const ULONG DescriptorType = ValueW >> 8;
        if(DescriptorType == 1)
        {
            EmuUsb0SlotSetResponse(Slot, g_EmuUsb0DeviceDescriptor,
                                   sizeof(g_EmuUsb0DeviceDescriptor), LengthW);
            return true;
        }
        if(DescriptorType == 2)
        {
            EmuUsb0SlotSetResponse(Slot, g_EmuUsb0ConfigDescriptor,
                                   sizeof(g_EmuUsb0ConfigDescriptor), LengthW);
            return true;
        }
        return false; // strings etc. -- none advertised
    }

    if(RequestType == 0x00 && Request == 5) // SET_ADDRESS
    {
        Device->Address = (UCHAR)(ValueW & 0x7F);
        return true;
    }

    if(RequestType == 0x00 && Request == 9) // SET_CONFIGURATION
    {
        Device->Configuration = (UCHAR)(ValueW & 0xFF);
        return true;
    }

    if(RequestType == 0x80 && Request == 8) // GET_CONFIGURATION
    {
        EmuUsb0SlotSetResponse(Slot, &Device->Configuration, 1, LengthW);
        return true;
    }

    if((RequestType == 0x80 || RequestType == 0x81 || RequestType == 0x82) &&
       Request == 0) // GET_STATUS (device/interface/endpoint)
    {
        static const UCHAR Status[2] = { 0x00, 0x00 };
        EmuUsb0SlotSetResponse(Slot, Status, sizeof(Status), LengthW);
        return true;
    }

    if((RequestType == 0x00 || RequestType == 0x01 || RequestType == 0x02) &&
       (Request == 1 || Request == 3)) // CLEAR_FEATURE / SET_FEATURE
    {
        return true;
    }

    if(RequestType == 0x01 && Request == 11) // SET_INTERFACE
    {
        return true;
    }

    if(RequestType == 0x81 && Request == 10) // GET_INTERFACE
    {
        static const UCHAR AltSetting = 0x00;
        EmuUsb0SlotSetResponse(Slot, &AltSetting, 1, LengthW);
        return true;
    }

    if(RequestType == 0xC1 && Request == 6 && ValueW == 0x4200) // XID descriptor
    {
        EmuUsb0SlotSetResponse(Slot, g_EmuUsb0XidDescriptor,
                               sizeof(g_EmuUsb0XidDescriptor), LengthW);
        return true;
    }

    if(RequestType == 0xC1 && Request == 1) // XID GET_CAPABILITIES
    {
        UCHAR Capabilities[20];
        memset(Capabilities, 0xFF, sizeof(Capabilities));
        Capabilities[0] = 0x00;
        if((ValueW >> 8) == 1) // input capabilities: 20-byte report
        {
            Capabilities[1] = 0x14;
            EmuUsb0SlotSetResponse(Slot, Capabilities, 20, LengthW);
            return true;
        }
        if((ValueW >> 8) == 2) // output capabilities: 6-byte report
        {
            Capabilities[1] = 0x06;
            EmuUsb0SlotSetResponse(Slot, Capabilities, 6, LengthW);
            return true;
        }
        return false;
    }

    if(RequestType == 0xA1 && Request == 1 && (ValueW >> 8) == 1) // XID GET_REPORT
    {
        // Live 20-byte report from the host-input cache (neutral until the
        // delivery thread's first refresh).
        UCHAR Report[EmuUsbXidReportSize] = { 0 };
        EmuXidGetInputReport((ULONG)(Device - g_EmuUsb0StubDevices), Report);
        EmuUsb0SlotSetResponse(Slot, Report, sizeof(Report), LengthW);
        return true;
    }

    if(RequestType == 0x21 && Request == 9) // XID SET_REPORT (rumble) -- accept
    {
        return true;
    }

    return false;
}

static ULONG g_EmuUsb0DoneQueueHead = 0;
static volatile LONG g_EmuUsb0EngineBusy = 0;

// Opt-in engine trace (CXBX_USB_TD_TRACE=1): reports what the list walk
// actually sees -- list heads, each ED's raw dwords and the resolved host
// address -- so a driver whose transfers never retire can be triaged from the
// run log. State-change gated, so the 125 Hz idle walk stays quiet.
static bool EmuUsb0TdTraceEnabled(void)
{
    static LONG s_Enabled = -1;
    if(s_Enabled < 0)
    {
        char Value[8] = { 0 };
        s_Enabled =
            GetEnvironmentVariableA("CXBX_USB_TD_TRACE", Value, sizeof(Value)) != 0 ? 1 : 0;
    }
    return s_Enabled != 0;
}

// Retire one TD: write back its condition code and buffer pointer, push it on
// the done queue (NextTD becomes the done-queue link, as on hardware), and
// advance the ED's head past it -- halting the endpoint on error. Quiet
// suppresses the per-TD log line: periodic interrupt endpoints retire a TD
// every few frames forever, unlike the finite enumeration traffic.
static void EmuUsb0RetireTd(ULONG EdPhys, ULONG TdPhys, ULONG TdControl,
                            ULONG NewBufferPointer, ULONG ConditionCode,
                            bool HaltEndpoint, bool Quiet = false)
{
    ULONG NextTd = 0;
    static_cast<void>(EmuUsb0ReadGuestDword(TdPhys + 8, &NextTd));

    ULONG HeadP = 0;
    static_cast<void>(EmuUsb0ReadGuestDword(EdPhys + 8, &HeadP));

    // Preserve the transfer fields, clear the error count, set the condition.
    const ULONG UpdatedControl = (TdControl & 0x03FFFFFF) | (ConditionCode << 28);
    static_cast<void>(EmuUsb0WriteGuestDword(TdPhys + 0, UpdatedControl));
    static_cast<void>(EmuUsb0WriteGuestDword(TdPhys + 4, NewBufferPointer));
    static_cast<void>(EmuUsb0WriteGuestDword(TdPhys + 8, g_EmuUsb0DoneQueueHead));
    g_EmuUsb0DoneQueueHead = TdPhys;

    ULONG NewHead = (NextTd & ~0xFu) | (HeadP & EmuUsbEdHeadToggleCarry);
    if(HaltEndpoint)
    {
        NewHead |= EmuUsbEdHeadHalted;
    }
    static_cast<void>(EmuUsb0WriteGuestDword(EdPhys + 8, NewHead));

    if(!Quiet)
    {
        printf("Emu (0x%lX): USB0 TD 0x%.08lX retired cc=%lu%s.\n",
               GetCurrentThreadId(), TdPhys, ConditionCode,
               HaltEndpoint ? " (endpoint halted)" : "");
        fflush(stdout);
    }
}

// Service a non-control endpoint of the stub gamepad. Interrupt IN (0x81)
// completes ONE queued TD per engine pass with the freshest cached 20-byte XID
// input report -- one report per frame tick approximates the 4 ms polling
// cadence the endpoint is enumerated with, and keeps a multi-TD queue from
// draining in a single pass with identical data. Interrupt OUT (0x02, rumble)
// TDs are accepted and their data discarded. The direction comes from the
// ED's D field (01 OUT / 10 IN); the 00/11 "get from TD" encodings fall back
// to the TD's DP bits. Data toggles are not modeled: nothing in this engine
// consumes them, and the guest driver only ever sees the carry bit it wrote.
static void EmuUsb0ProcessInterruptEndpoint(ULONG EdPhys, ULONG EdControl,
                                            ULONG TailP)
{
    const ULONG FunctionAddress = EdControl & 0x7F;
    EmuUsb0StubDeviceState* Device = EmuUsb0StubDeviceForFunction(FunctionAddress);
    if(Device == NULL)
    {
        return; // no stub device at this address: TDs stay pending (a NAK)
    }

    ULONG HeadP = 0;
    if(!EmuUsb0ReadGuestDword(EdPhys + 8, &HeadP) ||
       (HeadP & EmuUsbEdHeadHalted) != 0)
    {
        return;
    }

    const ULONG TdPhys = HeadP & ~0xFu;
    if(TdPhys == 0 || TdPhys == (TailP & ~0xFu))
    {
        return; // queue empty
    }

    ULONG Td[4];
    if(!EmuUsb0ReadGuest(TdPhys, Td, sizeof(Td)))
    {
        return;
    }

    ULONG Direction = (EdControl >> 11) & 3;
    if(Direction != 1 && Direction != 2)
    {
        Direction = (Td[0] >> 19) & 3;
    }

    const ULONG Cbp = Td[1];
    const ULONG BufferEnd = Td[3];
    const ULONG BufferLength =
        (Cbp != 0 && BufferEnd >= Cbp) ? BufferEnd - Cbp + 1 : 0;
    const bool Quiet = !EmuUsb0TdTraceEnabled();

    if(Direction == 2) // interrupt IN: deliver an XID input report
    {
        UCHAR Report[EmuUsbXidReportSize] = { 0 };
        EmuXidGetInputReport((ULONG)(Device - g_EmuUsb0StubDevices), Report);

        const ULONG Copy =
            BufferLength < EmuUsbXidReportSize ? BufferLength : EmuUsbXidReportSize;
        if(Copy != 0 && !EmuUsb0WriteGuest(Cbp, Report, Copy))
        {
            EmuUsb0RetireTd(EdPhys, TdPhys, Td[0], Cbp, EmuUsbTdCcStall, true);
            return;
        }

        if(!Quiet)
        {
            printf("Emu (0x%lX): USB0 TDT intr-IN ep 0x%lX report "
                   "btn=%.02X%.02X copy=%lu -> TD 0x%.08lX.\n",
                   GetCurrentThreadId(), (EdControl >> 7) & 0xF, Report[3],
                   Report[2], Copy, TdPhys);
            fflush(stdout);
        }

        const ULONG NewCbp = (Copy == BufferLength) ? 0 : Cbp + Copy;
        EmuUsb0RetireTd(EdPhys, TdPhys, Td[0], NewCbp, EmuUsbTdCcNoError, false,
                        Quiet);
        return;
    }

    if(Direction == 1) // interrupt OUT (rumble): accept, discard the data
    {
        EmuUsb0RetireTd(EdPhys, TdPhys, Td[0], 0, EmuUsbTdCcNoError, false,
                        Quiet);
        return;
    }

    // A SETUP-encoded TD on a non-control endpoint is not a valid schedule.
    EmuUsb0RetireTd(EdPhys, TdPhys, Td[0], Cbp, EmuUsbTdCcStall, true);
}

// Service every ready TD queued on one endpoint descriptor.
static void EmuUsb0ProcessEndpoint(ULONG EdPhys)
{
    ULONG EdControl = 0;
    ULONG TailP = 0;
    if(!EmuUsb0ReadGuestDword(EdPhys + 0, &EdControl) ||
       !EmuUsb0ReadGuestDword(EdPhys + 4, &TailP))
    {
        if(EmuUsb0TdTraceEnabled())
        {
            printf("Emu (0x%lX): USB0 TDT ED 0x%.08lX unreadable (host 0x%.08lX).\n",
                   GetCurrentThreadId(), EdPhys, EmuUsb0HostFromPhysical(EdPhys));
            fflush(stdout);
        }
        return;
    }

    if(EmuUsb0TdTraceEnabled())
    {
        ULONG HeadNow = 0;
        static_cast<void>(EmuUsb0ReadGuestDword(EdPhys + 8, &HeadNow));
        static ULONG s_LastReported[8][4];
        const ULONG Slot = (EdPhys >> 4) & 7;
        if(s_LastReported[Slot][0] != EdPhys || s_LastReported[Slot][1] != EdControl ||
           s_LastReported[Slot][2] != TailP || s_LastReported[Slot][3] != HeadNow)
        {
            s_LastReported[Slot][0] = EdPhys;
            s_LastReported[Slot][1] = EdControl;
            s_LastReported[Slot][2] = TailP;
            s_LastReported[Slot][3] = HeadNow;
            printf("Emu (0x%lX): USB0 TDT ED 0x%.08lX (host 0x%.08lX) ctrl=0x%.08lX "
                   "tail=0x%.08lX head=0x%.08lX.\n",
                   GetCurrentThreadId(), EdPhys, EmuUsb0HostFromPhysical(EdPhys),
                   EdControl, TailP, HeadNow);
            fflush(stdout);
        }
    }

    if((EdControl & (EmuUsbEdSkip | EmuUsbEdIsochronous)) != 0)
    {
        return;
    }

    const ULONG FunctionAddress = EdControl & 0x7F;
    const ULONG EndpointNumber = (EdControl >> 7) & 0xF;
    if(EndpointNumber != 0)
    {
        EmuUsb0ProcessInterruptEndpoint(EdPhys, EdControl, TailP);
        return;
    }

    for(ULONG Processed = 0; Processed < 32; ++Processed)
    {
        ULONG HeadP = 0;
        if(!EmuUsb0ReadGuestDword(EdPhys + 8, &HeadP))
        {
            return;
        }
        if((HeadP & EmuUsbEdHeadHalted) != 0)
        {
            return;
        }

        const ULONG TdPhys = HeadP & ~0xFu;
        if(TdPhys == 0 || TdPhys == (TailP & ~0xFu))
        {
            return; // queue empty
        }

        ULONG Td[4];
        if(!EmuUsb0ReadGuest(TdPhys, Td, sizeof(Td)))
        {
            return;
        }

        const ULONG Direction = (Td[0] >> 19) & 3; // 0=SETUP, 1=OUT, 2=IN
        const ULONG Cbp = Td[1];
        const ULONG BufferEnd = Td[3];
        const ULONG BufferLength =
            (Cbp != 0 && BufferEnd >= Cbp) ? BufferEnd - Cbp + 1 : 0;

        EmuUsb0ControlSlot* Slot = EmuUsb0SlotForEd(EdPhys);

        if(Direction == 0) // SETUP stage
        {
            if(BufferLength < 8 || !EmuUsb0ReadGuest(Cbp, Slot->Setup, 8))
            {
                EmuUsb0RetireTd(EdPhys, TdPhys, Td[0], Cbp, EmuUsbTdCcStall, true);
                continue;
            }

            Slot->Active = true;
            Slot->Stalled = !EmuUsb0StubHandleSetup(Slot, FunctionAddress);

            printf("Emu (0x%lX): USB0 SETUP fa=%lu bmReq=0x%.02X bReq=0x%.02X "
                   "wValue=0x%.04lX wLength=%lu -> %s.\n",
                   GetCurrentThreadId(), FunctionAddress, Slot->Setup[0],
                   Slot->Setup[1],
                   (ULONG)(Slot->Setup[2] | ((ULONG)Slot->Setup[3] << 8)),
                   (ULONG)(Slot->Setup[6] | ((ULONG)Slot->Setup[7] << 8)),
                   Slot->Stalled ? "STALL" : "ok");
            fflush(stdout);

            EmuUsb0RetireTd(EdPhys, TdPhys, Td[0], 0, EmuUsbTdCcNoError, false);
        }
        else if(Direction == 2) // IN: data stage or status of an OUT/no-data request
        {
            if(Slot->Stalled)
            {
                EmuUsb0RetireTd(EdPhys, TdPhys, Td[0], Cbp, EmuUsbTdCcStall, true);
                continue;
            }

            ULONG Remaining = 0;
            if(Slot->Active && Slot->ResponseLength > Slot->ResponseOffset)
            {
                Remaining = Slot->ResponseLength - Slot->ResponseOffset;
            }
            ULONG Copy = Remaining < BufferLength ? Remaining : BufferLength;
            if(EmuUsb0TdTraceEnabled() && Copy != 0)
            {
                printf("Emu (0x%lX): USB0 TDT IN data phys 0x%.08lX -> host 0x%.08lX "
                       "copy=%lu first=%.02X%.02X.\n",
                       GetCurrentThreadId(), Cbp, EmuUsb0HostFromPhysical(Cbp), Copy,
                       Slot->Response[Slot->ResponseOffset],
                       Copy > 1 ? Slot->Response[Slot->ResponseOffset + 1] : 0);
                fflush(stdout);
            }
            if(Copy != 0 &&
               !EmuUsb0WriteGuest(Cbp, Slot->Response + Slot->ResponseOffset, Copy))
            {
                EmuUsb0RetireTd(EdPhys, TdPhys, Td[0], Cbp, EmuUsbTdCcStall, true);
                continue;
            }
            Slot->ResponseOffset += Copy;

            if(BufferLength == 0)
            {
                Slot->Active = false; // zero-length status stage completes the transfer
            }

            // Fully-filled buffer reads back CBP=0; a short packet leaves CBP
            // just past the last byte written (lenient: short IN completes
            // NoError regardless of the TD's bufferRounding bit).
            const ULONG NewCbp = (Copy == BufferLength) ? 0 : Cbp + Copy;
            EmuUsb0RetireTd(EdPhys, TdPhys, Td[0], NewCbp, EmuUsbTdCcNoError, false);
        }
        else if(Direction == 1) // OUT: data stage or status of an IN request
        {
            if(Slot->Stalled)
            {
                EmuUsb0RetireTd(EdPhys, TdPhys, Td[0], Cbp, EmuUsbTdCcStall, true);
                continue;
            }

            if(BufferLength == 0)
            {
                Slot->Active = false; // status stage completes the transfer
            }
            EmuUsb0RetireTd(EdPhys, TdPhys, Td[0], 0, EmuUsbTdCcNoError, false);
        }
        else // reserved direction encoding
        {
            EmuUsb0RetireTd(EdPhys, TdPhys, Td[0], Cbp, EmuUsbTdCcStall, true);
        }
    }
}

static void EmuUsb0ProcessEndpointList(ULONG HeadRegisterOffset)
{
    ULONG EdPhys =
        EmuUsb0CachedRegister(EmuUsb0MmioBase + HeadRegisterOffset, 0) & ~0xFu;

    if(EmuUsb0TdTraceEnabled())
    {
        static ULONG s_LastHead[2] = { 0xFFFFFFFF, 0xFFFFFFFF };
        const ULONG Index = HeadRegisterOffset == EmuUsbHcControlHeadEd ? 0 : 1;
        if(s_LastHead[Index] != EdPhys)
        {
            s_LastHead[Index] = EdPhys;
            printf("Emu (0x%lX): USB0 TDT %s list head now 0x%.08lX.\n",
                   GetCurrentThreadId(),
                   Index == 0 ? "control" : "bulk", EdPhys);
            fflush(stdout);
        }
    }

    for(ULONG Count = 0; Count < 32 && EdPhys != 0; ++Count)
    {
        EmuUsb0ProcessEndpoint(EdPhys);

        ULONG NextEd = 0;
        if(!EmuUsb0ReadGuestDword(EdPhys + 12, &NextEd))
        {
            return;
        }
        EdPhys = NextEd & ~0xFu;
    }
}

// Walk the periodic schedule: the HCCA opens with 32 interrupt-ED list heads,
// one per frame slot. Drivers build a polling tree where several slots share
// ED chains (a 4 ms endpoint appears in 8 of the 32), so each pass dedups on
// the ED address -- otherwise one pass would service the same endpoint many
// times over and flood it with duplicate reports. Chains converge: once an
// already-visited ED shows up, the rest of that chain was walked too.
static void EmuUsb0ProcessPeriodicLists(ULONG Hcca)
{
    ULONG Visited[64];
    ULONG VisitedCount = 0;

    for(ULONG Entry = 0; Entry < 32; ++Entry)
    {
        ULONG EdPhys = 0;
        if(!EmuUsb0ReadGuestDword(Hcca + Entry * 4, &EdPhys))
        {
            continue;
        }
        EdPhys &= ~0xFu;

        for(ULONG Count = 0; Count < 32 && EdPhys != 0; ++Count)
        {
            bool AlreadyVisited = false;
            for(ULONG i = 0; i < VisitedCount; ++i)
            {
                if(Visited[i] == EdPhys)
                {
                    AlreadyVisited = true;
                    break;
                }
            }
            if(AlreadyVisited)
            {
                break;
            }
            if(VisitedCount < sizeof(Visited) / sizeof(Visited[0]))
            {
                Visited[VisitedCount++] = EdPhys;
            }

            EmuUsb0ProcessEndpoint(EdPhys);

            ULONG NextEd = 0;
            if(!EmuUsb0ReadGuestDword(EdPhys + 12, &NextEd))
            {
                break;
            }
            EdPhys = NextEd & ~0xFu;
        }
    }
}

// Publish accumulated retired TDs: hardware only writes a new HccaDoneHead
// once the driver has acknowledged the previous one by clearing WDH.
static void EmuUsb0FlushDoneQueue(void)
{
    if(g_EmuUsb0DoneQueueHead == 0 ||
       (g_EmuUsb0IntStatus & EmuUsbIntStatusWDH) != 0)
    {
        return;
    }

    const ULONG Hcca =
        EmuUsb0CachedRegister(EmuUsb0MmioBase + EmuUsbHcHcca, 0) & ~0xFFu;
    if(Hcca == 0)
    {
        return;
    }

    if(!EmuUsb0WriteGuestDword(Hcca + EmuUsbHccaDoneHeadOffset,
                               g_EmuUsb0DoneQueueHead))
    {
        return;
    }

    // Enumeration produces a handful of these; a live interrupt endpoint
    // produces one per pass forever. Log the first stretch, then go quiet
    // unless the TD trace is on.
    static LONG s_LoggedFlushes = 0;
    if(s_LoggedFlushes < 64 || EmuUsb0TdTraceEnabled())
    {
        ++s_LoggedFlushes;
        printf("Emu (0x%lX): USB0 done head 0x%.08lX -> HCCA, WDH raised.\n",
               GetCurrentThreadId(), g_EmuUsb0DoneQueueHead);
        fflush(stdout);
    }

    g_EmuUsb0DoneQueueHead = 0;
    g_EmuUsb0IntStatus |= EmuUsbIntStatusWDH;
}

static void EmuUsb0RunTransferEngine(void)
{
    if(EmuUsb0ConfiguredConnectPorts() <= 0)
    {
        return;
    }

    const ULONG Control =
        EmuUsb0CachedRegister(EmuUsb0MmioBase + EmuUsbHcControl, 0);
    if((Control & EmuUsbHcControlHcfsMask) != EmuUsbHcControlHcfsOperational)
    {
        return;
    }

    // Guest threads and the USB delivery thread can both land here; a single
    // pass at a time keeps a TD from being retired twice.
    if(InterlockedCompareExchange(&g_EmuUsb0EngineBusy, 1, 0) != 0)
    {
        return;
    }

    // The delivery thread refreshes injected reports at the SOF cadence; when
    // it is not running (CXBX_USB_IRQ off) the guest's own MMIO polls are the
    // only tick, so a polling XID driver would read a neutral gamepad forever.
    // The injected refresh never calls the host backend and is MMIO-safe.
    EmuXidRefreshInjectedReports(EmuUsb0ConfiguredConnectPorts());

    // Mirror the frame number into the HCCA like the hardware's per-frame write.
    const ULONG Hcca =
        EmuUsb0CachedRegister(EmuUsb0MmioBase + EmuUsbHcHcca, 0) & ~0xFFu;
    if(Hcca != 0)
    {
        static_cast<void>(EmuUsb0WriteGuestDword(
            Hcca + EmuUsbHccaFrameNumberOffset, g_EmuUsb0FmNumber & 0xFFFF));
    }

    if((Control & EmuUsbHcControlCle) != 0)
    {
        EmuUsb0ProcessEndpointList(EmuUsbHcControlHeadEd);
    }
    if((Control & EmuUsbHcControlBle) != 0)
    {
        EmuUsb0ProcessEndpointList(EmuUsbHcBulkHeadEd);
    }
    if((Control & EmuUsbHcControlPle) != 0 && Hcca != 0)
    {
        EmuUsb0ProcessPeriodicLists(Hcca);
    }

    // The lists were serviced; consume the list-filled bits like hardware does.
    const ULONG CommandStatus =
        EmuUsb0CachedRegister(EmuUsb0MmioBase + EmuUsbHcCommandStatus, 0);
    if((CommandStatus & (EmuUsbHcCommandStatusClf | EmuUsbHcCommandStatusBlf)) != 0)
    {
        EmuStoreMmioRegister(
            EmuUsb0MmioBase + EmuUsbHcCommandStatus,
            CommandStatus & ~(EmuUsbHcCommandStatusClf | EmuUsbHcCommandStatusBlf));
    }

    EmuUsb0FlushDoneQueue();

    InterlockedExchange(&g_EmuUsb0EngineBusy, 0);
}

static ULONG EmuUsb0ReadRegister32(ULONG Address)
{
    ULONG Offset = EmuUsb0Offset(Address);
    ULONG PortIndex = 0;
    ULONG Value;

    // A polling driver must see the synthetic connect too, not only one that
    // enables the interrupt delivery thread. Likewise its port resets and
    // queued transfers must make progress even without the delivery thread.
    EmuUsb0MaybeSyntheticConnect();
    EmuUsb0AdvancePortResets();
    EmuUsb0UpdateRhscSource();
    EmuUsb0RunTransferEngine();

    if(Offset == 0)
    {
        Value = EmuUsbOhciRevision;
    }
    else if(EmuUsb0IsPortStatus(Offset, &PortIndex))
    {
        Value = g_EmuUsb0PortStatus[PortIndex];
    }
    else if(Offset == EmuUsbHcRhDescriptorA)
    {
        // Keep whatever the driver wrote back (it read-modify-writes this
        // register during init) but always report the real port count.
        Value = EmuUsb0CachedRegister(Address, 0);
        Value &= ~EmuUsbRhDescriptorANdpMask;
        Value |= EmuUsbPortCount | EmuUsbRhDescriptorANps | EmuUsbRhDescriptorANocp;
    }
    else if(Offset == EmuUsbHcCommandStatus)
    {
        // The controller reset bit self-clears once the reset completes.
        Value = EmuUsb0CachedRegister(Address, 0) & ~EmuUsbHcCommandStatusReset;
    }
    else if(Offset == EmuUsbHcInterruptStatus)
    {
        Value = g_EmuUsb0IntStatus;
    }
    else if(Offset == EmuUsbHcInterruptEnable)
    {
        Value = g_EmuUsb0IntEnable;
    }
    else if(Offset == EmuUsbHcFmNumber)
    {
        Value = g_EmuUsb0FmNumber;
    }
    else
    {
        Value = EmuUsb0CachedRegister(Address, 0);
    }

    printf("Emu (0x%lX): USB0 MMIO read 0x%.08lX = 0x%.08lX.\n",
           GetCurrentThreadId(), Address, Value);
    fflush(stdout);

    return Value;
}

// Apply OHCI HcRhPortStatus write semantics: set/clear enable, power and reset,
// and write-1-to-clear the change bits. With no device attached (CCS clear) the
// enable/reset writes are no-ops and the change bits simply clear, so the
// guest's "clear change, re-read" hub poll terminates.
static void EmuUsb0WritePortStatus(ULONG PortIndex, ULONG Value)
{
    ULONG Status = g_EmuUsb0PortStatus[PortIndex];

    if(Value & (1u << 0)) // ClearPortEnable
        Status &= ~EmuUsbPortPES;
    if((Value & (1u << 1)) && (Status & EmuUsbPortCCS)) // SetPortEnable
        Status |= EmuUsbPortPES;
    if((Value & (1u << 4)) && (Status & EmuUsbPortCCS)) // SetPortReset -> in progress
    {
        // Port disabled while the reset runs; EmuUsb0AdvancePortResets
        // completes it (PES + PRSC) a couple of ticks later.
        Status = (Status | EmuUsbPortPRS) & ~EmuUsbPortPES;
        g_EmuUsb0PortResetTicks[PortIndex] = 2;
        // A bus reset returns the attached device to its default state.
        g_EmuUsb0StubDevices[PortIndex].Address = 0;
        g_EmuUsb0StubDevices[PortIndex].Configuration = 0;
    }
    if(Value & (1u << 8)) // SetPortPower
        Status |= EmuUsbPortPPS;
    if(Value & (1u << 9)) // ClearPortPower
        Status &= ~EmuUsbPortPPS;

    Status &= ~(Value & EmuUsbPortChangeMask); // write-1-to-clear change bits
    g_EmuUsb0PortStatus[PortIndex] = Status;
}

static void EmuUsb0WriteRegister32(ULONG Address, ULONG Value)
{
    ULONG Offset = EmuUsb0Offset(Address);
    ULONG PortIndex = 0;

    if(EmuUsb0IsPortStatus(Offset, &PortIndex))
        EmuUsb0WritePortStatus(PortIndex, Value);
    else if(Offset == EmuUsbHcInterruptStatus)
        g_EmuUsb0IntStatus &= ~Value; // write-1-to-clear
    else if(Offset == EmuUsbHcInterruptEnable)
        g_EmuUsb0IntEnable |= Value; // set-bits register
    else if(Offset == EmuUsbHcInterruptDisable)
        g_EmuUsb0IntEnable &= ~Value; // paired clear-bits register
    else
        EmuStoreMmioRegister(Address, Value);

    // The driver announcing freshly queued work (ControlListFilled /
    // BulkListFilled) is the natural moment to service the lists.
    if(Offset == EmuUsbHcCommandStatus &&
       (Value & (EmuUsbHcCommandStatusClf | EmuUsbHcCommandStatusBlf)) != 0)
    {
        EmuUsb0RunTransferEngine();
    }

    printf("Emu (0x%lX): USB0 MMIO write 0x%.08lX = 0x%.08lX.\n",
           GetCurrentThreadId(), Address, Value);
    fflush(stdout);
}

static const ULONG EmuApuVpVoiceSelect = 0x000202F8;
static const ULONG EmuApuVpVoiceOn = 0x00020124;
static const ULONG EmuApuVpVoiceOff = 0x00020128;
static ULONG g_EmuApuSelectedVoice = 0xFFFF;
static volatile LONG g_EmuApuVoiceOffPending[8]; // 256-bit set

static BYTE* EmuApuGetVoiceState(ULONG Voice)
{
    if(Voice >= 256 || g_EmuDsoundApuContextTable == 0 ||
       IsBadReadPtr((void*)(g_EmuDsoundApuContextTable + 0x30), sizeof(PVOID)))
    {
        return NULL;
    }

    BYTE* VoiceArray = *(BYTE**)(g_EmuDsoundApuContextTable + 0x30);
    BYTE* State = VoiceArray != NULL ? VoiceArray + Voice * 0x80 : NULL;
    return State != NULL && !IsBadWritePtr(State, 0x80) ? State : NULL;
}

static void EmuApuMirrorVoiceMethod(ULONG Method, ULONG Value)
{
    BYTE* State = EmuApuGetVoiceState(g_EmuApuSelectedVoice);
    if(State == NULL)
    {
        return;
    }

    ULONG StateOffset = 0xFFFFFFFF;
    if(Method >= 0x00020300 && Method <= 0x0002031C)
    {
        StateOffset = Method - 0x00020300;
    }
    else if(Method >= 0x00020360 && Method <= 0x0002036C)
    {
        StateOffset = Method - 0x00020300;
    }
    else if(Method >= 0x00020374 && Method <= 0x0002037C)
    {
        StateOffset = Method - 0x00020300;
    }
    else
    {
        switch(Method)
        {
            case 0x000203A0: StateOffset = 0x20; break;
            case 0x000203A4: StateOffset = 0x24; break;
            case 0x000203D8: StateOffset = 0x58; break;
            case 0x000203DC: StateOffset = 0x5C; break;
            default: break;
        }
    }

    if(StateOffset == 0xFFFFFFFF)
    {
        return;
    }
    if(StateOffset == 0x20 || StateOffset == 0x24 ||
       StateOffset == 0x58 || StateOffset == 0x5C)
    {
        ULONG& Field = *(ULONG*)(State + StateOffset);
        Field = (Field & 0xFF000000) | (Value & 0x00FFFFFF);
    }
    else if(StateOffset == 0x7C)
    {
        ULONG& Field = *(ULONG*)(State + StateOffset);
        Field = (Field & 0x0000FFFF) | (Value & 0xFFFF0000);
    }
    else
    {
        *(ULONG*)(State + StateOffset) = Value;
    }
}

static void EmuApuAdvanceSelectedVoice()
{
    static DWORD LastTick[256] = {};
    static unsigned __int64 Remainder[256] = {};

    const ULONG Voice = g_EmuApuSelectedVoice;
    BYTE* State = EmuApuGetVoiceState(Voice);
    if(State == NULL)
    {
        return;
    }

    const DWORD Now = GetTickCount();
    DWORD& Previous = LastTick[Voice];
    if(Previous == 0)
    {
        Previous = Now;
        return;
    }
    const DWORD ElapsedMs = Now - Previous;
    if(ElapsedMs == 0)
    {
        return;
    }
    Previous = Now;

    const ULONG VoiceState = *(ULONG*)(State + 0x54);
    if((VoiceState & 0x00200000) == 0 || (VoiceState & 0x00040000) != 0)
    {
        return;
    }

    const ULONG Format = *(ULONG*)(State + 0x04);
    const int Pitch = (short)(*(ULONG*)(State + 0x7C) >> 16);
    const unsigned ContainerBytes[] = { 1, 2, 1, 4 };
    const ULONG BytesPerSample = ContainerBytes[(Format >> 30) & 3];
    const ULONG Channels = (Format & 0x08000000) != 0 ? 2 : 1;
    const double SamplesPerSecond = 48000.0 * pow(2.0, Pitch / 4096.0);
    const unsigned __int64 BytesPerSecond =
        (unsigned __int64)(SamplesPerSecond * BytesPerSample * Channels);
    const unsigned __int64 Numerator =
        BytesPerSecond * ElapsedMs + Remainder[Voice];
    ULONG Advance = (ULONG)(Numerator / 1000);
    Remainder[Voice] = Numerator % 1000;
    if(Advance == 0)
    {
        return;
    }

    ULONG& OffsetAndLevel = *(ULONG*)(State + 0x58);
    const ULONG Current = OffsetAndLevel & 0x00FFFFFF;
    const ULONG LoopStart = *(ULONG*)(State + 0x24) & 0x00FFFFFF;
    const ULONG End = *(ULONG*)(State + 0x5C) & 0x00FFFFFF;
    static LONG TraceCount = 0;
    if(getenv("CXBX_APU_CURSOR_TRACE") != NULL &&
       InterlockedIncrement(&TraceCount) <= 32)
    {
        printf("Emu (0x%lX): APU cursor voice=0x%02lX state=0x%.08lX "
               "format=0x%.08lX pitch=%d cbo=0x%.06lX lbo=0x%.06lX "
               "ebo=0x%.06lX advance=0x%lX.\n",
               GetCurrentThreadId(), Voice, VoiceState, Format, Pitch, Current,
               LoopStart, End, Advance);
        fflush(stdout);
    }
    if(End < LoopStart)
    {
        return;
    }
    ULONG Next = Current + Advance;
    if(End >= LoopStart && Next > End)
    {
        if((Format & 0x02000000) != 0)
        {
            const ULONG LoopBytes = End - LoopStart + 1;
            Next = LoopStart + (Next - LoopStart) % LoopBytes;
        }
        else
        {
            Next = End;
        }
    }
    OffsetAndLevel = (OffsetAndLevel & 0xFF000000) | (Next & 0x00FFFFFF);
}

static ULONG EmuApuReadRegister32(ULONG Address)
{
    ULONG Offset = EmuApuOffset(Address);
    ULONG Value = 0;

    switch(Offset)
    {
        case EmuApuXgscnt:
            Value = GetTickCount() * 10000;
            break;

        case EmuApuVpPioFree:
            EmuApuAdvanceSelectedVoice();
            Value = EmuApuVpPioFreeQueueEmpty;
            break;

        default:
            Value = EmuApuCachedRegister(Address, 0);
            break;
    }

    if(EmuMmioTraceEnabled())
    {
        printf("Emu (0x%lX): APU MMIO read 0x%.08lX = 0x%.08lX.\n",
               GetCurrentThreadId(), Address, Value);
        fflush(stdout);
    }

    return Value;
}

static const ULONG EmuApuInterruptStatus = 0x00001000; // NV_PAPU ISTS: W1C
static const ULONG EmuApuIstsClaimBit = 0x00000001;    // "our interrupt"
static const ULONG EmuApuIstsVoiceBit = 0x00000040;    // voice event pending

// VP PIO command capture. Live traces settled the encoding by REGISTER, not
// command-word bits: every submission is strobed via 0x202F8 (voice select)
// and the 0x202FC 1/0 toggle; ActivateVoice adds a voice to the hardware
// list through 0x20120/0x20124/0x20140, while DeactivateVoice (and only it,
// in practice -- steady-state playback shows zero such writes) removes it
// through a write of the voice number to 0x20128. Record voices commanded
// off so the voice-event thread completes exactly those.
extern "C" int EmuApuConsumeOffPendingVoice(ULONG Voice)
{
    if(Voice >= 256)
        return 0;
    LONG Mask = 1 << (Voice & 31);
    return (InterlockedAnd(&g_EmuApuVoiceOffPending[Voice >> 5], ~Mask) & Mask) != 0;
}

static void EmuApuWriteRegister32(ULONG Address, ULONG Value)
{
    ULONG Offset = EmuApuOffset(Address);
    if(Offset == EmuApuVpVoiceSelect)
    {
        g_EmuApuSelectedVoice = Value & 0xFFFF;
    }
    else if(Offset == EmuApuVpVoiceOn)
    {
        BYTE* State = EmuApuGetVoiceState(Value & 0xFFFF);
        if(State != NULL)
        {
            *(ULONG*)(State + 0x54) |= 0x00200000;
            *(ULONG*)(State + 0x58) &= 0xFF000000;
        }
    }
    else if(Offset == EmuApuVpVoiceOff && (Value & 0xFFFF) < 256)
    {
        ULONG Voice = Value & 0xFFFF;
        BYTE* State = EmuApuGetVoiceState(Voice);
        if(State != NULL)
        {
            *(ULONG*)(State + 0x54) &= ~0x00200000;
        }
        InterlockedOr(&g_EmuApuVoiceOffPending[Voice >> 5], 1 << (Voice & 31));
        if(EmuMmioTraceEnabled())
        {
            printf("Emu (0x%lX): APU voice 0x%02lX commanded off.\n",
                   GetCurrentThreadId(), Voice);
            fflush(stdout);
        }
    }
    else
    {
        EmuApuMirrorVoiceMethod(Offset, Value);
    }

    if(EmuApuOffset(Address) == EmuApuInterruptStatus)
    {
        // Interrupt status is write-1-to-clear: the DSOUND ISR acks by
        // writing back the bits it read. Storing the raw value would leave
        // the status latched forever.
        ULONG Status = EmuApuCachedRegister(Address, 0);
        EmuStoreMmioRegister(Address, Status & ~Value);
    }
    else
    {
        EmuStoreMmioRegister(Address, Value);
    }

    if(EmuMmioTraceEnabled())
    {
        printf("Emu (0x%lX): APU MMIO write 0x%.08lX = 0x%.08lX.\n",
               GetCurrentThreadId(), Address, Value);
        fflush(stdout);
    }
}

// Latch a voice-event interrupt status (claim + voice bits) so the DSOUND
// ApuInterruptServiceRoutine reads a real pending interrupt from ISTS, claims
// it, and queues its voice-service DPC. Called by the voice-event thread
// right before it fires the connected audio-level ISR.
extern "C" void EmuApuRaiseVoiceInterrupt()
{
    ULONG Address = EmuApuMmioBase + EmuApuInterruptStatus;
    ULONG Status = 0;
    EmuLookupMmioRegister(Address, &Status);
    EmuStoreMmioRegister(Address, Status | EmuApuIstsClaimBit | EmuApuIstsVoiceBit);
}

extern "C" ULONG EmuApuReadInterruptStatus()
{
    ULONG Status = 0;
    EmuLookupMmioRegister(EmuApuMmioBase + EmuApuInterruptStatus, &Status);
    return Status;
}

static void EmuAciDmaSync(); // time-based DMA state-machine catch-up (defined below)

static ULONG EmuAciReadRegister32(ULONG Address)
{
    ULONG Offset = EmuAciOffset(Address);
    ULONG Value = 0;

    // Bring the bus-master DMA state machine up to date before the guest reads a
    // channel/status register. Advancement is otherwise driven by a background
    // thread; making a read observe current state removes the dependency on that
    // thread being scheduled within the guest's poll window (which starves under
    // heavy host load and left CIV/SR/GLOB_STA reading stale-zero).
    if(Offset >= EmuAciBusMasterBase)
        EmuAciDmaSync();

    switch(Offset)
    {
        case EmuAciGlobSta:
            Value = EmuAciCachedRegister(Address, 0) | EmuAciGlobStaCodec0Ready;
            break;

        case EmuAciCas:
            // Codec Access Semaphore: bit 0 = "codec access in progress"; on real
            // hardware it is set for the (microsecond-scale) duration of a codec
            // register access and cleared by hardware the moment it completes. Model
            // that completion as immediate -- return the current value then auto-clear
            // -- so a guest that spin-polls the semaphore waiting for it to read free
            // (e.g. the FCEUltra DSOUND ISR looping on `test [0xFEC00134],1`) sees it
            // free instead of latched busy forever.
            Value = EmuAciCachedRegister(Address, 0);
            EmuStoreMmioRegister(Address, 0);
            break;

        default:
            if(Offset < EmuAciBusMasterBase)
                EmuAciClearCas();

            Value = EmuAciCachedRegister(Address,
                                         EmuAciIsBusMasterStatus(Offset) ? EmuAciStatusDmaHalted : 0);
            break;
    }

    printf("Emu (0x%lX): ACI MMIO read 0x%.08lX = 0x%.08lX.\n",
           GetCurrentThreadId(), Address, Value);
    fflush(stdout);

    return Value;
}

static void EmuAciWriteRegister32(ULONG Address, ULONG Value)
{
    ULONG Offset = EmuAciOffset(Address);

    if(Offset == EmuAciGlobCnt)
    {
        if((Value & 0x00000006) == 0)
            EmuStoreMmioRegister(Address, Value & 0x0000003F);
    }
    else if(Offset == EmuAciGlobSta)
    {
        ULONG Current = EmuAciReadRegister32(Address);
        EmuStoreMmioRegister(Address, (Current & ~Value) | EmuAciGlobStaCodec0Ready);
    }
    else if(Offset == EmuAciCas)
    {
        EmuStoreMmioRegister(Address, Value);
    }
    else if(Offset < EmuAciBusMasterBase)
    {
        EmuAciClearCas();
        EmuStoreMmioRegister(Address, Value);
    }
    else
    {
        EmuStoreMmioRegister(Address, Value);
    }

    printf("Emu (0x%lX): ACI MMIO write 0x%.08lX = 0x%.08lX.\n",
           GetCurrentThreadId(), Address, Value);
    fflush(stdout);
}

// Raise an AC97 PCM-out buffer-completion status in GLOB_STA. The audio ISR reads
// GLOB_STA & 0x51 to decide whether a real interrupt is pending; with only the
// Codec0Ready bit set it treats every synthesized interrupt as spurious and never
// services audio. Set bit 0x40 (a masked status bit) so the ISR processes; the
// guest clears it write-1-to-clear afterwards. Called from the audio delivery
// thread (kernel_emulation.cpp) just before it fires the ISR.
extern "C" void EmuAciSignalAudioInterrupt()
{
    ULONG Address = EmuAciMmioBase + EmuAciGlobSta;
    EmuStoreMmioRegister(Address, EmuAciCachedRegister(Address, 0) | 0x40);
}

// ---------------------------------------------------------------------------
// AC97 bus-master DMA engine
//
// A title programs a channel by writing a buffer-descriptor-list base (BDBAR),
// a last-valid index (LVI) and then setting the channel Control run bit; real
// hardware then consumes descriptors, advancing the current index (CIV) and
// raising buffer-completion statuses/interrupts the title's audio path blocks
// on. Model that state machine: each tick consumes the current buffer of every
// running channel -- PICB drains, CIV advances, SR latches BCIS (and
// CELV/LVBCI + halt on the last valid buffer), GLOB_STA latches the channel's
// interrupt status. Buffer CONTENT is not consumed (no host audio device);
// every completion is treated as interrupt-on-completion since the descriptor
// entries hold guest-physical addresses this HLE cannot translate back.
// ---------------------------------------------------------------------------
static const ULONG EmuAciDmaChannels[3] = { 0x100, 0x110, 0x170 }; // PCM-in, PCM-out, SPDIF
static const ULONG EmuAciDmaGlobStaBits[3] = { 0x10, 0x40, 0x01 }; // ISR mask GLOB_STA & 0x51
static const ULONG EmuAciStatusCelv = 0x02;                        // current equals last valid
static const ULONG EmuAciStatusLvbci = 0x04;                       // last valid buffer completed
static const ULONG EmuAciStatusBcis = 0x08;                        // buffer completion status
static const ULONG EmuAciControlIoce = 0x10;                       // interrupt-on-completion enable

// The DMA state machine advances at a fixed buffer cadence. It is stepped from
// two places -- the background delivery thread and, lazily, a guest register
// read -- so both share one monotonic time base guarded by a lock, and whoever
// runs first consumes the elapsed buffer periods (the other then sees none).
// This makes the observable register state (CIV/SR/GLOB_STA) a pure function of
// elapsed wall time, independent of host thread scheduling.
static const DWORD EmuAciDmaPeriodMs = 5;    // ~200 Hz buffer cadence
static const DWORD EmuAciDmaMaxCatchup = 64; // cap a backlog burst after a long stall

static CRITICAL_SECTION g_EmuAciDmaLock;
static DWORD g_EmuAciDmaLastMs = 0;
static volatile LONG g_EmuAciDmaPendingIrq = 0;
static volatile LONG g_EmuAciDmaInitState = 0; // 0=uninit, 1=initializing, 2=ready

// Race-safe one-time init of the lock + time base without depending on Vista's
// InitOnce (this tree targets the XP-era SDK). The winner initializes; any
// concurrent caller briefly spins until the lock is constructed.
static void EmuAciDmaEnsureInit()
{
    if(g_EmuAciDmaInitState == 2)
        return;

    if(InterlockedCompareExchange(&g_EmuAciDmaInitState, 1, 0) == 0)
    {
        InitializeCriticalSection(&g_EmuAciDmaLock);
        g_EmuAciDmaLastMs = GetTickCount();
        InterlockedExchange(&g_EmuAciDmaInitState, 2);
    }
    else
    {
        while(g_EmuAciDmaInitState != 2)
            Sleep(0);
    }
}

// Advance every running channel by one buffer. Returns the number of
// completions that want an interrupt delivered (caller fires the audio ISR).
static int EmuAciDmaAdvanceOnce()
{
    int Fired = 0;

    for(int i = 0; i < 3; i++)
    {
        ULONG Channel = EmuAciMmioBase + EmuAciDmaChannels[i];

        ULONG Control = (EmuAciCachedRegister(Channel + 0x08, 0) >> 24) & 0xFF; // CR at +0x0B
        if((Control & EmuAciBusMasterControlRun) == 0)
            continue;

        ULONG IndexWord = EmuAciCachedRegister(Channel + 0x04, 0);
        ULONG Civ = IndexWord & 0x1F;              // CIV at +0x04
        ULONG Lvi = (IndexWord >> 8) & 0x1F;       // LVI at +0x05
        ULONG Status = (IndexWord >> 16) & 0xFFFF; // SR at +0x06

        if((Status & EmuAciStatusDmaHalted) != 0)
        {
            // Halted on the last valid buffer; resume only once the title
            // moves LVI ahead again.
            if(Civ == Lvi)
                continue;
            Status &= ~(EmuAciStatusDmaHalted | EmuAciStatusCelv);
        }

        // Current buffer consumed: drain PICB.
        EmuAciStorePartialRegister(Channel + 0x08, 2, 0);

        if(Civ == Lvi)
        {
            // Last valid buffer completed: latch and halt until LVI advances.
            Status |= EmuAciStatusLvbci | EmuAciStatusCelv | EmuAciStatusDmaHalted;
        }
        else
        {
            Civ = (Civ + 1) & 0x1F;
            EmuAciStorePartialRegister(Channel + 0x04, 1, Civ);
            EmuAciStorePartialRegister(Channel + 0x0A, 1, (Civ + 1) & 0x1F); // prefetch index
        }

        Status |= EmuAciStatusBcis;
        EmuAciStorePartialRegister(Channel + 0x06, 2, Status);

        ULONG GlobStaAddress = EmuAciMmioBase + EmuAciGlobSta;
        EmuStoreMmioRegister(GlobStaAddress,
                             EmuAciCachedRegister(GlobStaAddress, 0) | EmuAciDmaGlobStaBits[i]);

        if((Control & EmuAciControlIoce) != 0)
            Fired++;
    }

    return Fired;
}

// Step the DMA model forward by however many buffer periods have elapsed since
// the last catch-up. Idempotent and safe to call from either the delivery
// thread or a guest read: the lock serializes the two, and a caller that finds
// no whole period elapsed does nothing. Completions that want an interrupt are
// accumulated for the delivery thread to fire (a read never delivers an ISR).
static void EmuAciDmaSync()
{
    EmuAciDmaEnsureInit();
    EnterCriticalSection(&g_EmuAciDmaLock);

    DWORD Now = GetTickCount();
    DWORD Elapsed = Now - g_EmuAciDmaLastMs; // unsigned: correct across a single wrap
    DWORD Steps = Elapsed / EmuAciDmaPeriodMs;

    if(Steps > 0)
    {
        if(Steps > EmuAciDmaMaxCatchup)
        {
            Steps = EmuAciDmaMaxCatchup;
            g_EmuAciDmaLastMs = Now; // collapse a large backlog
        }
        else
        {
            g_EmuAciDmaLastMs += Steps * EmuAciDmaPeriodMs; // keep the sub-period remainder
        }

        for(DWORD k = 0; k < Steps; k++)
        {
            int Fired = EmuAciDmaAdvanceOnce();
            if(Fired > 0)
                InterlockedExchangeAdd(&g_EmuAciDmaPendingIrq, Fired);
        }
    }

    LeaveCriticalSection(&g_EmuAciDmaLock);
}

// Background delivery-thread entry point: bring the model up to date and report
// whether a buffer completion is pending an interrupt (delivered by the caller).
extern "C" int EmuAciDmaAdvance()
{
    EmuAciDmaSync();
    return (int)InterlockedExchange(&g_EmuAciDmaPendingIrq, 0);
}

static void EmuAciWriteRegister(ULONG Address, ULONG Size, ULONG Value)
{
    if(Size == 4)
    {
        EmuAciWriteRegister32(Address, Value);
        return;
    }

    ULONG Offset = EmuAciOffset(Address);
    if(Offset < EmuAciBusMasterBase)
    {
        EmuAciClearCas();
        EmuAciStorePartialRegister(Address, Size, Value);
    }
    else if(Size == 1 && ((Offset - EmuAciBusMasterBase) & 0x0F) == EmuAciBusMasterControlOffset)
    {
        ULONG StreamBase = Offset & ~0x0F;
        ULONG Control = Value & 0x1F;

        if((Control & EmuAciBusMasterControlReset) != 0)
            Control = 0;

        EmuAciStorePartialRegister(Address, 1, Control);

        if((Control & EmuAciBusMasterControlRun) == 0)
            EmuAciSetBusMasterStatus(StreamBase, EmuAciStatusDmaHalted);
    }
    else
    {
        EmuAciStorePartialRegister(Address, Size, Value);
    }

    printf("Emu (0x%lX): ACI MMIO %s write 0x%.08lX = 0x%.08lX.\n",
           GetCurrentThreadId(), Size == 1 ? "byte" : "word", Address, Value);
    fflush(stdout);
}

static ULONG EmuNv2aReadRamin32(ULONG Offset)
{
    return g_EmuNv2aDeviceState.ReadRamin32(Offset);
}

static void EmuNv2aWriteRamin32(ULONG Offset, ULONG Value)
{
    g_EmuNv2aDeviceState.WriteRamin32(Offset, Value);
}

static ULONG EmuNv2aPendingPmcInterrupts()
{
    ULONG Pending = 0;
    ULONG PfifoIntr = EmuNv2aCachedRegister(NV_PFIFO_INTR_0, 0);
    ULONG PfifoIntrEn = EmuNv2aCachedRegister(NV_PFIFO_INTR_EN_0, 0);
    ULONG PgraphIntr = EmuNv2aCachedRegister(NV_PGRAPH_INTR, 0);
    ULONG PgraphIntrEn = EmuNv2aCachedRegister(NV_PGRAPH_INTR_EN, 0);
    ULONG PcrtcIntr = EmuNv2aCachedRegister(NV_PCRTC_INTR_0, 0);
    ULONG PcrtcIntrEn = EmuNv2aCachedRegister(NV_PCRTC_INTR_EN_0, 0);

    if((PfifoIntr & PfifoIntrEn) != 0)
        Pending |= EmuNv2aPmcIntrPfifo;

    if((PgraphIntr & PgraphIntrEn) != 0)
        Pending |= EmuNv2aPmcIntrPgraph;

    if((PcrtcIntr & PcrtcIntrEn) != 0)
        Pending |= EmuNv2aPmcIntrPcrtc;

    return Pending;
}

// Raise the CRTC vertical-blank interrupt in the NV2A model. The vblank thread
// (kernel_emulation.cpp) calls this ~60x/second, then invokes the guest's connected
// display ISR, which reads these pending bits, acks them, and queues the DPC
// that unblocks D3D's BlockUntilVerticalBlank -- letting a natively-running XDK
// title (e.g. NestopiaX 1.3) advance from render-state init into its frame loop.
// The XDK display ISR samples bit 5 of port 0x80C0 for field parity.
// Publish one toggle per blank, stable across repeated reads. The bit
// carries no other state between the display and guest threads.
static std::atomic<BYTE> g_EmuDisplayField{ 0 };

extern "C" void EmuNv2aRaiseVblank()
{
    g_EmuDisplayField.fetch_xor(0x20, std::memory_order_relaxed);
    ULONG Intr = EmuNv2aCachedRegister(NV_PCRTC_INTR_0, 0);
    EmuNv2aStoreRegister(NV_PCRTC_INTR_0, Intr | EmuNv2aPcrtcIntrVblank);
}

// Report whether the guest has enabled CRTC vblank interrupts yet, so the vblank
// thread can hold off firing the ISR until the title is actually listening.
extern "C" int EmuNv2aVblankEnabled()
{
    return (EmuNv2aCachedRegister(NV_PCRTC_INTR_EN_0, 0) & EmuNv2aPcrtcIntrVblank) != 0 ? 1 : 0;
}

// Clear the CRTC vblank pending bit. The XDK display ISR acknowledges vblank via
// legacy port I/O (in al, 0x80C0), not the PCRTC MMIO register, so nothing in the
// guest ever clears the bit this model raises. Left set, PMC_INTR_0 reports an
// unserviceable PCRTC interrupt forever and the title's kernel jams with
// interrupts masked. The vblank thread calls this right after the ISR returns to
// emulate the acknowledge the guest performed out-of-band.
extern "C" void EmuNv2aAckVblank()
{
    ULONG Intr = EmuNv2aCachedRegister(NV_PCRTC_INTR_0, 0);
    EmuNv2aStoreRegister(NV_PCRTC_INTR_0, Intr & ~EmuNv2aPcrtcIntrVblank);
}

// Re-enable master PMC interrupts. The XDK vblank path masks them (writes 0 to
// PMC_INTR_EN) once a vblank is serviced and relies on its vblank callback to
// re-enable them; that callback slot is null here (see the near-null recovery),
// so without this the enable bit stays 0 and the title's vblank-wait -- which
// only advances while PMC_INTR_EN != 0 -- deadlocks. The vblank thread restores
// it each tick so the next synthesized vblank can be observed.
extern "C" void EmuNv2aEnableGpuInterrupts()
{
    ULONG En = EmuNv2aCachedRegister(NV_PMC_INTR_EN_0, 0);
    EmuNv2aStoreRegister(NV_PMC_INTR_EN_0, En | 0x00000001);
}

static bool EmuNv2aRamhtLookup(ULONG Handle, ULONG* Instance, ULONG* Class)
{
    const ULONG Ramht = EmuNv2aCachedRegister(NV_PFIFO_RAMHT, 0);
    const ULONG ChannelId =
        EmuNv2aCachedRegister(EmuNv2aPfifoCache1Push1, 0) & 0x1F;
    const auto Lookup = g_EmuNv2aDeviceState.LookupRamht(
        static_cast<std::uint32_t>(Handle), static_cast<std::uint32_t>(Ramht),
        static_cast<std::uint32_t>(ChannelId));
    if(!Lookup)
    {
        return false;
    }

    const ULONG ObjectInstance = static_cast<ULONG>(Lookup->instance);
    ULONG ObjectClass = static_cast<ULONG>(Lookup->objectClass);
    if(ObjectClass == 0)
    {
        ObjectClass = NV_CLASS_KELVIN;
    }

    if(Instance != NULL)
    {
        *Instance = ObjectInstance;
    }

    if(Class != NULL)
    {
        *Class = ObjectClass;
    }

    NV2A_TRACE_RAMHT(Handle, ObjectInstance, ObjectClass);
    cxbx::trace::RecordNv2aRamht(static_cast<std::uint32_t>(Handle),
                                 static_cast<std::uint32_t>(ObjectInstance),
                                 static_cast<std::uint32_t>(ObjectClass));
    return true;
}

// ---------------------------------------------------------------------------
// NV2A source-texture interception (path 1)
//
// The register-level model does not rasterize, so titles that draw through the
// KELVIN 3D pipeline (e.g. NestopiaX) never leave a finished frame in a CPU
// framebuffer. But the *source* image a title uploads -- the NES picture, a UI
// atlas -- is a plain texture in guest memory before it enters that pipeline.
// By decoding the KELVIN SET_TEXTURE_* methods we recover the texture offset +
// format and dump the bytes directly, giving "the picture the title drew"
// without a GPU. Triggered on SET_BEGIN_END (a primitive batch) when a stage-0
// texture is bound.
// ---------------------------------------------------------------------------
#define NV097_NO_OPERATION 0x0100u
static constexpr ULONG EmuNv2aTextureStageCount =
    static_cast<ULONG>(cxbx::nv2a::PgraphTextureStageCount);
static ULONG g_EmuNv2aTextureDumpIndex = 0;
static ULONG g_EmuNv2aTextureMethodLogCount = 0;
static ULONG g_EmuNv2aMethodLogBudget = 0;
static ULONG g_EmuNv2aScanoutDumpIndex = 0;
static std::array<cxbx::nv2a::PfifoInsertedCallbackState, 8>
    g_EmuNv2aInsertedCallbackStates = {};
static ULONG g_EmuNv2aInsertedCallbackCount = 0;
// Draw-level debug counters (see the NV2A draw-debug aids below): the frame
// index advances at each FLIP_STALL present, the draw index at each rasterized
// draw or clear and resets at the frame boundary.
static ULONG g_EmuNv2aDebugFrame = 0;
static ULONG g_EmuNv2aDebugDrawIndex = 0;
static cxbx::nv2a::PushbufferCaptureWriter g_EmuNv2aCapture;
static bool g_EmuNv2aCaptureConfigured = false;
static ULONG g_EmuNv2aCaptureOutputCrc = 0;

static void EmuNv2aConfigureCapture()
{
    if(g_EmuNv2aCaptureConfigured)
    {
        return;
    }
    g_EmuNv2aCaptureConfigured = true;

    char Path[1024] = {};
    if(GetEnvironmentVariableA("CXBX_NV2A_CAPTURE", Path, sizeof(Path)) == 0)
    {
        return;
    }

    char FrameValue[32] = {};
    GetEnvironmentVariableA("CXBX_NV2A_CAPTURE_FRAME", FrameValue,
                            sizeof(FrameValue));
    const ULONG TargetFrame = FrameValue[0] != '\0'
                                  ? strtoul(FrameValue, nullptr, 0)
                                  : 0;

    char LimitValue[32] = {};
    GetEnvironmentVariableA("CXBX_NV2A_CAPTURE_LIMIT_MB", LimitValue,
                            sizeof(LimitValue));
    ULONG LimitMb = LimitValue[0] != '\0' ? strtoul(LimitValue, nullptr, 0) : 256;
    if(LimitMb < 64)
    {
        LimitMb = 64;
    }
    if(LimitMb > 1024)
    {
        LimitMb = 1024;
    }

    if(!g_EmuNv2aCapture.Open(
           Path, TargetFrame, static_cast<std::uint64_t>(LimitMb) * 1024u * 1024u))
    {
        printf("NVCAP| open-failed path=%s\n", Path);
        fflush(stdout);
        return;
    }

    g_EmuNv2aCapture.RecordRamin(g_EmuNv2aDeviceState.RaminData(),
                                 g_EmuNv2aDeviceState.RaminByteSize());
    printf("NVCAP| opened frame=%lu limit_mb=%lu path=%s\n",
           TargetFrame, LimitMb, Path);
    fflush(stdout);
}

static cxbx::nv2a::PushbufferCaptureWriter* EmuNv2aCaptureForFrame(ULONG Frame)
{
    return g_EmuNv2aCapture.CapturesFrame(Frame) ? &g_EmuNv2aCapture : nullptr;
}

static void EmuNv2aCaptureMemory(ULONG Address, const void* Data, ULONG Size)
{
    cxbx::nv2a::PushbufferCaptureWriter* Capture =
        EmuNv2aCaptureForFrame(g_EmuNv2aDebugFrame);
    if(Capture != nullptr)
    {
        Capture->RecordMemory(Address, Data, Size);
    }
}

static void EmuNv2aFinishCaptureFrame(ULONG Frame)
{
    if(g_EmuNv2aCapture.IsActive() &&
       Frame == g_EmuNv2aCapture.TargetFrame())
    {
        g_EmuNv2aCapture.Finish(Frame, g_EmuNv2aCaptureOutputCrc);
        printf("NVCAP| complete frame=%lu crc=0x%.08lX\n",
               Frame, g_EmuNv2aCaptureOutputCrc);
        fflush(stdout);
    }
}
// Last physical address the guest programmed into the CRTC scanout base
// (NV_PCRTC_START). Used as the render-target fallback for raw-NV2A titles whose
// color-surface DMA object this HLE does not model (the kernel-created
// framebuffer DMA object is absent, so SET_SURFACE_COLOR_OFFSET's DMA cannot be
// resolved); the displayed surface is the best available target.
static ULONG g_EmuNv2aScanoutAddress = 0;

// Bytes/scanline of the displayed surface, published by the video HAL's
// AvSetDisplayMode (kernel_emulation.cpp). Lets the scanout capture recover the width
// (pitch/4 at 32bpp); 0 until a mode is set, in which case a 640-wide default
// is assumed. See EmuNv2aDumpScanout.
extern "C" ULONG g_EmuDisplayPitch = 0;

// ---------------------------------------------------------------------------
// NV2A software rasterizer (Phase 0): the register model above captures the
// method stream but never turns a triangle into pixels, so raw-NV2A titles
// (nxdk / non-XDK homebrew that render through the pushbuffer instead of the
// HLE D3D8 path) present a black frame. Phase 0 takes the simplest slice that
// proves the pipeline end to end: a bound color surface + pre-transformed
// (screen-space) vertices fetched from the vertex arrays + a flat-shaded
// edge-function triangle raster writing straight into the surface. No z-buffer,
// no texturing, no vertex program yet. Gated behind CXBX_NV2A_RASTER so it
// cannot perturb the working HLE-D3D8 titles or the conformance suite.
// CPU vertex-program interpreter (implemented in vsh_decoder.cpp): transform
// one vertex through the loaded NV2A microcode. Inputs are the 16 attribute
// registers (16*4 floats), constants the 192-entry constant memory (192*4
// floats), outputs clip-space oPos + oD0 diffuse.
extern "C" bool EmuVshExecuteProgram(const DWORD* Program, int InstrCount, int Start,
                                     const float* Const, const float* Input,
                                     float* OutPos, float* OutCol0, float* OutTex0);
extern "C" bool EmuVshExecuteProgramRaster(
    const std::uint32_t* Program, int InstrCount, int Start,
    const float* Const, const float* Input, float* OutPos,
    float* OutColors, float* OutTexCoords);

static bool g_EmuNv2aRasterizingImmediate = false;
struct EmuNv2aAaColorSurface
{
    ULONG Address;
    ULONG Host;
    ULONG Pitch;
    ULONG Width;
    ULONG Height;
    ULONG Mode;
    ULONG Frame;
    bool Valid;
};
static EmuNv2aAaColorSurface g_EmuNv2aAaColorSurface = {};
// The live overlay must read an owned snapshot from the last flip. Guest front
// buffers are recycled and can become active render targets again immediately.
static std::atomic<ULONG> g_EmuNv2aPresentedFrameAddress{ 0 };
// Incremented for every stored snapshot, so the window path can skip repeated
// presents of an unchanged frame.
static std::atomic<ULONG> g_EmuNv2aPresentedFrameSerial{ 0 };
static SRWLOCK g_EmuNv2aPresentedFrameLock = SRWLOCK_INIT;
static ULONG* g_EmuNv2aPresentedFramePixels = NULL;
static size_t g_EmuNv2aPresentedFrameCapacity = 0;
static ULONG g_EmuNv2aPresentedFrameWidth = 0;
static ULONG g_EmuNv2aPresentedFrameHeight = 0;
static bool g_bEmuNv2aRaster = false;
static bool g_bEmuNv2aRasterChecked = false;
static bool g_bEmuNv2aHleRaster = false;
extern "C" void EmuNv2aSetTransformConstant(ULONG HardwareIndex, const float* Value)
{
    if(Value == nullptr)
    {
        return;
    }

    const std::span<const float,
                    cxbx::nv2a::PgraphTransformVectorComponentCount>
        Constant{ Value,
                  cxbx::nv2a::PgraphTransformVectorComponentCount };
    if(!cxbx::nv2a::SetPgraphTransformConstant(
           g_EmuNv2aTransformState,
           static_cast<std::uint32_t>(HardwareIndex), Constant))
    {
        return;
    }

    cxbx::nv2a::PushbufferCaptureWriter* Capture =
        EmuNv2aCaptureForFrame(g_EmuNv2aDebugFrame);
    if(Capture != nullptr)
    {
        Capture->RecordTransformConstant(g_EmuNv2aDebugFrame,
                                         HardwareIndex, Value);
    }
}

extern "C" bool EmuNv2aSetRenderState(ULONG Method, ULONG Data)
{
    const bool RenderTracked = cxbx::nv2a::ApplyPgraphRenderStateMethod(
        g_EmuNv2aRenderState, static_cast<std::uint32_t>(Method),
        static_cast<std::uint32_t>(Data));
    const bool CombinerTracked = cxbx::nv2a::ApplyPgraphCombinerStateMethod(
        g_EmuNv2aCombinerState, static_cast<std::uint32_t>(Method),
        static_cast<std::uint32_t>(Data));
    return RenderTracked || CombinerTracked;
}

static void EmuNv2aDumpSourceTexture(ULONG Stage);
static void EmuNv2aDumpScanout(ULONG PhysicalAddress);
static void EmuNv2aRasterizeDrawArrays(
    const cxbx::nv2a::PgraphVertexFetchPlan& VertexFetchPlan,
    const cxbx::nv2a::PgraphTransformState& TransformState,
    ULONG BeginOp, ULONG Start, ULONG Count,
    const std::uint32_t* Indices = nullptr,
    std::span<const BYTE> InlineData = {});
static void EmuNv2aRasterizeInlineArray(
    const cxbx::nv2a::PgraphVertexBatchAction& Batch, ULONG BeginOp);
static void EmuNv2aRasterizeImmediateVertices(
    const cxbx::nv2a::PgraphVertexBatchAction& Batch, ULONG BeginOp);
static void EmuNv2aWriteBackendSemaphore(
    const cxbx::nv2a::PgraphSemaphoreRelease& Release);
static void EmuNv2aClearSurface(ULONG Flags);
static void EmuNv2aPresentColorSurface();
static void EmuNv2aTrackAaColorSurface(ULONG Host, ULONG Pitch,
                                       ULONG Width, ULONG Height);
static void EmuNv2aResolveAaColorSurface(ULONG DestinationAddress);
static void EmuNv2aInvalidateSampler(ULONG Stage);
static void EmuNv2aInvalidateFrameSamplers();
static void EmuNv2aCopyImage(const cxbx::nv2a::ImageBlitState& State, ULONG Size);

static bool EmuNv2aIsExecutableGuestAddress(ULONG Address)
{
    if(g_pXbeHeader == NULL || Address < g_pXbeHeader->dwBaseAddr ||
       Address >= g_pXbeHeader->dwBaseAddr + g_pXbeHeader->dwSizeofImage)
    {
        return false;
    }

    MEMORY_BASIC_INFORMATION Memory = {};
    if(VirtualQuery(reinterpret_cast<const void*>(Address), &Memory,
                    sizeof(Memory)) != sizeof(Memory) ||
       Memory.State != MEM_COMMIT ||
       (Memory.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0)
    {
        return false;
    }

    const DWORD Access = Memory.Protect & 0xFF;
    return Access == PAGE_EXECUTE || Access == PAGE_EXECUTE_READ ||
           Access == PAGE_EXECUTE_READWRITE ||
           Access == PAGE_EXECUTE_WRITECOPY;
}

static void EmuNv2aDispatchInsertedCallback(
    ULONG Subchannel, ULONG Method, ULONG Data)
{
    const ULONG Index = Subchannel & 0x07;
    ULONG Class = g_EmuNv2aSubchannelClass[Index];
    if(Class == 0)
    {
        Class = NV_CLASS_KELVIN;
    }
    if(Class != NV_CLASS_KELVIN)
    {
        g_EmuNv2aInsertedCallbackStates[Index] = {};
        return;
    }

    const cxbx::nv2a::PfifoInsertedCallback Callback =
        cxbx::nv2a::ApplyPfifoInsertedCallbackMethod(
            g_EmuNv2aInsertedCallbackStates[Index],
            static_cast<std::uint32_t>(Method),
            static_cast<std::uint32_t>(Data));
    if(!Callback.ready)
    {
        return;
    }

    if(!EmuNv2aIsExecutableGuestAddress(
           static_cast<ULONG>(Callback.address)))
    {
        printf("Emu (0x%lX): NV2A rejected inserted callback "
               "address 0x%.08lX context=0x%.08lX.\n",
               GetCurrentThreadId(),
               static_cast<ULONG>(Callback.address),
               static_cast<ULONG>(Callback.context));
        fflush(stdout);
        return;
    }

    if(g_EmuNv2aInsertedCallbackCount < 8)
    {
        printf("Emu (0x%lX): NV2A inserted callback "
               "address=0x%.08lX context=0x%.08lX.\n",
               GetCurrentThreadId(),
               static_cast<ULONG>(Callback.address),
               static_cast<ULONG>(Callback.context));
        fflush(stdout);
    }
    ++g_EmuNv2aInsertedCallbackCount;

    using InsertedCallback = void(__cdecl*)(DWORD);
    const bool WasXboxFs = EmuIsXboxFS();
    if(!WasXboxFs)
    {
        EmuSwapFS();
    }
    reinterpret_cast<InsertedCallback>(
        static_cast<uintptr_t>(Callback.address))(
        static_cast<DWORD>(Callback.context));
    if(!WasXboxFs)
    {
        EmuSwapFS();
    }
}

static bool EmuNv2aTextureDumpEnabled()
{
    static int Enabled = -1;
    if(Enabled < 0)
    {
        char Buffer[8] = {};
        DWORD Length = GetEnvironmentVariableA("CXBX_NV2A_TEXTURE_DUMP", Buffer, sizeof(Buffer));
        Enabled = (Length > 0 && Buffer[0] == '1') ? 1 : 0;
    }
    return Enabled == 1;
}

// Opt-in PGRAPH method histogram (CXBX_NV2A_METHOD_STATS=1): count every
// dispatched method per object class so a title's method vocabulary — in
// particular which draw/clear methods it uses — can be enumerated from one run
// without drowning in per-method trace lines. Methods are 4-byte-aligned
// offsets < 0x2000, so 0x800 slots per class; the begin-op distribution of
// SET_BEGIN_END is tracked separately (the primitive types matter, not just
// the count). Dumped every 64k recorded methods and again from EmuCleanup.
#define EmuNv2aStatsClassMax  16u
#define EmuNv2aStatsSlotCount 0x800u

struct EmuNv2aMethodStats
{
    ULONG Class;
    ULONG Binds;
    ULONG Counts[EmuNv2aStatsSlotCount];
};

static EmuNv2aMethodStats g_EmuNv2aMethodStats[EmuNv2aStatsClassMax] = {};
static ULONG g_EmuNv2aStatsClassCount = 0;
static ULONG g_EmuNv2aStatsBeginOps[32] = {};
static ULONG g_EmuNv2aStatsTotal = 0;
static int g_EmuNv2aStatsEnabled = -1;

static bool EmuNv2aMethodStatsEnabled()
{
    if(g_EmuNv2aStatsEnabled < 0)
    {
        char Buffer[8] = {};
        DWORD Length = GetEnvironmentVariableA("CXBX_NV2A_METHOD_STATS", Buffer, sizeof(Buffer));
        g_EmuNv2aStatsEnabled = (Length > 0 && Buffer[0] == '1') ? 1 : 0;
    }
    return g_EmuNv2aStatsEnabled == 1;
}

extern "C" void EmuNv2aDumpMethodStats(const char* Reason)
{
    if(g_EmuNv2aStatsEnabled != 1 || g_EmuNv2aStatsTotal == 0)
        return;

    printf("NV2A| stats dump (%s) total=%lu\n", Reason, g_EmuNv2aStatsTotal);

    for(ULONG i = 0; i < g_EmuNv2aStatsClassCount; i++)
    {
        EmuNv2aMethodStats* Stats = &g_EmuNv2aMethodStats[i];

        if(Stats->Binds != 0)
            printf("NV2A| stats class=0x%.02lX bind count=%lu\n", Stats->Class, Stats->Binds);

        for(ULONG Slot = 0; Slot < EmuNv2aStatsSlotCount; Slot++)
        {
            if(Stats->Counts[Slot] != 0)
                printf("NV2A| stats class=0x%.02lX method=0x%.04lX count=%lu\n",
                       Stats->Class, Slot * 4, Stats->Counts[Slot]);
        }
    }

    for(ULONG Op = 0; Op < 32; Op++)
    {
        if(g_EmuNv2aStatsBeginOps[Op] != 0)
            printf("NV2A| stats begin_op=0x%.02lX count=%lu\n", Op, g_EmuNv2aStatsBeginOps[Op]);
    }

    fflush(stdout);
}

static EmuNv2aMethodStats* EmuNv2aStatsForClass(ULONG Class)
{
    for(ULONG i = 0; i < g_EmuNv2aStatsClassCount; i++)
    {
        if(g_EmuNv2aMethodStats[i].Class == Class)
            return &g_EmuNv2aMethodStats[i];
    }

    if(g_EmuNv2aStatsClassCount >= EmuNv2aStatsClassMax)
        return NULL;

    EmuNv2aMethodStats* Stats = &g_EmuNv2aMethodStats[g_EmuNv2aStatsClassCount++];
    Stats->Class = Class;
    return Stats;
}

static void EmuNv2aRecordMethodStat(ULONG Class, ULONG Method, ULONG Data)
{
    if(!EmuNv2aMethodStatsEnabled())
        return;

    EmuNv2aMethodStats* Stats = EmuNv2aStatsForClass(Class);
    if(Stats == NULL)
        return;

    if(Method == 0)
        Stats->Binds++;
    else if((Method / 4) < EmuNv2aStatsSlotCount)
        Stats->Counts[Method / 4]++;

    if(Method == cxbx::nv2a::PgraphDrawMethod::SetBeginEnd &&
       Data != 0 && Data < 32)
    {
        g_EmuNv2aStatsBeginOps[Data]++;
    }

    if((++g_EmuNv2aStatsTotal % 65536) == 0)
        EmuNv2aDumpMethodStats("periodic");
}

static void EmuNv2aHandlePgraphMethod(ULONG Subchannel, ULONG Method, ULONG Data)
{
    ULONG Class = g_EmuNv2aSubchannelClass[Subchannel & 0x07];

    if(Method == 0)
    {
        ULONG Instance = 0;

        if(EmuNv2aRamhtLookup(Data, &Instance, &Class))
            g_EmuNv2aSubchannelClass[Subchannel & 0x07] = Class;
        else
            Class = NV_CLASS_KELVIN;

        EmuNv2aRecordMethodStat(Class, Method, Data);
        NV2A_TRACE_METHOD(Class, Method, Data);
        cxbx::trace::RecordNv2aMethod(static_cast<std::uint32_t>(Class),
                                      static_cast<std::uint32_t>(Method),
                                      static_cast<std::uint32_t>(Data));
        return;
    }

    if(Class == 0)
        Class = NV_CLASS_KELVIN;

    EmuNv2aRecordMethodStat(Class, Method, Data);

    if(Method >= 0x180 && Method < 0x200)
    {
        ULONG Instance = 0;
        ULONG ObjectClass = 0;

        if(EmuNv2aRamhtLookup(Data, &Instance, &ObjectClass))
            Data = Instance;
    }

    // Method-stream log budget. 64 entries only covers an object-binding
    // prologue, which is not enough to tell whether a title's real drawing
    // work is 3D or 2D (EvolutionX binds the 2D blit classes first and only
    // then streams its blits). CXBX_NV2A_METHOD_LOG=<n> raises it.
    if(g_EmuNv2aMethodLogBudget == 0)
    {
        char Value[16] = { 0 };
        g_EmuNv2aMethodLogBudget =
            GetEnvironmentVariableA("CXBX_NV2A_METHOD_LOG", Value, sizeof(Value)) != 0
                ? (ULONG)strtoul(Value, NULL, 0)
                : 64;
        if(g_EmuNv2aMethodLogBudget == 0)
        {
            g_EmuNv2aMethodLogBudget = 64;
        }
    }

    if(g_EmuNv2aTextureMethodLogCount < g_EmuNv2aMethodLogBudget && Method != 0)
    {
        printf("Emu (0x%lX): PGRAPH method class=0x%.04lX m=0x%.04lX data=0x%.08lX\n",
               GetCurrentThreadId(), Class, Method, Data);
        fflush(stdout);
        g_EmuNv2aTextureMethodLogCount++;
    }

    // Source-texture interception: capture the KELVIN texture descriptors as
    // they stream past, and snapshot the bound stage-0 texture whenever a
    // primitive batch begins.
    if(Class == NV_CLASS_KELVIN &&
       Method == cxbx::nv2a::PgraphVertexSubmissionMethod::InlineArray)
    {
        // Inline payload words only append vertex data. Keep register,
        // callback and trace handling below, without redispatching each
        // component to every state decoder.
        static_cast<void>(cxbx::nv2a::ApplyPgraphVertexSubmissionMethod(
            g_EmuNv2aVertexSubmissionState, Method, Data));
    }
    else if(Class == NV_CLASS_KELVIN)
    {
        const cxbx::nv2a::PgraphTextureStep TextureStep =
            cxbx::nv2a::ApplyPgraphTextureMethod(
                g_EmuNv2aTextureState,
                static_cast<std::uint32_t>(Method),
                static_cast<std::uint32_t>(Data));
        if(TextureStep.kind !=
           cxbx::nv2a::PgraphTextureStepKind::Unhandled)
        {
            for(ULONG Stage = 0; Stage < EmuNv2aTextureStageCount; ++Stage)
            {
                if((TextureStep.samplerInvalidationMask &
                    (1u << Stage)) != 0)
                {
                    EmuNv2aInvalidateSampler(Stage);
                }
            }

            if(TextureStep.kind ==
                   cxbx::nv2a::PgraphTextureStepKind::TextureStage &&
               g_EmuNv2aTextureMethodLogCount < 32)
            {
                printf("Emu (0x%lX): KELVIN texture[%lu] method 0x%.04lX = 0x%.08lX.\n",
                       GetCurrentThreadId(),
                       static_cast<ULONG>(TextureStep.stage), Method, Data);
                fflush(stdout);
                g_EmuNv2aTextureMethodLogCount++;
            }
        }
        const cxbx::nv2a::PgraphFlipStep FlipStep =
            cxbx::nv2a::ApplyPgraphFlipMethod(
                g_EmuNv2aFlipState, static_cast<std::uint32_t>(Method),
                static_cast<std::uint32_t>(Data));
        if(FlipStep.kind == cxbx::nv2a::PgraphFlipStepKind::Present)
        {
            const ULONG PresentedFrame = g_EmuNv2aDebugFrame;
            EmuNv2aPresentColorSurface();
            EmuNv2aFinishCaptureFrame(PresentedFrame);
            EmuNv2aInvalidateFrameSamplers();
        }
        else if(TextureStep.kind ==
                    cxbx::nv2a::PgraphTextureStepKind::Unhandled &&
                FlipStep.kind ==
                    cxbx::nv2a::PgraphFlipStepKind::Unhandled &&
                Method == cxbx::nv2a::PgraphDrawMethod::SetBeginEnd &&
                Data != 0)
        {
            if(EmuNv2aTextureDumpEnabled() &&
               g_EmuNv2aTextureState.stages[0].offset != 0 &&
               g_EmuNv2aTextureState.stages[0].format != 0)
            {
                EmuNv2aDumpSourceTexture(0);
            }
        }

        // Phase 0 rasterizer state: track the color surface, the vertex arrays,
        // and the active primitive so a DRAW_ARRAYS can be turned into pixels.
        EmuNv2aSetRenderState(Method, Data);
        if(const auto report = cxbx::nv2a::ApplyPgraphReportMethod(g_EmuNv2aReportState, Method, Data))
        {
            EmuNv2aWriteReport(*report);
        }
        const cxbx::nv2a::PgraphSemaphoreStep SemaphoreStep =
            cxbx::nv2a::ApplyPgraphSemaphoreMethod(
                g_EmuNv2aSemaphoreState,
                static_cast<std::uint32_t>(Method),
                static_cast<std::uint32_t>(Data));
        if(SemaphoreStep.kind ==
           cxbx::nv2a::PgraphSemaphoreStepKind::Release)
        {
            EmuNv2aWriteBackendSemaphore(SemaphoreStep.release);
        }
        static_cast<void>(cxbx::nv2a::ApplyPgraphTransformMethod(
            g_EmuNv2aTransformState,
            static_cast<std::uint32_t>(Method),
            static_cast<std::uint32_t>(Data)));
        static_cast<void>(cxbx::nv2a::ApplyPgraphVertexStateMethod(
            g_EmuNv2aVertexState, static_cast<std::uint32_t>(Method),
            static_cast<std::uint32_t>(Data)));
        const cxbx::nv2a::PgraphDrawStep DrawStep =
            cxbx::nv2a::ApplyPgraphDrawMethod(
                g_EmuNv2aDrawState, static_cast<std::uint32_t>(Method),
                static_cast<std::uint32_t>(Data));
        static_cast<void>(
            cxbx::nv2a::ApplyPgraphVertexSubmissionMethod(
                g_EmuNv2aVertexSubmissionState,
                static_cast<std::uint32_t>(Method),
                static_cast<std::uint32_t>(Data)));
        switch(Method)
        {
            case cxbx::nv2a::PgraphSurfaceMethod::SetContextDmaColor:
            case cxbx::nv2a::PgraphSurfaceMethod::SetContextDmaZeta:
            case cxbx::nv2a::PgraphSurfaceMethod::SetSurfaceClipHorizontal:
            case cxbx::nv2a::PgraphSurfaceMethod::SetSurfaceClipVertical:
            case cxbx::nv2a::PgraphSurfaceMethod::SetSurfaceFormat:
            case cxbx::nv2a::PgraphSurfaceMethod::SetSurfacePitch:
            case cxbx::nv2a::PgraphSurfaceMethod::SetSurfaceColorOffset:
            case cxbx::nv2a::PgraphSurfaceMethod::SetSurfaceZetaOffset:
            case cxbx::nv2a::PgraphSurfaceMethod::SetZStencilClearValue:
            case cxbx::nv2a::PgraphSurfaceMethod::SetColorClearValue:
            case cxbx::nv2a::PgraphSurfaceMethod::ClearSurface:
            case cxbx::nv2a::PgraphSurfaceMethod::SetClearRectHorizontal:
            case cxbx::nv2a::PgraphSurfaceMethod::SetClearRectVertical:
            {
                const cxbx::nv2a::PgraphSurfaceStep SurfaceStep =
                    cxbx::nv2a::ApplyPgraphSurfaceMethod(
                        g_EmuNv2aSurfaceState,
                        static_cast<std::uint32_t>(Method),
                        static_cast<std::uint32_t>(Data));
                if(SurfaceStep.kind ==
                   cxbx::nv2a::PgraphSurfaceStepKind::ClearSurface)
                {
                    EmuNv2aClearSurface(
                        static_cast<ULONG>(SurfaceStep.data));
                }
                static bool ClipTraceLookedUp = false;
                static bool ClipTraceOn = false;
                if(!ClipTraceLookedUp)
                {
                    char Buffer[8] = { 0 };
                    ClipTraceOn =
                        GetEnvironmentVariableA("CXBX_NV2A_CLIP_TRACE", Buffer,
                                                sizeof(Buffer)) != 0 &&
                        Buffer[0] == '1';
                    ClipTraceLookedUp = true;
                }
                if(ClipTraceOn &&
                   (Method ==
                        cxbx::nv2a::PgraphSurfaceMethod::
                            SetSurfaceClipHorizontal ||
                    Method ==
                        cxbx::nv2a::PgraphSurfaceMethod::
                            SetSurfaceClipVertical))
                {
                    printf(
                        "NVCLIP| tid=0x%lX %s = 0x%.08lX -> clip now "
                        "x=%lu y=%lu w=%lu h=%lu\n",
                        GetCurrentThreadId(),
                        Method == cxbx::nv2a::PgraphSurfaceMethod::
                                      SetSurfaceClipHorizontal
                            ? "H"
                            : "V",
                        static_cast<std::uint32_t>(Data),
                        g_EmuNv2aSurfaceState.clipX,
                        g_EmuNv2aSurfaceState.clipY,
                        g_EmuNv2aSurfaceState.clipWidth,
                        g_EmuNv2aSurfaceState.clipHeight);
                    fflush(stdout);
                }
                break;
            }
            case cxbx::nv2a::PgraphDrawMethod::SetBeginEnd:
                if(Data == 0)
                {
                    const cxbx::nv2a::PgraphVertexBatchAction Batch =
                        cxbx::nv2a::SnapshotPgraphVertexBatch(
                            g_EmuNv2aVertexSubmissionState);
                    if(Batch.kind ==
                       cxbx::nv2a::PgraphVertexBatchKind::Immediate)
                    {
                        EmuNv2aRasterizeImmediateVertices(
                            Batch,
                            static_cast<ULONG>(DrawStep.action.beginOp));
                    }
                    else if(Batch.kind ==
                            cxbx::nv2a::PgraphVertexBatchKind::Inline)
                    {
                        EmuNv2aRasterizeInlineArray(
                            Batch,
                            static_cast<ULONG>(DrawStep.action.beginOp));
                    }
                    else if(
                        DrawStep.action.kind ==
                        cxbx::nv2a::PgraphDrawActionKind::Indexed)
                    {
                        EmuNv2aRasterizeDrawArrays(
                            cxbx::nv2a::BuildPgraphVertexFetchPlan(
                                g_EmuNv2aVertexState),
                            g_EmuNv2aTransformState,
                            static_cast<ULONG>(DrawStep.action.beginOp),
                            static_cast<ULONG>(
                                DrawStep.action.startVertex),
                            static_cast<ULONG>(
                                DrawStep.action.vertexCount),
                            g_EmuNv2aDrawState.elementIndices.data());
                    }
                    cxbx::nv2a::ResetPgraphVertexSubmissionBatch(
                        g_EmuNv2aVertexSubmissionState);
                }
                else
                {
                    cxbx::nv2a::ResetPgraphVertexSubmissionBatch(
                        g_EmuNv2aVertexSubmissionState);
                }
                break;
            case cxbx::nv2a::PgraphDrawMethod::ArrayElement16:
            case cxbx::nv2a::PgraphDrawMethod::ArrayElement32:
                break;
            case cxbx::nv2a::PgraphDrawMethod::DrawArrays:
                if(DrawStep.kind != cxbx::nv2a::PgraphDrawStepKind::Draw)
                {
                    break;
                }
                EmuNv2aRasterizeDrawArrays(
                    cxbx::nv2a::BuildPgraphVertexFetchPlan(
                        g_EmuNv2aVertexState),
                    g_EmuNv2aTransformState,
                    static_cast<ULONG>(DrawStep.action.beginOp),
                    static_cast<ULONG>(DrawStep.action.startVertex),
                    static_cast<ULONG>(DrawStep.action.vertexCount));
                break;
            default:
                break;
        }
    }

    static cxbx::nv2a::ImageBlitState Blit{};
    if(Class == NV_CLASS_SURFACES_2D)
    {
        Blit.SetSurfacesMethod(Method, Data);
    }
    else if(Class == NV_CLASS_IMAGE_BLIT && Blit.SetBlitMethod(Method, Data))
    {
        EmuNv2aCopyImage(Blit, Data);
    }

    // Native D3D pairs NV044_SET_MONOCHROME_COLOR0 with a backend
    // semaphore and polls the pattern register for the same fence tag.
    const ULONG Register = NV_PGRAPH + (Method & 0x1FFC);
    if(Class == NV_CLASS_PATTERN && Method == 0x0310)
    {
        EmuNv2aStoreRegister(NV_PGRAPH_PATT_COLOR0, Data);
    }
    else if(Register != NV_PGRAPH_PATT_COLOR0)
    {
        EmuNv2aStoreRegister(Register, Data);
    }
    EmuNv2aDispatchInsertedCallback(Subchannel, Method, Data);

    if(Class == NV_CLASS_KELVIN && Method == NV097_NO_OPERATION && Data != 0)
    {
        ULONG Intr = EmuNv2aCachedRegister(NV_PGRAPH_INTR, 0);
        EmuNv2aStoreRegister(NV_PGRAPH_INTR, Intr | 0x00100000);
    }

    NV2A_TRACE_METHOD(Class, Method, Data);
    cxbx::trace::RecordNv2aMethod(static_cast<std::uint32_t>(Class),
                                  static_cast<std::uint32_t>(Method),
                                  static_cast<std::uint32_t>(Data));
}

static void EmuNv2aRunPusher();

// Replay an XDK CPU-copy push buffer through the same method decoder used by
// the register-level NV2A pusher. The guest-address adapter is defined below
// the physical-memory helpers and feeds this same packet walker.
extern "C" bool EmuNv2aExecutePushBuffer(const DWORD* Buffer, DWORD Size)
{
    if(Buffer == NULL || Size < sizeof(DWORD) || Size > cxbx::d3d::PushBufferMaxBytes)
    {
        return false;
    }

    __try
    {
        const auto ReadWord = [Buffer](std::uint32_t Offset, std::uint32_t& Word)
        {
            memcpy(&Word, reinterpret_cast<const BYTE*>(Buffer) + Offset, sizeof(Word));
            return true;
        };
        if(!cxbx::d3d::ValidatePushBuffer(Size, ReadWord))
        {
            return false;
        }
        return cxbx::d3d::WalkPushBuffer(
            Size,
            [Buffer](std::uint32_t Offset, std::uint32_t& Word)
            {
                memcpy(&Word, reinterpret_cast<const BYTE*>(Buffer) + Offset, sizeof(Word));
                NV2A_TRACE_PB(Word);
                cxbx::trace::RecordNv2aPush(Word);
                return true;
            },
            [](std::uint32_t Subchannel, std::uint32_t Method, std::uint32_t Data)
            {
                EmuNv2aHandlePgraphMethod(Subchannel, Method, Data);
                return true;
            });
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

static ULONG EmuReadMmioRegister32(ULONG Address)
{
    ULONG Offset = EmuNv2aOffset(Address);
    ULONG Value = 0;

    if(EmuNv2aIsRaminOffset(Offset))
    {
        Value = EmuNv2aReadRamin32(Offset);
        NV2A_TRACE_REG("rd", Offset, Value);
        cxbx::trace::RecordNv2aRegister(false, static_cast<std::uint32_t>(Offset),
                                        static_cast<std::uint32_t>(Value));
        return Value;
    }

    switch(Offset)
    {
        case NV_PMC_BOOT_0:
            Value = 0x02A000A1;
            break;

        case NV_PMC_INTR_0:
            Value = EmuNv2aPendingPmcInterrupts();
            break;

        case NV_PMC_ENABLE:
            Value = EmuNv2aCachedRegister(Offset, EmuNv2aPmcEnablePfifo | EmuNv2aPmcEnablePgraph);
            break;

        case NV_PFIFO_INTR_0:
        case NV_PFIFO_INTR_EN_0:
        case NV_PFIFO_RAMHT:
        case NV_PFIFO_RAMFC:
        case NV_PFIFO_RAMRO:
        case NV_PFIFO_CACHE1_DMA_STATE:
        case NV_PFIFO_CACHE1_DMA_INSTANCE:
        case NV_PFIFO_CACHE1_DMA_PUT:
        case NV_PFIFO_CACHE1_DMA_GET:
        case NV_PFIFO_CACHE1_DMA_SUBROUTINE:
        case NV_PFIFO_CACHE1_DMA_DCOUNT:
        case NV_PGRAPH_INTR:
        case NV_PGRAPH_INTR_EN:
        case NV_PGRAPH_CTX_CONTROL:
            Value = EmuNv2aCachedRegister(Offset, 0);
            break;

        case NV_PFIFO_CACHE1_PUSH0:
        case NV_PFIFO_CACHE1_DMA_PUSH:
            Value = EmuNv2aCachedRegister(Offset, 1);
            break;

        case EmuNv2aPfifoRunoutStatus:
            Value = 0x10;
            break;

        case EmuNv2aPfifoCache1Status:
            Value = EmuNv2aCachedRegister(Offset, 0) | 0x10;
            break;

        case NV_PGRAPH_STATUS:
            Value = 0;
            break;

        case NV_PGRAPH_FIFO:
            Value = EmuNv2aCachedRegister(Offset, EmuNv2aPgraphFifoAccess) | EmuNv2aPgraphFifoAccess;
            break;

        case NV_PCRTC_RASTER:
        {
            // Native D3D polls raster position while pacing presentation. A
            // fixed zero stalls titles before their next pushbuffer submission.
            // Observable monotonic scan progress is sufficient for this model.
            static volatile LONG Raster = 0;
            Value = static_cast<ULONG>(InterlockedIncrement(&Raster)) - 1u;
            break;
        }

        case NV_PFB_CFG0:
            // Framebuffer memory config. The low two bits report the RAM type/
            // config; nxdk pbkit requires them set (CFG0 & 3 == 3) to proceed with
            // channel setup and otherwise bails into a cleanup path that crashes.
            Value = EmuNv2aCachedRegister(Offset, 0) | 0x00000003;
            break;

        case 0x100240:
            Value = EmuNv2aCachedRegister(Offset, 0);
            break;

        case EmuNv2aPvideoStop:
        case EmuNv2aPfbWbc:
            Value = 0;
            break;

        case EmuNv2aUserChannel0Get:
            Value = EmuNv2aCachedRegister(EmuNv2aUserChannel0Put, 0);
            break;

        // NV2A PRAMDAC clock-PLL coefficients. Software (e.g. nxdk pbkit) reads
        // these to derive the GPU/memory/video clocks and DIVIDES by the M field
        // (bits 0-7); a zero coefficient means M==0, so pbkit bails out of channel
        // setup, leaves its DMA-context pointer null, and later crashes. Report
        // realistic Xbox values: clock = N * 16.66MHz / (M << P).
        case 0x680500: // NVPLL_COEFF: GPU core ~233 MHz  (M=1, N=28, P=1)
            Value = 0x00011C01;
            break;
        case 0x680504: // MPLL_COEFF:  memory  ~200 MHz  (M=1, N=12, P=0)
            Value = 0x00000C01;
            break;
        case 0x680508: // VPLL_COEFF:  video   ~33 MHz   (M=1, N=2,  P=0)
            Value = 0x00000201;
            break;

        default:
            Value = EmuNv2aCachedRegister(Offset, 0);
            break;
    }

    NV2A_TRACE_REG("rd", Offset, Value);
    cxbx::trace::RecordNv2aRegister(false, static_cast<std::uint32_t>(Offset),
                                    static_cast<std::uint32_t>(Value));
    return Value;
}

// Unimplemented device-MMIO catch-all. A faulting access to hardware-MMIO space
// that no device model (NV2A, USB0, ...) backs is logged and stubbed (reads -> 0,
// writes ignored) instead of crashing the title. This mirrors the kernel warned
// trap: the title survives to reveal the *next* device it needs, and the log
// names the exact address (e.g. the NIC at 0xFEF00000, USB1 at 0xFED08000).
// Set CXBX_STUB_UNHANDLED_MMIO=0 to restore crash-on-unhandled-MMIO when
// isolating a specific device.
#ifndef CXBX_STUB_UNHANDLED_MMIO
#define CXBX_STUB_UNHANDLED_MMIO 1
#endif

// Xbox hardware device / flash MMIO region, above the NV2A aperture (0xFD...).
// Kept high so genuine null/wild-pointer bugs (low addresses) still crash.
static const ULONG EmuStubMmioBase = 0xFE000000;
static const ULONG EmuStubMmioEnd = 0xFEFFFFFF;

static bool EmuIsStubMmioAddress(ULONG Address)
{
#if CXBX_STUB_UNHANDLED_MMIO
    return Address >= EmuStubMmioBase && Address <= EmuStubMmioEnd;
#else
    (void)Address;
    return false;
#endif
}

static ULONG EmuStubMmioRead(ULONG Address)
{
    printf("Emu (0x%lX): *UNIMPLEMENTED MMIO* read 0x%.08lX -> 0\n",
           GetCurrentThreadId(), Address);
    fflush(stdout);
    return 0;
}

static void EmuStubMmioWrite(ULONG Address, ULONG Value)
{
    printf("Emu (0x%lX): *UNIMPLEMENTED MMIO* write 0x%.08lX = 0x%.08lX (ignored)\n",
           GetCurrentThreadId(), Address, Value);
    fflush(stdout);
}

static ULONG EmuReadMmio(ULONG Address, ULONG Size)
{
    cxbx::trace::RecordBinary(cxbx::trace::Event::MmioAccess,
                              static_cast<std::uint32_t>(Address));
    ULONG AlignedAddress = Address & ~3;

    ULONG Value;
    if(EmuUsb0IsMmioAddress(AlignedAddress))
        Value = EmuUsb0ReadRegister32(AlignedAddress);
    else if(EmuApuIsMmioAddress(AlignedAddress))
        Value = EmuApuReadRegister32(AlignedAddress);
    else if(EmuAciIsMmioAddress(AlignedAddress))
        Value = EmuAciReadRegister32(AlignedAddress);
    else if(EmuNvnetIsMmioAddress(AlignedAddress))
        Value = EmuNvnetReadRegister32(AlignedAddress);
    else if(EmuNv2aIsMmioAddress(AlignedAddress))
        Value = EmuReadMmioRegister32(AlignedAddress);
    else
        Value = EmuStubMmioRead(AlignedAddress);

    ULONG Shift = (Address & 3) * 8;

    if(Size == 1)
        Value = (Value >> Shift) & 0xFF;
    else if(Size == 2)
        Value = (Value >> Shift) & 0xFFFF;

    // One value-carrying line per read regardless of which opcode decoder
    // serviced it — the per-site traces name the access shape but omit the
    // value, which is exactly what's needed to spot a failed guest poll.
    if(EmuMmioTraceEnabled())
    {
        printf("Emu (0x%lX): MMIO rd%lu 0x%.08lX -> 0x%.08lX\n",
               GetCurrentThreadId(), Size, Address, Value);
        fflush(stdout);
    }

    return Value;
}

static void EmuWriteMmio(ULONG Address, ULONG Size, ULONG Value)
{
    cxbx::trace::RecordBinary(cxbx::trace::Event::MmioAccess,
                              static_cast<std::uint32_t>(Address));
    ULONG AlignedAddress = Address & ~3;
    ULONG Offset = EmuNv2aOffset(AlignedAddress);

    if(EmuAciIsMmioAddress(Address))
    {
        EmuAciWriteRegister(Address, Size, Value);
        return;
    }

    if(Size == 1 || Size == 2)
    {
        ULONG OldValue = EmuReadMmio(AlignedAddress, 4);
        ULONG Shift = (Address & 3) * 8;
        ULONG Mask = (Size == 1 ? 0xFF : 0xFFFF) << Shift;
        Value = (OldValue & ~Mask) | ((Value & (Size == 1 ? 0xFF : 0xFFFF)) << Shift);
        Address = AlignedAddress;
    }

    if(EmuUsb0IsMmioAddress(Address))
    {
        EmuUsb0WriteRegister32(Address, Value);
        return;
    }

    if(EmuApuIsMmioAddress(Address))
    {
        EmuApuWriteRegister32(Address, Value);
        return;
    }

    if(EmuNvnetIsMmioAddress(Address))
    {
        EmuNvnetWriteRegister32(Address, Value);
        return;
    }

    if(!EmuNv2aIsMmioAddress(Address))
    {
        EmuStubMmioWrite(Address, Value);
        return;
    }

    if(EmuNv2aIsRaminOffset(Offset))
    {
        EmuNv2aWriteRamin32(Offset, Value);
        NV2A_TRACE_REG("wr", Offset, Value);
        cxbx::trace::RecordNv2aRegister(true, static_cast<std::uint32_t>(Offset),
                                        static_cast<std::uint32_t>(Value));
        return;
    }

    if(Offset == NV_PMC_INTR_0)
    {
        Value = EmuNv2aPendingPmcInterrupts() & ~Value;
    }
    else if(Offset == NV_PFIFO_INTR_0 || Offset == NV_PGRAPH_INTR || Offset == NV_PCRTC_INTR_0)
    {
        Value = EmuReadMmioRegister32(Address) & ~Value;
    }
    else if(Offset == EmuNv2aPfbWbc || Offset == EmuNv2aPvideoStop)
    {
        // STOP is a command. With no pending overlay DMA, both slots
        // become idle immediately and the guest can reclaim their memory.
        if(Offset == EmuNv2aPvideoStop && (Value & 1u) != 0)
        {
            EmuNv2aStoreRegister(EmuNv2aPvideoBuffer, 0);
        }
        NV2A_TRACE_REG("wr", Offset, Value);
        cxbx::trace::RecordNv2aRegister(true, static_cast<std::uint32_t>(Offset),
                                        static_cast<std::uint32_t>(Value));
        return;
    }

    EmuNv2aStoreRegister(Offset, Value);
    NV2A_TRACE_REG("wr", Offset, Value);
    cxbx::trace::RecordNv2aRegister(true, static_cast<std::uint32_t>(Offset),
                                    static_cast<std::uint32_t>(Value));

    // A write to the CRTC scanout base flips the display to that surface; capture
    // what the guest just put on screen (path 2). The programmed value is a
    // masked physical address (low 28 bits).
    if(Offset == EmuNv2aPcrtcStart)
    {
        g_EmuNv2aScanoutAddress = Value & 0x0FFFFFFF;
        EmuNv2aDumpScanout(Value & 0x0FFFFFFF);
    }
    else if(Offset == EmuNv2aPvideoBuffer && (Value & 0x11u))
    {
        // A movie can update the overlay without flipping the backbuffer.
        EmuNv2aDumpScanout(g_EmuNv2aScanoutAddress);
    }

    // The Xbox pushbuffer kickoff is a write to the per-channel USER PUT register
    // (NV_USER + 0x40). Hardware mirrors that into the PFIFO CACHE1 DMA_PUT that
    // the pusher actually advances against, so mirror it here before running the
    // pusher; otherwise DMA_GET==DMA_PUT stays stale and no methods dispatch.
    if(Offset == EmuNv2aUserChannel0Put)
        EmuNv2aStoreRegister(NV_PFIFO_CACHE1_DMA_PUT, Value);

    if(Offset == NV_PFIFO_CACHE1_DMA_PUT || Offset == NV_PFIFO_CACHE1_DMA_PUSH ||
       Offset == NV_PFIFO_CACHE1_PUSH0 || Offset == EmuNv2aUserChannel0Put)
    {
        EmuNv2aRunPusher();
    }
}

static const ULONG EmuPhysicalMapBase = 0x80000000;
static const ULONG EmuPhysicalMapEnd = 0x8FFFFFFF;
static const ULONG EmuPhysicalRamMirrorSize = 0x04000000;
static const ULONG EmuPhysicalRamMirrorMask = EmuPhysicalRamMirrorSize - 1;
static const ULONG EmuPhysicalShadowBase = 0xF0000000;
static const ULONG EmuPhysicalShadowEnd = 0xFCFFFFFF;
static const ULONG EmuPhysicalPageSize = 0x1000;
static const ULONG EmuPhysicalPageSlotCount = 4096;

struct EmuPhysicalPage
{
    ULONG Address;
    BYTE* Data;
};

static EmuPhysicalPage g_EmuPhysicalPages[EmuPhysicalPageSlotCount] = {};
static ULONG g_EmuPhysicalMovntpsLogCount = 0;

static bool EmuIsPhysicalMapAddress(ULONG Address)
{
    return (Address >= EmuPhysicalMapBase && Address <= EmuPhysicalMapEnd) ||
           (Address >= EmuPhysicalShadowBase && Address <= EmuPhysicalShadowEnd);
}

static ULONG EmuPhysicalMapPageAddress(ULONG Address)
{
    if(Address >= EmuPhysicalMapBase && Address <= EmuPhysicalMapEnd)
        return Address;

    return EmuPhysicalMapBase + (Address & EmuPhysicalRamMirrorMask);
}

static BYTE* EmuGetPhysicalPage(ULONG Address, bool Create)
{
    if(!EmuIsPhysicalMapAddress(Address))
        return NULL;

    ULONG PageAddress = EmuPhysicalMapPageAddress(Address) & ~(EmuPhysicalPageSize - 1);

    for(ULONG i = 0; i < EmuPhysicalPageSlotCount; i++)
    {
        if(g_EmuPhysicalPages[i].Data != NULL && g_EmuPhysicalPages[i].Address == PageAddress)
            return g_EmuPhysicalPages[i].Data;
    }

    if(!Create)
        return NULL;

    for(ULONG i = 0; i < EmuPhysicalPageSlotCount; i++)
    {
        if(g_EmuPhysicalPages[i].Data == NULL)
        {
            BYTE* Page = new BYTE[EmuPhysicalPageSize];
            ZeroMemory(Page, EmuPhysicalPageSize);
            g_EmuPhysicalPages[i].Address = PageAddress;
            g_EmuPhysicalPages[i].Data = Page;
            return Page;
        }
    }

    printf("Emu (0x%lX): Physical map backing exhausted at 0x%.08lX.\n",
           GetCurrentThreadId(), Address);
    fflush(stdout);

    return NULL;
}

// Physical-map aliases in the 0x80000000 identity view frequently target real
// host contiguous allocations: the guest takes the physical address D3D stored
// in a resource, adds the identity-map base, and streams data through it
// (XGRAPHCL swizzle copies do this with MMX moves). Those bytes must land in
// the real allocation -- the NV2A model reads textures and pushbuffers through
// raw host pointers -- so resolve the alias to its host backing first; the
// shadow pool stays the fallback for unbacked physical ranges (kernel-image
// decode, the probe apertures at 0xF0000000+).
extern "C" ULONG EmuContiguousBlockBase(ULONG HostAddress, ULONG* BlockSize);
extern "C" ULONG EmuContiguousHostFromPhysical(ULONG PhysicalAddress);

static bool EmuIsWritableHostRange(ULONG Address, ULONG Size)
{
    if(Address == 0 || Size == 0 || Address + Size < Address)
        return false;

    const ULONG End = Address + Size;
    ULONG Current = Address;
    while(Current < End)
    {
        MEMORY_BASIC_INFORMATION Memory;
        if(VirtualQuery((const void*)(uintptr_t)Current, &Memory, sizeof(Memory)) != sizeof(Memory) ||
           Memory.State != MEM_COMMIT || (Memory.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0)
        {
            return false;
        }

        const DWORD Access = Memory.Protect & 0xFF;
        if(Access != PAGE_READWRITE && Access != PAGE_WRITECOPY &&
           Access != PAGE_EXECUTE_READWRITE && Access != PAGE_EXECUTE_WRITECOPY)
        {
            return false;
        }

        const ULONG RegionEnd = (ULONG)(uintptr_t)Memory.BaseAddress + (ULONG)Memory.RegionSize;
        if(RegionEnd <= Current)
            return false;
        Current = RegionEnd < End ? RegionEnd : End;
    }

    return true;
}

static BYTE* EmuPhysicalHostSpan(ULONG Address, ULONG Size);

// D3D-visible resolver for physically-aliased guest pointers. A title library
// can hand a hooked D3D entry a resource pointer in the 0x8xxxxxxx alias range
// (Turok's XMV movie player does this for its video overlay surface); host
// code cannot trap-and-emulate its own dereference the way guest code can, so
// the wrapper must translate before touching any field.
extern "C" BYTE* EmuResolvePhysicalHostSpan(ULONG Address, ULONG Size)
{
    return EmuPhysicalHostSpan(Address, Size);
}

static BYTE* EmuPhysicalHostSpan(ULONG Address, ULONG Size)
{
    // Kill switch for A/B attribution: CXBX_PHYS_NO_HOST_SPAN=1 restores the
    // pure-shadow behavior so regressions can be bisected against this path.
    static int s_Disabled = -1;
    if(s_Disabled < 0)
        s_Disabled = getenv("CXBX_PHYS_NO_HOST_SPAN") != NULL ? 1 : 0;
    if(s_Disabled)
        return NULL;

    if(Size == 0 || Address + Size - 1 < Address)
        return NULL;

    ULONG BlockSize = 0;
    if(Address >= EmuPhysicalShadowBase)
    {
        // Xbox D3D obtains a CPU-visible AGP pointer by ORing a contiguous
        // address with 0xF0000000. Heap fallback allocations preserve their
        // host low 28 bits, so recover and validate that pointer first. This
        // also covers aliases above the nominal shadow aperture, but only when
        // they resolve to real host backing; MMIO stays on its normal path.
        const ULONG HostAlias = Address & 0x0FFFFFFF;
        ULONG Base = EmuContiguousBlockBase(HostAlias, &BlockSize);
        if(Base != 0 && HostAlias + Size >= HostAlias && HostAlias + Size <= Base + BlockSize)
            return (BYTE*)(uintptr_t)HostAlias;

        const ULONG GuestImageBase = g_pXbeHeader != NULL ? g_pXbeHeader->dwBaseAddr : 0;
        const ULONG GuestImageEnd = g_pXbeHeader != NULL &&
                                            g_pXbeHeader->dwBaseAddr + g_pXbeHeader->dwSizeofImage >=
                                                g_pXbeHeader->dwBaseAddr
                                        ? g_pXbeHeader->dwBaseAddr + g_pXbeHeader->dwSizeofImage
                                        : 0;
        const bool InGuestImage = GuestImageEnd > GuestImageBase &&
                                  HostAlias >= GuestImageBase && HostAlias < GuestImageEnd;
        if(!InGuestImage && EmuIsWritableHostRange(HostAlias, Size))
            return (BYTE*)(uintptr_t)HostAlias;
    }

    if(Address < EmuPhysicalMapBase || Address > EmuPhysicalMapEnd)
        return NULL;

    ULONG Physical = Address - EmuPhysicalMapBase;
    ULONG Base = EmuContiguousBlockBase(Physical, &BlockSize);

    if(Base != 0 && Physical + Size <= Base + BlockSize)
        return (BYTE*)(uintptr_t)Physical;

    ULONG Host = EmuContiguousHostFromPhysical(Physical);
    if(Host != 0)
    {
        Base = EmuContiguousBlockBase(Host, &BlockSize);
        if(Base != 0 && Host + Size <= Base + BlockSize)
            return (BYTE*)(uintptr_t)Host;
    }

    // Oversized images can force D3D resources into ordinary host heap blocks.
    // Their Xbox identity-map pointers preserve the host low 28 bits even though
    // those blocks are absent from the contiguous-memory tracker. Accept the
    // alias only when the complete recovered span is committed and writable.
    // The loaded XBE occupies the same low-address space, so never reinterpret
    // its bytes as backing for the synthesized 0x80010000 kernel image.
    const ULONG HostAlias = Address & 0x0FFFFFFF;
    const ULONG GuestImageBase = g_pXbeHeader != NULL ? g_pXbeHeader->dwBaseAddr : 0;
    const ULONG GuestImageEnd = g_pXbeHeader != NULL &&
                                        g_pXbeHeader->dwBaseAddr + g_pXbeHeader->dwSizeofImage >=
                                            g_pXbeHeader->dwBaseAddr
                                    ? g_pXbeHeader->dwBaseAddr + g_pXbeHeader->dwSizeofImage
                                    : 0;
    const bool InGuestImage = GuestImageEnd > GuestImageBase &&
                              HostAlias >= GuestImageBase && HostAlias < GuestImageEnd;
    if(!InGuestImage && EmuIsWritableHostRange(HostAlias, Size))
        return (BYTE*)(uintptr_t)HostAlias;

    return NULL;
}

static bool EmuReadPhysicalMap(ULONG Address, ULONG Size, ULONG* Value)
{
    ULONG End = Address + Size - 1;
    if(Size == 0 || Value == NULL || End < Address)
        return false;

    BYTE* Host = EmuPhysicalHostSpan(Address, Size);
    if(Host != NULL)
    {
        ULONG Result = 0;
        for(ULONG i = 0; i < Size; i++)
            Result |= (ULONG)Host[i] << (i * 8);
        *Value = Result;
        return true;
    }

    if(!EmuIsPhysicalMapAddress(Address) || !EmuIsPhysicalMapAddress(End))
        return false;

    ULONG Result = 0;
    for(ULONG i = 0; i < Size; i++)
    {
        BYTE* Page = EmuGetPhysicalPage(Address + i, false);
        BYTE ByteValue = 0;
        if(Page != NULL)
            ByteValue = Page[(Address + i) & (EmuPhysicalPageSize - 1)];

        Result |= (ULONG)ByteValue << (i * 8);
    }

    *Value = Result;
    return true;
}

static bool EmuWritePhysicalMap(ULONG Address, ULONG Size, ULONG Value)
{
    ULONG End = Address + Size - 1;
    if(Size == 0 || End < Address)
        return false;

    BYTE* Host = EmuPhysicalHostSpan(Address, Size);
    if(Host != NULL)
    {
        for(ULONG i = 0; i < Size; i++)
            Host[i] = (BYTE)(Value >> (i * 8));
        return true;
    }

    if(!EmuIsPhysicalMapAddress(Address) || !EmuIsPhysicalMapAddress(End))
        return false;

    for(ULONG i = 0; i < Size; i++)
    {
        BYTE* Page = EmuGetPhysicalPage(Address + i, true);
        if(Page == NULL)
            return false;

        Page[(Address + i) & (EmuPhysicalPageSize - 1)] = (BYTE)(Value >> (i * 8));
    }

    return true;
}

static bool EmuNv2aPhysicalPushSpanMapped(ULONG Address, ULONG Size)
{
    if(Size == 0 || Address + Size - 1 < Address ||
       !EmuIsPhysicalMapAddress(Address) ||
       !EmuIsPhysicalMapAddress(Address + Size - 1))
    {
        return false;
    }
    if(EmuPhysicalHostSpan(Address, Size) != NULL)
    {
        return true;
    }

    const ULONG FirstPage = EmuPhysicalMapPageAddress(Address) & ~(EmuPhysicalPageSize - 1);
    const ULONG LastPage =
        EmuPhysicalMapPageAddress(Address + Size - 1) & ~(EmuPhysicalPageSize - 1);
    for(ULONG Page = FirstPage;; Page += EmuPhysicalPageSize)
    {
        if(EmuGetPhysicalPage(Page, false) == NULL)
        {
            return false;
        }
        if(Page == LastPage)
        {
            return true;
        }
        if(Page > LastPage - EmuPhysicalPageSize)
        {
            return false;
        }
    }
}

static bool EmuNv2aInAliasWindow(ULONG Address)
{
    return g_EmuUseContiguousAlias && Address >= 0x04000000 && Address < 0x08000000;
}

static ULONG EmuNv2aPushHostSpan(ULONG GuestAddress, ULONG Size)
{
    ULONG BlockSize = 0;
    // The additional physical window has a page index. Check it before
    // scanning the host allocation list for each vertex attribute.
    if(EmuNv2aInAliasWindow(GuestAddress))
    {
        const ULONG Alias = GuestAddress + EmuPhysicalMapBase;
        const ULONG Base = EmuContiguousBlockBase(Alias, &BlockSize);
        if(Base && Alias - Base < BlockSize && Size <= BlockSize - (Alias - Base))
        {
            return Alias;
        }
    }
    ULONG BlockBase = EmuContiguousBlockBase(GuestAddress, &BlockSize);
    if(BlockBase != 0 && GuestAddress - BlockBase <= BlockSize &&
       Size <= BlockSize - (GuestAddress - BlockBase))
    {
        return GuestAddress;
    }

    const ULONG HostAddress = EmuContiguousHostFromPhysical(GuestAddress);
    BlockBase = EmuContiguousBlockBase(HostAddress, &BlockSize);
    if(HostAddress != 0 && BlockBase != 0 && HostAddress - BlockBase <= BlockSize &&
       Size <= BlockSize - (HostAddress - BlockBase))
    {
        return HostAddress;
    }
    return 0;
}

extern "C" bool EmuNv2aExecuteGuestPushBuffer(DWORD GuestAddress, DWORD Size)
{
    if(GuestAddress == 0 || Size < sizeof(DWORD) ||
       Size > cxbx::d3d::PushBufferMaxBytes ||
       (Size % sizeof(DWORD)) != 0 || GuestAddress + Size - 1 < GuestAddress)
    {
        return false;
    }

    const ULONG HostAddress = EmuNv2aPushHostSpan(GuestAddress, Size);
    if(HostAddress != 0)
    {
        return EmuNv2aExecutePushBuffer(reinterpret_cast<const DWORD*>(HostAddress), Size);
    }
    if(EmuIsReadableRange(GuestAddress, Size))
    {
        return EmuNv2aExecutePushBuffer(reinterpret_cast<const DWORD*>(GuestAddress), Size);
    }

    ULONG PhysicalAddress = 0;
    if(EmuIsPhysicalMapAddress(GuestAddress))
    {
        PhysicalAddress = GuestAddress;
    }
    else if(GuestAddress <= 0x0FFFFFFF)
    {
        PhysicalAddress = EmuPhysicalMapBase + (GuestAddress & EmuPhysicalRamMirrorMask);
    }
    else
    {
        return false;
    }

    if(!EmuNv2aPhysicalPushSpanMapped(PhysicalAddress, Size))
    {
        return false;
    }

    __try
    {
        const auto ReadWord = [PhysicalAddress](std::uint32_t Offset, std::uint32_t& Word)
        {
            ULONG RawWord = 0;
            if(!EmuReadPhysicalMap(PhysicalAddress + Offset, sizeof(RawWord), &RawWord))
            {
                return false;
            }
            Word = static_cast<std::uint32_t>(RawWord);
            return true;
        };
        if(!cxbx::d3d::ValidatePushBuffer(Size, ReadWord))
        {
            return false;
        }
        return cxbx::d3d::WalkPushBuffer(
            Size,
            [PhysicalAddress](std::uint32_t Offset, std::uint32_t& Word)
            {
                ULONG RawWord = 0;
                if(!EmuReadPhysicalMap(PhysicalAddress + Offset, sizeof(RawWord), &RawWord))
                {
                    return false;
                }
                Word = static_cast<std::uint32_t>(RawWord);
                NV2A_TRACE_PB(RawWord);
                cxbx::trace::RecordNv2aPush(Word);
                return true;
            },
            [](std::uint32_t Subchannel, std::uint32_t Method, std::uint32_t Data)
            {
                EmuNv2aHandlePgraphMethod(Subchannel, Method, Data);
                return true;
            });
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// ******************************************************************
// * NV2A push-buffer completion notifiers (D3D-HLE mode)
// ******************************************************************
// A title's raw NV2A push-buffer ends a batch by having the GPU write a
// completion sentinel (0x8000BEEF) into a notifier in physical memory, then
// spins reading that notifier until it appears. In High-Level-Emulation mode
// Cxbx executes the equivalent work synchronously through the host Direct3D
// device and never runs the raw push-buffer, so the notifier is never written
// and the guest spins forever (NestopiaX 1.3's menu/video path does exactly
// this). Since the host work the notifier stands for is already complete by the
// time the guest polls, signalling completion is legitimate: when a title
// compares a physical-map location against the sentinel, write it through so the
// poll (and any later read of the same notifier) terminates.
static const ULONG EmuNv2aNotifierSentinel = 0x8000BEEF;

static bool EmuNv2aNotifySatisfyEnabled()
{
    // On by default: in D3D-HLE mode the host has already performed the batch's
    // work synchronously by the time the guest polls, so reporting the NV2A
    // completion sentinel is legitimate. Titles that spin on it -- NestopiaX
    // 1.3's XMV menu/video path -- otherwise hang or, worse, present torn frames
    // (the decoder blocks mid-frame, so the YUY2 buffer the overlay samples is
    // half-written and shows as garbage). Opt out with CXBX_NV2A_NO_NOTIFY when
    // diagnosing the raw push-buffer path.
    static int s_Enabled = -1;
    if(s_Enabled < 0)
        s_Enabled = getenv("CXBX_NV2A_NO_NOTIFY") != NULL ? 0 : 1;

    return s_Enabled != 0;
}

// If the guest is polling a physical notifier for the NV2A completion sentinel,
// write it through and report the satisfied value back so the emulated compare
// reflects equality on this very iteration. Returns true when it acted.
static bool EmuMaybeSatisfyNv2aNotifier(ULONG Address, ULONG ComparedValue, ULONG* MemoryValue)
{
    if(!EmuNv2aNotifySatisfyEnabled() || ComparedValue != EmuNv2aNotifierSentinel)
        return false;

    if(MemoryValue != NULL && *MemoryValue == EmuNv2aNotifierSentinel)
        return false;

    if(!EmuWritePhysicalMap(Address, 4, EmuNv2aNotifierSentinel))
        return false;

    if(MemoryValue != NULL)
        *MemoryValue = EmuNv2aNotifierSentinel;

    static ULONG s_Logged = 0;
    if(s_Logged < 16)
    {
        s_Logged++;
        printf("Emu (0x%lX): Satisfied NV2A completion notifier 0x%.08lX.\n",
               GetCurrentThreadId(), Address);
        fflush(stdout);
    }

    return true;
}

// Opt-in thread-EIP watchdog: after a delay, suspend every other thread in the
// process and log its EIP/ESP, so a stalled title's thread landscape is visible.
// Thread id of the fence-dump watchdog. It inspects other threads' stacks with
// SEH-guarded probes (EmuLooksLikeReturnAddress) that intentionally touch
// possibly-unmapped or guest-physical-range addresses. The first-chance VEH
// must NOT route those probe faults through MMIO/physical emulation or the dump
// path -- that hijacks the probe's own __except and churns an endless fault
// storm (misdiagnosed as a Turok "Swap" hang). The VEH checks this id and
// defers such faults to frame SEH instead.
static volatile LONG g_EmuWatchdogThreadId = 0;

static DWORD WINAPI EmuThreadEipWatchdog(LPVOID)
{
    g_EmuWatchdogThreadId = (LONG)GetCurrentThreadId();

    // CXBX_FENCE_DUMP holds the snapshot interval in seconds; anything
    // unparsable keeps the legacy one-shot-ish default of 14s. Snapshots
    // repeat so a stall that develops minutes in (e.g. after a title's asset
    // load) is still captured.
    ULONG IntervalMs = 14000;
    const char* Value = getenv("CXBX_FENCE_DUMP");
    if(Value != NULL)
    {
        ULONG Seconds = strtoul(Value, NULL, 10);
        if(Seconds >= 1 && Seconds <= 3600)
            IntervalMs = Seconds * 1000;
    }

    printf("WATCHDOG: armed, snapshot interval %lums.\n", IntervalMs);
    fflush(stdout);

    // CXBX_WATCH_MEM="hexaddr[,bytes[,hexoff[:hexdisp]]]": hexdump a guest
    // address with each snapshot (e.g. a critical section, to read its owner
    // during a deadlock). The optional third field names an offset holding a
    // pointer; the pointed-to block (plus an optional displacement into it)
    // is dumped too -- one deref hop, e.g. an entry inside a dynamically
    // allocated notifier block.
    ULONG WatchAddress = 0;
    ULONG WatchBytes = 0x20;
    LONG WatchDerefOffset = -1;
    ULONG WatchDerefDisp = 0;
    const char* WatchValue = getenv("CXBX_WATCH_MEM");
    if(WatchValue != NULL)
    {
        char* End = NULL;
        WatchAddress = strtoul(WatchValue, &End, 16);
        if(End != NULL && *End == ',')
        {
            ULONG Bytes = strtoul(End + 1, &End, 0);
            if(Bytes >= 4 && Bytes <= 0x100)
                WatchBytes = Bytes;
            if(End != NULL && *End == ',')
            {
                WatchDerefOffset = (LONG)strtoul(End + 1, &End, 16);
                if(End != NULL && *End == ':')
                    WatchDerefDisp = strtoul(End + 1, NULL, 16);
            }
        }
    }

    for(;;)
    {
        Sleep(IntervalMs);

        DWORD Pid = GetCurrentProcessId();
        DWORD Self = GetCurrentThreadId();
        HANDLE Snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if(Snap == INVALID_HANDLE_VALUE)
            continue; // transient failure must not end the watchdog

        THREADENTRY32 Te;
        Te.dwSize = sizeof(Te);
        printf("WATCHDOG: --- thread EIP snapshot ---\n");

        if(WatchAddress != 0 && !IsBadReadPtr((void*)WatchAddress, WatchBytes))
        {
            printf("WATCHDOG: mem 0x%.08lX:", WatchAddress);
            for(ULONG i = 0; i < WatchBytes; i += 4)
                printf(" %.08lX", *(ULONG*)(WatchAddress + i));
            printf("\n");

            if(WatchDerefOffset >= 0 &&
               (ULONG)WatchDerefOffset + 4 <= WatchBytes)
            {
                ULONG Pointee = *(ULONG*)(WatchAddress + WatchDerefOffset);
                if(Pointee != 0)
                    Pointee += WatchDerefDisp;
                if(Pointee != 0 && !IsBadReadPtr((void*)Pointee, 0x40))
                {
                    printf("WATCHDOG: mem2 0x%.08lX:", Pointee);
                    for(ULONG i = 0; i < 0x40; i += 4)
                        printf(" %.08lX", *(ULONG*)(Pointee + i));
                    printf("\n");
                }
            }

            // Treat the watched address as an Xbox RTL_CRITICAL_SECTION and
            // name the owner: OwningThread at +0x18 is an &ETHREAD->Tcb whose
            // host thread id lives at ETHREAD+0x12C.
            ULONG Owner = *(ULONG*)(WatchAddress + 0x18);
            if(Owner != 0 && !IsBadReadPtr((void*)(Owner + 0x12C), 4))
            {
                DWORD OwnerTid = *(DWORD*)(Owner + 0x12C);
                HANDLE OwnerThread = OpenThread(THREAD_QUERY_INFORMATION, FALSE, OwnerTid);
                DWORD ExitCode = 0;
                bool Alive = OwnerThread != NULL &&
                             GetExitCodeThread(OwnerThread, &ExitCode) && ExitCode == STILL_ACTIVE;
                if(OwnerThread != NULL)
                    CloseHandle(OwnerThread);
                printf("WATCHDOG: cs owner=0x%.08lX host_tid=0x%lX alive=%d\n",
                       Owner, (unsigned long)OwnerTid, Alive ? 1 : 0);
            }
        }
        if(Thread32First(Snap, &Te))
        {
            do
            {
                if(Te.th32OwnerProcessID != Pid || Te.th32ThreadID == Self)
                    continue;

                HANDLE Th = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, Te.th32ThreadID);
                if(Th == NULL)
                    continue;

                // Capture context and stack words while suspended, but do NOT
                // call printf (or anything taking a CRT lock) until the thread
                // is resumed -- the target may be mid-printf holding the stdio
                // lock, and blocking on it here would leave the target frozen
                // forever (watchdog deadlock).
                CONTEXT Ctx;
                Ctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
                ULONG StackCopy[96];
                ULONG StackWords = 0;
                bool GotContext = false;

                SuspendThread(Th);
                if(GetThreadContext(Th, &Ctx))
                {
                    GotContext = true;
                    while(StackWords < 96 &&
                          EmuIsReadableRange(Ctx.Esp + StackWords * 4, 4))
                    {
                        StackCopy[StackWords] = *(ULONG*)(Ctx.Esp + StackWords * 4);
                        StackWords++;
                    }
                }
                ResumeThread(Th);
                CloseHandle(Th);

                if(GotContext)
                {
                    printf("WATCHDOG: tid 0x%lX eip=0x%08X esp=0x%08X eax=0x%08X ecx=0x%08X edx=0x%08X esi=0x%08X edi=0x%08X\n",
                           Te.th32ThreadID, (unsigned)Ctx.Eip, (unsigned)Ctx.Esp,
                           (unsigned)Ctx.Eax, (unsigned)Ctx.Ecx, (unsigned)Ctx.Edx,
                           (unsigned)Ctx.Esi, (unsigned)Ctx.Edi);

                    // Attribute the wait: return addresses into loaded modules
                    // or guest code name who is waiting, not just that the
                    // thread waits in ntdll.
                    char Where[MAX_PATH + 16];
                    ULONG Shown = 0;
                    for(ULONG Slot = 0; Slot < StackWords && Shown < 8; Slot++)
                    {
                        ULONG SlotValue = StackCopy[Slot];
                        if(EmuHostAddressToModuleOffset(SlotValue, Where, sizeof(Where)) != NULL)
                        {
                            printf("WATCHDOG:   [%02lu] 0x%08lX = %s\n", Slot, SlotValue, Where);
                            Shown++;
                        }
                        else if(SlotValue >= 0x00010000 && SlotValue < 0x10000000 &&
                                EmuLooksLikeReturnAddress(SlotValue))
                        {
                            printf("WATCHDOG:   [%02lu] 0x%08lX = guest return\n", Slot, SlotValue);
                            Shown++;
                        }
                    }
                }
            } while(Thread32Next(Snap, &Te));
        }
        CloseHandle(Snap);
        printf("WATCHDOG: --- end ---\n");
        fflush(stdout);
    }
}

static bool EmuWritePhysicalMapBytes(ULONG Address, const BYTE* Data, ULONG Size)
{
    ULONG End = Address + Size - 1;
    if(Size == 0 || Data == NULL || End < Address)
        return false;

    BYTE* Host = EmuPhysicalHostSpan(Address, Size);
    if(Host != NULL)
    {
        memcpy(Host, Data, Size);
        return true;
    }

    if(!EmuIsPhysicalMapAddress(Address) || !EmuIsPhysicalMapAddress(End))
        return false;

    for(ULONG i = 0; i < Size; i++)
    {
        BYTE* Page = EmuGetPhysicalPage(Address + i, true);
        if(Page == NULL)
            return false;

        Page[(Address + i) & (EmuPhysicalPageSize - 1)] = Data[i];
    }

    return true;
}

extern "C" bool EmuWritePhysicalMapBytesFromHle(ULONG Address, const BYTE* Data, ULONG Size)
{
    return EmuWritePhysicalMapBytes(Address, Data, Size);
}

static bool EmuWritePhysicalMapRepeated(ULONG Address, ULONG Count, ULONG Size, ULONG Value, bool DirectionDown)
{
    if(Count == 0 || Size == 0)
        return false;

    ULONGLONG TotalSize = (ULONGLONG)Count * Size;
    if(TotalSize > 0x100000000ULL)
        return false;

    ULONG FirstAddress = Address;
    ULONG LastAddress = Address;

    if(DirectionDown)
    {
        ULONGLONG Span = TotalSize - Size;
        if(Span > Address)
            return false;

        FirstAddress = Address - (ULONG)Span;
    }
    else
    {
        ULONGLONG End = (ULONGLONG)Address + TotalSize - 1;
        if(End > 0xFFFFFFFFULL)
            return false;

        LastAddress = (ULONG)End;
    }

    if(!EmuIsPhysicalMapAddress(FirstAddress) || !EmuIsPhysicalMapAddress(LastAddress))
        return false;

    ULONG CurrentAddress = Address;
    for(ULONG i = 0; i < Count; i++)
    {
        if(!EmuWritePhysicalMap(CurrentAddress, Size, Value))
            return false;

        if(DirectionDown)
            CurrentAddress -= Size;
        else
            CurrentAddress += Size;
    }

    return true;
}

static bool EmuReadMemoryValue(ULONG Address, ULONG Size, ULONG* Value)
{
    if(Value == NULL)
        return false;

    if(EmuIsPhysicalMapAddress(Address))
        return EmuReadPhysicalMap(Address, Size, Value);

    __try
    {
        if(Size == 1)
            *Value = *(BYTE*)Address;
        else if(Size == 4)
            *Value = *(ULONG*)Address;
        else
            return false;
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }

    return true;
}

static bool EmuCopyToPhysicalMapRepeated(ULONG DestinationAddress, ULONG SourceAddress, ULONG Count, ULONG Size, bool DirectionDown)
{
    if(Count == 0 || Size == 0)
        return false;

    ULONGLONG TotalSize = (ULONGLONG)Count * Size;
    if(TotalSize > 0x100000000ULL)
        return false;

    ULONG FirstAddress = DestinationAddress;
    ULONG LastAddress = DestinationAddress;

    if(DirectionDown)
    {
        ULONGLONG Span = TotalSize - Size;
        if(Span > DestinationAddress)
            return false;

        FirstAddress = DestinationAddress - (ULONG)Span;
    }
    else
    {
        ULONGLONG End = (ULONGLONG)DestinationAddress + TotalSize - 1;
        if(End > 0xFFFFFFFFULL)
            return false;

        LastAddress = (ULONG)End;
    }

    if(!EmuIsPhysicalMapAddress(FirstAddress) || !EmuIsPhysicalMapAddress(LastAddress))
        return false;

    ULONG CurrentDestination = DestinationAddress;
    ULONG CurrentSource = SourceAddress;
    for(ULONG i = 0; i < Count; i++)
    {
        ULONG Value = 0;
        if(!EmuReadMemoryValue(CurrentSource, Size, &Value))
            return false;

        if(!EmuWritePhysicalMap(CurrentDestination, Size, Value))
            return false;

        if(DirectionDown)
        {
            CurrentDestination -= Size;
            CurrentSource -= Size;
        }
        else
        {
            CurrentDestination += Size;
            CurrentSource += Size;
        }
    }

    return true;
}

// Bridges into the kernel's contiguous-memory tracker (defined in kernel_emulation.cpp).
// Used to reach guest data the NV2A references by raw host pointer.
extern "C" ULONG EmuContiguousBlockBase(ULONG HostAddress, ULONG* BlockSize);
extern "C" ULONG EmuContiguousHostFromPhysical(ULONG PhysicalAddress);

// SEH-guarded read of guest data straight from host memory. In this HLE model
// the guest hands the NV2A real host pointers (pushbuffer PUT, texture offsets),
// so the payload is directly addressable -- but a bad pointer must not crash the
// emulator, hence the guard.
static bool EmuTryReadHost(ULONG Address, void* Dst, ULONG Size)
{
    if(Address == 0 || Dst == NULL || Size == 0)
        return false;

    // Clamp to what is actually mapped before copying. A vertex attribute (or
    // any other payload) that sits at the very end of a guest block is a normal
    // thing for a title to produce -- the last element's stride can reach past
    // the allocation -- and the read then crosses into an unmapped page. Relying
    // on the SEH guard alone made that case discard the ENTIRE read, so a
    // perfectly good vertex was dropped because of trailing padding, and every
    // occurrence raised a first-chance AV that the vectored handler dumped
    // (EvolutionX produced one per run out of the NV2A vertex path). Copy the
    // mapped prefix and zero the remainder instead.
    ULONG Readable = 0;
    {
        ULONG Cursor = Address;
        const ULONG End = Address + Size;
        while(Cursor < End && End > Address)
        {
            MEMORY_BASIC_INFORMATION Info;
            if(VirtualQuery((LPCVOID)Cursor, &Info, sizeof(Info)) != sizeof(Info) ||
               Info.State != MEM_COMMIT ||
               (Info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0)
            {
                break;
            }

            const ULONG RegionEnd = (ULONG)Info.BaseAddress + (ULONG)Info.RegionSize;
            if(RegionEnd <= Cursor)
                break;

            Cursor = RegionEnd < End ? RegionEnd : End;
        }
        Readable = Cursor > Address ? Cursor - Address : 0;
    }

    if(Readable == 0)
        return false;

    __try
    {
        memcpy(Dst, (const void*)Address, Readable);
        if(Readable < Size)
            memset((BYTE*)Dst + Readable, 0, Size - Readable);
        EmuNv2aCaptureMemory(Address, Dst, Size);
        return true;
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// Resolve a value the guest programmed into the NV2A (pushbuffer/texture pointer)
// to a directly-readable host address. It is usually already a host pointer into
// a contiguous block; titles that route through MmGetPhysicalAddress instead
// program a fake physical address, which reverse-maps back to its host block.
static ULONG EmuNv2aHostPointer(ULONG GuestAddress)
{
    ULONG BlockSize = 0;
    if(EmuContiguousBlockBase(GuestAddress, &BlockSize) != 0)
        return GuestAddress;

    ULONG Host = EmuContiguousHostFromPhysical(GuestAddress);
    if(Host != 0)
        return Host;

    return 0;
}

// Bulk-read a contiguous span from the physical-map shadow, walking one page at
// a time (byte-at-a-time via EmuReadPhysicalMap would be ~1e9 ops for a 256 KiB
// texture). Unbacked pages read as zero.
static bool EmuReadPhysicalMapBlock(ULONG Address, BYTE* Dst, ULONG Size)
{
    ULONG End = Address + Size - 1;
    if(Size == 0 || Dst == NULL || End < Address ||
       !EmuIsPhysicalMapAddress(Address) || !EmuIsPhysicalMapAddress(End))
    {
        return false;
    }

    BYTE* Host = EmuPhysicalHostSpan(Address, Size);
    if(Host != NULL)
    {
        memcpy(Dst, Host, Size);
        EmuNv2aCaptureMemory(Address, Dst, Size);
        return true;
    }

    ULONG Copied = 0;
    while(Copied < Size)
    {
        ULONG Cur = Address + Copied;
        ULONG PageOffset = Cur & (EmuPhysicalPageSize - 1);
        ULONG Chunk = EmuPhysicalPageSize - PageOffset;
        if(Chunk > Size - Copied)
            Chunk = Size - Copied;

        BYTE* Page = EmuGetPhysicalPage(Cur, false);
        if(Page != NULL)
            memcpy(Dst + Copied, Page + PageOffset, Chunk);
        else
            ZeroMemory(Dst + Copied, Chunk);

        Copied += Chunk;
    }

    EmuNv2aCaptureMemory(Address, Dst, Size);
    return true;
}

// Resolve a texture's context-DMA object handle to its physical base frame, so
// SET_TEXTURE_OFFSET (which is relative to that DMA object) becomes an absolute
// guest physical address. Returns 0 when the handle is unbound/unknown, which is
// the common Xbox case where the texture offset is already a physical address.
static ULONG EmuNv2aResolveDmaBase(ULONG Handle)
{
    if(Handle == 0)
    {
        return 0;
    }

    ULONG Instance = Handle;
    // Context-DMA methods are relocated from a RAMHT handle to their RAMIN
    // instance by EmuNv2aHandlePgraphMethod before render state sees them.
    // Callers outside that path can still supply the original handle, so
    // support both forms here.
    const bool ResolvedFromRamht =
        EmuNv2aRamhtLookup(Handle, &Instance, NULL);
    const auto DmaObject = g_EmuNv2aDeviceState.DecodeDmaObject(
        static_cast<std::uint32_t>(Instance));
    if(!DmaObject)
    {
        return 0;
    }

    if(!ResolvedFromRamht)
    {
        const ULONG ObjectClass =
            static_cast<ULONG>(DmaObject->ObjectClass());
        if(ObjectClass != 2 && ObjectClass != 3 && ObjectClass != 0x3D)
        {
            return 0;
        }
    }

    return static_cast<ULONG>(DmaObject->AdjustedAddress());
}

static ULONG EmuNv2aTextureDmaHandle(ULONG Format)
{
    // NV097_SET_TEXTURE_FORMAT_CONTEXT_DMA is a two-bit field, but hardware
    // treats every non-zero value as context DMA B.
    return static_cast<ULONG>(cxbx::nv2a::SelectPgraphTextureDmaHandle(
        g_EmuNv2aTextureState, static_cast<std::uint32_t>(Format)));
}

// NV097_GET_REPORT writes the timestamp and Z-pass count before publishing
// completion. The XDK polls the final word in GetVisibilityTestResult.
static void EmuNv2aWriteReport(const cxbx::nv2a::PgraphReport& request)
{
    const auto dma = g_EmuNv2aDeviceState.DecodeDmaObject(request.contextDma);
    const ULONG offset = request.offset;
    if(!dma || offset > dma->limit || dma->limit - offset < 15 ||
       dma->AdjustedAddress() > 0xFFFFFFFFu - offset - 15)
    {
        return;
    }
    const ULONG host = EmuNv2aPushHostSpan(dma->AdjustedAddress() + offset, 16);
    if(host && (host & 3u) == 0)
    {
        auto* report = reinterpret_cast<volatile ULONG*>(host);
        const ULONGLONG time = GetTickCount64() * 1000000ull;
        report[0] = static_cast<ULONG>(time);
        report[1] = static_cast<ULONG>(time >> 32u);
        report[2] = request.value;
        report[3] = 0;
    }
}

// Execute NV097_BACK_END_WRITE_SEMAPHORE_RELEASE: real hardware writes the
// release value into the bound semaphore DMA object's memory once the back end
// drains; D3D's fence spins on that dword, so a model that ignores the method
// stalls the title forever after its first pushbuffer (KOF2002's exact hang).
// The bound handle has usually already been RAMHT-resolved to an instance by
// the 0x180-0x200 rewrite in EmuNv2aHandlePgraphMethod, so try the handle path
// first and fall back to reading the DMA object straight from RAMIN.
static void EmuNv2aWriteBackendSemaphore(
    const cxbx::nv2a::PgraphSemaphoreRelease& Release)
{
    const ULONG ContextDmaSemaphore =
        static_cast<ULONG>(Release.contextDmaSemaphore);
    const ULONG SemaphoreOffset = static_cast<ULONG>(Release.offset);
    const ULONG Data = static_cast<ULONG>(Release.value);
    ULONG DmaInstance = ContextDmaSemaphore;
    ULONG ResolvedInstance = 0;
    ULONG ObjectClass = 0;
    ULONG Base = 0;
    ULONG Flags = 0, Limit = 0, Frame = 0;

    if(EmuNv2aRamhtLookup(ContextDmaSemaphore,
                          &ResolvedInstance, &ObjectClass))
    {
        DmaInstance = ResolvedInstance;
    }

    const auto DmaObject = g_EmuNv2aDeviceState.DecodeDmaObject(
        static_cast<std::uint32_t>(DmaInstance));
    if(DmaObject)
    {
        Flags = static_cast<ULONG>(DmaObject->rawFlags);
        Limit = static_cast<ULONG>(DmaObject->limit);
        Frame = static_cast<ULONG>(DmaObject->rawFrame);
        // NV_DMA_IN_MEMORY object: word0 = class | adjust<<20, word2 = page
        // frame | target bits. The XDK D3D semaphore object carries the
        // sub-page offset in adjust, so honor it (frame|class-bits is wrong).
        Base = static_cast<ULONG>(DmaObject->AdjustedAddress());
    }

    if(SemaphoreOffset > Limit ||
       Limit - SemaphoreOffset < sizeof(ULONG) - 1)
    {
        printf("Emu (0x%lX): NV2A semaphore release out of range (limit=0x%.08lX off=0x%.08lX val=0x%.08lX).\n",
               GetCurrentThreadId(), Limit, SemaphoreOffset, Data);
        fflush(stdout);
        return;
    }

    ULONG Host = EmuNv2aHostPointer(Base + SemaphoreOffset);

    if(Host == 0)
    {
        printf("Emu (0x%lX): NV2A semaphore release unresolved (dma=0x%.08lX obj={0x%.08lX,0x%.08lX,0x%.08lX} base=0x%.08lX off=0x%.08lX val=0x%.08lX).\n",
               GetCurrentThreadId(), ContextDmaSemaphore, Flags, Limit, Frame,
               Base, SemaphoreOffset, Data);
        fflush(stdout);
        return;
    }

    *(volatile ULONG*)(uintptr_t)Host = Data;

    static ULONG s_ReleaseCount = 0;
    if(s_ReleaseCount < 8 || (s_ReleaseCount % 1000) == 0)
    {
        printf("Emu (0x%lX): NV2A semaphore release #%lu: [0x%.08lX+0x%lX] <- 0x%.08lX.\n",
               GetCurrentThreadId(), s_ReleaseCount, Base, SemaphoreOffset, Data);
        fflush(stdout);
    }
    s_ReleaseCount++;
}

// Interleave the low bits of x and y (Morton / Z-order) to locate a texel inside
// an NV2A swizzled texture. Handles non-square by consuming each axis until it
// runs out of bits, then appending the remainder of the longer axis.
static ULONG EmuNv2aSwizzleTexelIndex(ULONG X, ULONG Y, ULONG LogW, ULONG LogH)
{
    ULONG Result = 0, Out = 0, Bx = 0, By = 0;

    while(Bx < LogW || By < LogH)
    {
        if(Bx < LogW)
        {
            Result |= ((X >> Bx) & 1u) << Out;
            Out++;
            Bx++;
        }
        if(By < LogH)
        {
            Result |= ((Y >> By) & 1u) << Out;
            Out++;
            By++;
        }
    }

    return Result;
}

static ULONG EmuNv2aLog2(ULONG Value)
{
    ULONG Log = 0;
    while((1ul << Log) < Value && Log < 31)
        Log++;
    return Log;
}

// Decode a KELVIN texture color format code to bytes-per-texel, an unpack kind
// (0=A8R8G8B8/X8R8G8B8, 1=R5G6B5, 2=A1R5G5B5, 3=A4R4G4B4, 4=Y8,
// 5=P8 palette index, 6=A8B8G8R8), and whether it
// is swizzled (Morton) or linear. Returns false for unsupported codes.
//
// Opt-in linear override (CXBX_NV2A_TEXTURE_LINEAR=1): on hardware, a guest
// CPU upload into a PFB-tiled VRAM window is swizzled by the memory
// controller, so an SZ-format binding holds Morton data. This emulator does
// not model PFB tiling, so a title whose uploads go straight from guest CPU
// stores into emulated VRAM keeps linear data while its bindings still claim
// SZ formats -- deswizzling scrambles the image into coherent 16x16 tiles at
// permuted positions. Titles in that state opt in per-profile.
static bool EmuNv2aTextureLinearOverride(void)
{
    static LONG s_Enabled = -1;
    if(s_Enabled < 0)
    {
        char Value[8] = { 0 };
        s_Enabled =
            GetEnvironmentVariableA("CXBX_NV2A_TEXTURE_LINEAR", Value, sizeof(Value)) != 0 ? 1 : 0;
    }
    return s_Enabled != 0;
}

static bool EmuNv2aTextureFormatCodeInfo(
    ULONG Color, ULONG* Bpp, ULONG* Kind, bool* Swizzled)
{
    switch(Color)
    {
        case 0x00:
            *Bpp = 1;
            *Kind = 4;
            *Swizzled = true;
            return true; // SZ_Y8
        case 0x13:
            *Bpp = 1;
            *Kind = 4;
            *Swizzled = false;
            return true; // LU_Y8
        case 0x02:
            *Bpp = 2;
            *Kind = 2;
            *Swizzled = true;
            return true; // SZ_A1R5G5B5
        case 0x03:
            *Bpp = 2;
            *Kind = 2;
            *Swizzled = true;
            return true; // SZ_X1R5G5B5
        case 0x10:
            *Bpp = 2;
            *Kind = 2;
            *Swizzled = false;
            return true; // LU_A1R5G5B5
        case 0x04:
            *Bpp = 2;
            *Kind = 3;
            *Swizzled = true;
            return true; // SZ_A4R4G4B4
        case 0x19:
            *Bpp = 2;
            *Kind = 3;
            *Swizzled = false;
            return true; // LU_A4R4G4B4
        case 0x05:
            *Bpp = 2;
            *Kind = 1;
            *Swizzled = true;
            return true; // SZ_R5G6B5
        case 0x11:
            *Bpp = 2;
            *Kind = 1;
            *Swizzled = false;
            return true; // LU_R5G6B5
        case 0x06:
            *Bpp = 4;
            *Kind = 0;
            *Swizzled = true;
            return true; // SZ_A8R8G8B8
        case 0x07:
            *Bpp = 4;
            *Kind = 0;
            *Swizzled = true;
            return true; // SZ_X8R8G8B8
        case 0x0B:
            *Bpp = 1;
            *Kind = 5;
            *Swizzled = true;
            return true; // SZ_I8_A8R8G8B8 (P8)
        case 0x12:
            *Bpp = 4;
            *Kind = 0;
            *Swizzled = false;
            return true; // LU_A8R8G8B8
        case 0x1A:
            *Bpp = 4;
            *Kind = 0;
            *Swizzled = false;
            return true; // LU_A8R8G8B8 (rect)
        case 0x1C:
            *Bpp = 4;
            *Kind = 0;
            *Swizzled = false;
            return true; // LU_X8R8G8B8
        case 0x1E:
            *Bpp = 4;
            *Kind = 0;
            *Swizzled = false;
            return true; // LU_A8B8G8R8 approx
        case 0x3F:
            *Bpp = 4;
            *Kind = 6;
            *Swizzled = false;
            return true; // LU_A8B8G8R8
        default: return false;
    }
}

// Apply the per-title linear override on top of the format-code layout so the
// sampler and the source dump stay in agreement about the data in memory.
static bool EmuNv2aTextureFormatInfo(
    ULONG Color, ULONG* Bpp, ULONG* Kind, bool* Swizzled)
{
    if(!EmuNv2aTextureFormatCodeInfo(Color, Bpp, Kind, Swizzled))
    {
        return false;
    }
    if(EmuNv2aTextureLinearOverride())
    {
        *Swizzled = false;
    }
    return true;
}

// Unpack one raw texel (per the format Kind) to 0xAARRGGBB.
static ULONG EmuNv2aUnpackTexel(ULONG Raw, ULONG Kind)
{
    ULONG R = 0, G = 0, B = 0, A = 0xFF;
    switch(Kind)
    {
        case 0:
            B = Raw & 0xFF;
            G = (Raw >> 8) & 0xFF;
            R = (Raw >> 16) & 0xFF;
            A = (Raw >> 24) & 0xFF;
            break;
        case 1:
            R = ((Raw >> 11) & 0x1F) << 3;
            G = ((Raw >> 5) & 0x3F) << 2;
            B = (Raw & 0x1F) << 3;
            break;
        case 2:
            R = ((Raw >> 10) & 0x1F) << 3;
            G = ((Raw >> 5) & 0x1F) << 3;
            B = (Raw & 0x1F) << 3;
            A = (Raw & 0x8000) ? 0xFF : 0xFF;
            break;
        case 3:
            A = ((Raw >> 12) & 0xF) << 4;
            R = ((Raw >> 8) & 0xF) << 4;
            G = ((Raw >> 4) & 0xF) << 4;
            B = (Raw & 0xF) << 4;
            break;
        case 4: R = G = B = Raw & 0xFF; break;
        case 6: return cxbx::nv2a::AbgrToArgb(Raw);
    }
    return (A << 24) | (R << 16) | (G << 8) | B;
}

// A bound texture prepared for sampling. Decoded texels remain cached until the
// texture memory descriptor changes or the guest finishes the frame.
struct EmuNv2aSampler
{
    ULONG* Pixels;
    BYTE* Source;
    ULONG Size, Width, Height, SourcePitch, Bpp, Kind, LogW, LogH;
    ULONG DxtFormat, BlockBytes;
    ULONG Palette[256];
    ULONG Address;
    ULONG Control0;
    bool Swizzled;
    bool Bilinear; // mag filter == LINEAR
    bool OwnsSource;
    bool UsesLinearStorage;
};

static EmuNv2aSampler g_EmuNv2aSamplerCache[EmuNv2aTextureStageCount] = {};
static bool g_EmuNv2aSamplerCacheValid[EmuNv2aTextureStageCount] = {};
// Keep storage, never contents, across linear texture rebinds. Each stage
// owns its snapshot until invalidation, including during parallel sampling.
static std::vector<ULONG> g_EmuNv2aLinearPixels[EmuNv2aTextureStageCount];

static void EmuNv2aInvalidateSampler(ULONG Stage)
{
    if(Stage >= EmuNv2aTextureStageCount)
    {
        return;
    }

    if(g_EmuNv2aSamplerCache[Stage].Pixels != nullptr)
    {
        if(!g_EmuNv2aSamplerCache[Stage].UsesLinearStorage)
        {
            delete[] g_EmuNv2aSamplerCache[Stage].Pixels;
        }
        g_EmuNv2aSamplerCache[Stage].Pixels = nullptr;
    }
    if(g_EmuNv2aSamplerCache[Stage].OwnsSource &&
       g_EmuNv2aSamplerCache[Stage].Source != nullptr)
    {
        delete[] g_EmuNv2aSamplerCache[Stage].Source;
    }
    g_EmuNv2aSamplerCache[Stage].Source = nullptr;
    g_EmuNv2aSamplerCache[Stage].OwnsSource = false;
    g_EmuNv2aSamplerCacheValid[Stage] = false;
}

static void EmuNv2aInvalidateFrameSamplers()
{
    for(ULONG Stage = 0; Stage < EmuNv2aTextureStageCount; ++Stage)
    {
        const EmuNv2aSampler& Sampler = g_EmuNv2aSamplerCache[Stage];
        if(!g_EmuNv2aSamplerCacheValid[Stage] ||
           Sampler.Kind != 5 || Sampler.OwnsSource)
        {
            EmuNv2aInvalidateSampler(Stage);
        }
    }
}

// A palette changes in place between draws. Copy its current bytes with a
// bounded read instead of asking VirtualQuery for the extent of the entire
// contiguous RAM mapping. Keep the prefix/zero-fill path for partial reads.
static bool EmuNv2aReadTextureBytes(ULONG Address, void* Destination, ULONG Size)
{
    if(Address && EmuNv2aPushHostSpan(Address, Size) == Address)
    {
        memcpy(Destination, reinterpret_cast<const void*>(Address), Size);
        EmuNv2aCaptureMemory(Address, Destination, Size);
        return true;
    }
    SIZE_T Copied = 0;
    if(ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(Address),
                         Destination, Size, &Copied) &&
       Copied == Size)
    {
        EmuNv2aCaptureMemory(Address, Destination, Size);
        return true;
    }
    return EmuTryReadHost(Address, Destination, Size);
}

static bool EmuNv2aLoadSamplerPalette(ULONG Stage, EmuNv2aSampler* Sampler)
{
    const auto& Texture = g_EmuNv2aTextureState.stages[Stage];
    const ULONG PaletteState = static_cast<ULONG>(Texture.palette);
    const ULONG PaletteHandle =
        static_cast<ULONG>(cxbx::nv2a::SelectPgraphPaletteDmaHandle(
            g_EmuNv2aTextureState,
            static_cast<std::uint32_t>(PaletteState)));
    const ULONG PaletteBase = EmuNv2aResolveDmaBase(PaletteHandle);
    ULONG PaletteAddress = PaletteBase + (PaletteState & 0xFFFFFFC0u);
    const ULONG PaletteLengthIndex = (PaletteState >> 2) & 3u;
    const ULONG PaletteEntries = 256u >> PaletteLengthIndex;
    const ULONG PaletteBytes = PaletteEntries * sizeof(Sampler->Palette[0]);

    // HLE titles can submit a tracked host allocation as the DMA offset. The
    // low control bits obscure which adjacent 16-byte allocation boundary was
    // submitted, so probe both. Physical DMA offsets retain the NV2A's 64-byte
    // alignment mask above.
    if(PaletteBase == 0)
    {
        const ULONG AlignedDown = PaletteState & 0xFFFFFFF0u;
        const ULONG AlignedUp = PaletteState <= 0xFFFFFFF0u
                                    ? (PaletteState + 0x0Fu) & 0xFFFFFFF0u
                                    : AlignedDown;
        const ULONG HostCandidates[2] = {
            AlignedDown,
            AlignedUp
        };
        for(ULONG CandidateIndex = 0; CandidateIndex < 2; ++CandidateIndex)
        {
            const ULONG HostCandidate = HostCandidates[CandidateIndex];
            if(CandidateIndex != 0 && HostCandidate == HostCandidates[0])
            {
                continue;
            }
            ULONG BlockSize = 0;
            const ULONG BlockBase = EmuContiguousBlockBase(
                HostCandidate, &BlockSize);
            if(BlockBase != 0 && HostCandidate >= BlockBase &&
               HostCandidate - BlockBase <= BlockSize &&
               PaletteBytes <= BlockSize - (HostCandidate - BlockBase))
            {
                PaletteAddress = HostCandidate;
                break;
            }
        }
    }

    const ULONG PaletteHost = EmuNv2aHostPointer(PaletteAddress);
    ZeroMemory(Sampler->Palette, sizeof(Sampler->Palette));
    if(PaletteHost != 0 && EmuNv2aReadTextureBytes(PaletteHost, Sampler->Palette, PaletteBytes))
    {
        const ULONG CaptureAddress = EmuIsPhysicalMapAddress(PaletteAddress)
                                         ? PaletteAddress
                                         : EmuPhysicalMapBase +
                                               (PaletteAddress & EmuPhysicalRamMirrorMask);
        EmuNv2aCaptureMemory(CaptureAddress, Sampler->Palette, PaletteBytes);
        return true;
    }

    ULONG PalettePhysical = PaletteAddress;
    if(!EmuIsPhysicalMapAddress(PalettePhysical))
    {
        PalettePhysical = EmuPhysicalMapBase +
                          (PalettePhysical & EmuPhysicalRamMirrorMask);
    }
    return EmuReadPhysicalMapBlock(PalettePhysical,
                                   reinterpret_cast<BYTE*>(Sampler->Palette),
                                   PaletteBytes);
}

static bool EmuNv2aSetupSampler(
    ULONG Stage, EmuNv2aSampler* S, bool AllowDisabled = false)
{
    ZeroMemory(S, sizeof(*S));
    if(Stage >= EmuNv2aTextureStageCount)
    {
        return false;
    }

    const auto& Texture = g_EmuNv2aTextureState.stages[Stage];
    if(!AllowDisabled && (Texture.control0 & 0x40000000u) == 0)
    {
        return false;
    }

    ULONG Format = static_cast<ULONG>(Texture.format);
    ULONG Color = (Format >> 8) & 0xFF;
    ULONG SizeU = (Format >> 20) & 0xF;
    ULONG SizeV = (Format >> 24) & 0xF;
    ULONG ImageRect = static_cast<ULONG>(Texture.imageRect);
    // DXT has normalized coordinates like swizzled textures, but its
    // storage is a linear array of 4x4 blocks.
    if(Color == 0x0C || Color == 0x0E || Color == 0x0F)
    {
        S->DxtFormat = Color == 0x0C ? 0x31545844u : (Color == 0x0E ? 0x33545844u : 0x35545844u);
        S->BlockBytes = Color == 0x0C ? 8 : 16;
        S->Swizzled = true;
    }
    else if(!EmuNv2aTextureFormatInfo(Color, &S->Bpp, &S->Kind, &S->Swizzled))
    {
        return false;
    }

    if(S->Kind == 5)
    {
        if(!EmuNv2aLoadSamplerPalette(Stage, S))
        {
            return false;
        }
    }

    if(S->Swizzled || ImageRect == 0)
    {
        S->Width = 1ul << SizeU;
        S->Height = 1ul << SizeV;
    }
    else
    {
        S->Width = (ImageRect >> 16) & 0xFFFF;
        S->Height = ImageRect & 0xFFFF;
    }
    if(S->Width == 0 || S->Height == 0 || S->Width > 4096 || S->Height > 4096)
    {
        return false;
    }

    S->LogW = EmuNv2aLog2(S->Width);
    S->LogH = EmuNv2aLog2(S->Height);
    S->Bilinear = (((Texture.filter >> 24) & 0xF) == 2); // MAG == LINEAR
    S->Address = static_cast<ULONG>(Texture.address);

    ULONG Base = EmuNv2aResolveDmaBase(EmuNv2aTextureDmaHandle(Format));
    ULONG Address = Base + static_cast<ULONG>(Texture.offset);
    S->SourcePitch = S->Swizzled
                         ? S->Width * S->Bpp
                         : ((Texture.control1 >> 16) & 0xFFFF);
    if(S->SourcePitch < S->Width * S->Bpp)
    {
        S->SourcePitch = S->Width * S->Bpp;
    }
    S->Size = S->Swizzled
                  ? S->Width * S->Height * S->Bpp
                  : S->SourcePitch * S->Height;
    if(S->DxtFormat)
    {
        S->Size = cxbx::d3d::CompressedTextureLevelSize(S->Width, S->Height, S->BlockBytes);
    }
    ULONG Host = EmuNv2aHostPointer(Address);
    // A validated, tightly packed 32-bit image already has the sampler's
    // layout. Copy it once instead of allocating a second temporary image.
    constexpr ULONG MaxLinearBytes = 2 * 1024 * 1024;
    if(!S->Swizzled && S->Kind == 0 && S->SourcePitch == S->Width * sizeof(ULONG) &&
       S->Size <= MaxLinearBytes && Host && EmuNv2aPushHostSpan(Address, S->Size) == Host)
    {
        auto& Pixels = g_EmuNv2aLinearPixels[Stage];
        const ULONG Count = S->Width * S->Height;
        if(Pixels.size() < Count)
        {
            Pixels.resize(Count);
        }
        S->UsesLinearStorage = true;
        S->Pixels = Pixels.data();
        memcpy(S->Pixels, reinterpret_cast<const void*>(Host), S->Size);
        const ULONG CaptureAddress = EmuIsPhysicalMapAddress(Address)
                                         ? Address
                                         : EmuPhysicalMapBase + (Address & EmuPhysicalRamMirrorMask);
        EmuNv2aCaptureMemory(CaptureAddress, reinterpret_cast<BYTE*>(S->Pixels), S->Size);
        return true;
    }
    BYTE* Source = nullptr;
    bool OwnsSource = true;
    bool Loaded = false;
    bool LoadedFromHost = false;
    if((S->Kind == 5 || S->DxtFormat) && Host != 0 &&
       EmuNv2aPushHostSpan(Address, S->Size) == Host)
    {
        Source = reinterpret_cast<BYTE*>(Host);
        Loaded = true;
        OwnsSource = false;
        LoadedFromHost = true;
    }
    else if(S->Kind == 5 && Host != 0)
    {
        BYTE Probe = 0;
        Loaded = EmuNv2aReadTextureBytes(Host, &Probe, sizeof(Probe)) &&
                 EmuNv2aReadTextureBytes(Host + S->Size - 1, &Probe, sizeof(Probe));
        if(Loaded)
        {
            Source = reinterpret_cast<BYTE*>(static_cast<uintptr_t>(Host));
            OwnsSource = false;
            LoadedFromHost = true;
        }
    }

    if(Source == nullptr)
    {
        Source = new BYTE[S->Size];
        if(Host && EmuNv2aPushHostSpan(Address, S->Size) == Host)
        {
            memcpy(Source, reinterpret_cast<const void*>(Host), S->Size);
            Loaded = true;
        }
        else
        {
            Loaded = Host != 0 && EmuTryReadHost(Host, Source, S->Size);
        }
        LoadedFromHost = Loaded;
        if(!Loaded)
        {
            ULONG Phys = Address;
            if(!EmuIsPhysicalMapAddress(Phys))
            {
                Phys = EmuPhysicalMapBase + (Phys & EmuPhysicalRamMirrorMask);
            }
            Loaded = EmuReadPhysicalMapBlock(Phys, Source, S->Size);
        }
    }
    if(!Loaded)
    {
        delete[] Source;
        return false;
    }
    if(LoadedFromHost)
    {
        const ULONG CaptureAddress = EmuIsPhysicalMapAddress(Address)
                                         ? Address
                                         : EmuPhysicalMapBase +
                                               (Address & EmuPhysicalRamMirrorMask);
        EmuNv2aCaptureMemory(CaptureAddress, Source, S->Size);
    }

    if(S->DxtFormat)
    {
        S->Source = Source;
        S->OwnsSource = OwnsSource;
        return true;
    }

    // Swizzled dimensions are powers of two. Interleaving their last
    // coordinates yields disjoint masks, including for rectangular atlases.
    // Advance only one axis at a time, as in XGSwizzleRect.
    const ULONG XMask = EmuNv2aSwizzleTexelIndex(S->Width - 1, 0, S->LogW, S->LogH);
    const ULONG YMask = EmuNv2aSwizzleTexelIndex(0, S->Height - 1, S->LogW, S->LogH);
    if(S->Kind == 5)
    {
        // P8 reads live indices, so only the address calculation is cached.
        // A pair of disjoint axis tables replaces a full atlas of offsets.
        S->Pixels = new ULONG[S->Width + S->Height];
        ULONG U = 0;
        for(ULONG X = 0; X < S->Width; ++X)
        {
            S->Pixels[X] = S->Swizzled ? U : X;
            U = (U - XMask) & XMask;
        }
        ULONG V = 0;
        for(ULONG Y = 0; Y < S->Height; ++Y)
        {
            S->Pixels[S->Width + Y] = S->Swizzled ? V : Y * S->SourcePitch;
            V = (V - YMask) & YMask;
        }
        S->Source = Source;
        S->OwnsSource = OwnsSource;
        return true;
    }

    S->Pixels = new ULONG[S->Width * S->Height];
    if(!S->Swizzled && S->Kind == 0 && S->SourcePitch == S->Width * sizeof(ULONG))
    {
        memcpy(S->Pixels, Source, S->Size);
        delete[] Source;
        return true;
    }
    ULONG V = 0;
    for(ULONG Y = 0; Y < S->Height; ++Y)
    {
        ULONG U = 0;
        for(ULONG X = 0; X < S->Width; ++X)
        {
            const ULONG ByteOffset = S->Swizzled
                                         ? (U | V) * S->Bpp
                                         : Y * S->SourcePitch + X * S->Bpp;
            U = (U - XMask) & XMask;
            ULONG Raw = 0;
            for(ULONG Byte = 0; Byte < S->Bpp; ++Byte)
            {
                Raw |= static_cast<ULONG>(Source[ByteOffset + Byte]) << (Byte * 8);
            }
            S->Pixels[Y * S->Width + X] = EmuNv2aUnpackTexel(Raw, S->Kind);
        }
        V = (V - YMask) & YMask;
    }
    delete[] Source;
    return true;
}

// Fetch one texel at integer coordinates (clamped to the edge, swizzle-aware).
static ULONG EmuNv2aFetchTexel(const EmuNv2aSampler* S, int X, int Y)
{
    if(X < 0)
    {
        X = 0;
    }
    if(X >= static_cast<int>(S->Width))
    {
        X = static_cast<int>(S->Width) - 1;
    }
    if(Y < 0)
    {
        Y = 0;
    }
    if(Y >= static_cast<int>(S->Height))
    {
        Y = static_cast<int>(S->Height) - 1;
    }

    if(S->Kind == 5)
    {
        const ULONG Offset = S->Pixels[X] + S->Pixels[S->Width + Y];
        return S->Palette[S->Source[Offset]];
    }
    if(S->DxtFormat)
    {
        // Only decode blocks that reach the screen. Comparing the block
        // contents keeps the worker-local cache valid across rebindings
        // and guest writes, even when the allocator reuses an address.
        struct DecodedBlock
        {
            ULONG Format;
            BYTE Bytes[16];
            std::uint32_t Pixels[16];
        };
        static thread_local DecodedBlock Cache[64] = {};
        const ULONG BlockIndex = (Y / 4) * ((S->Width + 3) / 4) + X / 4;
        const BYTE* Block = S->Source + BlockIndex * S->BlockBytes;
        auto& Entry = Cache[(BlockIndex ^ (BlockIndex >> 6)) & 63];
        if(Entry.Format != S->DxtFormat || memcmp(Entry.Bytes, Block, S->BlockBytes) != 0)
        {
            Entry.Format = S->DxtFormat;
            memcpy(Entry.Bytes, Block, S->BlockBytes);
            cxbx::d3d::DecodeDxtBlock(Block, Entry.Format, Entry.Pixels);
        }
        return Entry.Pixels[(Y & 3) * 4 + (X & 3)];
    }
    return S->Pixels[static_cast<ULONG>(Y) * S->Width + static_cast<ULONG>(X)];
}

static const EmuNv2aSampler* EmuNv2aGetSampler(
    ULONG Stage, bool AllowDisabled = false)
{
    if(Stage >= EmuNv2aTextureStageCount)
    {
        return nullptr;
    }

    if(!g_EmuNv2aSamplerCacheValid[Stage])
    {
        EmuNv2aInvalidateSampler(Stage);
        if(!EmuNv2aSetupSampler(
               Stage, &g_EmuNv2aSamplerCache[Stage], AllowDisabled))
        {
            return nullptr;
        }
        g_EmuNv2aSamplerCacheValid[Stage] = true;
    }
    else if(g_EmuNv2aSamplerCache[Stage].Kind == 5 &&
            !EmuNv2aLoadSamplerPalette(Stage, &g_EmuNv2aSamplerCache[Stage]))
    {
        EmuNv2aInvalidateSampler(Stage);
        return nullptr;
    }
    const auto& Texture = g_EmuNv2aTextureState.stages[Stage];
    g_EmuNv2aSamplerCache[Stage].Address =
        static_cast<ULONG>(Texture.address);
    g_EmuNv2aSamplerCache[Stage].Control0 = Texture.control0;
    g_EmuNv2aSamplerCache[Stage].Bilinear =
        ((Texture.filter >> 24) & 0xFu) == 2u;
    if(g_EmuNv2aSamplerCache[Stage].Kind == 5 &&
       g_EmuNv2aSamplerCache[Stage].Source != nullptr)
    {
        const ULONG Format = static_cast<ULONG>(Texture.format);
        const ULONG Base = EmuNv2aResolveDmaBase(
            EmuNv2aTextureDmaHandle(Format));
        const ULONG Address = Base + static_cast<ULONG>(Texture.offset);
        const ULONG CaptureAddress = EmuIsPhysicalMapAddress(Address)
                                         ? Address
                                         : EmuPhysicalMapBase +
                                               (Address & EmuPhysicalRamMirrorMask);
        EmuNv2aCaptureMemory(CaptureAddress,
                             g_EmuNv2aSamplerCache[Stage].Source,
                             g_EmuNv2aSamplerCache[Stage].Size);
    }
    return &g_EmuNv2aSamplerCache[Stage];
}

static float EmuNv2aAddressCoordinate(float Coordinate, ULONG Mode)
{
    if(Mode == 1u)
    {
        int Whole = static_cast<int>(Coordinate);
        if(Coordinate < static_cast<float>(Whole))
        {
            --Whole;
        }
        return Coordinate - static_cast<float>(Whole);
    }

    if(Mode == 2u)
    {
        int Whole = static_cast<int>(Coordinate);
        if(Coordinate < static_cast<float>(Whole))
        {
            --Whole;
        }
        float Fraction = Coordinate - static_cast<float>(Whole);
        return (Whole & 1) != 0 ? 1.0f - Fraction : Fraction;
    }
    return Coordinate;
}

static ULONG EmuNv2aSampleNearest(const EmuNv2aSampler* S, float U, float V)
{
    const float TexU = EmuNv2aAddressCoordinate(U, S->Address & 7u);
    const float TexV = EmuNv2aAddressCoordinate(V, (S->Address >> 8) & 7u);
    return EmuNv2aFetchTexel(
        S, static_cast<int>(TexU * static_cast<float>(S->Width)),
        static_cast<int>(TexV * static_cast<float>(S->Height)));
}

static bool EmuNv2aSse2Available();

__attribute__((target("sse2"))) static __m128 EmuNv2aUnpackChannels(ULONG Color)
{
    const __m128i Bytes = _mm_cvtsi32_si128(Color);
    const __m128i Words = _mm_unpacklo_epi8(Bytes, _mm_setzero_si128());
    return _mm_cvtepi32_ps(_mm_unpacklo_epi16(Words, _mm_setzero_si128()));
}

__attribute__((target("sse2"))) static ULONG EmuNv2aFilterChannels(
    ULONG C00, ULONG C10, ULONG C01, ULONG C11, float Wx, float Wy)
{
    const __m128 A = EmuNv2aUnpackChannels(C00);
    const __m128 B = EmuNv2aUnpackChannels(C10);
    const __m128 C = EmuNv2aUnpackChannels(C01);
    const __m128 D = EmuNv2aUnpackChannels(C11);
    const __m128 X = _mm_set1_ps(Wx);
    const __m128 Top = _mm_add_ps(A, _mm_mul_ps(_mm_sub_ps(B, A), X));
    const __m128 Bottom = _mm_add_ps(C, _mm_mul_ps(_mm_sub_ps(D, C), X));
    const __m128 Result = _mm_add_ps(Top, _mm_mul_ps(_mm_sub_ps(Bottom, Top), _mm_set1_ps(Wy)));
    const __m128i Rounded = _mm_cvttps_epi32(_mm_add_ps(Result, _mm_set1_ps(0.5f)));
    const __m128i Words = _mm_packs_epi32(Rounded, Rounded);
    return _mm_cvtsi128_si32(_mm_packus_epi16(Words, Words));
}

// Sample at normalized (u,v): nearest, or bilinear (4-texel blend) when the mag
// filter is LINEAR.
static ULONG EmuNv2aSampleTexel(const EmuNv2aSampler* S, float u, float v)
{
    if(!S->Bilinear)
    {
        return EmuNv2aSampleNearest(S, u, v);
    }

    // Sample the 2x2 texel neighborhood around the point (texel centers at +0.5).
    u = EmuNv2aAddressCoordinate(u, S->Address & 0x7u);
    v = EmuNv2aAddressCoordinate(v, (S->Address >> 8) & 0x7u);
    float fx = u * (float)S->Width - 0.5f;
    float fy = v * (float)S->Height - 0.5f;
    int x0 = (int)fx;
    if((float)x0 > fx) x0--; // floor without libm
    int y0 = (int)fy;
    if((float)y0 > fy) y0--;
    float wx = fx - (float)x0, wy = fy - (float)y0;

    ULONG c00 = EmuNv2aFetchTexel(S, x0, y0);
    ULONG c10 = EmuNv2aFetchTexel(S, x0 + 1, y0);
    ULONG c01 = EmuNv2aFetchTexel(S, x0, y0 + 1);
    ULONG c11 = EmuNv2aFetchTexel(S, x0 + 1, y0 + 1);

    if(EmuNv2aSse2Available())
    {
        return EmuNv2aFilterChannels(c00, c10, c01, c11, wx, wy);
    }
    ULONG Out = 0;
    for(int sh = 0; sh < 32; sh += 8)
    {
        float a = (float)((c00 >> sh) & 0xFF), b = (float)((c10 >> sh) & 0xFF);
        float c = (float)((c01 >> sh) & 0xFF), d = (float)((c11 >> sh) & 0xFF);
        float top = a + (b - a) * wx;
        float bot = c + (d - c) * wx;
        float val = top + (bot - top) * wy;
        Out |= ((ULONG)(val + 0.5f) & 0xFF) << sh;
    }
    return Out;
}

// Decode a bound KELVIN texture from guest memory and write it to a BMP. This is
// Texture dump budget (CXBX_NV2A_TEXTURE_LOG=<n>): stage-0 source dumps cap
// at the first <n> draw-begins (default 16). A title whose interesting
// textures bind later needs the budget raised.
static ULONG EmuNv2aTextureDumpBudget()
{
    static LONG s_Budget = -1;
    if(s_Budget < 0)
    {
        char Value[16] = { 0 };
        s_Budget = GetEnvironmentVariableA("CXBX_NV2A_TEXTURE_LOG", Value, sizeof(Value)) != 0
                       ? (LONG)strtoul(Value, NULL, 0)
                       : 0;
    }
    return s_Budget > 0 ? (ULONG)s_Budget : 16;
}

// the payload of path 1: it reproduces the source image the title uploaded,
// independent of any rasterization.
//
// Dedup by (offset, format): a title re-binds the same texture on most draws,
// which would spend the whole dump budget on repeats of one image before a
// later screen's textures ever get a turn. A re-upload to the SAME address is
// not re-dumped -- raise the budget and note that when hunting content that
// streams into a reused surface.
static void EmuNv2aDumpSourceTexture(ULONG Stage)
{
    if(Stage >= EmuNv2aTextureStageCount ||
       g_EmuNv2aTextureDumpIndex >= EmuNv2aTextureDumpBudget())
        return;

    const auto& Texture = g_EmuNv2aTextureState.stages[Stage];
    ULONG Format = static_cast<ULONG>(Texture.format);
    static ULONG s_DumpedOffsets[128] = {};
    static ULONG s_DumpedFormats[128] = {};
    static ULONG s_DumpedCount = 0;
    bool AlreadyDumped = false;
    for(ULONG i = 0; i < s_DumpedCount; ++i)
    {
        if(s_DumpedOffsets[i] == Texture.offset && s_DumpedFormats[i] == Format)
        {
            AlreadyDumped = true;
            break;
        }
    }
    if(AlreadyDumped)
    {
        return;
    }
    if(s_DumpedCount < 128)
    {
        s_DumpedOffsets[s_DumpedCount] = Texture.offset;
        s_DumpedFormats[s_DumpedCount] = Format;
        s_DumpedCount++;
    }
    ULONG Color = (Format >> 8) & 0xFF;
    ULONG SizeU = (Format >> 20) & 0xF;
    ULONG SizeV = (Format >> 24) & 0xF;
    ULONG ImageRect = static_cast<ULONG>(Texture.imageRect);

    // Byte width and how each texel maps to RGB (see EmuNv2aTextureFormatInfo).
    ULONG Bpp = 0, Kind = 0;
    bool Swizzled = false;
    if(!EmuNv2aTextureFormatInfo(Color, &Bpp, &Kind, &Swizzled))
    {
        printf("Emu (0x%lX): KELVIN texture[%lu] unsupported color format 0x%.02lX (offset=0x%.08lX); skipping dump.\n",
               GetCurrentThreadId(), Stage, Color,
               static_cast<ULONG>(Texture.offset));
        fflush(stdout);
        return;
    }

    // Dimensions: swizzled textures carry log2 sizes in the format word; linear
    // (rect) textures carry pixel dimensions in SET_TEXTURE_IMAGE_RECT.
    ULONG Width = 0, Height = 0;
    if(Swizzled || ImageRect == 0)
    {
        Width = 1ul << SizeU;
        Height = 1ul << SizeV;
    }
    else
    {
        Width = (ImageRect >> 16) & 0xFFFF;
        Height = ImageRect & 0xFFFF;
    }

    if(Width == 0 || Height == 0 || Width > 4096 || Height > 4096)
    {
        printf("Emu (0x%lX): KELVIN texture[%lu] implausible size %lux%lu; skipping dump.\n",
               GetCurrentThreadId(), Stage, Width, Height);
        fflush(stdout);
        return;
    }

    ULONG TextureDmaHandle = EmuNv2aTextureDmaHandle(Format);
    ULONG Base = EmuNv2aResolveDmaBase(TextureDmaHandle);
    ULONG TextureAddress = Base + static_cast<ULONG>(Texture.offset);
    ULONG SourceSize = Width * Height * Bpp;
    BYTE* Source = new BYTE[SourceSize];
    const char* SourceKind = NULL;

    // Palettized (P8) sources index a 256-entry A8R8G8B8 palette; decode
    // through the same loader the sampler uses so the dump shows the colors
    // the rasterizer will actually sample (a palette-less decode renders
    // every texel of a CI8 texture as opaque black).
    ULONG Palette[256] = {};
    bool PaletteLoaded = false;
    if(Kind == 5)
    {
        EmuNv2aSampler PaletteProbe = {};
        PaletteLoaded = EmuNv2aLoadSamplerPalette(Stage, &PaletteProbe);
        memcpy(Palette, PaletteProbe.Palette, sizeof(Palette));
        printf("Emu (0x%lX): KELVIN texture[%lu] palette %s: "
               "[0]=0x%.08lX [1]=0x%.08lX [2]=0x%.08lX [3]=0x%.08lX "
               "[255]=0x%.08lX.\n",
               GetCurrentThreadId(), Stage,
               PaletteLoaded ? "loaded" : "UNREADABLE",
               Palette[0], Palette[1], Palette[2], Palette[3], Palette[255]);
        fflush(stdout);
    }

    // The texture is normally a raw host pointer into a contiguous block (or a
    // fake-physical that reverse-maps to one); read it straight from host memory.
    // Fall back to the physical-map shadow for the probe path.
    ULONG HostAddress = EmuNv2aHostPointer(TextureAddress);
    if(HostAddress != 0 && EmuTryReadHost(HostAddress, Source, SourceSize))
    {
        SourceKind = "host";
    }
    else
    {
        ULONG PhysicalAddress = TextureAddress;
        if(!EmuIsPhysicalMapAddress(PhysicalAddress))
            PhysicalAddress = EmuPhysicalMapBase + (PhysicalAddress & EmuPhysicalRamMirrorMask);

        if(EmuReadPhysicalMapBlock(PhysicalAddress, Source, SourceSize))
            SourceKind = "shadow";
    }

    if(SourceKind == NULL)
    {
        printf("Emu (0x%lX): KELVIN texture[%lu] source 0x%.08lX unreadable (host=0x%.08lX); skipping dump.\n",
               GetCurrentThreadId(), Stage, TextureAddress, HostAddress);
        fflush(stdout);
        delete[] Source;
        return;
    }

    ULONG LogW = EmuNv2aLog2(Width);
    ULONG LogH = EmuNv2aLog2(Height);
    ULONG* Pixels = new ULONG[Width * Height]; // BGRA, top-down (BMP view)
    ULONG* True = new ULONG[Width * Height];   // format-true ARGB (sidecar)

    // The BMP forces alpha opaque so image viewers show the colors; the
    // sidecar keeps the format's real alpha so "is the texture actually
    // transparent" is answerable from the dump (the forced BMP alpha
    // previously masqueraded as evidence). The sampler's own unpack keeps
    // its documented opaque-alpha simplification -- this is ground truth
    // for the dump only.
    ULONG DistinctSample = 0;
    ULONG FirstColor = 0;
    ULONG FirstRaw = 0;
    ULONG AlphaZero = 0, AlphaFull = 0, AlphaMid = 0;
    for(ULONG Y = 0; Y < Height; Y++)
    {
        for(ULONG X = 0; X < Width; X++)
        {
            ULONG TexelIndex = Swizzled ? EmuNv2aSwizzleTexelIndex(X, Y, LogW, LogH)
                                        : (Y * Width + X);
            ULONG ByteOffset = TexelIndex * Bpp;
            ULONG Raw = 0;
            for(ULONG b = 0; b < Bpp && ByteOffset + b < SourceSize; b++)
                Raw |= (ULONG)Source[ByteOffset + b] << (b * 8);

            ULONG Argb = Kind == 5
                             ? Palette[Raw & 0xFF]
                             : EmuNv2aUnpackTexel(Raw, Kind);

            // Format-true alpha: A8R8G8B8 kinds carry it in Argb already;
            // A4R4G4B4 too; A1R5G5B5 (colors 0x02/0x10) encodes it in bit 15,
            // which the sampler's opaque simplification drops.
            ULONG TrueAlpha = (Argb >> 24) & 0xFF;
            if(Kind == 2 && (Color == 0x02 || Color == 0x10))
            {
                TrueAlpha = (Raw & 0x8000) != 0 ? 0xFF : 0x00;
            }
            ULONG TrueArgb = (TrueAlpha << 24) | (Argb & 0x00FFFFFF);
            True[Y * Width + X] = TrueArgb;
            if(TrueAlpha == 0)
            {
                AlphaZero++;
            }
            else if(TrueAlpha == 0xFF)
            {
                AlphaFull++;
            }
            else
            {
                AlphaMid++;
            }

            ULONG Bgra = (Argb & 0x00FFFFFF) | 0xFF000000;
            Pixels[Y * Width + X] = Bgra;

            if(X == 0 && Y == 0)
            {
                FirstColor = Bgra;
                FirstRaw = Raw;
            }
            else if(Bgra != FirstColor && DistinctSample < 2)
                DistinctSample = 2;
        }
    }

    char dir[MAX_PATH] = { 0 };
    GetTempPathA(sizeof(dir), dir);
    char path[MAX_PATH];
    sprintf(path, "%scxbx_tex%lu.bmp", dir, g_EmuNv2aTextureDumpIndex);

    FILE* f = fopen(path, "wb");
    if(f != NULL)
    {
        ULONG DataSize = Width * Height * 4;
        unsigned char fh[14] = { 0 }, ih[40] = { 0 };
        ULONG fileSize = 54 + DataSize;
        fh[0] = 'B';
        fh[1] = 'M';
        fh[2] = (unsigned char)fileSize;
        fh[3] = (unsigned char)(fileSize >> 8);
        fh[4] = (unsigned char)(fileSize >> 16);
        fh[5] = (unsigned char)(fileSize >> 24);
        fh[10] = 54;
        ih[0] = 40;
        ih[4] = (unsigned char)Width;
        ih[5] = (unsigned char)(Width >> 8);
        LONG nh = -(LONG)Height; // negative height => top-down
        ih[8] = (unsigned char)nh;
        ih[9] = (unsigned char)(nh >> 8);
        ih[10] = (unsigned char)(nh >> 16);
        ih[11] = (unsigned char)(nh >> 24);
        ih[12] = 1;
        ih[14] = 32;
        fwrite(fh, 1, 14, f);
        fwrite(ih, 1, 40, f);
        fwrite(Pixels, 1, DataSize, f);
        fclose(f);

        // Ground-truth sidecars, decodable by tools/nv2a/texdump.py:
        // .argb = format-true ARGB dwords (alpha NOT forced) behind a
        // 24-byte header, .raw = the source bytes exactly as read from
        // guest memory (pre-deswizzle, pre-unpack).
        char sidecar[MAX_PATH];
        sprintf(sidecar, "%scxbx_tex%lu.argb", dir, g_EmuNv2aTextureDumpIndex);
        FILE* sf = fopen(sidecar, "wb");
        if(sf != NULL)
        {
            ULONG header[6] = { 0x58455458 /* 'XTEX' */, Width, Height,
                                Color, Kind, Swizzled ? 1ul : 0ul };
            fwrite(header, 1, sizeof(header), sf);
            fwrite(True, 1, Width * Height * 4, sf);
            fclose(sf);
        }
        sprintf(sidecar, "%scxbx_tex%lu.raw", dir, g_EmuNv2aTextureDumpIndex);
        sf = fopen(sidecar, "wb");
        if(sf != NULL)
        {
            fwrite(Source, 1, SourceSize, sf);
            fclose(sf);
        }

        printf("Emu (0x%lX): KELVIN texture[%lu] dumped %lux%lu color=0x%.02lX %s src=%s format=0x%.08lX control1=0x%.08lX imageRect=0x%.08lX dma=0x%.08lX base=0x%.08lX offset=0x%.08lX address=0x%.08lX palette=0x%.08lX first=0x%.08lX firstraw=0x%.08lX alpha0=%lu alphaFF=%lu alphaMid=%lu distinct>=2:%s -> %s\n",
               GetCurrentThreadId(), Stage, Width, Height, Color,
               Swizzled ? "swizzled" : "linear", SourceKind, Format,
               static_cast<ULONG>(Texture.control1),
               static_cast<ULONG>(Texture.imageRect),
               TextureDmaHandle, Base, static_cast<ULONG>(Texture.offset),
               TextureAddress, static_cast<ULONG>(Texture.palette), FirstColor,
               FirstRaw, AlphaZero, AlphaFull, AlphaMid,
               DistinctSample >= 2 ? "yes" : "no", path);
        fflush(stdout);
        g_EmuNv2aTextureDumpIndex++;
    }

    delete[] True;
    delete[] Pixels;
    delete[] Source;
}

// Optional live window for the raw-NV2A scanout. A raw-NV2A / pbkit title never
// creates a host D3D8 window (that only exists on the HLE-D3D8 path), so its
// software-rasterized frames were visible only as BMP dumps. When
// CXBX_NV2A_WINDOW=1 this opens a window and blits the displayed framebuffer to
// it on each present -- the same on-screen path the D3D8 titles get. Off by
// default, so the conformance suite (which never sets it) is untouched.
static HWND g_hEmuNv2aWindow = NULL;
static HWND g_hEmuNv2aOverlayWindow = NULL;
static volatile LONG g_EmuNv2aWindowChecked = 0;
static bool g_bEmuNv2aWindow = false;

static bool EmuNv2aWindowEnabled()
{
    if(InterlockedCompareExchange(&g_EmuNv2aWindowChecked, 1, 0) == 0)
    {
        char Buffer[8] = { 0 };
        DWORD Length = GetEnvironmentVariableA("CXBX_NV2A_WINDOW", Buffer, sizeof(Buffer));
        g_bEmuNv2aWindow = (Length > 0 && Buffer[0] == '1');
    }
    return g_bEmuNv2aWindow;
}

static LRESULT CALLBACK EmuNv2aWndProc(HWND Hwnd, UINT Msg, WPARAM W, LPARAM L)
{
    if(Msg == WM_DESTROY)
    {
        g_hEmuNv2aWindow = NULL;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(Hwnd, Msg, W, L);
}

static DWORD WINAPI EmuNv2aWindowThread(LPVOID Param)
{
    ULONG Packed = (ULONG)(uintptr_t)Param;
    int W = (int)(Packed >> 16), H = (int)(Packed & 0xFFFF);

    WNDCLASSA Wc = {};
    Wc.lpfnWndProc = EmuNv2aWndProc;
    Wc.hInstance = GetModuleHandle(NULL);
    Wc.lpszClassName = "CxbxNv2aRender";
    Wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    RegisterClassA(&Wc);

    RECT R = { 0, 0, W, H };
    AdjustWindowRect(&R, WS_OVERLAPPEDWINDOW, FALSE);
    g_hEmuNv2aWindow = CreateWindowA("CxbxNv2aRender", "cxbx : NV2A software rasterizer",
                                     WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, R.right - R.left, R.bottom - R.top,
                                     NULL, NULL, GetModuleHandle(NULL), NULL);
    ShowWindow(g_hEmuNv2aWindow, SW_SHOW);
    UpdateWindow(g_hEmuNv2aWindow);

    MSG Msg;
    while(GetMessage(&Msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&Msg);
        DispatchMessage(&Msg);
    }
    return 0;
}

static int EmuBlitPixelsToWindow(HWND Window, const ULONG* Pixels,
                                 ULONG Width, ULONG Height)
{
    if(Window == NULL || Pixels == NULL || Width == 0 || Height == 0)
    {
        return 0;
    }

    HDC Hdc = GetDC(Window);
    if(Hdc == NULL)
    {
        return 0;
    }

    BITMAPINFO Bmi = {};
    Bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    Bmi.bmiHeader.biWidth = (LONG)Width;
    Bmi.bmiHeader.biHeight = -(LONG)Height; // top-down
    Bmi.bmiHeader.biPlanes = 1;
    Bmi.bmiHeader.biBitCount = 32;
    Bmi.bmiHeader.biCompression = BI_RGB;

    RECT Rc;
    GetClientRect(Window, &Rc);
    int Result = 0;
    if(Rc.right > 0 && Rc.bottom > 0)
    {
        Result = StretchDIBits(Hdc, 0, 0, Rc.right, Rc.bottom,
                               0, 0, (int)Width, (int)Height,
                               Pixels, &Bmi, DIB_RGB_COLORS, SRCCOPY);
    }
    ReleaseDC(Window, Hdc);
    return Result;
}

static LRESULT CALLBACK EmuNv2aOverlayWndProc(HWND Hwnd, UINT Msg, WPARAM W, LPARAM L)
{
    switch(Msg)
    {
        case WM_ERASEBKGND:
            return 1;
        case WM_NCHITTEST:
            return HTTRANSPARENT;
        case WM_PAINT:
        {
            PAINTSTRUCT Paint = {};
            BeginPaint(Hwnd, &Paint);
            EndPaint(Hwnd, &Paint);
            return 0;
        }
        case WM_DESTROY:
            if(Hwnd == g_hEmuNv2aOverlayWindow)
            {
                g_hEmuNv2aOverlayWindow = NULL;
            }
            return 0;
    }
    return DefWindowProcA(Hwnd, Msg, W, L);
}

static HWND EmuNv2aEnsureOverlayWindow(HWND Parent)
{
    if(Parent == NULL)
    {
        return NULL;
    }

    DWORD WindowThread = GetWindowThreadProcessId(Parent, NULL);
    if(WindowThread != GetCurrentThreadId())
    {
        return NULL;
    }

    if(g_hEmuNv2aOverlayWindow == NULL ||
       GetParent(g_hEmuNv2aOverlayWindow) != Parent)
    {
        WNDCLASSA Wc = {};
        Wc.lpfnWndProc = EmuNv2aOverlayWndProc;
        Wc.hInstance = GetModuleHandle(NULL);
        Wc.lpszClassName = "CxbxNv2aOverlay";
        Wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        RegisterClassA(&Wc);

        g_hEmuNv2aOverlayWindow = CreateWindowExA(
            0, Wc.lpszClassName, "", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
            0, 0, 1, 1, Parent, NULL, Wc.hInstance, NULL);
    }

    if(g_hEmuNv2aOverlayWindow != NULL)
    {
        RECT Client = {};
        GetClientRect(Parent, &Client);
        SetWindowPos(g_hEmuNv2aOverlayWindow, HWND_TOP, 0, 0,
                     Client.right, Client.bottom,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    return g_hEmuNv2aOverlayWindow;
}

// Blit a top-down BGRA framebuffer to the live window, creating it (on its own
// message-pump thread) on first use.
static void EmuNv2aBlitToWindow(const ULONG* Pixels, ULONG Width, ULONG Height)
{
    if(g_hEmuNv2aWindow == NULL)
    {
        ULONG WinH = Height > 480 ? 480 : Height; // pbkit hands over-tall buffers
        ULONG Packed = (Width << 16) | (WinH & 0xFFFF);
        CreateThread(NULL, 0, EmuNv2aWindowThread, (LPVOID)(uintptr_t)Packed, 0, NULL);
        for(int i = 0; i < 200 && g_hEmuNv2aWindow == NULL; i++)
        {
            Sleep(2);
        }
    }
    EmuBlitPixelsToWindow(g_hEmuNv2aWindow, Pixels, Width, Height);
}

// Exposed for the D3D8-HLE present path (d3d8_emulation.cpp). Draw the captured host
// backbuffer over the actual HLE render window after Direct3D Present returns.
// The separate NV2A window remains only as a fallback for raw-GPU paths that do
// not create an HLE window.
extern "C" void EmuHostBlitToWindow(const void* Pixels, unsigned Width, unsigned Height)
{
    if(XTL::g_hEmuWindow != NULL)
    {
        EmuBlitPixelsToWindow(XTL::g_hEmuWindow, static_cast<const ULONG*>(Pixels),
                              static_cast<ULONG>(Width), static_cast<ULONG>(Height));
    }
    else
    {
        EmuNv2aBlitToWindow(static_cast<const ULONG*>(Pixels),
                            static_cast<ULONG>(Width), static_cast<ULONG>(Height));
    }
}

// Defined in d3d8_emulation.cpp: presents one raw frame through the selected
// host backend (the Vulkan swapchain when it owns the window). False when no
// host presenter is active, in which case the GDI overlay below still works.
extern "C" bool EmuHostBackendPresentRawFrame(const void* Pixels,
                                              unsigned int Width,
                                              unsigned int Height,
                                              unsigned int Pitch);

extern "C" void EmuNv2aBlitResolvedFrame()
{
    const ULONG Address =
        g_EmuNv2aPresentedFrameAddress.load(std::memory_order_acquire);
    const ULONG Serial =
        g_EmuNv2aPresentedFrameSerial.load(std::memory_order_acquire);
    static ULONG LastPresentedSerial = (ULONG)-1;
    static ULONG BlitLogCount = 0;
    if(Address == 0 || XTL::g_hEmuWindow == NULL)
    {
        return;
    }
    // The pump calls this every ~16 ms; an unchanged snapshot needs no new
    // present (the swapchain keeps showing the last frame).
    if(Serial == LastPresentedSerial)
    {
        return;
    }

    AcquireSRWLockShared(&g_EmuNv2aPresentedFrameLock);
    const ULONG* Pixels = g_EmuNv2aPresentedFramePixels;
    const ULONG Width = g_EmuNv2aPresentedFrameWidth;
    const ULONG Height = g_EmuNv2aPresentedFrameHeight;
    if(Pixels != NULL && Width != 0 && Height != 0 &&
       EmuHostBackendPresentRawFrame(Pixels, Width, Height, Width * 4))
    {
        // A Vulkan presenter owns the window surface, so its swapchain covers
        // any GDI child overlay. Raw-NV2A titles (no HLE D3D8 draws) never
        // feed that renderer, which left the window black; present the guest
        // scanout snapshot through it instead.
        static ULONG PresentLogCount = 0;
        if(PresentLogCount < 4)
        {
            printf("Emu (0x%lX): NV2A scanout presented via the host backend "
                   "addr=0x%.08lX size=%lux%lu.\n",
                   GetCurrentThreadId(), Address, Width, Height);
            fflush(stdout);
            ++PresentLogCount;
        }
        LastPresentedSerial = Serial;
        ReleaseSRWLockShared(&g_EmuNv2aPresentedFrameLock);
        return;
    }
    if(Pixels != NULL && Width != 0 && Height != 0)
    {
        LastPresentedSerial = Serial;
        if(BlitLogCount < 4)
        {
            printf("Emu (0x%lX): NV2A window blit snapshot addr=0x%.08lX "
                   "hwnd=0x%p size=%lux%lu.\n",
                   GetCurrentThreadId(), Address, XTL::g_hEmuWindow,
                   Width, Height);
            fflush(stdout);
            ++BlitLogCount;
        }
        HWND Overlay = EmuNv2aEnsureOverlayWindow(XTL::g_hEmuWindow);
        if(Overlay != NULL)
        {
            const int Result = EmuBlitPixelsToWindow(
                Overlay, Pixels, Width, Height);
            static bool LoggedVisibleFrame = false;
            if(!LoggedVisibleFrame)
            {
                ULONG FirstVisible = 0;
                for(size_t Index = 0;
                    Index < static_cast<size_t>(Width) * Height; ++Index)
                {
                    if((Pixels[Index] & 0x00FFFFFF) != 0)
                    {
                        FirstVisible = Pixels[Index];
                        break;
                    }
                }
                if(FirstVisible != 0)
                {
                    printf("Emu (0x%lX): NV2A overlay received visible pixels "
                           "(first=0x%.08lX, StretchDIBits=%d).\n",
                           GetCurrentThreadId(), FirstVisible, Result);
                    fflush(stdout);
                    LoggedVisibleFrame = true;
                }
            }
        }
    }
    ReleaseSRWLockShared(&g_EmuNv2aPresentedFrameLock);
}

// ******************************************************************
// * NV2A draw-level debugging aids (all opt-in via environment variables)
// ******************************************************************
// The raw-pushbuffer rasterizer mirrors the D3D8 HLE draw-debug set in
// d3d8_emulation.cpp: per-draw trace, bisection skip, and post-draw surface dumps,
// keyed by the per-frame draw index. Clears count as draws so a
// composited-then-cleared frame can be bisected too. A frame boundary is the
// FLIP_STALL present.
// CXBX_NV2A_DRAW_TRACE=1      one NVDRAW| line per rasterized draw or clear
// CXBX_NV2A_SKIP_DRAWS=i[:j]  skip draws/clears with per-frame index in [i,j)
// CXBX_NV2A_DUMP_DRAWS=i[:j]  after each draw/clear with per-frame index in
//                             [i,j), dump the color surface to
//                             %TEMP%\cxbx_nv2a_draw\f<frame>_d<draw>.bmp plus
//                             the decoded pipeline state beside it (.txt);
//                             capped at 64 dumps
// CXBX_NV2A_DUMP_FRAMES=i[:j] limit draw dumps to frames in [i,j)
// CXBX_NV2A_CRC=1             one NVCRC| line per present: zlib-compatible
//                             CRC32 of the normalized scanout pixels

static bool EmuNv2aParseDrawRange(const char* Value, ULONG* Begin, ULONG* End)
{
    if(Value == NULL || *Value == '\0')
    {
        return false;
    }

    char* Cursor = NULL;
    *Begin = strtoul(Value, &Cursor, 0);
    if(Cursor != NULL && (*Cursor == ':' || *Cursor == '-'))
    {
        *End = strtoul(Cursor + 1, NULL, 0);
    }
    else
    {
        *End = *Begin + 1;
    }
    return *End > *Begin;
}

// Build "%TEMP%\cxbx_nv2a_draw\<fileName>" and make sure the directory exists.
static void EmuNv2aDebugDumpPath(char* Buffer, size_t Size, const char* FileName)
{
    char TempPath[MAX_PATH] = { 0 };
    DWORD Length = GetTempPathA(MAX_PATH, TempPath);
    if(Length == 0 || Length >= MAX_PATH)
    {
        TempPath[0] = '\0';
    }

    char Directory[MAX_PATH];
    _snprintf(Directory, sizeof(Directory), "%scxbx_nv2a_draw", TempPath);
    Directory[sizeof(Directory) - 1] = '\0';
    CreateDirectoryA(Directory, NULL);
    _snprintf(Buffer, Size, "%s\\%s", Directory, FileName);
    Buffer[Size - 1] = '\0';
}

// zlib-compatible CRC32 (poly 0xEDB88320, init/final 0xFFFFFFFF) so host tools
// can recompute the same value with Python's zlib.crc32.
static ULONG EmuNv2aCrc32(const void* Data, ULONG Size)
{
    static ULONG Table[256];
    static bool Built = false;
    if(!Built)
    {
        for(ULONG i = 0; i < 256; i++)
        {
            ULONG c = i;
            for(int Bit = 0; Bit < 8; Bit++)
            {
                c = (c & 1) != 0 ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            Table[i] = c;
        }
        Built = true;
    }

    ULONG Crc = 0xFFFFFFFFu;
    const unsigned char* Bytes = (const unsigned char*)Data;
    for(ULONG i = 0; i < Size; i++)
    {
        Crc = (Crc >> 8) ^ Table[(Crc ^ Bytes[i]) & 0xFF];
    }
    return Crc ^ 0xFFFFFFFFu;
}

// Read one environment variable via the Win32 API: msvcrt getenv() does not
// reliably see the process environment inside the generated guest executable,
// so the NV2A gates all query the live environment (compare
// EmuNv2aRasterEnabled / EmuNv2aTextureDumpEnabled).
static bool EmuNv2aGetEnv(const char* Name, char* Buffer, DWORD Size)
{
    DWORD Length = GetEnvironmentVariableA(Name, Buffer, Size);
    return Length > 0 && Length < Size;
}

static bool EmuNv2aCrcEnabled()
{
    static int Enabled = -1;
    if(Enabled < 0)
    {
        char Value[8];
        Enabled = EmuNv2aGetEnv("CXBX_NV2A_CRC", Value, sizeof(Value)) ? 1 : 0;
    }
    return Enabled == 1;
}

// Called at the top of every rasterized draw/clear. Assigns the operation its
// per-frame index, traces it, and returns false when it falls inside the
// CXBX_NV2A_SKIP_DRAWS bisection range (the caller must skip it).
static bool EmuNv2aDrawGate(
    const char* What, ULONG BeginOp, ULONG Count)
{
    static int s_SkipEnabled = -1;
    static ULONG s_SkipBegin = 0, s_SkipEnd = 0;
    static int s_TraceEnabled = -1;

    ULONG Index = g_EmuNv2aDebugDrawIndex++;

    if(s_SkipEnabled < 0)
    {
        char Value[32];
        s_SkipEnabled = EmuNv2aGetEnv("CXBX_NV2A_SKIP_DRAWS", Value, sizeof(Value)) &&
                                EmuNv2aParseDrawRange(Value, &s_SkipBegin, &s_SkipEnd)
                            ? 1
                            : 0;
    }
    if(s_TraceEnabled < 0)
    {
        char Value[8];
        s_TraceEnabled = EmuNv2aGetEnv("CXBX_NV2A_DRAW_TRACE", Value, sizeof(Value)) ? 1 : 0;
    }

    bool Skipped = s_SkipEnabled == 1 && Index >= s_SkipBegin && Index < s_SkipEnd;

    if(s_TraceEnabled == 1)
    {
        printf("NVDRAW| frame=%lu draw=%lu %s op=0x%lX count=%lu vp=%lu/%lu "
               "tex0=0x%.08lX ssp=0x%.08lX blend=%u depth=%u alpha=%u stencil=%u%s\n",
               g_EmuNv2aDebugFrame, Index, What, BeginOp, Count,
               static_cast<ULONG>(g_EmuNv2aTransformState.executionMode),
               static_cast<ULONG>(
                   g_EmuNv2aTransformState.programInstructionCount),
               static_cast<ULONG>(g_EmuNv2aTextureState.stages[0].format),
               static_cast<ULONG>(
                   g_EmuNv2aCombinerState.shaderStageProgram),
               g_EmuNv2aRenderState.blendEnable ? 1u : 0u, g_EmuNv2aRenderState.depthTest ? 1u : 0u,
               g_EmuNv2aRenderState.alphaTest ? 1u : 0u, g_EmuNv2aRenderState.stencilTest ? 1u : 0u,
               Skipped ? " SKIPPED" : "");
        fflush(stdout);
    }

    return !Skipped;
}

// Write the complete decoded rasterizer state as key=value text. This is the
// sidecar the host decoders (tools/nv2a: vp_disasm, combiner, drawreport)
// consume, so keep field names stable.
static void EmuNv2aWriteDrawStateFile(
    const char* Path, const char* What, ULONG BeginOp, ULONG Count)
{
    FILE* f = fopen(Path, "w");
    if(f == NULL)
    {
        return;
    }

    fprintf(f, "# CXBX NV2A draw state\n");
    fprintf(f, "frame=%lu draw=%lu what=%s count=%lu begin_op=0x%lX\n",
            g_EmuNv2aDebugFrame,
            g_EmuNv2aDebugDrawIndex != 0 ? g_EmuNv2aDebugDrawIndex - 1 : 0,
            What, Count, BeginOp);
    fprintf(f, "surface color_dma=0x%.08lX color_offset=0x%.08lX pitch_color=%lu "
               "format=0x%.08lX clip_x=%lu clip_y=%lu clip_w=%lu clip_h=%lu "
               "scanout=0x%.08lX\n",
            static_cast<ULONG>(g_EmuNv2aSurfaceState.contextDmaColor),
            static_cast<ULONG>(g_EmuNv2aSurfaceState.colorOffset),
            static_cast<ULONG>(g_EmuNv2aSurfaceState.colorPitch),
            static_cast<ULONG>(g_EmuNv2aSurfaceState.format),
            static_cast<ULONG>(g_EmuNv2aSurfaceState.clipX),
            static_cast<ULONG>(g_EmuNv2aSurfaceState.clipY),
            static_cast<ULONG>(g_EmuNv2aSurfaceState.clipWidth),
            static_cast<ULONG>(g_EmuNv2aSurfaceState.clipHeight),
            g_EmuNv2aScanoutAddress);
    fprintf(f, "zeta dma=0x%.08lX offset=0x%.08lX pitch=%lu format=%lu\n",
            static_cast<ULONG>(g_EmuNv2aSurfaceState.contextDmaZeta),
            static_cast<ULONG>(g_EmuNv2aSurfaceState.zetaOffset),
            static_cast<ULONG>(g_EmuNv2aSurfaceState.zetaPitch),
            static_cast<ULONG>(g_EmuNv2aSurfaceState.zetaFormat));
    fprintf(f, "depth test=%u write=%u func=0x%lX\n",
            g_EmuNv2aRenderState.depthTest ? 1u : 0u, g_EmuNv2aRenderState.depthWrite ? 1u : 0u,
            static_cast<ULONG>(g_EmuNv2aRenderState.depthFunc));
    fprintf(f, "alpha test=%u func=0x%lX ref=0x%lX\n",
            g_EmuNv2aRenderState.alphaTest ? 1u : 0u,
            static_cast<ULONG>(g_EmuNv2aRenderState.alphaFunc),
            static_cast<ULONG>(g_EmuNv2aRenderState.alphaRef));
    fprintf(f, "blend enable=%u sfactor=0x%lX dfactor=0x%lX equation=0x%lX color=0x%.08lX\n",
            g_EmuNv2aRenderState.blendEnable ? 1u : 0u,
            static_cast<ULONG>(g_EmuNv2aRenderState.blendSourceFactor),
            static_cast<ULONG>(g_EmuNv2aRenderState.blendDestinationFactor),
            static_cast<ULONG>(g_EmuNv2aRenderState.blendEquation),
            static_cast<ULONG>(g_EmuNv2aRenderState.blendColor));
    fprintf(f, "poly_offset point=%u line=%u fill=%u scale=0x%.08lX bias=0x%.08lX\n",
            g_EmuNv2aRenderState.polyOffsetPoint ? 1u : 0u,
            g_EmuNv2aRenderState.polyOffsetLine ? 1u : 0u,
            g_EmuNv2aRenderState.polyOffsetFill ? 1u : 0u,
            static_cast<ULONG>(g_EmuNv2aRenderState.polygonOffsetScaleFactor),
            static_cast<ULONG>(g_EmuNv2aRenderState.polygonOffsetBias));
    fprintf(f, "misc zmin_max_control=0x%.08lX color_clear=0x%.08lX\n",
            static_cast<ULONG>(g_EmuNv2aRenderState.zMinMaxControl),
            static_cast<ULONG>(g_EmuNv2aRenderState.colorClearValue));
    fprintf(f, "stencil test=%u func=0x%lX ref=0x%lX func_mask=0x%lX mask=0x%lX "
               "op_fail=0x%lX op_zfail=0x%lX op_zpass=0x%lX\n",
            g_EmuNv2aRenderState.stencilTest ? 1u : 0u,
            static_cast<ULONG>(g_EmuNv2aRenderState.stencilFunc),
            static_cast<ULONG>(g_EmuNv2aRenderState.stencilRef),
            static_cast<ULONG>(g_EmuNv2aRenderState.stencilFuncMask),
            static_cast<ULONG>(g_EmuNv2aRenderState.stencilMask),
            static_cast<ULONG>(g_EmuNv2aRenderState.stencilOpFail),
            static_cast<ULONG>(g_EmuNv2aRenderState.stencilOpZFail),
            static_cast<ULONG>(
                g_EmuNv2aRenderState.stencilOpZPass));
    fprintf(f, "combiner control=0x%.08lX shader_stage_program=0x%.08lX "
               "final_cw0=0x%.08lX final_cw1=0x%.08lX final_mask=0x%lX\n",
            static_cast<ULONG>(g_EmuNv2aCombinerState.control),
            static_cast<ULONG>(
                g_EmuNv2aCombinerState.shaderStageProgram),
            static_cast<ULONG>(
                g_EmuNv2aCombinerState.finalCombinerCw0),
            static_cast<ULONG>(
                g_EmuNv2aCombinerState.finalCombinerCw1),
            static_cast<ULONG>(
                g_EmuNv2aCombinerState.finalCombinerMask));
    for(ULONG i = 0; i < cxbx::nv2a::PgraphCombinerStageCount; i++)
    {
        const auto& Combiner = g_EmuNv2aCombinerState.stages[i];
        fprintf(f, "combiner[%lu] rgb_icw=0x%.08lX rgb_ocw=0x%.08lX "
                   "alpha_icw=0x%.08lX alpha_ocw=0x%.08lX factor0=0x%.08lX "
                   "factor1=0x%.08lX\n",
                i, static_cast<ULONG>(Combiner.colorIcw),
                static_cast<ULONG>(Combiner.colorOcw),
                static_cast<ULONG>(Combiner.alphaIcw),
                static_cast<ULONG>(Combiner.alphaOcw),
                static_cast<ULONG>(Combiner.factor0),
                static_cast<ULONG>(Combiner.factor1));
    }
    for(ULONG i = 0; i < EmuNv2aTextureStageCount; i++)
    {
        const auto& Texture = g_EmuNv2aTextureState.stages[i];
        fprintf(f, "texture[%lu] offset=0x%.08lX format=0x%.08lX address=0x%.08lX "
                   "control0=0x%.08lX control1=0x%.08lX image_rect=0x%.08lX "
                   "filter=0x%.08lX palette=0x%.08lX\n",
                i, static_cast<ULONG>(Texture.offset),
                static_cast<ULONG>(Texture.format),
                static_cast<ULONG>(Texture.address),
                static_cast<ULONG>(Texture.control0),
                static_cast<ULONG>(Texture.control1),
                static_cast<ULONG>(Texture.imageRect),
                static_cast<ULONG>(Texture.filter),
                static_cast<ULONG>(Texture.palette));
    }
    for(ULONG i = 0; i < cxbx::nv2a::PgraphVertexAttributeCount; i++)
    {
        const auto& VertexArray = g_EmuNv2aVertexState.arrays[i];
        if(VertexArray.offset != 0 || VertexArray.format != 0)
        {
            fprintf(f, "vertex_array[%lu] offset=0x%.08lX format=0x%.08lX\n",
                    i, static_cast<ULONG>(VertexArray.offset),
                    static_cast<ULONG>(VertexArray.format));
        }
    }
    fprintf(f, "viewport offset=(%g,%g,%g,%g) scale=(%g,%g,%g,%g)\n",
            g_EmuNv2aTransformState.viewportOffset[0],
            g_EmuNv2aTransformState.viewportOffset[1],
            g_EmuNv2aTransformState.viewportOffset[2],
            g_EmuNv2aTransformState.viewportOffset[3],
            g_EmuNv2aTransformState.viewportScale[0],
            g_EmuNv2aTransformState.viewportScale[1],
            g_EmuNv2aTransformState.viewportScale[2],
            g_EmuNv2aTransformState.viewportScale[3]);
    for(ULONG Row = 0;
        Row < cxbx::nv2a::PgraphTransformVectorComponentCount; Row++)
    {
        fprintf(f, "composite_matrix[%lu] %g %g %g %g\n", Row,
                g_EmuNv2aTransformState.compositeMatrix[Row * 4 + 0],
                g_EmuNv2aTransformState.compositeMatrix[Row * 4 + 1],
                g_EmuNv2aTransformState.compositeMatrix[Row * 4 + 2],
                g_EmuNv2aTransformState.compositeMatrix[Row * 4 + 3]);
    }
    fprintf(f, "vp exec_mode=%lu start=%lu instr_count=%lu\n",
            static_cast<ULONG>(g_EmuNv2aTransformState.executionMode),
            static_cast<ULONG>(g_EmuNv2aTransformState.programStart),
            static_cast<ULONG>(
                g_EmuNv2aTransformState.programInstructionCount));
    for(ULONG i = 0;
        i < g_EmuNv2aTransformState.programInstructionCount &&
        i < cxbx::nv2a::PgraphTransformProgramInstructionCount;
        i++)
    {
        fprintf(f, "vp[%lu] %.08lX %.08lX %.08lX %.08lX\n", i,
                static_cast<ULONG>(
                    g_EmuNv2aTransformState.program[i * 4 + 0]),
                static_cast<ULONG>(
                    g_EmuNv2aTransformState.program[i * 4 + 1]),
                static_cast<ULONG>(
                    g_EmuNv2aTransformState.program[i * 4 + 2]),
                static_cast<ULONG>(
                    g_EmuNv2aTransformState.program[i * 4 + 3]));
    }
    for(ULONG i = 0; i < cxbx::nv2a::PgraphTransformConstantCount; i++)
    {
        const float* C =
            &g_EmuNv2aTransformState.constants[i * cxbx::nv2a::PgraphTransformVectorComponentCount];
        if(C[0] != 0.0f || C[1] != 0.0f || C[2] != 0.0f || C[3] != 0.0f)
        {
            fprintf(f, "const[%lu] %g %g %g %g\n", i, C[0], C[1], C[2], C[3]);
        }
    }

    fclose(f);
}

// Called after a rasterized draw/clear wrote the color surface; dumps the
// surface (plus the state sidecar) when the operation falls inside the
// CXBX_NV2A_DUMP_DRAWS range.
static void EmuNv2aDrawPost(
    const char* What, ULONG BeginOp, ULONG Count, ULONG SurfaceHost,
    int PitchB, int Width, int Height)
{
    static int s_DumpEnabled = -1;
    static ULONG s_DumpBegin = 0, s_DumpEnd = 0;
    static int s_FrameRangeParsed = 0;
    static bool s_FrameRangeEnabled = false;
    static ULONG s_FrameBegin = 0, s_FrameEnd = 0;
    static LONG s_DumpsRemaining = 64;

    if(s_DumpEnabled < 0)
    {
        char Value[32];
        s_DumpEnabled = EmuNv2aGetEnv("CXBX_NV2A_DUMP_DRAWS", Value, sizeof(Value)) &&
                                EmuNv2aParseDrawRange(Value, &s_DumpBegin, &s_DumpEnd)
                            ? 1
                            : 0;
    }
    if(s_DumpEnabled != 1)
    {
        return;
    }

    if(s_FrameRangeParsed == 0)
    {
        char Value[32];
        s_FrameRangeEnabled = EmuNv2aGetEnv("CXBX_NV2A_DUMP_FRAMES", Value, sizeof(Value)) &&
                              EmuNv2aParseDrawRange(Value, &s_FrameBegin, &s_FrameEnd);
        s_FrameRangeParsed = 1;
    }
    if(s_FrameRangeEnabled &&
       (g_EmuNv2aDebugFrame < s_FrameBegin || g_EmuNv2aDebugFrame >= s_FrameEnd))
    {
        return;
    }

    ULONG Index = g_EmuNv2aDebugDrawIndex != 0 ? g_EmuNv2aDebugDrawIndex - 1 : 0;
    if(Index < s_DumpBegin || Index >= s_DumpEnd || s_DumpsRemaining <= 0)
    {
        return;
    }
    if(SurfaceHost == 0 || Width <= 0 || Height <= 0 || PitchB <= 0)
    {
        return;
    }

    s_DumpsRemaining--;

    char FileName[64];
    _snprintf(FileName, sizeof(FileName), "f%05lu_d%04lu.txt",
              g_EmuNv2aDebugFrame, Index);
    FileName[sizeof(FileName) - 1] = '\0';
    char StatePath[MAX_PATH * 2];
    EmuNv2aDebugDumpPath(StatePath, sizeof(StatePath), FileName);
    EmuNv2aWriteDrawStateFile(StatePath, What, BeginOp, Count);

    _snprintf(FileName, sizeof(FileName), "f%05lu_d%04lu.bmp",
              g_EmuNv2aDebugFrame, Index);
    FileName[sizeof(FileName) - 1] = '\0';
    char BmpPath[MAX_PATH * 2];
    EmuNv2aDebugDumpPath(BmpPath, sizeof(BmpPath), FileName);

    FILE* f = fopen(BmpPath, "wb");
    if(f == NULL)
    {
        printf("NVDRAW| dump open failed (%s)\n", BmpPath);
        fflush(stdout);
        return;
    }

    ULONG DataSize = (ULONG)Width * (ULONG)Height * 4;
    unsigned char fh[14] = { 0 }, ih[40] = { 0 };
    ULONG FileSize = 54 + DataSize;
    fh[0] = 'B';
    fh[1] = 'M';
    fh[2] = (unsigned char)FileSize;
    fh[3] = (unsigned char)(FileSize >> 8);
    fh[4] = (unsigned char)(FileSize >> 16);
    fh[5] = (unsigned char)(FileSize >> 24);
    fh[10] = 54;
    ih[0] = 40;
    ih[4] = (unsigned char)Width;
    ih[5] = (unsigned char)(Width >> 8);
    ih[6] = (unsigned char)(Width >> 16);
    ih[7] = (unsigned char)(Width >> 24);
    LONG nh = -(LONG)Height; // negative height => top-down
    ih[8] = (unsigned char)nh;
    ih[9] = (unsigned char)(nh >> 8);
    ih[10] = (unsigned char)(nh >> 16);
    ih[11] = (unsigned char)(nh >> 24);
    ih[12] = 1;
    ih[14] = 32;
    fwrite(fh, 1, 14, f);
    fwrite(ih, 1, 40, f);

    // Copy row by row through the guarded reader (the surface pointer came from
    // guest state) and force opaque alpha so the BMP renders solid.
    ULONG* Row = new ULONG[Width];
    bool Ok = true;
    for(int Y = 0; Y < Height && Ok; Y++)
    {
        Ok = EmuTryReadHost(SurfaceHost + (ULONG)Y * (ULONG)PitchB, Row,
                            (ULONG)Width * 4);
        if(Ok)
        {
            for(int X = 0; X < Width; X++)
            {
                Row[X] |= 0xFF000000;
            }
            fwrite(Row, 1, (size_t)Width * 4, f);
        }
    }
    delete[] Row;
    fclose(f);

    if(Ok)
    {
        printf("NVDRAW| dumped %s\n", BmpPath);
    }
    else
    {
        printf("NVDRAW| surface read failed (%s)\n", BmpPath);
    }
    fflush(stdout);
}

// Capture the displayed framebuffer ("path 2"). The CRTC scanout base register
// (NV_PCRTC_START) is programmed with the physical address of the surface to put
// on screen -- exactly what a title flips to at frame end (nxdk pbkit's
// pb_show_front_screen / VBL swap, the XDK's D3D present). Snapshotting the
// surface at that address reproduces the actual on-screen image, independent of
// any rasterization: whatever the guest drew into that buffer (CPU or GPU) is
// what we write to %TEMP%\cxbx_fbN.bmp and (with CXBX_NV2A_WINDOW=1) the window.
// Scanout BMP dump budget (CXBX_NV2A_SCANOUT_LOG=<n>, default 16). Presents
// run at frame rate, so an ungated cap is spent on the first fraction of a
// second of the session -- Samurai Shodown V's 16 dumps all captured the dark
// boot fade and none of the screens after it. A minimum interval of ~1 dump
// per second makes a raised budget sample the whole session instead.
static ULONG EmuNv2aScanoutDumpBudget()
{
    static LONG s_Budget = -1;
    if(s_Budget < 0)
    {
        char Value[16] = { 0 };
        s_Budget = GetEnvironmentVariableA("CXBX_NV2A_SCANOUT_LOG", Value, sizeof(Value)) != 0
                       ? (LONG)strtoul(Value, NULL, 0)
                       : 0;
    }
    return s_Budget > 0 ? (ULONG)s_Budget : 16;
}

// Opaque full-screen YUY2 overlays with a 1:1 source and destination.
// Keep the converted image in the display snapshot, outside guest RAM.
static void EmuNv2aCompositePvideo(ULONG* pixels, ULONG width, ULONG height)
{
    const ULONG active = EmuNv2aCachedRegister(EmuNv2aPvideoBuffer, 0) & 0x11u;
    if(!active)
    {
        return;
    }
    const ULONG slot = (active & 1u) ? 0u : 4u;
    const auto reg = [slot](ULONG offset)
    { return EmuNv2aCachedRegister(NV_PVIDEO + offset + slot, 0); };
    const ULONG format = reg(0x958);
    const ULONG pitch = format & 0x1FFFu;
    const ULONG size = (height << 16u) | width;
    if((format & 0x130000u) != 0x10000u || pitch < width * 2u || (width & 1u) ||
       reg(0x928) != size || reg(0x950) != size || reg(0x930) || reg(0x948) ||
       reg(0x938) != 0x100000u || reg(0x940) != 0x100000u)
    {
        return;
    }
    const ULONG base = reg(0x900);
    const ULONG limit = reg(0x908);
    const ULONG offset = reg(0x920);
    const ULONG bytes = (height - 1u) * pitch + width * 2u;
    if(offset > limit || bytes - 1u > limit - offset || base > MAXDWORD - offset - (bytes - 1u))
    {
        return;
    }
    const ULONG host = EmuNv2aPushHostSpan(base + offset, bytes);
    if(host)
    {
        CxbxVideo::ConvertYuy2ToBgra(reinterpret_cast<const BYTE*>(host), pitch,
                                     reinterpret_cast<BYTE*>(pixels), width * 4u, width, height);
    }
}

static void EmuNv2aDumpScanout(ULONG PhysicalAddress)
{
    if(PhysicalAddress == 0)
    {
        return;
    }

    bool WantWindow = EmuNv2aWindowEnabled();
    bool WantOverlay = XTL::g_hEmuWindow != NULL;
    static DWORD s_LastDumpTick = 0;
    const DWORD NowTick = GetTickCount();
    bool WantBmp = g_EmuNv2aScanoutDumpIndex < EmuNv2aScanoutDumpBudget() &&
                   (s_LastDumpTick == 0 || NowTick - s_LastDumpTick >= 1000);
    bool WantCrc = EmuNv2aCrcEnabled();
    cxbx::nv2a::PushbufferCaptureWriter* Capture =
        EmuNv2aCaptureForFrame(g_EmuNv2aDebugFrame);
    if(!WantBmp && !WantWindow && !WantOverlay && !WantCrc && Capture == nullptr)
    {
        return;
    }

    // Geometry: pitch from the video HAL (else a 640-wide default); height from
    // the contiguous surface's tracked size (a scanout buffer is width*height*4).
    ULONG Pitch = g_EmuDisplayPitch != 0 ? g_EmuDisplayPitch : (640u * 4u);
    ULONG Width = Pitch / 4u;
    if(Width == 0 || Width > 4096)
        return;

    // Resolve the scanout physical address to a readable host pointer. With the
    // framebuffer in the low Xbox-RAM window, host == physical in the low bits,
    // so the masked PCRTC_START value maps straight back to the host surface.
    ULONG BlockSize = 0;
    ULONG Host = EmuNv2aHostPointer(PhysicalAddress);
    if(Host != 0)
        EmuContiguousBlockBase(Host, &BlockSize);

    ULONG Height = g_EmuNv2aSurfaceState.clipHeight;
    if(Height == 0)
    {
        Height = (BlockSize != 0) ? (BlockSize / Pitch) : 480u;
    }
    if(Height == 0)
        Height = 480u;
    if(Height > 2048)
        Height = 2048u;

    ULONG SurfaceSize = Pitch * Height;
    BYTE* Surface = new BYTE[SurfaceSize];
    const char* SourceKind = NULL;

    if(Host != 0 && EmuTryReadHost(Host, Surface, SurfaceSize))
    {
        SourceKind = "host";
    }
    else
    {
        ULONG Phys = PhysicalAddress;
        if(!EmuIsPhysicalMapAddress(Phys))
            Phys = EmuPhysicalMapBase + (Phys & EmuPhysicalRamMirrorMask);
        if(EmuReadPhysicalMapBlock(Phys, Surface, SurfaceSize))
            SourceKind = "shadow";
    }

    if(SourceKind == NULL)
    {
        printf("Emu (0x%lX): scanout 0x%.08lX unreadable (host=0x%.08lX); skipping dump.\n",
               GetCurrentThreadId(), PhysicalAddress, Host);
        fflush(stdout);
        delete[] Surface;
        return;
    }

    // Repack each X8R8G8B8 scanline to BGRA (drop any pitch padding beyond width)
    // and force opaque alpha so the BMP renders solid.
    ULONG* Pixels = new ULONG[Width * Height];
    ULONG DistinctSample = 0, FirstColor = 0;
    for(ULONG Y = 0; Y < Height; Y++)
    {
        const ULONG* Row = (const ULONG*)(Surface + (size_t)Y * Pitch);
        for(ULONG X = 0; X < Width; X++)
        {
            ULONG Bgra = (Row[X] & 0x00FFFFFF) | 0xFF000000;
            Pixels[Y * Width + X] = Bgra;
            if(X == 0 && Y == 0)
                FirstColor = Bgra;
            else if(Bgra != FirstColor && DistinctSample < 2)
                DistinctSample = 2;
        }
    }

    EmuNv2aCompositePvideo(Pixels, Width, Height);

    // The guest recycles front buffers. Publish an owned copy so the UI thread
    // cannot sample the same memory while it is being rendered into again.
    if(WantOverlay)
    {
        const size_t PixelCount = static_cast<size_t>(Width) * Height;
        AcquireSRWLockExclusive(&g_EmuNv2aPresentedFrameLock);
        if(g_EmuNv2aPresentedFrameCapacity < PixelCount)
        {
            delete[] g_EmuNv2aPresentedFramePixels;
            g_EmuNv2aPresentedFramePixels = new ULONG[PixelCount];
            g_EmuNv2aPresentedFrameCapacity = PixelCount;
        }
        memcpy(g_EmuNv2aPresentedFramePixels, Pixels,
               PixelCount * sizeof(ULONG));
        g_EmuNv2aPresentedFrameWidth = Width;
        g_EmuNv2aPresentedFrameHeight = Height;
        g_EmuNv2aPresentedFrameAddress.store(
            PhysicalAddress, std::memory_order_release);
        g_EmuNv2aPresentedFrameSerial.fetch_add(1, std::memory_order_release);
        ReleaseSRWLockExclusive(&g_EmuNv2aPresentedFrameLock);
    }

    // Per-present CRC of the normalized pixels: the frame-level regression
    // signature (compare with Python zlib.crc32 over the BMP pixel data).
    ULONG Crc = 0;
    if(WantCrc || Capture != nullptr)
    {
        Crc = EmuNv2aCrc32(Pixels, Width * Height * 4);
    }
    if(WantCrc)
    {
        printf("NVCRC| frame=%lu addr=0x%.08lX w=%lu h=%lu crc=0x%.08lX\n",
               g_EmuNv2aDebugFrame, PhysicalAddress, Width, Height, Crc);
        fflush(stdout);
    }
    if(Capture != nullptr)
    {
        g_EmuNv2aCaptureOutputCrc = Capture->RecordScanout(
            g_EmuNv2aDebugFrame, PhysicalAddress, Width, Height, Pixels,
            Width * Height * 4);
    }

    // Live window (every present, uncapped) then the BMP dump (first 16 only).
    if(WantWindow)
        EmuNv2aBlitToWindow(Pixels, Width, Height);

    char dir[MAX_PATH] = { 0 };
    GetTempPathA(sizeof(dir), dir);
    char path[MAX_PATH];
    sprintf(path, "%scxbx_fb%lu.bmp", dir, g_EmuNv2aScanoutDumpIndex);

    FILE* f = WantBmp ? fopen(path, "wb") : NULL;
    if(f != NULL)
    {
        ULONG DataSize = Width * Height * 4;
        unsigned char fh[14] = { 0 }, ih[40] = { 0 };
        ULONG fileSize = 54 + DataSize;
        fh[0] = 'B';
        fh[1] = 'M';
        fh[2] = (unsigned char)fileSize;
        fh[3] = (unsigned char)(fileSize >> 8);
        fh[4] = (unsigned char)(fileSize >> 16);
        fh[5] = (unsigned char)(fileSize >> 24);
        fh[10] = 54;
        ih[0] = 40;
        ih[4] = (unsigned char)Width;
        ih[5] = (unsigned char)(Width >> 8);
        ih[6] = (unsigned char)(Width >> 16);
        ih[7] = (unsigned char)(Width >> 24);
        LONG nh = -(LONG)Height; // negative height => top-down
        ih[8] = (unsigned char)nh;
        ih[9] = (unsigned char)(nh >> 8);
        ih[10] = (unsigned char)(nh >> 16);
        ih[11] = (unsigned char)(nh >> 24);
        ih[12] = 1;
        ih[14] = 32;
        fwrite(fh, 1, 14, f);
        fwrite(ih, 1, 40, f);
        fwrite(Pixels, 1, DataSize, f);
        fclose(f);

        printf("Emu (0x%lX): NV2A scanout dumped %lux%lu pitch=%lu %s phys=0x%.08lX host=0x%.08lX first=0x%.08lX distinct>=2:%s -> %s\n",
               GetCurrentThreadId(), Width, Height, Pitch, SourceKind,
               PhysicalAddress, Host, FirstColor,
               DistinctSample >= 2 ? "yes" : "no", path);
        fflush(stdout);
        g_EmuNv2aScanoutDumpIndex++;
        s_LastDumpTick = NowTick;
    }

    delete[] Pixels;
    delete[] Surface;
}

// Native push buffers can alternate between the display and smaller
// render targets. Complete the old color image in guest memory before
// resolving texture inputs for the next surface or presenting a flip.
struct EmuNv2aGpuSurface
{
    ULONG Host;
    int Width;
    int Height;
    ULONG Pitch;
    bool Rgb565;
    bool ClearMirrored = false;
};
static EmuNv2aGpuSurface g_EmuNv2aGpuSurface = {};
static bool g_EmuNv2aGpuEnabled = false;
extern "C" bool g_EmuSoulCaliburProfile;
bool g_EmuSoulCaliburProfile = false;
static bool g_EmuViewportScaleBakedIn = false;

static void EmuNv2aFlushGpuSurface()
{
    auto& S = g_EmuNv2aGpuSurface;
    if(!S.Host)
    {
        return;
    }
    unsigned W = 0, H = 0;
    if(!S.ClearMirrored && cxbx::d3d8::HostBackendCurrentTargetSize(&W, &H) &&
       W == static_cast<unsigned>(S.Width) && H == static_cast<unsigned>(S.Height) &&
       EmuNv2aPushHostSpan(S.Host, S.Pitch * H) == S.Host)
    {
        if(S.Rgb565)
        {
            // Vulkan readback is BGRA8 even when the guest binds a 16-bit
            // render texture. Never write a 32-bit row into its half pitch.
            static std::vector<ULONG> Pixels;
            Pixels.resize(W * H);
            if(cxbx::d3d8::HostBackendReadFrame(Pixels.data(), W * 4))
            {
                std::transform(Pixels.begin(), Pixels.end(), reinterpret_cast<WORD*>(S.Host),
                               cxbx::nv2a::PackRgb565);
            }
        }
        else
        {
            cxbx::d3d8::HostBackendReadFrame(reinterpret_cast<void*>(S.Host), S.Pitch);
        }
    }
    S = {};
}

static bool EmuNv2aGpuTarget(int Width, int Height)
{
    if(!g_EmuNv2aGpuEnabled || EmuNv2aCaptureForFrame(g_EmuNv2aDebugFrame))
    {
        return false;
    }
    const auto& Surface = g_EmuNv2aSurfaceState;
    const ULONG Host = EmuNv2aInAliasWindow(Surface.colorOffset)
                           ? EmuContiguousHostFromPhysical(Surface.colorOffset)
                           : Surface.colorOffset;
    auto& S = g_EmuNv2aGpuSurface;
    const auto ColorFormat = Surface.format & 0xFu;
    const auto AaMode = (Surface.format >> 12u) & 0xFu;
    // AA1 stores two samples per pixel. Render at logical resolution and
    // keep the guest row stride for the existing scanout resolve.
    const bool Rgb565 = ColorFormat == 3 && AaMode == 0;
    const bool Supported = (ColorFormat == 8 || ColorFormat == 4 || Rgb565) &&
                           Surface.colorPitch == static_cast<ULONG>(Width) * (Rgb565 ? 2u : AaMode == 1 ? 8u : 4u);
    if(Supported && Host && S.Host == Host && S.Width == Width && S.Height >= Height &&
       S.Pitch == Surface.colorPitch && S.Rgb565 == Rgb565)
    {
        return true;
    }
    EmuNv2aFlushGpuSurface();
    unsigned W = 0, H = 0;
    if(!Host || Width <= 0 || Height <= 0 || Width > 4096 || Height > 4096 ||
       !Supported ||
       EmuNv2aPushHostSpan(Host, Surface.colorPitch * Height) != Host ||
       !cxbx::d3d8::HostBackendTargetSize(&W, &H) ||
       static_cast<unsigned>(Width * Height) > W * H * 2)
    {
        return false;
    }
    // Clipping changes between the scene and HUD passes. Resizing the
    // render target on each change would discard the preceding draws.
    if(Width == static_cast<int>(W) && Height < static_cast<int>(H))
    {
        ULONG Size = 0;
        const ULONG Base = EmuContiguousBlockBase(Host, &Size);
        if(Base && cxbx::nv2a::IsScanoutBuffer(Size, Host - Base, Surface.colorPitch, H))
        {
            Height = static_cast<int>(H);
        }
    }
    void* Key = Width == static_cast<int>(W) && Height == static_cast<int>(H)
                    ? nullptr
                    : reinterpret_cast<void*>(Surface.colorOffset);
    if(!cxbx::d3d8::HostBackendSetRenderTarget(Key, Width, Height, nullptr, Key) ||
       !cxbx::d3d8::HostBackendCurrentTargetSize(&W, &H) ||
       Width != static_cast<int>(W) || Height != static_cast<int>(H))
    {
        return false;
    }
    S = { Host, Width, Height, Surface.colorPitch, Rgb565 };
    return true;
}

static void EmuNv2aPresentColorSurface()
{
    if(g_EmuNv2aSurfaceState.colorOffset == 0)
    {
        return;
    }

    if(g_EmuNativeVblank)
    {
        // The synchronous pusher retires flips immediately. Limit native
        // presentation to one per display tick, skipping elapsed intervals.
        using Clock = std::chrono::steady_clock;
        constexpr auto Period = std::chrono::nanoseconds(1'000'000'000 / 60);
        static auto Next = Clock::now();
        const auto Now = Clock::now();
        if(Now < Next)
        {
            const auto Delay = std::chrono::ceil<std::chrono::milliseconds>(Next - Now);
            Sleep(static_cast<DWORD>(Delay.count()));
        }
        Next = Now >= Next + Period ? Now + Period : Next + Period;
    }

    ULONG Base = EmuNv2aResolveDmaBase(g_EmuNv2aSurfaceState.contextDmaColor);
    ULONG Address = Base + g_EmuNv2aSurfaceState.colorOffset;
    if(EmuNv2aHostPointer(Address) == 0 && Base != 0)
    {
        Address = g_EmuNv2aSurfaceState.colorOffset;
    }

    // A native D3D surface can point directly into a tracked host allocation.
    // Masking that pointer as a PCRTC register aliases unrelated guest RAM.
    ULONG blockSize = 0;
    g_EmuNv2aScanoutAddress = EmuContiguousBlockBase(Address, &blockSize) != 0
                                  ? Address
                                  : Address & 0x0FFFFFFF;
    EmuNv2aFlushGpuSurface();
    EmuNv2aResolveAaColorSurface(g_EmuNv2aScanoutAddress);
    EmuNv2aDumpScanout(g_EmuNv2aScanoutAddress);

    // Frame boundary for the draw-debug aids: next frame, draw indices restart.
    g_EmuNv2aDebugFrame++;
    g_EmuNv2aDebugDrawIndex = 0;

    static ULONG FlipLogCount = 0;
    if(FlipLogCount < 8)
    {
        printf("Emu (0x%lX): NV2A flip read=%lu write=%lu modulo=%lu color=0x%.08lX.\n",
               GetCurrentThreadId(),
               static_cast<ULONG>(g_EmuNv2aFlipState.readIndex),
               static_cast<ULONG>(g_EmuNv2aFlipState.writeIndex),
               static_cast<ULONG>(g_EmuNv2aFlipState.modulo),
               g_EmuNv2aScanoutAddress);
        fflush(stdout);
        ++FlipLogCount;
    }
}

static void EmuNv2aTrackAaColorSurface(ULONG Host, ULONG Pitch,
                                       ULONG Width, ULONG Height)
{
    const ULONG AaMode = (g_EmuNv2aSurfaceState.format >> 12) & 0x0F;
    if(AaMode == 0 || Host == 0 || Pitch == 0 || Width == 0 || Height == 0)
    {
        return;
    }

    const ULONG HorizontalSamples = AaMode == 1 || AaMode == 2 ? 2 : 1;
    const ULONG LogicalWidth = Pitch / sizeof(ULONG) / HorizontalSamples;
    if(LogicalWidth == 0)
    {
        return;
    }

    ULONG Base = EmuNv2aResolveDmaBase(g_EmuNv2aSurfaceState.contextDmaColor);
    ULONG Address = Base + g_EmuNv2aSurfaceState.colorOffset;
    if(EmuNv2aHostPointer(Address) == 0 && Base != 0)
    {
        Address = g_EmuNv2aSurfaceState.colorOffset;
    }

    g_EmuNv2aAaColorSurface.Address = Address;
    g_EmuNv2aAaColorSurface.Host = Host;
    g_EmuNv2aAaColorSurface.Pitch = Pitch;
    g_EmuNv2aAaColorSurface.Width = LogicalWidth;
    g_EmuNv2aAaColorSurface.Height = Height;
    g_EmuNv2aAaColorSurface.Mode = AaMode;
    g_EmuNv2aAaColorSurface.Frame = g_EmuNv2aDebugFrame;
    g_EmuNv2aAaColorSurface.Valid = true;
}

static void EmuNv2aResolveAaColorSurface(ULONG DestinationAddress)
{
    const EmuNv2aAaColorSurface& Source = g_EmuNv2aAaColorSurface;
    if(!Source.Valid || Source.Frame != g_EmuNv2aDebugFrame ||
       Source.Address == DestinationAddress)
    {
        return;
    }

    const ULONG DestinationHost = EmuNv2aHostPointer(DestinationAddress);
    ULONG DestinationPitch = g_EmuDisplayPitch;
    if(DestinationPitch == 0)
    {
        DestinationPitch = 640 * sizeof(ULONG);
    }
    const ULONG DestinationWidth = DestinationPitch / sizeof(ULONG);
    const ULONG Height = min(Source.Height, 480ul);
    if(DestinationHost == 0 || Source.Width == 0 || DestinationWidth == 0 ||
       Height == 0)
    {
        return;
    }

    ULONG SourceBlockSize = 0;
    ULONG DestinationBlockSize = 0;
    const ULONG SourceBlock = EmuContiguousBlockBase(Source.Host, &SourceBlockSize);
    const ULONG DestinationBlock =
        EmuContiguousBlockBase(DestinationHost, &DestinationBlockSize);
    const ULONGLONG SourceEnd = static_cast<ULONGLONG>(Source.Host) +
                                static_cast<ULONGLONG>(Source.Pitch) * Height;
    const ULONGLONG DestinationEnd =
        static_cast<ULONGLONG>(DestinationHost) +
        static_cast<ULONGLONG>(DestinationPitch) * 480;
    if(SourceBlock == 0 || DestinationBlock == 0 ||
       SourceEnd > static_cast<ULONGLONG>(SourceBlock) + SourceBlockSize ||
       DestinationEnd > static_cast<ULONGLONG>(DestinationBlock) +
                            DestinationBlockSize)
    {
        return;
    }

    BYTE* Destination = reinterpret_cast<BYTE*>(
        static_cast<uintptr_t>(DestinationHost));
    const BYTE* SourcePixels = reinterpret_cast<const BYTE*>(
        static_cast<uintptr_t>(Source.Host));
    memset(Destination, 0, DestinationPitch * 480);
    cxbx::nv2a::StretchSurfaceRowsNearest(
        reinterpret_cast<const std::uint32_t*>(SourcePixels),
        Source.Pitch / sizeof(ULONG), Source.Width, Height,
        reinterpret_cast<std::uint32_t*>(Destination),
        DestinationPitch / sizeof(ULONG), DestinationWidth);
    static ULONG ResolveLogCount = 0;
    if(ResolveLogCount < 8)
    {
        printf("Emu (0x%lX): NV2A resolved AA%lu color 0x%.08lX "
               "(%lux%lu pitch=%lu) to scanout 0x%.08lX (%lux%lu pitch=%lu).\n",
               GetCurrentThreadId(), Source.Mode, Source.Address,
               Source.Width, Height, Source.Pitch, DestinationAddress,
               DestinationWidth, Height, DestinationPitch);
        fflush(stdout);
        ++ResolveLogCount;
    }
}

// Read the Phase 0 raster gate once. CXBX_NV2A_RASTER=1 turns on the pixel path;
// off by default so the HLE-D3D8 titles and the conformance suite are untouched.
static bool EmuNv2aRasterEnabled()
{
    if(g_bEmuNv2aHleRaster)
    {
        return true;
    }
    if(!g_bEmuNv2aRasterChecked)
    {
        char Buffer[8] = { 0 };
        DWORD Length = GetEnvironmentVariableA("CXBX_NV2A_RASTER", Buffer, sizeof(Buffer));
        g_bEmuNv2aRaster = (Length > 0 && Buffer[0] == '1');
        g_bEmuNv2aRasterChecked = true;
    }
    return g_bEmuNv2aRaster;
}

static void EmuNv2aCopyImage(const cxbx::nv2a::ImageBlitState& State, ULONG Size)
{
    if(!EmuNv2aRasterEnabled())
    {
        return;
    }
    const ULONG RowBytes = (Size & 0xFFFFu) * 4u;
    const ULONG Height = Size >> 16;
    const auto Resolve = [=](const cxbx::nv2a::BlitSurface& Surface, bool Write) -> std::span<BYTE>
    {
        // Context methods have already relocated the handle to RAMIN.
        // Accept an in-memory object or a matching one-way DMA object.
        const auto Dma = g_EmuNv2aDeviceState.DecodeDmaObject(Surface.dma);
        if(!Dma || (Dma->ObjectClass() != 0x3D && Dma->ObjectClass() != (Write ? 3u : 2u)))
        {
            return {};
        }
        const auto Span = cxbx::nv2a::ResolveBlitSpan(
            Surface, Dma->AdjustedAddress(), RowBytes, Height, Dma->limit);
        if(Span.size == 0)
        {
            return {};
        }
        const ULONG Host = EmuNv2aHostPointer(Span.address);
        ULONG BlockSize = 0;
        const ULONG Base = EmuContiguousBlockBase(Host, &BlockSize);
        if(Base == 0 || Span.size > BlockSize || Host - Base > BlockSize - Span.size)
        {
            return {};
        }
        return { reinterpret_cast<BYTE*>(Host), Span.size };
    };
    if(cxbx::nv2a::CopyBlitRows(Resolve(State.source, false), Resolve(State.destination, true),
                                State.source.pitch, State.destination.pitch, RowBytes, Height))
    {
        EmuNv2aInvalidateFrameSamplers();
    }
}

// Total shaded pixels since the last NVPERF window (see the RasterPerfScope in
// EmuNv2aRasterizeDrawArrays). Incremented unconditionally: one add per shaded
// pixel is noise next to the shading itself.
static volatile ULONG g_EmuNv2aShadedPixelCount = 0;

// Shared NVPERF accumulators. Raster and pusher work serialize on the pusher
// thread; MMIO faults and guest dispatcher waits arrive on guest threads, so
// their counters interlock.
extern "C" volatile LONGLONG g_EmuPerfRasterNs = 0;
extern "C" volatile LONGLONG g_EmuPerfPusherNs = 0;
extern "C" volatile LONGLONG g_EmuPerfWaitNs = 0;
extern "C" volatile ULONG g_EmuPerfWaitCalls = 0;
extern "C" volatile ULONG g_EmuPerfPusherRuns = 0;
extern "C" volatile ULONG g_EmuPerfWords = 0;
extern "C" volatile ULONG g_EmuPerfFaults = 0;
extern "C" volatile ULONG g_EmuPerfPacedSatisfies = 0;
extern "C" volatile ULONG g_EmuPerfQuads = 0;
extern "C" volatile ULONG g_EmuPerfP8Spans = 0;
extern "C" volatile ULONG g_EmuPerfTriangles = 0;
extern "C" volatile ULONG g_EmuPerfFlatSpans = 0;
extern "C" volatile ULONG g_EmuPerfSpanPixels = 0;
extern "C" volatile ULONG g_EmuPerfBlockPx = 0;
extern "C" volatile ULONG g_EmuPerfScalarPx = 0;
extern "C" volatile ULONG g_EmuPerfVertices = 0;
extern "C" volatile ULONG g_EmuPerfQuadWRejects = 0;
extern "C" volatile ULONG g_EmuPerfBigDrawLogs = 0;
extern "C" volatile LONGLONG g_EmuPerfFetchNs = 0;
extern "C" volatile LONGLONG g_EmuPerfStepNs = 0;
extern "C" volatile LONGLONG g_EmuPerfMethodNs = 0;
extern "C" volatile LONGLONG g_EmuPerfPresentNs = 0;

static bool EmuNv2aPerfEnabled()
{
    static int Enabled = -1;
    if(Enabled < 0)
    {
        char Buffer[8] = { 0 };
        DWORD Length = GetEnvironmentVariableA("CXBX_NV2A_PERF", Buffer, sizeof(Buffer));
        Enabled = (Length > 0 && Buffer[0] == '1') ? 1 : 0;
    }
    return Enabled == 1;
}

extern "C" bool EmuNv2aPerfEnabledC()
{
    return EmuNv2aPerfEnabled();
}

// Print and reset the shared 5 s window. Called from the pusher scope, which
// serializes with the raster scope on the pusher thread.
static void EmuPerfReportWindow(LARGE_INTEGER Now, LARGE_INTEGER Freq)
{
    static LONGLONG s_WindowStart = 0;
    if(s_WindowStart == 0)
    {
        s_WindowStart = Now.QuadPart;
        return;
    }
    const LONGLONG Window = Now.QuadPart - s_WindowStart;
    if(Window < Freq.QuadPart * 5)
    {
        return;
    }
    const double WallSeconds =
        static_cast<double>(Window) / static_cast<double>(Freq.QuadPart);
    const double RasterSeconds =
        static_cast<double>(g_EmuPerfRasterNs) / 1000000000.0;
    const double PusherSeconds =
        static_cast<double>(g_EmuPerfPusherNs) / 1000000000.0;
    const double WaitSeconds =
        static_cast<double>(g_EmuPerfWaitNs) / 1000000000.0;
    printf("NVPERF| wall=%.1fs raster=%.1fs pusher=%.1fs wait=%.1fs "
           "wait_calls=%lu paced=%lu faults=%lu "
           "pusher_runs=%lu pusher_words=%lu pixels=%lu spanpx=%lu "
           "quads=%lu p8spans=%lu flats=%lu tris=%lu verts=%lu wrej=%lu blockpx=%lu fetch=%.2fs step=%.2fs method=%.2fs present=%.2fs\n",
           WallSeconds, RasterSeconds, PusherSeconds, WaitSeconds,
           g_EmuPerfWaitCalls, g_EmuPerfPacedSatisfies, g_EmuPerfFaults,
           g_EmuPerfPusherRuns, g_EmuPerfWords, g_EmuNv2aShadedPixelCount,
           g_EmuPerfSpanPixels, g_EmuPerfQuads, g_EmuPerfP8Spans, g_EmuPerfFlatSpans,
           g_EmuPerfTriangles, g_EmuPerfVertices, g_EmuPerfQuadWRejects,
           g_EmuPerfBlockPx,
           static_cast<double>(g_EmuPerfFetchNs) / 1000000000.0,
           static_cast<double>(g_EmuPerfStepNs) / 1000000000.0,
           static_cast<double>(g_EmuPerfMethodNs) / 1000000000.0,
           static_cast<double>(g_EmuPerfPresentNs) / 1000000000.0);
    fflush(stdout);
    s_WindowStart = Now.QuadPart;
    g_EmuPerfRasterNs = 0;
    g_EmuPerfPusherNs = 0;
    g_EmuPerfWaitNs = 0;
    g_EmuPerfWaitCalls = 0;
    g_EmuPerfPacedSatisfies = 0;
    g_EmuPerfPusherRuns = 0;
    g_EmuPerfWords = 0;
    g_EmuPerfFaults = 0;
    g_EmuNv2aShadedPixelCount = 0;
    g_EmuPerfSpanPixels = 0;
    g_EmuPerfBlockPx = 0;
    g_EmuPerfFetchNs = 0;
    g_EmuPerfStepNs = 0;
    g_EmuPerfMethodNs = 0;
    g_EmuPerfPresentNs = 0;
    g_EmuPerfQuads = 0;
    g_EmuPerfP8Spans = 0;
    g_EmuPerfFlatSpans = 0;
    g_EmuPerfTriangles = 0;
    g_EmuPerfVertices = 0;
    g_EmuPerfQuadWRejects = 0;
    g_EmuPerfBigDrawLogs = 0;
}

static void EmuNv2aClearSurface(ULONG Flags)
{
    if(!EmuNv2aRasterEnabled())
    {
        return;
    }

    const ULONG BeginOp =
        static_cast<ULONG>(g_EmuNv2aDrawState.beginOp);
    if(!EmuNv2aDrawGate("clear", BeginOp, 0))
    {
        return;
    }

    int ColorPitchB = static_cast<int>(g_EmuNv2aSurfaceState.colorPitch);
    if(ColorPitchB <= 0)
    {
        ColorPitchB = 640 * 4;
    }
    const ULONG AaMode = (g_EmuNv2aSurfaceState.format >> 12) & 0x0Fu;
    const int HorizontalSamples = AaMode == 1 || AaMode == 2 ? 2 : 1;
    const bool Rgb565 = (g_EmuNv2aSurfaceState.format & 0xFu) == 3 && AaMode == 0;
    const int Width = ColorPitchB / (Rgb565 ? 2 : 4) / HorizontalSamples;
    int Height = static_cast<int>(g_EmuNv2aSurfaceState.clipY +
                                  g_EmuNv2aSurfaceState.clipHeight);
    if(Height <= 0 || Height > 4096)
    {
        Height = 480;
    }

    const int ClearMinX = static_cast<int>(g_EmuNv2aSurfaceState.clearRectHorizontal & 0xFFFF);
    const int ClearMaxX =
        static_cast<int>((g_EmuNv2aSurfaceState.clearRectHorizontal >> 16) & 0xFFFF);
    const int ClearMinY = static_cast<int>(g_EmuNv2aSurfaceState.clearRectVertical & 0xFFFF);
    const int ClearMaxY =
        static_cast<int>((g_EmuNv2aSurfaceState.clearRectVertical >> 16) & 0xFFFF);
    if(Width <= 0 || ClearMaxX < ClearMinX || ClearMaxY < ClearMinY)
    {
        return;
    }

    const cxbx::nv2a::RasterBounds SurfaceClip = {
        g_EmuNv2aSurfaceState.clipWidth != 0
            ? min(static_cast<int>(g_EmuNv2aSurfaceState.clipX), Width)
            : 0,
        g_EmuNv2aSurfaceState.clipHeight != 0
            ? min(static_cast<int>(g_EmuNv2aSurfaceState.clipY), Height)
            : 0,
        g_EmuNv2aSurfaceState.clipWidth != 0
            ? min(static_cast<int>(g_EmuNv2aSurfaceState.clipX +
                                   g_EmuNv2aSurfaceState.clipWidth),
                  Width)
            : Width,
        g_EmuNv2aSurfaceState.clipHeight != 0
            ? min(static_cast<int>(g_EmuNv2aSurfaceState.clipY +
                                   g_EmuNv2aSurfaceState.clipHeight),
                  Height)
            : Height,
    };
    const cxbx::nv2a::RasterBounds ClearBounds =
        cxbx::nv2a::IntersectRasterBounds(
            { ClearMinX, ClearMinY, ClearMaxX + 1, ClearMaxY + 1 }, SurfaceClip);
    if(ClearBounds.Empty())
    {
        return;
    }
    const int MinX = ClearBounds.minX;
    const int MinY = ClearBounds.minY;
    const int MaxX = ClearBounds.maxX - 1;
    const int MaxY = ClearBounds.maxY - 1;

    const bool GpuTarget = EmuNv2aGpuTarget(Width, Height);
    if(GpuTarget)
    {
        // A clear can precede the first draw after switching from scanout.
        g_EmuNv2aGpuSurface.ClearMirrored = false;
        cxbx::d3d8::HostBackendSetViewport(0, 0, static_cast<float>(Width), static_cast<float>(Height));
        const int Rect[4] = { MinX, MinY, MaxX + 1, MaxY + 1 };
        const ULONG Z = g_EmuNv2aSurfaceState.zStencilClearValue;
        const float Depth = g_EmuNv2aSurfaceState.zetaFormat == 2 ? (Z >> 8) / 16777215.0f : (Z & 0xFFFF) / 65535.0f;
        cxbx::d3d8::HostBackendClear(((Flags & 0xF0) ? 1 : 0) | ((Flags & 3) << 1),
                                     g_EmuNv2aSurfaceState.colorClearValue, Depth,
                                     Z & 255, Rect, 1);
    }
    ULONG ColorHost = 0;
    if((Flags & 0xF0) != 0 && g_EmuNv2aSurfaceState.colorOffset != 0)
    {
        ULONG Base = EmuNv2aResolveDmaBase(g_EmuNv2aSurfaceState.contextDmaColor);
        ColorHost = EmuNv2aHostPointer(Base + g_EmuNv2aSurfaceState.colorOffset);
        if(ColorHost == 0 && Base != 0)
        {
            ColorHost = EmuNv2aHostPointer(g_EmuNv2aSurfaceState.colorOffset);
        }
    }

    ULONG ZetaHost = 0;
    if((Flags & 0x03) != 0 && g_EmuNv2aSurfaceState.zetaOffset != 0 &&
       g_EmuNv2aSurfaceState.zetaFormat != 0)
    {
        ULONG Base = EmuNv2aResolveDmaBase(g_EmuNv2aSurfaceState.contextDmaZeta);
        ZetaHost = EmuNv2aHostPointer(Base + g_EmuNv2aSurfaceState.zetaOffset);
        if(ZetaHost == 0 && Base != 0)
        {
            ZetaHost = EmuNv2aHostPointer(g_EmuNv2aSurfaceState.zetaOffset);
        }
    }

    __try
    {
        if(ColorHost != 0)
        {
            ULONG Mask = 0;
            if((Flags & 0x10) != 0)
            {
                Mask |= 0x00FF0000;
            }
            if((Flags & 0x20) != 0)
            {
                Mask |= 0x0000FF00;
            }
            if((Flags & 0x40) != 0)
            {
                Mask |= 0x000000FF;
            }
            if((Flags & 0x80) != 0)
            {
                Mask |= 0xFF000000;
            }
            ULONG* Color = reinterpret_cast<ULONG*>(static_cast<uintptr_t>(ColorHost));
            int Pitch = ColorPitchB / 4;
            for(int Y = MinY; Y <= MaxY; ++Y)
            {
                for(int X = MinX; X <= MaxX; ++X)
                {
                    if(Rgb565)
                    {
                        auto& Pixel = reinterpret_cast<WORD*>(Color)[Y * (ColorPitchB / 2) + X];
                        const WORD Bits = cxbx::nv2a::PackRgb565(Mask);
                        Pixel = (Pixel & ~Bits) | (cxbx::nv2a::PackRgb565(g_EmuNv2aSurfaceState.colorClearValue) & Bits);
                    }
                    else
                    {
                        ULONG& Pixel = Color[Y * Pitch + X];
                        Pixel = (Pixel & ~Mask) | (g_EmuNv2aSurfaceState.colorClearValue & Mask);
                    }
                }
            }
            // A complete color clear is already visible to the guest. Keep
            // the GPU clear for subsequent rendering, but avoid a synchronous
            // readback if the next command switches to another surface.
            if(GpuTarget && ColorHost == g_EmuNv2aGpuSurface.Host && Mask == 0xFFFFFFFFu &&
               MinX == 0 && MinY == 0 && MaxX + 1 == Width && MaxY + 1 == Height)
            {
                g_EmuNv2aGpuSurface.ClearMirrored = true;
            }
        }

        if(ZetaHost != 0)
        {
            int PitchB = static_cast<int>(g_EmuNv2aSurfaceState.zetaPitch);
            if(g_EmuNv2aSurfaceState.zetaFormat == 2)
            {
                if(PitchB <= 0)
                {
                    PitchB = Width * 4;
                }
                ULONG* Zeta = reinterpret_cast<ULONG*>(static_cast<uintptr_t>(ZetaHost));
                int Pitch = PitchB / 4;
                ULONG Mask = ((Flags & 0x01) != 0 ? 0xFFFFFF00 : 0) |
                             ((Flags & 0x02) != 0 ? 0x000000FF : 0);
                for(int Y = MinY; Y <= MaxY; ++Y)
                {
                    for(int X = MinX; X <= MaxX; ++X)
                    {
                        ULONG& Pixel = Zeta[Y * Pitch + X];
                        Pixel = (Pixel & ~Mask) | (g_EmuNv2aSurfaceState.zStencilClearValue & Mask);
                    }
                }
            }
            else if(g_EmuNv2aSurfaceState.zetaFormat == 1 && (Flags & 0x01) != 0)
            {
                if(PitchB <= 0)
                {
                    PitchB = Width * 2;
                }
                unsigned short* Zeta = reinterpret_cast<unsigned short*>(static_cast<uintptr_t>(ZetaHost));
                int Pitch = PitchB / 2;
                unsigned short Value = static_cast<unsigned short>(g_EmuNv2aSurfaceState.zStencilClearValue);
                for(int Y = MinY; Y <= MaxY; ++Y)
                {
                    for(int X = MinX; X <= MaxX; ++X)
                    {
                        Zeta[Y * Pitch + X] = Value;
                    }
                }
            }
        }
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        printf("Emu (0x%lX): NV2A clear fault color=0x%.08lX zeta=0x%.08lX.\n",
               GetCurrentThreadId(), ColorHost, ZetaHost);
        fflush(stdout);
    }

    EmuNv2aTrackAaColorSurface(ColorHost, ColorPitchB, Width, Height);
    EmuNv2aDrawPost(
        "clear", BeginOp, 0, ColorHost, ColorPitchB, Width, Height);

    static ULONG ClearLogCount = 0;
    if(ClearLogCount < 8)
    {
        printf("Emu (0x%lX): NV2A clear flags=0x%.02lX rect=(%d,%d)-(%d,%d) color=0x%.08lX@0x%.08lX zeta=0x%.08lX@0x%.08lX fmt=%lu.\n",
               GetCurrentThreadId(), Flags, MinX, MinY, MaxX, MaxY,
               static_cast<ULONG>(g_EmuNv2aSurfaceState.colorClearValue),
               ColorHost,
               static_cast<ULONG>(
                   g_EmuNv2aSurfaceState.zStencilClearValue),
               ZetaHost,
               static_cast<ULONG>(g_EmuNv2aSurfaceState.zetaFormat));
        fflush(stdout);
        ++ClearLogCount;
    }
}

extern "C" void EmuNv2aEnableHleRaster()
{
    g_bEmuNv2aHleRaster = true;
}

using EmuNv2aVertexAttributeScratchRow =
    BYTE[cxbx::nv2a::PgraphImmediateVertexAttributeStride];

struct EmuNv2aVertexAttributeMemoryContext
{
    std::span<const BYTE> InlineData;
    ULONG VertexBase;
    EmuNv2aVertexAttributeScratchRow* AttributeScratch;
};

static ULONG EmuNv2aResolveVertexAttributeHost(
    const EmuNv2aVertexAttributeMemoryContext& Context,
    ULONG Attribute,
    const cxbx::nv2a::PgraphVertexAttributeFetchRequest& FetchRequest)
{
    if(!FetchRequest.fetchOffset.valid)
    {
        return 0;
    }
    if(FetchRequest.source !=
       cxbx::nv2a::PgraphVertexFetchSource::VertexArray)
    {
        return 0;
    }

    const ULONGLONG AddressValue =
        static_cast<ULONGLONG>(Context.VertexBase) +
        FetchRequest.fetchOffset.relativeByteOffset;
    if(AddressValue > (std::numeric_limits<ULONG>::max)())
    {
        return 0;
    }
    const ULONG Address = static_cast<ULONG>(AddressValue);
    const auto& ByteSpan = FetchRequest.accessPlan.byteSpan;
    const ULONG Host = EmuNv2aHostPointer(Address);
    if(Host != 0)
    {
        if(ByteSpan.captureByteCount != 0 && EmuNv2aCaptureForFrame(g_EmuNv2aDebugFrame) &&
           EmuTryReadHost(
               Host, Context.AttributeScratch[Attribute],
               ByteSpan.captureByteCount))
        {
            const ULONG CaptureAddress =
                EmuIsPhysicalMapAddress(Address)
                    ? Address
                    : EmuPhysicalMapBase +
                          (Address & EmuPhysicalRamMirrorMask);
            EmuNv2aCaptureMemory(
                CaptureAddress, Context.AttributeScratch[Attribute],
                ByteSpan.captureByteCount);
        }
        return Host;
    }

    const ULONG PhysicalAddress =
        EmuIsPhysicalMapAddress(Address)
            ? Address
            : EmuPhysicalMapBase +
                  (Address & EmuPhysicalRamMirrorMask);
    if(ByteSpan.stagingByteCount != 0 &&
       EmuReadPhysicalMapBlock(
           PhysicalAddress, Context.AttributeScratch[Attribute],
           ByteSpan.stagingByteCount))
    {
        return static_cast<ULONG>(reinterpret_cast<uintptr_t>(
            Context.AttributeScratch[Attribute]));
    }
    return 0;
}

static void EmuNv2aReadHostVertexComponents(
    ULONG HostAddress, std::uint32_t ComponentMask,
    cxbx::nv2a::PgraphVertexAttributeBytes& Bytes)
{
    if(HostAddress == 0)
    {
        return;
    }

    for(std::uint32_t Component = 0;
        Component < cxbx::nv2a::PgraphVertexAttributeComponentCount;
        ++Component)
    {
        if((ComponentMask & (1u << Component)) == 0)
        {
            continue;
        }

        static_cast<void>(EmuTryReadHost(
            HostAddress + Component * sizeof(std::uint32_t),
            Bytes.data() + Component * sizeof(std::uint32_t),
            sizeof(std::uint32_t)));
    }
}

struct EmuNv2aVertexAttributeReadResult
{
    bool Valid;
    cxbx::nv2a::PgraphVertexAttributeBytes Bytes;
};

static EmuNv2aVertexAttributeReadResult
EmuNv2aReadVertexAttribute(
    const EmuNv2aVertexAttributeMemoryContext& Context,
    ULONG Attribute,
    const cxbx::nv2a::PgraphVertexAttributeFetchRequest& FetchRequest)
{
    // Inline words already belong to this draw. Only guest arrays need
    // address translation and a guarded host read for every component.
    if(FetchRequest.source == cxbx::nv2a::PgraphVertexFetchSource::Inline)
    {
        EmuNv2aVertexAttributeReadResult Inline{};
        Inline.Valid = cxbx::nv2a::ReadInlineVertexAttribute(
            Context.InlineData, FetchRequest, Inline.Bytes);
        return Inline;
    }
    // Copy dense components only when the complete span belongs to a
    // tracked contiguous allocation. Keep the fault-tolerant component
    // reads for partial spans, physical shadow memory and capture.
    const auto Mask = FetchRequest.accessPlan.readPlan.componentMask;
    if(FetchRequest.source == cxbx::nv2a::PgraphVertexFetchSource::VertexArray &&
       FetchRequest.fetchOffset.valid && Mask && (Mask & (Mask + 1)) == 0 &&
       !EmuNv2aCaptureForFrame(g_EmuNv2aDebugFrame))
    {
        const ULONGLONG Address = static_cast<ULONGLONG>(Context.VertexBase) +
                                  FetchRequest.fetchOffset.relativeByteOffset;
        const ULONG Size = std::popcount(Mask) * sizeof(std::uint32_t);
        if(Address <= MAXDWORD && Size <= cxbx::nv2a::PgraphVertexAttributeBytes{}.size())
        {
            const ULONG Host = EmuNv2aPushHostSpan(static_cast<ULONG>(Address), Size);
            if(Host)
            {
                EmuNv2aVertexAttributeReadResult Result = {
                    true,
                    cxbx::nv2a::InitializePgraphVertexAttributeBytes(
                        FetchRequest.accessPlan.readPlan),
                };
                memcpy(Result.Bytes.data(), reinterpret_cast<const void*>(Host), Size);
                return Result;
            }
        }
    }
    const ULONG HostAddress = EmuNv2aResolveVertexAttributeHost(
        Context, Attribute, FetchRequest);
    if(HostAddress == 0)
    {
        return {};
    }

    EmuNv2aVertexAttributeReadResult Result = {
        true,
        cxbx::nv2a::InitializePgraphVertexAttributeBytes(
            FetchRequest.accessPlan.readPlan),
    };
    EmuNv2aReadHostVertexComponents(
        HostAddress,
        FetchRequest.accessPlan.readPlan.componentMask,
        Result.Bytes);
    return Result;
}

struct EmuNv2aVertexProgramAttributeCollection
{
    cxbx::nv2a::PgraphVertexAttributeValues Values;
    std::uint32_t SuppliedAttributeMask;
};

static EmuNv2aVertexProgramAttributeCollection
EmuNv2aCollectVertexProgramAttributes(
    const EmuNv2aVertexAttributeMemoryContext& Context,
    const cxbx::nv2a::PgraphVertexFetchPlan& FetchPlan,
    std::uint32_t VertexIndex)
{
    EmuNv2aVertexProgramAttributeCollection Result{};
    for(ULONG Attribute = 0;
        Attribute < cxbx::nv2a::PgraphVertexAttributeCount;
        ++Attribute)
    {
        const auto& Fetch = FetchPlan.attributes[Attribute];
        const ULONG Stride = static_cast<ULONG>(Fetch.stride);
        const ULONG Size =
            static_cast<ULONG>(Fetch.componentCount);
        if(Stride == 0 || Size == 0)
        {
            continue;
        }

        const auto FetchRequest =
            cxbx::nv2a::BuildPgraphVertexAttributeFetchRequest(
                Fetch, VertexIndex,
                cxbx::nv2a::PgraphVertexAttributeReadPurpose::
                    VertexProgram);
        const auto AttributeRead =
            EmuNv2aReadVertexAttribute(
                Context, Attribute, FetchRequest);
        if(!AttributeRead.Valid)
        {
            continue;
        }

        Result.Values[Attribute] =
            cxbx::nv2a::DecodePgraphVertexAttribute(
                Fetch, AttributeRead.Bytes);
        Result.SuppliedAttributeMask |= 1u << Attribute;
    }
    return Result;
}

struct EmuNv2aFixedFunctionAttributeCollection
{
    cxbx::nv2a::PgraphVertexAttributeValues Values;
    std::uint32_t SuppliedAttributeMask;
    bool PositionValid;
};

static EmuNv2aFixedFunctionAttributeCollection
EmuNv2aCollectFixedFunctionAttributes(
    const EmuNv2aVertexAttributeMemoryContext& Context,
    const cxbx::nv2a::PgraphVertexFetchPlan& FetchPlan,
    std::uint32_t VertexIndex)
{
    EmuNv2aFixedFunctionAttributeCollection Result{};
    const auto& PositionFetch =
        FetchPlan
            .attributes[cxbx::nv2a::PgraphVertexPositionAttribute];
    const auto PositionFetchRequest =
        cxbx::nv2a::BuildPgraphVertexAttributeFetchRequest(
            PositionFetch, VertexIndex,
            cxbx::nv2a::PgraphVertexAttributeReadPurpose::
                FixedPosition);
    const auto PositionRead =
        EmuNv2aReadVertexAttribute(
            Context,
            cxbx::nv2a::PgraphVertexPositionAttribute,
            PositionFetchRequest);
    if(!PositionRead.Valid)
    {
        return Result;
    }

    Result.Values[cxbx::nv2a::PgraphVertexPositionAttribute] =
        cxbx::nv2a::DecodePgraphFloatVertexAttribute(
            PositionRead.Bytes,
            PositionFetchRequest.accessPlan.readPlan.decodeComponentCount);
    Result.SuppliedAttributeMask |=
        1u << cxbx::nv2a::PgraphVertexPositionAttribute;
    Result.PositionValid = true;

    const auto& DiffuseFetch =
        FetchPlan
            .attributes[cxbx::nv2a::PgraphVertexDiffuseAttribute];
    // The XDK programs the stream stride even for disabled arrays.
    // A zero component count must never trigger a read from offset zero.
    if(DiffuseFetch.stride != 0 && DiffuseFetch.componentCount != 0)
    {
        const auto DiffuseFetchRequest =
            cxbx::nv2a::BuildPgraphVertexAttributeFetchRequest(
                DiffuseFetch, VertexIndex,
                cxbx::nv2a::PgraphVertexAttributeReadPurpose::
                    FixedDiffuse);
        const auto DiffuseRead =
            EmuNv2aReadVertexAttribute(
                Context,
                cxbx::nv2a::PgraphVertexDiffuseAttribute,
                DiffuseFetchRequest);
        if(DiffuseRead.Valid)
        {
            if(DiffuseFetch.type == 2u /* TYPE_F, float4 RGBA */)
            {
                Result.Values[cxbx::nv2a::PgraphVertexDiffuseAttribute] =
                    cxbx::nv2a::DecodePgraphFloatVertexAttribute(
                        DiffuseRead.Bytes,
                        DiffuseFetchRequest.accessPlan.readPlan
                            .decodeComponentCount);
            }
            else
            {
                Result.Values[cxbx::nv2a::PgraphVertexDiffuseAttribute] =
                    cxbx::nv2a::
                        DecodePgraphPackedColorVertexAttribute(
                            DiffuseRead.Bytes);
            }
            Result.SuppliedAttributeMask |=
                1u << cxbx::nv2a::PgraphVertexDiffuseAttribute;
        }
    }

    for(ULONG Stage = 0;
        Stage < EmuNv2aTextureStageCount; ++Stage)
    {
        const std::uint32_t TextureAttribute =
            cxbx::nv2a::PgraphVertexTexcoord0Attribute + Stage;
        const auto& TextureFetch =
            FetchPlan.attributes[TextureAttribute];
        if(TextureFetch.stride == 0 || TextureFetch.componentCount == 0)
        {
            continue;
        }

        const auto TextureFetchRequest =
            cxbx::nv2a::BuildPgraphVertexAttributeFetchRequest(
                TextureFetch, VertexIndex,
                cxbx::nv2a::PgraphVertexAttributeReadPurpose::
                    FixedTexture);
        const auto TextureRead =
            EmuNv2aReadVertexAttribute(
                Context, TextureAttribute,
                TextureFetchRequest);
        if(!TextureRead.Valid)
        {
            continue;
        }

        Result.Values[TextureAttribute] =
            cxbx::nv2a::DecodePgraphFloatVertexAttribute(
                TextureRead.Bytes,
                TextureFetchRequest.accessPlan.readPlan
                    .decodeComponentCount);
        Result.SuppliedAttributeMask |=
            1u << TextureAttribute;
    }
    return Result;
}

static ULONG EmuNv2aClampByte(float v)
{
    if(v <= 0.0f) return 0;
    if(v >= 255.0f) return 255;
    return (ULONG)(v + 0.5f);
}

struct EmuNv2aRasterVertex
{
    cxbx::nv2a::PgraphVertexComponents Position =
        cxbx::nv2a::PgraphDefaultVertexComponents;
    cxbx::nv2a::PgraphVertexComponents HomogeneousPosition =
        cxbx::nv2a::PgraphDefaultVertexComponents;
    std::array<float, EmuNv2aTextureStageCount> TextureU{};
    std::array<float, EmuNv2aTextureStageCount> TextureV{};
    std::array<float, EmuNv2aTextureStageCount> TextureQ{};
    float InverseW = 1.0f;
    ULONG DiffuseColor = 0xFFFFFFFF;
    ULONG SecondaryColor = 0;
};

static EmuNv2aRasterVertex
EmuNv2aBuildVertexProgramRasterVertex(
    const XTL::VshDiagnostics::VertexShaderOutput& VertexProgram, bool AnySamplerReady)
{
    EmuNv2aRasterVertex Result{};
    // Vertex-program output is screen space: Kelvin folds the viewport
    // transform into the program's own composite-matrix constants (the XDK
    // D3D8 driver's generated programs do exactly this, and nxdk's pbkit
    // samples upload a viewport matrix as constants without ever touching the
    // viewport registers). The NV2A viewport scale/offset registers apply to
    // the fixed-function path only; xemu's hardware-faithful epilogue
    // likewise rescales oPos by the surface size and never reads them. Do not
    // transform programmable output again -- doing so pushed every draw
    // thousands of pixels off-surface.
    const float W = VertexProgram.position[3];
    const bool DegenerateW = !(W > 1e-6f || W < -1e-6f);
    Result.Position[0] = VertexProgram.position[0];
    Result.Position[1] = VertexProgram.position[1];
    Result.Position[2] = VertexProgram.position[2];
    std::copy_n(VertexProgram.position, 4, Result.HomogeneousPosition.begin());
    Result.InverseW = DegenerateW ? 1.0f : 1.0f / W;
    // The rasterizer's homogeneous-w guard rejects primitives at or behind
    // the camera plane; a degenerate w (2D overlays submit rhw = 0) becomes a
    // neutral w so the primitive still rasterizes.
    Result.Position[3] =
        cxbx::nv2a::NeutralizeDegenerateScreenSpaceW(W);
    const auto& Colors = VertexProgram.colors;
    Result.DiffuseColor = (EmuNv2aClampByte(Colors[3] * 255.0f) << 24u) |
                          (EmuNv2aClampByte(Colors[0] * 255.0f) << 16u) |
                          (EmuNv2aClampByte(Colors[1] * 255.0f) << 8u) |
                          EmuNv2aClampByte(Colors[2] * 255.0f);
    if(AnySamplerReady && Result.DiffuseColor == 0xFF000000)
    {
        // XDK passthrough programs often leave oD0 unwritten because
        // their combiner selects texture registers directly.
        Result.DiffuseColor = 0xFFFFFFFF;
    }
    Result.SecondaryColor = (EmuNv2aClampByte(Colors[7] * 255.0f) << 24) |
                            (EmuNv2aClampByte(Colors[4] * 255.0f) << 16) |
                            (EmuNv2aClampByte(Colors[5] * 255.0f) << 8) |
                            EmuNv2aClampByte(Colors[6] * 255.0f);
    for(ULONG Stage = 0; Stage < EmuNv2aTextureStageCount; ++Stage)
    {
        const ULONG FirstComponent =
            Stage *
            cxbx::nv2a::PgraphVertexAttributeComponentCount;
        Result.TextureU[Stage] =
            VertexProgram.texCoords[FirstComponent];
        Result.TextureV[Stage] =
            VertexProgram.texCoords[FirstComponent + 1];
        Result.TextureQ[Stage] =
            VertexProgram.texCoords[FirstComponent + 3];
    }
    return Result;
}

static EmuNv2aRasterVertex
EmuNv2aBuildFixedFunctionRasterVertex(
    const cxbx::nv2a::PgraphFixedFunctionVertexInput& Input,
    const cxbx::nv2a::PgraphTransformState& TransformState)
{
    const cxbx::nv2a::PgraphFixedFunctionTransformInput
        TransformInput{ Input.position, g_EmuViewportScaleBakedIn };
    const cxbx::nv2a::PgraphFixedFunctionTransformResult Transform =
        cxbx::nv2a::TransformPgraphFixedFunctionPosition(
            TransformState, TransformInput);

    EmuNv2aRasterVertex Result{};
    Result.Position[0] = Transform.screenPosition[0];
    Result.Position[1] = Transform.screenPosition[1];
    Result.Position[2] = Transform.screenPosition[2];
    Result.Position[3] = Transform.homogeneousPosition[3];
    Result.HomogeneousPosition = Transform.homogeneousPosition;
    Result.InverseW = Transform.inverseW;
    Result.DiffuseColor = Input.diffuseColor;
    for(ULONG Stage = 0; Stage < EmuNv2aTextureStageCount; ++Stage)
    {
        Result.TextureU[Stage] =
            Input.textureCoordinates[Stage][0];
        Result.TextureV[Stage] =
            Input.textureCoordinates[Stage][1];
        Result.TextureQ[Stage] =
            Input.textureCoordinates[Stage][3];
    }
    return Result;
}

using EmuNv2aTextureModes =
    std::array<ULONG, EmuNv2aTextureStageCount>;

struct EmuNv2aRasterTextureProjection
{
    std::array<
        cxbx::nv2a::ProjectedTextureCoordinates,
        EmuNv2aTextureStageCount>
        Stages{};
};

static EmuNv2aRasterTextureProjection
EmuNv2aProjectRasterVertexTextures(
    const EmuNv2aRasterVertex& Vertex,
    const EmuNv2aTextureModes& TextureModes)
{
    EmuNv2aRasterTextureProjection Result{};
    for(ULONG Stage = 0; Stage < EmuNv2aTextureStageCount; ++Stage)
    {
        if(TextureModes[Stage] == 1u)
        {
            Result.Stages[Stage] =
                cxbx::nv2a::ProjectTexture2D(
                    Vertex.TextureU[Stage],
                    Vertex.TextureV[Stage],
                    Vertex.TextureQ[Stage],
                    Vertex.InverseW);
        }
        else
        {
            Result.Stages[Stage] = {
                Vertex.TextureU[Stage],
                Vertex.TextureV[Stage],
                Vertex.InverseW
            };
        }
    }
    return Result;
}

struct EmuNv2aRasterVertexStorage
{
    std::vector<float> X, Y, Z, W;
    std::array<std::vector<float>, EmuNv2aTextureStageCount> TextureU;
    std::array<std::vector<float>, EmuNv2aTextureStageCount> TextureV;
    std::array<std::vector<float>, EmuNv2aTextureStageCount> TextureInverseW;
    std::vector<ULONG> DiffuseColor, SecondaryColor;

    // Inline arrays can span many packets in a single BEGIN/END. Grow
    // before lending pointers to the workers and retain the high-water size.
    void EnsureSize(std::size_t Count)
    {
        if(Count <= X.size())
        {
            return;
        }
        Y.resize(Count);
        Z.resize(Count);
        W.resize(Count);
        DiffuseColor.resize(Count);
        SecondaryColor.resize(Count);
        for(ULONG Stage = 0; Stage < EmuNv2aTextureStageCount; ++Stage)
        {
            TextureU[Stage].resize(Count);
            TextureV[Stage].resize(Count);
            TextureInverseW[Stage].resize(Count);
        }
        X.resize(Count);
    }
};

static void EmuNv2aCommitRasterVertex(
    EmuNv2aRasterVertexStorage& Storage,
    std::size_t Index,
    const EmuNv2aRasterVertex& Vertex,
    const EmuNv2aRasterTextureProjection& TextureProjection)
{
    Storage.W[Index] = Vertex.Position[3];
    Storage.X[Index] = Vertex.Position[0];
    Storage.Y[Index] = Vertex.Position[1];
    Storage.Z[Index] = Vertex.Position[2];
    for(ULONG Stage = 0; Stage < EmuNv2aTextureStageCount; ++Stage)
    {
        Storage.TextureU[Stage][Index] =
            TextureProjection.Stages[Stage].u;
        Storage.TextureV[Stage][Index] =
            TextureProjection.Stages[Stage].v;
        Storage.TextureInverseW[Stage][Index] =
            TextureProjection
                .Stages[Stage]
                .interpolationWeight;
    }
    Storage.DiffuseColor[Index] = Vertex.DiffuseColor;
    Storage.SecondaryColor[Index] = Vertex.SecondaryColor;
}

// Where the current draw's pixels land: color surface + optional bound depth
// (zeta) surface and the depth-test state. Populated once per DRAW_ARRAYS.
struct EmuNv2aRasterTarget
{
    ULONG* Color;
    int PitchPx;
    int Width;
    int Height;
    int ClipMinX;
    int ClipMinY;
    int ScissorTop; // Original row seed before partitioning.
    int ClipMaxX;
    int ClipMaxY;
    void* Depth; // NULL when neither depth nor stencil is active this draw
    int DepthPitchB;
    ULONG DepthFormat; // 1=Z16, 2=Z24S8
    ULONG DepthFunc;   // NV097_SET_DEPTH_FUNC value (0x200..0x207)
    bool DepthTest;
    bool DepthWrite;
    const EmuNv2aSampler* Sampler[EmuNv2aTextureStageCount];
    bool BlendEnable;
    ULONG BlendSFactor, BlendDFactor, BlendEquation;
    bool AlphaTest;
    ULONG AlphaFunc, AlphaRef;
    ULONG CombinerControl;
    ULONG CombinerColorIcw, CombinerAlphaIcw;
    ULONG CombinerColorOcw, CombinerAlphaOcw;
    ULONG CombinerFactor0, CombinerFactor1;
    ULONG CombinerMode;
    const ULONG* SecondaryColor;
    ULONG FinalCombinerCw0, FinalCombinerCw1;
    bool FinalCombiner;
    bool StencilTest;
    ULONG StencilFunc, StencilRef, StencilFuncMask, StencilMask;
    ULONG StencilOpFail, StencilOpZFail, StencilOpZPass;
    // Each fill worker has its own target copy. Merge counters after joining.
    mutable ULONG ShadedPixels;
    mutable ULONG BlockPixels;
};

struct EmuNv2aTextureCoordinateArrays
{
    const float* U[EmuNv2aTextureStageCount];
    const float* V[EmuNv2aTextureStageCount];
    const float* InverseW[EmuNv2aTextureStageCount];
};

enum EmuNv2aCombinerMode : ULONG
{
    EmuNv2aCombinerGeneric,
    EmuNv2aCombinerDiffuse,
    EmuNv2aCombinerTexture,
    EmuNv2aCombinerModulate,
    EmuNv2aCombinerModulate2X,
    EmuNv2aCombinerSpecularModulate,
    EmuNv2aCombinerMaskedModulate,
};

// The blend factor for one channel (all normalized 0..1). SRC/DST_COLOR use the
// channel's own value; SRC/DST_ALPHA use the alpha; the CONSTANT_* factors are
// approximated as ONE (blend color is rarely used by titles).
static float EmuNv2aBlendFactor(ULONG Factor, float ChanSrc, float ChanDst, float Sa, float Da)
{
    switch(Factor)
    {
        case 0x0000: return 0.0f;           // ZERO
        case 0x0001: return 1.0f;           // ONE
        case 0x0300: return ChanSrc;        // SRC_COLOR
        case 0x0301: return 1.0f - ChanSrc; // ONE_MINUS_SRC_COLOR
        case 0x0302: return Sa;             // SRC_ALPHA
        case 0x0303: return 1.0f - Sa;      // ONE_MINUS_SRC_ALPHA
        case 0x0304: return Da;             // DST_ALPHA
        case 0x0305: return 1.0f - Da;      // ONE_MINUS_DST_ALPHA
        case 0x0306: return ChanDst;        // DST_COLOR
        case 0x0307: return 1.0f - ChanDst; // ONE_MINUS_DST_COLOR
        case 0x0308:
        {
            float m = Sa < 1.0f - Da ? Sa : 1.0f - Da;
            return m;
        } // SRC_ALPHA_SATURATE
        default: return 1.0f;
    }
}

static ULONG EmuNv2aBlendChannel(ULONG Eq, float S, float D)
{
    float R;
    switch(Eq)
    {
        case 0x800A: R = S - D; break;         // FUNC_SUBTRACT
        case 0x800B: R = D - S; break;         // FUNC_REVERSE_SUBTRACT
        case 0x8007: R = S < D ? S : D; break; // MIN (of the pre-factored terms)
        case 0x8008: R = S > D ? S : D; break; // MAX
        default: R = S + D; break;             // FUNC_ADD
    }
    if(R <= 0.0f) return 0;
    if(R >= 1.0f) return 255;
    return (ULONG)(R * 255.0f + 0.5f);
}

// Blend a source pixel over the destination per the programmed factors/equation.
static ULONG EmuNv2aBlend(ULONG Src, ULONG Dst, ULONG Sf, ULONG Df, ULONG Eq)
{
    if(Sf == 0x0302 && Df == 0x0303 && Eq == 0x8006)
    {
        return cxbx::nv2a::BlendSourceAlpha(Src, Dst);
    }

    float sa = ((Src >> 24) & 0xFF) / 255.0f, sr = ((Src >> 16) & 0xFF) / 255.0f;
    float sg = ((Src >> 8) & 0xFF) / 255.0f, sb = (Src & 0xFF) / 255.0f;
    float da = ((Dst >> 24) & 0xFF) / 255.0f, dr = ((Dst >> 16) & 0xFF) / 255.0f;
    float dg = ((Dst >> 8) & 0xFF) / 255.0f, db = (Dst & 0xFF) / 255.0f;

    ULONG A = EmuNv2aBlendChannel(Eq, sa * EmuNv2aBlendFactor(Sf, sa, da, sa, da),
                                  da * EmuNv2aBlendFactor(Df, sa, da, sa, da));
    ULONG R = EmuNv2aBlendChannel(Eq, sr * EmuNv2aBlendFactor(Sf, sr, dr, sa, da),
                                  dr * EmuNv2aBlendFactor(Df, sr, dr, sa, da));
    ULONG G = EmuNv2aBlendChannel(Eq, sg * EmuNv2aBlendFactor(Sf, sg, dg, sa, da),
                                  dg * EmuNv2aBlendFactor(Df, sg, dg, sa, da));
    ULONG B = EmuNv2aBlendChannel(Eq, sb * EmuNv2aBlendFactor(Sf, sb, db, sa, da),
                                  db * EmuNv2aBlendFactor(Df, sb, db, sa, da));
    return (A << 24) | (R << 16) | (G << 8) | B;
}

static int EmuNv2aCombinerSource(ULONG Input, int Component, bool Alpha,
                                 ULONG Diffuse, const ULONG* Textures,
                                 ULONG Factor0, ULONG Factor1, ULONG R0)
{
    const ULONG Register = Input & 0x0Fu;
    ULONG Value = 0;
    switch(Register)
    {
        case 0x01: Value = Factor0; break;
        case 0x02: Value = Factor1; break;
        case 0x04: Value = Diffuse; break;
        case 0x08:
        case 0x09:
        case 0x0A:
        case 0x0B: Value = Textures[Register - 0x08]; break;
        case 0x0C: Value = R0; break;
        default: break;
    }

    int Shift = 0;
    if(Alpha)
    {
        Shift = (Input & 0x10u) != 0 ? 24 : 0;
    }
    else if((Input & 0x10u) != 0)
    {
        Shift = 24;
    }
    else
    {
        Shift = Component == 0 ? 16 : (Component == 1 ? 8 : 0);
    }
    int Channel = static_cast<int>((Value >> Shift) & 0xFFu);

    switch(Input & 0xE0u)
    {
        case 0x20: return 255 - Channel;
        case 0x40: return Channel * 2 - 255;
        case 0x60: return 255 - Channel * 2;
        case 0x80: return Channel - 128;
        case 0xA0: return 128 - Channel;
        case 0xC0: return Channel;
        case 0xE0: return -Channel;
        default: return Channel;
    }
}

static int EmuNv2aRunCombinerChannel(ULONG Icw, ULONG Ocw, int Component, bool Alpha,
                                     ULONG Diffuse, const ULONG* Textures,
                                     ULONG Factor0, ULONG Factor1, ULONG R0)
{
    const ULONG AInput = (Icw >> 24) & 0xFFu;
    const ULONG BInput = (Icw >> 16) & 0xFFu;
    const ULONG CInput = (Icw >> 8) & 0xFFu;
    const ULONG DInput = Icw & 0xFFu;
    const int A = EmuNv2aCombinerSource(AInput, Component, Alpha, Diffuse, Textures,
                                        Factor0, Factor1, R0);
    const int B = EmuNv2aCombinerSource(BInput, Component, Alpha, Diffuse, Textures,
                                        Factor0, Factor1, R0);
    const int C = EmuNv2aCombinerSource(CInput, Component, Alpha, Diffuse, Textures,
                                        Factor0, Factor1, R0);
    const int D = EmuNv2aCombinerSource(DInput, Component, Alpha, Diffuse, Textures,
                                        Factor0, Factor1, R0);
    const int AB = (A * B) / 255;
    const int CD = (C * D) / 255;
    const int Previous = static_cast<int>(
        (R0 >> (Alpha ? 24 : (Component == 0 ? 16 : (Component == 1 ? 8 : 0)))) &
        0xFFu);
    return cxbx::nv2a::SelectRegisterCombinerOutput(
        AB, CD, Ocw, Previous);
}

static ULONG EmuNv2aRunStage0Combiner(const EmuNv2aRasterTarget* Target,
                                      ULONG Diffuse, const ULONG* Textures)
{
    const ULONG Texture = Textures[0];
    switch(Target->CombinerMode)
    {
        case EmuNv2aCombinerDiffuse:
            return Diffuse;
        case EmuNv2aCombinerTexture:
            return Texture;
        case EmuNv2aCombinerModulate2X:
            return cxbx::nv2a::ScaleArgb2(cxbx::nv2a::ModulateArgb(Diffuse, Texture));
        case EmuNv2aCombinerModulate:
        {
            return cxbx::nv2a::ModulateArgb(Diffuse, Texture);
        }
        default:
            break;
    }

    if((Target->CombinerControl & 0xFFu) == 0)
    {
        if(Target->Sampler[0] == nullptr)
        {
            return Diffuse;
        }
        return cxbx::nv2a::ModulateArgb(Diffuse, Texture);
    }

    ULONG R0 = Target->Sampler[0] != nullptr ? (Texture & 0xFF000000u) : 0xFF000000u;
    const int R = EmuNv2aRunCombinerChannel(Target->CombinerColorIcw,
                                            Target->CombinerColorOcw, 0, false,
                                            Diffuse, Textures, Target->CombinerFactor0,
                                            Target->CombinerFactor1, R0);
    const int G = EmuNv2aRunCombinerChannel(Target->CombinerColorIcw,
                                            Target->CombinerColorOcw, 1, false,
                                            Diffuse, Textures, Target->CombinerFactor0,
                                            Target->CombinerFactor1, R0);
    const int B = EmuNv2aRunCombinerChannel(Target->CombinerColorIcw,
                                            Target->CombinerColorOcw, 2, false,
                                            Diffuse, Textures, Target->CombinerFactor0,
                                            Target->CombinerFactor1, R0);
    R0 = (R0 & 0xFF000000u) | (static_cast<ULONG>(R) << 16) |
         (static_cast<ULONG>(G) << 8) | static_cast<ULONG>(B);
    const int A = EmuNv2aRunCombinerChannel(Target->CombinerAlphaIcw,
                                            Target->CombinerAlphaOcw, 3, true,
                                            Diffuse, Textures, Target->CombinerFactor0,
                                            Target->CombinerFactor1, R0);
    return (static_cast<ULONG>(A) << 24) | (R0 & 0x00FFFFFFu);
}

static ULONG EmuNv2aClassifyCombiner(const EmuNv2aRasterTarget* Target)
{
    const auto& State = g_EmuNv2aCombinerState;
    const auto& A = State.stages[0];
    const auto& B = State.stages[1];
    const auto& C = State.stages[2];
    // Match all live inputs and destinations before folding register
    // stages. Inputs whose products are discarded do not affect R0/R1.
    if((State.control & 0xFFu) == 2 &&
       A.colorIcw == 0x0520090Au && A.colorOcw == 0xC00 &&
       A.alphaIcw == 0x18143030u && A.alphaOcw == 0x100C0 &&
       B.colorIcw == 0x0C1C0408u && B.colorOcw == 0x10C00 && B.alphaOcw == 0)
    {
        return EmuNv2aCombinerSpecularModulate;
    }
    if((State.control & 0x1FFu) == 0x103 &&
       A.colorIcw == 0x08040809u && A.colorOcw == 0x100CD &&
       A.alphaIcw == 0x18140A30u && A.alphaOcw == 0xDC &&
       B.colorIcw == 0x00000D15u && B.colorOcw == 0x4D00 && B.alphaOcw == 0 &&
       C.colorIcw == 0x0D05200Cu && C.colorOcw == 0xC00 &&
       C.alphaIcw == 0x1D301010u && C.alphaOcw == 0x100D0 &&
       cxbx::nv2a::IsPgraphFinalCombinerComplete(State) &&
       State.finalCombinerCw0 == 0x13010C00u && State.finalCombinerCw1 == 0x00101D00u)
    {
        return EmuNv2aCombinerMaskedModulate;
    }
    // AB = texture0 * primary, with only the scaled AB output routed
    // to R0. CD is discarded regardless of its input selectors.
    if((Target->CombinerControl & 0xFFu) == 1u &&
       (Target->CombinerColorIcw >> 16) == 0x0804 &&
       (Target->CombinerAlphaIcw >> 16) == 0x1814 &&
       Target->CombinerColorOcw == 0x000100C0u &&
       Target->CombinerAlphaOcw == 0x000100C0u)
    {
        return EmuNv2aCombinerModulate2X;
    }
    if((Target->CombinerControl & 0xFFu) != 1u ||
       Target->CombinerColorOcw != 0x00000C00u ||
       Target->CombinerAlphaOcw != 0x00000C00u)
    {
        return EmuNv2aCombinerGeneric;
    }
    if(Target->CombinerColorIcw == 0x00002004u &&
       Target->CombinerAlphaIcw == 0x00002014u)
    {
        return EmuNv2aCombinerDiffuse;
    }
    if(Target->CombinerColorIcw == 0x08200000u &&
       Target->CombinerAlphaIcw == 0x18200000u)
    {
        return EmuNv2aCombinerTexture;
    }
    if(Target->CombinerColorIcw == 0x08040000u &&
       Target->CombinerAlphaIcw == 0x18140000u)
    {
        return EmuNv2aCombinerModulate;
    }
    return EmuNv2aCombinerGeneric;
}

static bool EmuNv2aDepthPass(ULONG Func, ULONG Src, ULONG Dst)
{
    switch(Func)
    {
        case 0x200: return false;      // NEVER
        case 0x201: return Src < Dst;  // LESS
        case 0x202: return Src == Dst; // EQUAL
        case 0x203: return Src <= Dst; // LEQUAL
        case 0x204: return Src > Dst;  // GREATER
        case 0x205: return Src != Dst; // NOTEQUAL
        case 0x206: return Src >= Dst; // GEQUAL
        default: return true;          // ALWAYS
    }
}

// Apply a stencil operation to the current 8-bit stencil value.
static ULONG EmuNv2aStencilOp(ULONG Op, ULONG Value, ULONG Ref)
{
    switch(Op)
    {
        case 0x0000: return 0;                               // ZERO
        case 0x1E01: return Ref & 0xFF;                      // REPLACE
        case 0x1E02: return Value < 0xFF ? Value + 1 : 0xFF; // INCR (saturate)
        case 0x1E03: return Value > 0 ? Value - 1 : 0;       // DECR (saturate)
        case 0x150A: return (~Value) & 0xFF;                 // INVERT
        case 0x8507: return (Value + 1) & 0xFF;              // INCR_WRAP
        case 0x8508: return (Value - 1) & 0xFF;              // DECR_WRAP
        default: return Value;                               // KEEP
    }
}

// Per-draw pixel accounting (CXBX_NV2A_PIXEL_STATS=1). A black frame whose
// geometry, texture and surface all check out leaves only the shading
// pipeline, and the one-sample-per-draw raster line cannot say which stage
// drops the pixels. These counters bracket every stage between "pixel is
// inside the primitive" and "dword written to the surface", so the losing
// stage names itself. Off by default; the counters are a predictable-branch
// increment when on.
struct EmuNv2aPixelStats
{
    ULONG Shaded;           // reached the shader, inside the clip rect
    ULONG TexelOpaque;      // stage-0 texel had a nonzero alpha
    ULONG ShadedNonBlack;   // post-combiner colour had a nonzero RGB
    ULONG AlphaKilled;      // dropped by the alpha test
    ULONG DepthKilled;      // dropped by the depth/stencil test
    ULONG Written;          // reached the surface store
    ULONG WrittenNonBlack;  // ... and the stored dword had a nonzero RGB
    ULONG FirstOpaqueTexel; // first stage-0 texel seen with alpha != 0
    ULONG FirstWritten;     // first colour actually stored
    // Primitives dropped before any pixel is walked. The homogeneous-W guard
    // rejects a whole primitive silently, so a draw can report triangles while
    // shading nothing at all -- record the offending W so the vertex stage can
    // be blamed without guessing.
    ULONG PrimsRejectedW;
    float RejectedW[3];
};

static EmuNv2aPixelStats g_EmuNv2aPixelStats = {};

static bool EmuNv2aPixelStatsEnabled()
{
    static int Enabled = -1;
    if(Enabled < 0)
    {
        char Value[8];
        Enabled = EmuNv2aGetEnv("CXBX_NV2A_PIXEL_STATS", Value, sizeof(Value)) ? 1 : 0;
    }
    return Enabled == 1;
}

static void EmuNv2aShadePixel(const EmuNv2aRasterTarget* Target, int X, int Y,
                              float Z, ULONG Diffuse, const float* U,
                              const float* V, ULONG Secondary = 0)
{
    if(X < Target->ClipMinX || X >= Target->ClipMaxX ||
       Y < Target->ClipMinY || Y >= Target->ClipMaxY)
    {
        return;
    }

    const bool Stats = EmuNv2aPixelStatsEnabled();
    if(Stats)
    {
        g_EmuNv2aPixelStats.Shaded++;
    }

    // Reject occluded fragments before texture filtering. Stencil can
    // update on depth failure, and pixel tracing counts alpha kills first.
    if(!Stats && Target->Depth && Target->DepthTest && !Target->StencilTest)
    {
        const bool Depth24 = Target->DepthFormat == 2;
        const float Limit = Depth24 ? 16777215.0f : 65535.0f;
        const ULONG Source = static_cast<ULONG>(std::clamp(Z, 0.0f, Limit) + 0.5f);
        const auto* Row = static_cast<const BYTE*>(Target->Depth) + Y * Target->DepthPitchB;
        const ULONG Dest = Depth24 ? reinterpret_cast<const ULONG*>(Row)[X] >> 8
                                   : reinterpret_cast<const unsigned short*>(Row)[X];
        if(!EmuNv2aDepthPass(Target->DepthFunc, Source, Dest))
        {
            return;
        }
    }

    ULONG Textures[EmuNv2aTextureStageCount] = {};
    for(ULONG Stage = 0; Stage < EmuNv2aTextureStageCount; ++Stage)
    {
        if(Target->Sampler[Stage] != nullptr)
        {
            Textures[Stage] = EmuNv2aSampleTexel(
                Target->Sampler[Stage], U[Stage], V[Stage]);
            if(cxbx::nv2a::TextureAlphaKill(Target->Sampler[Stage]->Control0, Textures[Stage]))
            {
                if(Stats)
                {
                    g_EmuNv2aPixelStats.AlphaKilled++;
                }
                return;
            }
        }
    }
    if(Stats && (Textures[0] >> 24) != 0)
    {
        if(g_EmuNv2aPixelStats.TexelOpaque == 0)
        {
            g_EmuNv2aPixelStats.FirstOpaqueTexel = Textures[0];
        }
        g_EmuNv2aPixelStats.TexelOpaque++;
    }
    ULONG Color;
    if(Target->CombinerMode == EmuNv2aCombinerSpecularModulate)
    {
        Color = cxbx::nv2a::CombineSpecularModulate(
            Diffuse, Secondary, Textures[0], Textures[1], Textures[2]);
    }
    else if(Target->CombinerMode == EmuNv2aCombinerMaskedModulate)
    {
        Color = cxbx::nv2a::CombineMaskedModulate(
            Diffuse, Secondary, Textures[0], Textures[1], Textures[2]);
    }
    else
    {
        Color = EmuNv2aRunStage0Combiner(Target, Diffuse, Textures);
    }
    // With no fog input, fog.a * constant0 + (1 - fog.a) * r0
    // passes R0 through unchanged when G also selects R0.a.
    if(Target->FinalCombiner && Target->CombinerMode != EmuNv2aCombinerMaskedModulate &&
       !(Target->FinalCombinerCw0 == 0x13010C00u &&
         ((Target->FinalCombinerCw1 >> 8) & 0xFFu) == 0x1Cu))
    {
        cxbx::nv2a::FinalCombinerRegisters Registers = {};
        Registers.constant0 = Target->CombinerFactor0;
        Registers.constant1 = Target->CombinerFactor1;
        Registers.primary = Diffuse;
        Registers.secondary = Secondary;
        Registers.texture0 = Textures[0];
        Registers.texture1 = Textures[1];
        Registers.texture2 = Textures[2];
        Registers.texture3 = Textures[3];
        Registers.r0 = Color;
        Color = cxbx::nv2a::RunFinalCombiner(
            Target->FinalCombinerCw0, Target->FinalCombinerCw1, Registers);
    }

    if(Stats && (Color & 0x00FFFFFFu) != 0)
    {
        g_EmuNv2aPixelStats.ShadedNonBlack++;
    }

    if(Target->AlphaTest &&
       !EmuNv2aDepthPass(Target->AlphaFunc, (Color >> 24) & 0xFFu,
                         Target->AlphaRef))
    {
        if(Stats)
        {
            g_EmuNv2aPixelStats.AlphaKilled++;
        }
        return;
    }

    if(Target->Depth != nullptr)
    {
        const bool Depth24 = Target->DepthFormat == 2;
        const float DepthMax = Depth24 ? 16777215.0f : 65535.0f;
        if(Z < 0.0f)
        {
            Z = 0.0f;
        }
        if(Z > DepthMax)
        {
            Z = DepthMax;
        }
        const ULONG SourceDepth = static_cast<ULONG>(Z + 0.5f);
        const int DepthPitchElements = Depth24
                                           ? Target->DepthPitchB / 4
                                           : Target->DepthPitchB / 2;

        if(Depth24)
        {
            ULONG* Slot = static_cast<ULONG*>(Target->Depth) +
                          Y * DepthPitchElements + X;
            const ULONG Stored = *Slot;
            const ULONG DestinationDepth = Stored >> 8;
            ULONG Stencil = Stored & 0xFFu;
            const bool StencilPass = !Target->StencilTest ||
                                     EmuNv2aDepthPass(Target->StencilFunc,
                                                      Target->StencilRef & Target->StencilFuncMask,
                                                      Stencil & Target->StencilFuncMask);
            const bool DepthPass = !Target->DepthTest ||
                                   EmuNv2aDepthPass(Target->DepthFunc, SourceDepth, DestinationDepth);

            if(Target->StencilTest)
            {
                const ULONG Operation = !StencilPass
                                            ? Target->StencilOpFail
                                            : (!DepthPass ? Target->StencilOpZFail
                                                          : Target->StencilOpZPass);
                const ULONG NewStencil = EmuNv2aStencilOp(Operation, Stencil,
                                                          Target->StencilRef);
                Stencil = (NewStencil & Target->StencilMask) |
                          (Stencil & ~Target->StencilMask);
            }
            const ULONG NewDepth = Target->DepthTest && StencilPass && DepthPass &&
                                           Target->DepthWrite
                                       ? SourceDepth
                                       : DestinationDepth;
            *Slot = (NewDepth << 8) | (Stencil & 0xFFu);
            if(!StencilPass || !DepthPass)
            {
                if(Stats)
                {
                    g_EmuNv2aPixelStats.DepthKilled++;
                }
                return;
            }
        }
        else
        {
            auto* Slot = static_cast<unsigned short*>(Target->Depth) +
                         Y * DepthPitchElements + X;
            const ULONG DestinationDepth = *Slot;
            if(Target->DepthTest &&
               !EmuNv2aDepthPass(Target->DepthFunc, SourceDepth, DestinationDepth))
            {
                if(Stats)
                {
                    g_EmuNv2aPixelStats.DepthKilled++;
                }
                return;
            }
            if(Target->DepthTest && Target->DepthWrite)
            {
                *Slot = static_cast<unsigned short>(SourceDepth);
            }
        }
    }

    ULONG* Destination = &Target->Color[Y * Target->PitchPx + X];
    if(Target->BlendEnable)
    {
        Color = EmuNv2aBlend(Color, *Destination, Target->BlendSFactor,
                             Target->BlendDFactor, Target->BlendEquation);
    }
    ++Target->ShadedPixels;
    if(Stats)
    {
        if(g_EmuNv2aPixelStats.Written == 0)
        {
            g_EmuNv2aPixelStats.FirstWritten = Color;
        }
        g_EmuNv2aPixelStats.Written++;
        if((Color & 0x00FFFFFFu) != 0)
        {
            g_EmuNv2aPixelStats.WrittenNonBlack++;
        }
    }
    *Destination = Color;
}

static bool EmuNv2aCanUseP8TileFastPath(
    const EmuNv2aRasterTarget* Target)
{
    return Target->Sampler[0] != nullptr && Target->Sampler[0]->Kind == 5 &&
           !Target->Sampler[0]->Bilinear &&
           Target->Sampler[1] == nullptr && Target->Sampler[2] == nullptr &&
           Target->Sampler[3] == nullptr &&
           (Target->CombinerMode == EmuNv2aCombinerTexture ||
            Target->CombinerMode == EmuNv2aCombinerModulate) &&
           !EmuNv2aPixelStatsEnabled() && !Target->FinalCombiner && !Target->AlphaTest &&
           Target->BlendEnable && Target->BlendSFactor == 0x0302 &&
           Target->BlendDFactor == 0x0303 &&
           Target->BlendEquation == 0x8006 &&
           Target->Depth != nullptr && Target->DepthFormat == 2 &&
           Target->DepthTest && Target->DepthWrite &&
           Target->DepthFunc == 0x0206 && !Target->StencilTest;
}

static void EmuNv2aShadeP8TilePixel(
    const EmuNv2aRasterTarget* Target, int X, int Y, float Z, float U, float V, ULONG Diffuse)
{
    if(X < Target->ClipMinX || X >= Target->ClipMaxX ||
       Y < Target->ClipMinY || Y >= Target->ClipMaxY)
    {
        return;
    }

    if(Z < 0.0f)
    {
        Z = 0.0f;
    }
    if(Z > 16777215.0f)
    {
        Z = 16777215.0f;
    }

    const ULONG SourceDepth = static_cast<ULONG>(Z + 0.5f);
    const int DepthPitchElements = Target->DepthPitchB / 4;
    ULONG* Depth = static_cast<ULONG*>(Target->Depth) +
                   Y * DepthPitchElements + X;
    const ULONG StoredDepth = *Depth;
    if(SourceDepth < (StoredDepth >> 8))
    {
        return;
    }
    const ULONG Source = EmuNv2aSampleNearest(Target->Sampler[0], U, V);
    if(cxbx::nv2a::TextureAlphaKill(Target->Sampler[0]->Control0, Source))
    {
        return;
    }
    *Depth = (SourceDepth << 8) | (StoredDepth & 0xFFu);
    ULONG* Destination = &Target->Color[Y * Target->PitchPx + X];
    const ULONG Color = Target->CombinerMode == EmuNv2aCombinerModulate
                            ? cxbx::nv2a::ModulateArgb(Diffuse, Source)
                            : Source;
    *Destination = cxbx::nv2a::BlendSourceAlpha(Color, *Destination);
    ++Target->ShadedPixels;
}

// SSE2 availability (the vector span path below; any host that runs this
// emulator's 32-bit build at usable speed implements SSE2, but the check is
// cheap insurance).
static bool EmuNv2aSse2Available()
{
    static const bool Available = []
    {
        int Registers[4] = {};
        __cpuid(Registers, 1);
        return (Registers[3] & (1 << 26)) != 0;
    }();
    return Available;
}

// Four-pixel P8 span block, SSE2 (target attribute: the i686 cross build
// defaults below SSE2). Replicates the scalar pixel exactly: depth clamp +
// LE test + write and SRC_ALPHA blending with the alpha==0/255 shortcuts.
// Z and Colors arrive as the same values the scalar loop would produce
// (successive-add Z; caller-resolved palette colors).
__attribute__((target("sse2"))) static void EmuNv2aFillP8SpanBlock4(
    ULONG* DepthRow, ULONG* ColorRow, int X,
    const float* ZValues, const ULONG* Colors)
{
    const __m128 ZRaw = _mm_loadu_ps(ZValues);
    const __m128 Clamped = _mm_min_ps(
        _mm_max_ps(ZRaw, _mm_setzero_ps()), _mm_set1_ps(16777215.0f));
    const __m128i SD = _mm_cvttps_epi32(
        _mm_add_ps(Clamped, _mm_set1_ps(0.5f)));

    const __m128i D4 =
        _mm_loadu_si128(reinterpret_cast<const __m128i*>(DepthRow + X));
    // Pass when SourceDepth >= StoredDepth (signed compares are safe: both
    // sides are below 2^24).
    const __m128i Fail = _mm_cmpgt_epi32(_mm_srli_epi32(D4, 8), SD);
    const __m128i DepthOut = _mm_or_si128(
        _mm_andnot_si128(Fail, _mm_or_si128(_mm_slli_epi32(SD, 8),
                                            _mm_and_si128(D4, _mm_set1_epi32(0xFF)))),
        _mm_and_si128(D4, Fail));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(DepthRow + X), DepthOut);
    const int FailBits = _mm_movemask_epi8(Fail);

    for(int j = 0; j < 4; ++j)
    {
        if((FailBits >> (j * 4)) & 0xF)
        {
            continue;
        }
        const ULONG Source = Colors[j];
        const ULONG Alpha = (Source >> 24) & 0xFFu;
        if(Alpha == 255)
        {
            ColorRow[X + j] = Source;
        }
        else if(Alpha != 0)
        {
            ColorRow[X + j] =
                cxbx::nv2a::BlendSourceAlpha(Source, ColorRow[X + j]);
        }
    }
}

// Span-specialized P8 quad fill (CXBX title backgrounds and sprites). Same
// pixel semantics as EmuNv2aShadeP8TilePixel, but the whole quad iterates in
// one function so the address-mode branch, the fetch pipeline, and the blend
// stay inlined and the row/pixel loop carries no per-pixel call overhead.
// Restricted to LINEAR (unswizzled) sources with non-mirrored addressing;
// anything else keeps the generic path. Span advancement replicates the
// affine branch of EmuNv2aFillAxisAlignedQuad bit-for-bit (same builders, same
// per-pixel += order), so rendered output is unchanged.
//
// The hot variant (constant V per row, U advancing exactly one texel per
// pixel) walks the source bytes with a pointer instead of recomputing the
// texel index per pixel; everything else takes the per-pixel loop.
static void EmuNv2aFillP8LinearQuadSpans(
    const EmuNv2aRasterTarget* Target,
    const EmuNv2aTextureCoordinateArrays* TexCoords,
    ULONG I0, ULONG TopRight, ULONG BottomRight, ULONG BottomLeft,
    const float* VZ,
    float Left, float Right, float Top, float Bottom,
    int MinX, int MaxX, int MinY, int MaxY)
{
    const EmuNv2aSampler* S = Target->Sampler[0];
    const ULONG UMode = S->Address & 7u;
    const ULONG VMode = (S->Address >> 8) & 7u;
    const float InverseWidth = 1.0f / (Right - Left);
    const float InverseHeight = 1.0f / (Bottom - Top);
    const float FirstTx =
        (static_cast<float>(MinX) + 0.5f - Left) * InverseWidth;
    const int DepthPitchElements = Target->DepthPitchB / 4;
    // Sampler fields hoisted to locals: the per-pixel stores through
    // Target->Color could alias the sampler members, which would force the
    // compiler to reload them on every pixel.
    const ULONG TexWidth = S->Width;
    const ULONG TexHeight = S->Height;
    const ULONG TexPitch = S->SourcePitch;
    const ULONG* TexPalette = S->Palette;
    const BYTE* TexSource = S->Source;

    // In-range columns with the exact per-pixel tests (Left/Right are row
    // independent on an axis-aligned quad, so this holds for every row).
    int X0 = MinX;
    while(X0 < MaxX &&
          !((static_cast<float>(X0) + 0.5f >= Left) &&
            (static_cast<float>(X0) + 0.5f <= Right)))
    {
        ++X0;
    }
    int X1 = MaxX;
    while(X1 > X0 &&
          !((static_cast<float>(X1 - 1) + 0.5f >= Left) &&
            (static_cast<float>(X1 - 1) + 0.5f <= Right)))
    {
        --X1;
    }
    const ULONG ColCount = X1 > X0 ? (ULONG)(X1 - X0) : 0;
    const bool Sse2 = EmuNv2aSse2Available();

    for(int Y = MinY; Y < MaxY; ++Y)
    {
        const float PixelY = static_cast<float>(Y) + 0.5f;
        if(PixelY < Top || PixelY > Bottom || ColCount == 0)
        {
            continue;
        }
        const float Ty = (PixelY - Top) * InverseHeight;
        cxbx::nv2a::AffineQuadSpan USpan = cxbx::nv2a::BuildAffineQuadSpan(
            TexCoords->U[0][I0], TexCoords->U[0][TopRight],
            TexCoords->U[0][BottomRight], TexCoords->U[0][BottomLeft],
            Ty, FirstTx, InverseWidth);
        cxbx::nv2a::AffineQuadSpan VSpan = cxbx::nv2a::BuildAffineQuadSpan(
            TexCoords->V[0][I0], TexCoords->V[0][TopRight],
            TexCoords->V[0][BottomRight], TexCoords->V[0][BottomLeft],
            Ty, FirstTx, InverseWidth);
        auto ZSpan = cxbx::nv2a::BuildAffineQuadSpan(
            VZ[I0], VZ[TopRight], VZ[BottomRight], VZ[BottomLeft],
            Ty, FirstTx, InverseWidth);
        ULONG* DepthRow =
            static_cast<ULONG*>(Target->Depth) + Y * DepthPitchElements;
        ULONG* ColorRow = Target->Color + Y * Target->PitchPx;

        // Pre-roll the spans to the first in-range column (the skipped pixels
        // advance with the same += operations the per-pixel loop used).
        for(int X = MinX; X < X0; ++X)
        {
            USpan.value += USpan.step;
            VSpan.value += VSpan.step;
            ZSpan.value += ZSpan.step;
        }

        // Hot variant: V constant across the row and U advancing exactly one
        // texel per pixel -- the texture byte is a pointer walk.
        const bool VConstant = VSpan.step == 0.0f;
        const bool WalkU =
            UMode != 2u && USpan.step * static_cast<float>(TexWidth) == 1.0f;
        if(VConstant && WalkU)
        {
            float v = VSpan.value;
            if(VMode == 1u)
            {
                int Whole = static_cast<int>(v);
                if(v < static_cast<float>(Whole))
                {
                    --Whole;
                }
                v -= static_cast<float>(Whole);
            }
            int IY = static_cast<int>(v * static_cast<float>(TexHeight));
            if(IY < 0)
            {
                IY = 0;
            }
            if(IY >= static_cast<int>(TexHeight))
            {
                IY = static_cast<int>(TexHeight) - 1;
            }
            const ULONG RowBase = static_cast<ULONG>(IY) * TexPitch;

            float u = USpan.value;
            if(UMode == 1u)
            {
                int Whole = static_cast<int>(u);
                if(u < static_cast<float>(Whole))
                {
                    --Whole;
                }
                u -= static_cast<float>(Whole);
            }
            int IX = static_cast<int>(u * static_cast<float>(TexWidth));
            if(IX < 0)
            {
                IX = 0;
            }
            if(IX >= static_cast<int>(TexWidth))
            {
                IX = static_cast<int>(TexWidth) - 1;
            }

            int X = X0;
            ULONG Col = 0;
            while(Col < ColCount)
            {
                // Contiguous run: until the row ends, the pixel count ends,
                // or the texel walk wraps/pins at the texture edge.
                int Run = static_cast<int>(ColCount) - static_cast<int>(Col);
                {
                    const int TexRemaining =
                        static_cast<int>(TexWidth) - IX;
                    if(TexRemaining < Run)
                    {
                        Run = TexRemaining;
                    }
                }

                if(Sse2)
                {
                    // Four-pixel SSE2 blocks while the run allows.
                    while(Run >= 4)
                    {
                        float ZValues[4];
                        ZValues[0] = ZSpan.value;
                        ZSpan.value += ZSpan.step;
                        ZValues[1] = ZSpan.value;
                        ZSpan.value += ZSpan.step;
                        ZValues[2] = ZSpan.value;
                        ZSpan.value += ZSpan.step;
                        ZValues[3] = ZSpan.value;
                        ZSpan.value += ZSpan.step;
                        ULONG Colors[4];
                        const ULONG FourBytes = *reinterpret_cast<const ULONG*>(
                            TexSource + RowBase + IX);
                        Colors[0] = TexPalette[FourBytes & 0xFFu];
                        Colors[1] = TexPalette[(FourBytes >> 8) & 0xFFu];
                        Colors[2] = TexPalette[(FourBytes >> 16) & 0xFFu];
                        Colors[3] = TexPalette[(FourBytes >> 24) & 0xFFu];
                        EmuNv2aFillP8SpanBlock4(
                            DepthRow, ColorRow, X, ZValues, Colors);
                        Target->BlockPixels += 4;
                        USpan.value += USpan.step;
                        USpan.value += USpan.step;
                        USpan.value += USpan.step;
                        USpan.value += USpan.step;
                        X += 4;
                        IX += 4;
                        Col += 4;
                        Run -= 4;
                        if(IX >= static_cast<int>(TexWidth))
                        {
                            IX = UMode == 1u
                                     ? 0
                                     : static_cast<int>(TexWidth) - 1;
                        }
                    }
                }

                // Scalar tail (wrap edges, pinned clamps, non-SSE2 hosts).
                for(; Run > 0; --Run, ++Col, ++X)
                {
                    float Z = ZSpan.value;
                    if(Z < 0.0f)
                    {
                        Z = 0.0f;
                    }
                    if(Z > 16777215.0f)
                    {
                        Z = 16777215.0f;
                    }
                    const ULONG SourceDepth = static_cast<ULONG>(Z + 0.5f);
                    ULONG* Depth = DepthRow + X;
                    const ULONG StoredDepth = *Depth;
                    if(SourceDepth >= (StoredDepth >> 8))
                    {
                        *Depth = (SourceDepth << 8) | (StoredDepth & 0xFFu);

                        const ULONG Source =
                            TexPalette[TexSource[RowBase + IX]];
                        ULONG* Destination = ColorRow + X;
                        const ULONG Alpha = Source >> 24;
                        if(Alpha == 255)
                        {
                            *Destination = Source;
                        }
                        else if(Alpha != 0)
                        {
                            *Destination = cxbx::nv2a::BlendSourceAlpha(
                                Source, *Destination);
                        }
                    }
                    USpan.value += USpan.step;
                    ZSpan.value += ZSpan.step;
                    IX++;
                    if(UMode == 1u)
                    {
                        if(IX >= static_cast<int>(TexWidth))
                        {
                            IX = 0;
                        }
                    }
                    else if(IX >= static_cast<int>(TexWidth))
                    {
                        IX = static_cast<int>(TexWidth) - 1;
                    }
                }
            }
            continue;
        }

        // Row-invariant texel row: when V does not step across the row, the
        // V wrap/convert/clamp work collapses to one computation per row.
        const bool RowVConstant = VSpan.step == 0.0f;
        int IYRow = 0;
        if(RowVConstant)
        {
            float v = VSpan.value;
            if(VMode == 1u)
            {
                int Whole = static_cast<int>(v);
                if(v < static_cast<float>(Whole))
                {
                    --Whole;
                }
                v -= static_cast<float>(Whole);
            }
            IYRow = static_cast<int>(v * static_cast<float>(TexHeight));
            if(IYRow < 0)
            {
                IYRow = 0;
            }
            if(IYRow >= static_cast<int>(TexHeight))
            {
                IYRow = static_cast<int>(TexHeight) - 1;
            }
        }
        // With sub-texel U stepping the wrapped u stays below 2, so the floor
        // fraction reduces to one conditional subtract per pixel.
        const bool UWrapFast =
            UMode == 1u && USpan.step * static_cast<float>(TexWidth) < 1.0f;

        int X = X0;
        ULONG Col = 0;
        if(Sse2 && RowVConstant)
        {
            // Four-pixel SSE2 blocks: U and Z accumulate with the same
            // per-pixel operations; only the texel index and palette lookups
            // stay scalar.
            while(Col < ColCount)
            {
                float ZValues[4];
                float UValues[4];
                ULONG Colors[4];
                int IXs[4];
                bool BlockValid = true;
                for(int j = 0; j < 4 && Col + j < ColCount; ++j)
                {
                    ZValues[j] = ZSpan.value;
                    UValues[j] = USpan.value;
                    float u = UValues[j];
                    if(UWrapFast && u >= 1.0f)
                    {
                        u -= 1.0f;
                    }
                    else if(UMode == 1u && u >= 1.0f)
                    {
                        int Whole = static_cast<int>(u);
                        if(u < static_cast<float>(Whole))
                        {
                            --Whole;
                        }
                        u -= static_cast<float>(Whole);
                    }
                    int IX = static_cast<int>(u * static_cast<float>(TexWidth));
                    if(IX < 0)
                    {
                        IX = 0;
                    }
                    if(IX >= static_cast<int>(TexWidth))
                    {
                        IX = static_cast<int>(TexWidth) - 1;
                    }
                    IXs[j] = IX;
                    Colors[j] =
                        TexPalette[TexSource[IYRow * TexPitch + IX]];
                    ZSpan.value += ZSpan.step;
                    USpan.value += USpan.step;
                    VSpan.value += VSpan.step;
                }
                const int BlockPx =
                    Col + 4 <= ColCount ? 4 : static_cast<int>(ColCount - Col);
                if(BlockPx == 4)
                {
                    EmuNv2aFillP8SpanBlock4(
                        DepthRow, ColorRow, X, ZValues, Colors);
                    Target->BlockPixels += 4;
                }
                else
                {
                    for(int j = 0; j < BlockPx; ++j)
                    {
                        const ULONG Source = Colors[j];
                        const ULONG Alpha = (Source >> 24) & 0xFFu;
                        if(Alpha == 255)
                        {
                            ColorRow[X + j] = Source;
                        }
                        else if(Alpha != 0)
                        {
                            ColorRow[X + j] = cxbx::nv2a::BlendSourceAlpha(
                                Source, ColorRow[X + j]);
                        }
                    }
                }
                X += BlockPx;
                Col += BlockPx;
            }
            continue;
        }

        for(int X = X0; X < X1; ++X)
        {
            float Z = ZSpan.value;
            if(Z < 0.0f)
            {
                Z = 0.0f;
            }
            if(Z > 16777215.0f)
            {
                Z = 16777215.0f;
            }
            const ULONG SourceDepth = static_cast<ULONG>(Z + 0.5f);
            ULONG* Depth = DepthRow + X;
            const ULONG StoredDepth = *Depth;
            if(SourceDepth >= (StoredDepth >> 8))
            {
                *Depth = (SourceDepth << 8) | (StoredDepth & 0xFFu);

                float u = USpan.value;
                float v = VSpan.value;
                int IX = 0;
                int IY = IYRow;
                if(UMode == 1u)
                {
                    if(UWrapFast && u >= 1.0f)
                    {
                        u -= 1.0f;
                    }
                    else if(!UWrapFast)
                    {
                        int Whole = static_cast<int>(u);
                        if(u < static_cast<float>(Whole))
                        {
                            --Whole;
                        }
                        u -= static_cast<float>(Whole);
                    }
                }
                if(!RowVConstant)
                {
                    if(VMode == 1u)
                    {
                        int Whole = static_cast<int>(v);
                        if(v < static_cast<float>(Whole))
                        {
                            --Whole;
                        }
                        v -= static_cast<float>(Whole);
                    }
                    IY = static_cast<int>(v * static_cast<float>(TexHeight));
                    if(IY < 0)
                    {
                        IY = 0;
                    }
                    if(IY >= static_cast<int>(TexHeight))
                    {
                        IY = static_cast<int>(TexHeight) - 1;
                    }
                }
                IX = static_cast<int>(u * static_cast<float>(TexWidth));
                if(IX < 0)
                {
                    IX = 0;
                }
                if(IX >= static_cast<int>(TexWidth))
                {
                    IX = static_cast<int>(TexWidth) - 1;
                }
                const ULONG Source =
                    TexPalette[TexSource[IY * TexPitch + IX]];
                ULONG* Destination = ColorRow + X;
                *Destination =
                    cxbx::nv2a::BlendSourceAlpha(Source, *Destination);
            }
            USpan.value += USpan.step;
            VSpan.value += VSpan.step;
            ZSpan.value += ZSpan.step;
        }
    }
}

// Span-specialized untextured fill (fade backdrops, tint quads). One constant
// diffuse color, SRC_ALPHA/ONE_MINUS blending, 24-bit depth: the whole pixel
// pipeline reduces to depth-test + constant write, so the per-pixel cost is a
// fraction of the generic combiner path. Same depth semantics as the generic
// pixel (LE against the stored high 24 bits, stencil off, depth write on).
static void EmuNv2aFillFlatBlendQuadSpans(
    const EmuNv2aRasterTarget* Target,
    ULONG I0, ULONG TopRight, ULONG BottomRight, ULONG BottomLeft,
    const float* VZ,
    float Left, float Right, float Top, float Bottom,
    int MinX, int MaxX, int MinY, int MaxY, ULONG Color)
{
    const float InverseWidth = 1.0f / (Right - Left);
    const float InverseHeight = 1.0f / (Bottom - Top);
    const float FirstTx =
        (static_cast<float>(MinX) + 0.5f - Left) * InverseWidth;
    const ULONG Alpha = (Color >> 24) & 0xFFu;
    const ULONG InverseAlpha = 255u - Alpha;

    for(int Y = MinY; Y < MaxY; ++Y)
    {
        const float PixelY = static_cast<float>(Y) + 0.5f;
        if(PixelY < Top || PixelY > Bottom)
        {
            continue;
        }
        const float Ty = (PixelY - Top) * InverseHeight;
        auto ZSpan = cxbx::nv2a::BuildAffineQuadSpan(
            VZ[I0], VZ[TopRight], VZ[BottomRight], VZ[BottomLeft],
            Ty, FirstTx, InverseWidth);
        ULONG* DepthRow =
            static_cast<ULONG*>(Target->Depth) + Y * (Target->DepthPitchB / 4);
        ULONG* ColorRow = Target->Color + Y * Target->PitchPx;

        for(int X = MinX; X < MaxX; ++X)
        {
            const float PixelX = static_cast<float>(X) + 0.5f;
            if(PixelX >= Left && PixelX <= Right)
            {
                float Z = ZSpan.value;
                if(Z < 0.0f)
                {
                    Z = 0.0f;
                }
                if(Z > 16777215.0f)
                {
                    Z = 16777215.0f;
                }
                const ULONG SourceDepth = static_cast<ULONG>(Z + 0.5f);
                ULONG* Depth = DepthRow + X;
                const ULONG StoredDepth = *Depth;
                if(SourceDepth >= (StoredDepth >> 8))
                {
                    *Depth = (SourceDepth << 8) | (StoredDepth & 0xFFu);

                    ULONG* Destination = ColorRow + X;
                    if(Alpha == 0)
                    {
                        // Fully transparent: the blend keeps the destination.
                    }
                    else if(Alpha == 255)
                    {
                        *Destination = Color;
                    }
                    else
                    {
                        ULONG Out = 0;
                        for(int Shift = 0; Shift < 32; Shift += 8)
                        {
                            const ULONG S1 = (Color >> Shift) & 0xFFu;
                            const ULONG D1 = (*Destination >> Shift) & 0xFFu;
                            Out |= (((S1 * Alpha + D1 * InverseAlpha + 127u) /
                                     255u) &
                                    0xFFu)
                                   << Shift;
                        }
                        *Destination = Out;
                    }
                }
            }
            ZSpan.value += ZSpan.step;
        }
    }
}

// Gouraud-fill one screen-space triangle (vertices i0,i1,i2 in the transformed
// arrays) into a 32bpp surface with the edge-function (half-plane) test.
// Barycentric weights (normalized by the signed area, so winding is handled
// either way) cover the triangle and blend the three vertex diffuse colors per
// pixel; uniform-colored vertices collapse to a flat fill. When a depth surface
// is bound the screen z is interpolated and tested/written; when a sampler is
// bound the texcoords are perspective-correctly interpolated (via per-vertex
// 1/w), point-sampled, and modulated with the diffuse. Clipped to the surface.
static void EmuNv2aFillTriangle(const EmuNv2aRasterTarget* T,
                                const float* VX, const float* VY, const float* VZ,
                                const float* VW,
                                const EmuNv2aTextureCoordinateArrays* TexCoords,
                                const ULONG* VC, ULONG i0, ULONG i1, ULONG i2)
{
    if(!cxbx::nv2a::CanRasterizeHomogeneousTriangle(
           VW[i0], VW[i1], VW[i2]))
    {
        if(EmuNv2aPixelStatsEnabled())
        {
            if(g_EmuNv2aPixelStats.PrimsRejectedW == 0)
            {
                g_EmuNv2aPixelStats.RejectedW[0] = VW[i0];
                g_EmuNv2aPixelStats.RejectedW[1] = VW[i1];
                g_EmuNv2aPixelStats.RejectedW[2] = VW[i2];
            }
            g_EmuNv2aPixelStats.PrimsRejectedW++;
        }
        return;
    }

    float ax = VX[i0], ay = VY[i0], az = VZ[i0];
    float bx = VX[i1], by = VY[i1], bz = VZ[i1];
    float cx = VX[i2], cy = VY[i2], cz = VZ[i2];
    ULONG Ca = VC[i0], Cb = VC[i1], Cc = VC[i2];

    if(!std::isfinite(ax) || !std::isfinite(ay) || !std::isfinite(az) ||
       !std::isfinite(bx) || !std::isfinite(by) || !std::isfinite(bz) ||
       !std::isfinite(cx) || !std::isfinite(cy) || !std::isfinite(cz))
    {
        return;
    }

    float Area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
    if(Area > -1e-3f && Area < 1e-3f)
    {
        return; // degenerate / zero-area
    }
    float InvArea = 1.0f / Area;

    float LoXf = ax < bx ? (ax < cx ? ax : cx) : (bx < cx ? bx : cx);
    float HiXf = ax > bx ? (ax > cx ? ax : cx) : (bx > cx ? bx : cx);
    float LoYf = ay < by ? (ay < cy ? ay : cy) : (by < cy ? by : cy);
    float HiYf = ay > by ? (ay > cy ? ay : cy) : (by > cy ? by : cy);

    if(HiXf < static_cast<float>(T->ClipMinX) ||
       HiYf < static_cast<float>(T->ClipMinY) ||
       LoXf >= static_cast<float>(T->ClipMaxX) ||
       LoYf >= static_cast<float>(T->ClipMaxY))
    {
        return;
    }
    if(LoXf < static_cast<float>(T->ClipMinX))
    {
        LoXf = static_cast<float>(T->ClipMinX);
    }
    const int SeedY = static_cast<int>((std::max)(static_cast<float>(T->ScissorTop), LoYf));
    if(LoYf < static_cast<float>(T->ClipMinY))
    {
        LoYf = static_cast<float>(T->ClipMinY);
    }
    if(HiXf >= static_cast<float>(T->ClipMaxX))
    {
        HiXf = static_cast<float>(T->ClipMaxX - 1);
    }
    if(HiYf >= static_cast<float>(T->ClipMaxY))
    {
        HiYf = static_cast<float>(T->ClipMaxY - 1);
    }

    int MinX = (int)LoXf;
    int MinY = (int)LoYf;
    int MaxX = (int)HiXf + 1;
    int MaxY = (int)HiYf + 1;

    const bool P8TileFastPath = EmuNv2aCanUseP8TileFastPath(T);
    bool Uniform = (Ca == Cb && Cb == Cc);
    float Aa = (float)((Ca >> 24) & 0xFF), Ra = (float)((Ca >> 16) & 0xFF);
    float Ga = (float)((Ca >> 8) & 0xFF), Bva = (float)(Ca & 0xFF);
    float Ab = (float)((Cb >> 24) & 0xFF), Rb = (float)((Cb >> 16) & 0xFF);
    float Gb = (float)((Cb >> 8) & 0xFF), Bvb = (float)(Cb & 0xFF);
    float Ac = (float)((Cc >> 24) & 0xFF), Rc = (float)((Cc >> 16) & 0xFF);
    float Gc = (float)((Cc >> 8) & 0xFF), Bvc = (float)(Cc & 0xFF);

    // Incremental edge-function rasterization. Each barycentric weight is linear
    // in (px,py), so it is evaluated once per row seed and advanced with a single
    // add per pixel (3 adds) instead of recomputing the 9-mul closed form. The
    // X-gradients step every pixel; the Y-gradients step every row.
    // Accumulate in double: float accumulators drift enough across a row to
    // flip depth compares at the far edge (nv2a_depth right_blue_wins).
    const double laStepX = (double)(by - cy) * InvArea;
    const double lbStepX = (double)(cy - ay) * InvArea;
    const double lcStepX = (double)(ay - by) * InvArea;
    const double laStepY = (double)(cx - bx) * InvArea;
    const double lbStepY = (double)(ax - cx) * InvArea;
    const double lcStepY = (double)(bx - ax) * InvArea;
    const float px0 = (float)MinX + 0.5f;
    // A worker starting partway through a triangle must reach the exact
    // serial edge values. Re-seeding at the band boundary changes rounding
    // and can flip coverage, depth or a nearest-neighbor texel.
    const float py0 = (float)SeedY + 0.5f;
    double laRow = ((double)(cx - bx) * (py0 - by) - (double)(cy - by) * (px0 - bx)) * InvArea;
    double lbRow = ((double)(ax - cx) * (py0 - cy) - (double)(ay - cy) * (px0 - cx)) * InvArea;
    double lcRow = ((double)(bx - ax) * (py0 - ay) - (double)(by - ay) * (px0 - ax)) * InvArea;

    for(int Y = SeedY; Y < MinY; ++Y)
    {
        laRow += laStepY;
        lbRow += lbStepY;
        lcRow += lcStepY;
    }

    // Per-triangle texture-vertex constants. The generic loop re-read these
    // array elements for every pixel; bound stages are compacted once so the
    // per-pixel loop only touches registers. Values and operation order are
    // unchanged, so rendered output is identical.
    ULONG BoundStage[EmuNv2aTextureStageCount] = {};
    float StageU0[EmuNv2aTextureStageCount] = {};
    float StageU1[EmuNv2aTextureStageCount] = {};
    float StageU2[EmuNv2aTextureStageCount] = {};
    float StageV0[EmuNv2aTextureStageCount] = {};
    float StageV1[EmuNv2aTextureStageCount] = {};
    float StageV2[EmuNv2aTextureStageCount] = {};
    float StageIW0[EmuNv2aTextureStageCount] = {};
    float StageIW1[EmuNv2aTextureStageCount] = {};
    float StageIW2[EmuNv2aTextureStageCount] = {};
    ULONG BoundStageCount = 0;
    for(ULONG Stage = 0; Stage < EmuNv2aTextureStageCount; ++Stage)
    {
        if(T->Sampler[Stage] == nullptr)
        {
            continue;
        }
        BoundStage[BoundStageCount] = Stage;
        StageU0[BoundStageCount] = TexCoords->U[Stage][i0];
        StageU1[BoundStageCount] = TexCoords->U[Stage][i1];
        StageU2[BoundStageCount] = TexCoords->U[Stage][i2];
        StageV0[BoundStageCount] = TexCoords->V[Stage][i0];
        StageV1[BoundStageCount] = TexCoords->V[Stage][i1];
        StageV2[BoundStageCount] = TexCoords->V[Stage][i2];
        StageIW0[BoundStageCount] = TexCoords->InverseW[Stage][i0];
        StageIW1[BoundStageCount] = TexCoords->InverseW[Stage][i1];
        StageIW2[BoundStageCount] = TexCoords->InverseW[Stage][i2];
        BoundStageCount++;
    }

    for(int Y = MinY; Y < MaxY; Y++)
    {
        float la = (float)laRow;
        float lb = (float)lbRow;
        float lc = (float)lcRow;
        double laAcc = laRow;
        double lbAcc = lbRow;
        double lcAcc = lcRow;
        for(int X = MinX; X < MaxX; X++)
        {
            // Barycentric weights of a, b, c (sum to 1 inside the triangle).
            // Inverted inside test keeps the original continue semantics while
            // guaranteeing the incremental step runs for every pixel.
            if(!(la < -1e-4f || lb < -1e-4f || lc < -1e-4f))
            {
                ULONG Color;
                if(Uniform)
                {
                    Color = Ca;
                }
                else
                {
                    ULONG A = EmuNv2aClampByte(la * Aa + lb * Ab + lc * Ac);
                    ULONG R = EmuNv2aClampByte(la * Ra + lb * Rb + lc * Rc);
                    ULONG G = EmuNv2aClampByte(la * Ga + lb * Gb + lc * Gc);
                    ULONG B = EmuNv2aClampByte(la * Bva + lb * Bvb + lc * Bvc);
                    Color = (A << 24) | (R << 16) | (G << 8) | B;
                }

                float U[EmuNv2aTextureStageCount] = {};
                float V[EmuNv2aTextureStageCount] = {};
                for(ULONG Bound = 0; Bound < BoundStageCount; ++Bound)
                {
                    const ULONG Stage = BoundStage[Bound];
                    // Perspective-correct texcoords: interpolate u/w, v/w and 1/w.
                    float iw = la * StageIW0[Bound] + lb * StageIW1[Bound] +
                               lc * StageIW2[Bound];
                    float inv = (iw > 1e-9f || iw < -1e-9f) ? (1.0f / iw) : 0.0f;
                    U[Stage] =
                        (la * StageU0[Bound] * StageIW0[Bound] +
                         lb * StageU1[Bound] * StageIW1[Bound] +
                         lc * StageU2[Bound] * StageIW2[Bound]) *
                        inv;
                    V[Stage] =
                        (la * StageV0[Bound] * StageIW0[Bound] +
                         lb * StageV1[Bound] * StageIW1[Bound] +
                         lc * StageV2[Bound] * StageIW2[Bound]) *
                        inv;
                }
                const float z = la * az + lb * bz + lc * cz;
                if(P8TileFastPath)
                {
                    EmuNv2aShadeP8TilePixel(T, X, Y, z, U[0], V[0], Color);
                }
                else
                {
                    ULONG Secondary = 0;
                    if(const ULONG* Colors = T->SecondaryColor)
                    {
                        for(ULONG Shift = 0; Shift < 32; Shift += 8)
                        {
                            const ULONG Value = EmuNv2aClampByte(
                                la * ((Colors[i0] >> Shift) & 255) +
                                lb * ((Colors[i1] >> Shift) & 255) +
                                lc * ((Colors[i2] >> Shift) & 255));
                            Secondary |= Value << Shift;
                        }
                    }
                    EmuNv2aShadePixel(T, X, Y, z, Color, U, V, Secondary);
                }
            }
            laAcc += laStepX;
            lbAcc += lbStepX;
            lcAcc += lcStepX;
            la = (float)laAcc;
            lb = (float)lbAcc;
            lc = (float)lcAcc;
        }
        laRow += laStepY;
        lbRow += lbStepY;
        lcRow += lcStepY;
    }
}

static bool EmuNv2aFillAxisAlignedQuad(const EmuNv2aRasterTarget* Target,
                                       const float* VX, const float* VY,
                                       const float* VZ, const float* VW,
                                       const EmuNv2aTextureCoordinateArrays* TexCoords,
                                       const ULONG* VC, ULONG Base)
{
    if(Target->SecondaryColor || !cxbx::nv2a::CanRasterizeHomogeneousTriangle(VW[Base], VW[Base + 1], VW[Base + 2]) ||
       !cxbx::nv2a::CanRasterizeHomogeneousTriangle(
           VW[Base], VW[Base + 2], VW[Base + 3]))
    {
        // Fall back to the triangle path, which records the rejection.
        return false;
    }

    const auto NearlyEqual = [](float A, float B)
    {
        const float Difference = A - B;
        return Difference > -0.01f && Difference < 0.01f;
    };
    const ULONG I0 = Base;
    const ULONG I1 = Base + 1;
    const ULONG I2 = Base + 2;
    const ULONG I3 = Base + 3;
    const bool VerticalFirst = NearlyEqual(VX[I0], VX[I1]) &&
                               NearlyEqual(VX[I2], VX[I3]) &&
                               NearlyEqual(VY[I0], VY[I3]) &&
                               NearlyEqual(VY[I1], VY[I2]);
    const bool HorizontalFirst = NearlyEqual(VY[I0], VY[I1]) &&
                                 NearlyEqual(VY[I2], VY[I3]) &&
                                 NearlyEqual(VX[I0], VX[I3]) &&
                                 NearlyEqual(VX[I1], VX[I2]);
    if(!VerticalFirst && !HorizontalFirst)
    {
        return false;
    }

    const float Left = VX[I0];
    const float Top = VY[I0];
    const float Right = VerticalFirst ? VX[I2] : VX[I1];
    const float Bottom = VerticalFirst ? VY[I1] : VY[I2];
    if(!std::isfinite(Left) || !std::isfinite(Top) ||
       !std::isfinite(Right) || !std::isfinite(Bottom))
    {
        return false;
    }
    if(Right - Left < 0.01f || Bottom - Top < 0.01f)
    {
        return false;
    }

    if(Right < static_cast<float>(Target->ClipMinX) ||
       Bottom < static_cast<float>(Target->ClipMinY) ||
       Left >= static_cast<float>(Target->ClipMaxX) ||
       Top >= static_cast<float>(Target->ClipMaxY))
    {
        return true;
    }

    const float ClippedLeft = Left < static_cast<float>(Target->ClipMinX)
                                  ? static_cast<float>(Target->ClipMinX)
                                  : Left;
    const float ClippedTop = Top < static_cast<float>(Target->ClipMinY)
                                 ? static_cast<float>(Target->ClipMinY)
                                 : Top;
    const float ClippedRight =
        Right >= static_cast<float>(Target->ClipMaxX)
            ? static_cast<float>(Target->ClipMaxX - 1)
            : Right;
    const float ClippedBottom =
        Bottom >= static_cast<float>(Target->ClipMaxY)
            ? static_cast<float>(Target->ClipMaxY - 1)
            : Bottom;

    int MinX = static_cast<int>(ClippedLeft);
    int MinY = static_cast<int>(ClippedTop);
    int MaxX = static_cast<int>(ClippedRight) + 1;
    int MaxY = static_cast<int>(ClippedBottom) + 1;

    const ULONG TopRight = VerticalFirst ? I3 : I1;
    const ULONG BottomLeft = VerticalFirst ? I1 : I3;
    const ULONG BottomRight = I2;
    const bool UniformColor = VC[I0] == VC[TopRight] &&
                              VC[I0] == VC[BottomLeft] &&
                              VC[I0] == VC[BottomRight];

    // Span-specialized untextured fill: constant diffuse, plain SRC_ALPHA
    // blending, 24-bit depth. Fades and tint quads otherwise pay the full
    // per-pixel combiner path for a constant color.
    if(Target->Sampler[0] == nullptr && Target->Sampler[1] == nullptr &&
       Target->Sampler[2] == nullptr && Target->Sampler[3] == nullptr &&
       Target->CombinerMode == EmuNv2aCombinerDiffuse &&
       !Target->FinalCombiner && !Target->AlphaTest &&
       Target->BlendEnable && Target->BlendSFactor == 0x0302 &&
       Target->BlendDFactor == 0x0303 &&
       Target->BlendEquation == 0x8006 && Target->Depth != nullptr &&
       Target->DepthFormat == 2 && Target->DepthTest &&
       Target->DepthWrite && Target->DepthFunc == 0x0206 &&
       !Target->StencilTest && UniformColor)
    {
        InterlockedIncrement(&g_EmuPerfFlatSpans);
        EmuNv2aFillFlatBlendQuadSpans(
            Target, I0, TopRight, BottomRight, BottomLeft, VZ,
            Left, Right, Top, Bottom, MinX, MaxX, MinY, MaxY, VC[I0]);
        return true;
    }

    bool Affine = true;
    for(ULONG Stage = 0; Stage < EmuNv2aTextureStageCount; ++Stage)
    {
        if(Target->Sampler[Stage] != nullptr &&
           !cxbx::nv2a::CanUseAffineQuadInterpolation(
               TexCoords->InverseW[Stage][I0],
               TexCoords->InverseW[Stage][TopRight],
               TexCoords->InverseW[Stage][BottomRight],
               TexCoords->InverseW[Stage][BottomLeft]))
        {
            Affine = false;
            break;
        }
    }
    const bool P8TileFastPath = EmuNv2aCanUseP8TileFastPath(Target);
    // Span-specialized variant: same fast-path state plus a linear (unswizzled)
    // source and non-mirrored addressing, which the dedicated loop handles.
    const EmuNv2aSampler* P8FastSampler = Target->Sampler[0];
    const bool P8LinearSpanPath =
        P8TileFastPath && Target->CombinerMode == EmuNv2aCombinerTexture &&
        P8FastSampler != nullptr &&
        (P8FastSampler->Control0 & cxbx::nv2a::TextureControl0AlphaKillEnable) == 0 &&
        !P8FastSampler->Swizzled &&
        (P8FastSampler->Address & 7u) != 2u &&
        ((P8FastSampler->Address >> 8) & 7u) != 2u;
    if(Affine)
    {
        if(P8LinearSpanPath)
        {
            InterlockedIncrement(&g_EmuPerfP8Spans);
            EmuNv2aFillP8LinearQuadSpans(
                Target, TexCoords, I0, TopRight, BottomRight, BottomLeft,
                VZ, Left, Right, Top, Bottom, MinX, MaxX, MinY, MaxY);
            return true;
        }
        const float InverseWidth = 1.0f / (Right - Left);
        const float InverseHeight = 1.0f / (Bottom - Top);
        const float FirstTx =
            (static_cast<float>(MinX) + 0.5f - Left) * InverseWidth;
        for(int Y = MinY; Y < MaxY; ++Y)
        {
            const float PixelY = static_cast<float>(Y) + 0.5f;
            if(PixelY < Top || PixelY > Bottom)
            {
                continue;
            }
            const float Ty = (PixelY - Top) * InverseHeight;
            cxbx::nv2a::AffineQuadSpan U[EmuNv2aTextureStageCount] = {};
            cxbx::nv2a::AffineQuadSpan V[EmuNv2aTextureStageCount] = {};
            for(ULONG Stage = 0; Stage < EmuNv2aTextureStageCount; ++Stage)
            {
                if(Target->Sampler[Stage] == nullptr)
                {
                    continue;
                }
                U[Stage] = cxbx::nv2a::BuildAffineQuadSpan(
                    TexCoords->U[Stage][I0], TexCoords->U[Stage][TopRight],
                    TexCoords->U[Stage][BottomRight],
                    TexCoords->U[Stage][BottomLeft], Ty, FirstTx,
                    InverseWidth);
                V[Stage] = cxbx::nv2a::BuildAffineQuadSpan(
                    TexCoords->V[Stage][I0], TexCoords->V[Stage][TopRight],
                    TexCoords->V[Stage][BottomRight],
                    TexCoords->V[Stage][BottomLeft], Ty, FirstTx,
                    InverseWidth);
            }
            auto Z = cxbx::nv2a::BuildAffineQuadSpan(
                VZ[I0], VZ[TopRight], VZ[BottomRight], VZ[BottomLeft],
                Ty, FirstTx, InverseWidth);
            cxbx::nv2a::AffineQuadSpan Channels[4] = {};
            if(!UniformColor)
            {
                for(int Channel = 0; Channel < 4; ++Channel)
                {
                    const int Shift = Channel * 8;
                    Channels[Channel] = cxbx::nv2a::BuildAffineQuadSpan(
                        static_cast<float>((VC[I0] >> Shift) & 0xFFu),
                        static_cast<float>((VC[TopRight] >> Shift) & 0xFFu),
                        static_cast<float>((VC[BottomRight] >> Shift) & 0xFFu),
                        static_cast<float>((VC[BottomLeft] >> Shift) & 0xFFu),
                        Ty, FirstTx, InverseWidth);
                }
            }

            for(int X = MinX; X < MaxX; ++X)
            {
                const float PixelX = static_cast<float>(X) + 0.5f;
                if(PixelX >= Left && PixelX <= Right)
                {
                    ULONG Color = VC[I0];
                    if(!UniformColor)
                    {
                        Color = EmuNv2aClampByte(Channels[3].value) << 24 |
                                EmuNv2aClampByte(Channels[2].value) << 16 |
                                EmuNv2aClampByte(Channels[1].value) << 8 |
                                EmuNv2aClampByte(Channels[0].value);
                    }
                    if(P8TileFastPath)
                    {
                        EmuNv2aShadeP8TilePixel(
                            Target, X, Y, Z.value, U[0].value, V[0].value, Color);
                    }
                    else
                    {
                        float PixelU[EmuNv2aTextureStageCount] = {};
                        float PixelV[EmuNv2aTextureStageCount] = {};
                        for(ULONG Stage = 0; Stage < EmuNv2aTextureStageCount;
                            ++Stage)
                        {
                            PixelU[Stage] = U[Stage].value;
                            PixelV[Stage] = V[Stage].value;
                        }
                        EmuNv2aShadePixel(Target, X, Y, Z.value, Color,
                                          PixelU, PixelV);
                    }
                }
                for(ULONG Stage = 0; Stage < EmuNv2aTextureStageCount; ++Stage)
                {
                    U[Stage].value += U[Stage].step;
                    V[Stage].value += V[Stage].step;
                }
                Z.value += Z.step;
                if(!UniformColor)
                {
                    for(auto& Channel : Channels)
                    {
                        Channel.value += Channel.step;
                    }
                }
            }
        }
        return true;
    }

    for(int Y = MinY; Y < MaxY; ++Y)
    {
        const float PixelY = static_cast<float>(Y) + 0.5f;
        if(PixelY < Top || PixelY > Bottom)
        {
            continue;
        }
        const float Ty = (PixelY - Top) / (Bottom - Top);
        for(int X = MinX; X < MaxX; ++X)
        {
            const float PixelX = static_cast<float>(X) + 0.5f;
            if(PixelX < Left || PixelX > Right)
            {
                continue;
            }
            const float Tx = (PixelX - Left) / (Right - Left);
            const float W0 = (1.0f - Tx) * (1.0f - Ty);
            const float W1 = Tx * (1.0f - Ty);
            const float W2 = Tx * Ty;
            const float W3 = (1.0f - Tx) * Ty;

            ULONG Color = VC[I0];
            if(!UniformColor)
            {
                const auto Channel = [&](int Shift)
                {
                    return EmuNv2aClampByte(
                        W0 * static_cast<float>((VC[I0] >> Shift) & 0xFFu) +
                        W1 * static_cast<float>((VC[TopRight] >> Shift) & 0xFFu) +
                        W2 * static_cast<float>((VC[BottomRight] >> Shift) & 0xFFu) +
                        W3 * static_cast<float>((VC[BottomLeft] >> Shift) & 0xFFu));
                };
                Color = (Channel(24) << 24) | (Channel(16) << 16) |
                        (Channel(8) << 8) | Channel(0);
            }

            float U[EmuNv2aTextureStageCount] = {};
            float V[EmuNv2aTextureStageCount] = {};
            for(ULONG Stage = 0; Stage < EmuNv2aTextureStageCount; ++Stage)
            {
                if(Target->Sampler[Stage] == nullptr)
                {
                    continue;
                }
                const float InvW =
                    W0 * TexCoords->InverseW[Stage][I0] +
                    W1 * TexCoords->InverseW[Stage][TopRight] +
                    W2 * TexCoords->InverseW[Stage][BottomRight] +
                    W3 * TexCoords->InverseW[Stage][BottomLeft];
                const float ReciprocalW = InvW > 1e-9f || InvW < -1e-9f
                                              ? 1.0f / InvW
                                              : 0.0f;
                U[Stage] =
                    (W0 * TexCoords->U[Stage][I0] * TexCoords->InverseW[Stage][I0] +
                     W1 * TexCoords->U[Stage][TopRight] * TexCoords->InverseW[Stage][TopRight] +
                     W2 * TexCoords->U[Stage][BottomRight] * TexCoords->InverseW[Stage][BottomRight] +
                     W3 * TexCoords->U[Stage][BottomLeft] * TexCoords->InverseW[Stage][BottomLeft]) *
                    ReciprocalW;
                V[Stage] =
                    (W0 * TexCoords->V[Stage][I0] * TexCoords->InverseW[Stage][I0] +
                     W1 * TexCoords->V[Stage][TopRight] * TexCoords->InverseW[Stage][TopRight] +
                     W2 * TexCoords->V[Stage][BottomRight] * TexCoords->InverseW[Stage][BottomRight] +
                     W3 * TexCoords->V[Stage][BottomLeft] * TexCoords->InverseW[Stage][BottomLeft]) *
                    ReciprocalW;
            }
            const float Z = W0 * VZ[I0] + W1 * VZ[TopRight] +
                            W2 * VZ[BottomRight] + W3 * VZ[BottomLeft];
            EmuNv2aShadePixel(Target, X, Y, Z, Color, U, V);
        }
    }
    return true;
}

// Phase 0 draw: fetch pre-transformed vertices from the position/diffuse arrays,
// assemble the active primitive, and flat-shade each triangle into the bound
// color surface. Proves the pushbuffer -> pixels path without a vertex program,
// z-buffer, or texturing.
static ULONG g_EmuNv2aRasterLogCount = 0;

// Raster trace budget (CXBX_NV2A_RASTER_LOG=<n>): the per-draw "NV2A raster"
// lines print for the first <n> rasterized draws of the run. A title whose
// broken draws come later in the frame (Samurai Shodown V's palettized tiles
// start ~draw 2 of late frames but after the early boot draws) needs the
// budget raised to be visible.
static ULONG EmuNv2aRasterLogBudget(ULONG Default)
{
    static LONG s_Budget = -1;
    if(s_Budget < 0)
    {
        char Value[16] = { 0 };
        s_Budget = GetEnvironmentVariableA("CXBX_NV2A_RASTER_LOG", Value, sizeof(Value)) != 0
                       ? (LONG)strtoul(Value, NULL, 0)
                       : 0;
    }
    return s_Budget > 0 ? (ULONG)s_Budget : Default;
}

// Self-profiling scope (CXBX_NV2A_PERF=1): accumulate rasterization time per
// raster entry into the shared window reported by the pusher scope. All three
// raster entries need it: Samurai Shodown V's background strips rasterize via
// the inline path, whose cost previously hid inside the pusher's number.
struct EmuNv2aRasterPerfScope
{
    bool Active;
    LARGE_INTEGER Start;
    explicit EmuNv2aRasterPerfScope(bool Enabled) : Active(Enabled)
    {
        if(Active)
        {
            QueryPerformanceCounter(&Start);
        }
    }
    ~EmuNv2aRasterPerfScope()
    {
        if(!Active)
        {
            return;
        }
        LARGE_INTEGER End, Freq;
        QueryPerformanceCounter(&End);
        QueryPerformanceFrequency(&Freq);
        InterlockedExchangeAdd64(
            &g_EmuPerfRasterNs,
            static_cast<LONG>((End.QuadPart - Start.QuadPart) * 1000000000 /
                              Freq.QuadPart));
    }
};

static void EmuNv2aRasterizeInlineArray(
    const cxbx::nv2a::PgraphVertexBatchAction& Batch, ULONG BeginOp)
{
    EmuNv2aRasterPerfScope PerfScope(EmuNv2aPerfEnabled());
    cxbx::nv2a::PgraphVertexLayout Layout{};
    if(Batch.overflow ||
       !cxbx::nv2a::BuildPgraphInlineVertexLayout(
           g_EmuNv2aVertexState, Layout))
    {
        if(g_EmuNv2aRasterLogCount < EmuNv2aRasterLogBudget(16))
        {
            printf("Emu (0x%lX): NV2A raster: invalid inline batch words=%lu overflow=%u.\n",
                   GetCurrentThreadId(), static_cast<ULONG>(Batch.wordCount),
                   Batch.overflow ? 1u : 0u);
            fflush(stdout);
            g_EmuNv2aRasterLogCount++;
        }
        return;
    }

    const ULONG VertexSize = static_cast<ULONG>(Layout.stride);
    const ULONG ByteCount =
        static_cast<ULONG>(Batch.wordCount) * sizeof(ULONG);
    ULONG VertexCount = ByteCount / VertexSize;
    if(VertexCount < 3)
    {
        return;
    }

    if(g_EmuNv2aRasterLogCount < EmuNv2aRasterLogBudget(16))
    {
        printf("Emu (0x%lX): NV2A raster: inline words=%lu stride=%lu verts=%lu formats=0x%.08lX/0x%.08lX/0x%.08lX.\n",
               GetCurrentThreadId(), static_cast<ULONG>(Batch.wordCount),
               VertexSize, VertexCount,
               static_cast<ULONG>(
                   g_EmuNv2aVertexState
                       .arrays[cxbx::nv2a::PgraphVertexPositionAttribute]
                       .format),
               static_cast<ULONG>(
                   g_EmuNv2aVertexState
                       .arrays[cxbx::nv2a::PgraphVertexDiffuseAttribute]
                       .format),
               static_cast<ULONG>(
                   g_EmuNv2aVertexState
                       .arrays[cxbx::nv2a::PgraphVertexTexcoord0Attribute]
                       .format));
        for(ULONG Attribute = 0;
            Attribute < cxbx::nv2a::PgraphVertexAttributeCount;
            Attribute++)
        {
            if(Layout.offsets[Attribute] !=
               cxbx::nv2a::PgraphVertexLayoutUnusedOffset)
            {
                printf("NV2A| inline attr=%lu fmt=0x%.08lX offset=%lu\n",
                       Attribute,
                       static_cast<ULONG>(
                           Layout.vertexState.arrays[Attribute].format),
                       static_cast<ULONG>(Layout.offsets[Attribute]));
            }
        }
        fflush(stdout);
        g_EmuNv2aRasterLogCount++;
    }

    EmuNv2aRasterizeDrawArrays(
        cxbx::nv2a::BuildPgraphInlineVertexFetchPlan(Layout),
        g_EmuNv2aTransformState,
        BeginOp, 0, VertexCount, nullptr,
        { reinterpret_cast<const BYTE*>(
              g_EmuNv2aVertexSubmissionState.inlineWords.data()),
          ByteCount });
}

static void EmuNv2aRasterizeImmediateVertices(
    const cxbx::nv2a::PgraphVertexBatchAction& Batch, ULONG BeginOp)
{
    EmuNv2aRasterPerfScope PerfScope(EmuNv2aPerfEnabled());
    const ULONG WordsPerVertex =
        static_cast<ULONG>(cxbx::nv2a::PgraphImmediateWordsPerVertex);
    if(Batch.overflow || Batch.wordCount % WordsPerVertex != 0)
    {
        return;
    }

    const ULONG VertexCount =
        static_cast<ULONG>(Batch.wordCount) / WordsPerVertex;
    if(VertexCount < 3)
    {
        return;
    }

    const cxbx::nv2a::PgraphVertexLayout Layout =
        cxbx::nv2a::BuildPgraphImmediateVertexLayout(
            g_EmuNv2aVertexState,
            g_EmuNv2aVertexSubmissionState.immediateFormats);

    g_EmuNv2aRasterizingImmediate = true;
    EmuNv2aRasterizeDrawArrays(
        cxbx::nv2a::BuildPgraphInlineVertexFetchPlan(Layout),
        g_EmuNv2aTransformState,
        BeginOp, 0, VertexCount, nullptr,
        { reinterpret_cast<const BYTE*>(
              g_EmuNv2aVertexSubmissionState.immediateWords.data()),
          Batch.wordCount * sizeof(std::uint32_t) });
    g_EmuNv2aRasterizingImmediate = false;
}

// A worker owns disjoint clip rows, not a range of primitives. Every row sees
// the same overlapping primitives in guest submission order.
struct EmuNv2aFillChunk
{
    EmuNv2aRasterTarget Target;
    const EmuNv2aTextureCoordinateArrays* TexCoords;
    const float* VX;
    const float* VY;
    const float* VZ;
    const float* VW;
    const ULONG* VC;
    ULONG BeginOp;
    ULONG Count;
};

// Worker count is tunable (CXBX_NV2A_RASTER_WORKERS, default 3): fill
// threads stream read-modify-write into the shared surface, and the sweet
// spot depends on the host's cache hierarchy.
static ULONG EmuNv2aQuadWorkerCountActive = 0xFFFFFFFFu;
#define EmuNv2aQuadWorkerCount 8

static ULONG EmuNv2aQuadWorkerCountActiveGet()
{
    if(EmuNv2aQuadWorkerCountActive != 0xFFFFFFFFu)
    {
        return EmuNv2aQuadWorkerCountActive;
    }
    char Buffer[8] = { 0 };
    ULONG Workers = 3;
    if(GetEnvironmentVariableA("CXBX_NV2A_RASTER_WORKERS", Buffer,
                               sizeof(Buffer)) != 0)
    {
        const ULONG Parsed = static_cast<ULONG>(strtoul(Buffer, NULL, 0));
        Workers = Parsed > 7 ? 7 : Parsed;
    }
    EmuNv2aQuadWorkerCountActive = Workers;
    return Workers;
}

// Vertex-transform work: per-vertex independent, so a draw's [Begin, End)
// range splits contiguously across the pool with unchanged output. Each chunk
// carries its own attribute staging scratch: the fetch path stages attribute
// bytes through it per vertex, and a shared scratch would cross-contaminate
// parallel workers.
struct EmuNv2aTransformChunk
{
    EmuNv2aVertexAttributeMemoryContext AttributeMemory;
    EmuNv2aVertexAttributeScratchRow
        AttributeScratch[cxbx::nv2a::PgraphVertexAttributeCount] = {};
    const cxbx::nv2a::PgraphVertexFetchPlan* VertexFetchPlan;
    const cxbx::nv2a::PgraphTransformState* TransformState;
    const EmuNv2aTextureModes* TextureMode;
    const char* DrawKind;
    const std::uint32_t* Indices;
    ULONG Start;
    ULONG Begin;
    ULONG End;
    bool VpActive;
    bool Inline;
    bool AnySamplerReady;
};

enum EmuNv2aPoolWorkKind
{
    EmuNv2aPoolWorkFill,
    EmuNv2aPoolWorkTransform,
};

static HANDLE g_EmuQuadWorkerThreads[EmuNv2aQuadWorkerCount] = {};
static HANDLE g_EmuQuadWorkStart[EmuNv2aQuadWorkerCount] = {};
static HANDLE g_EmuQuadWorkDone[EmuNv2aQuadWorkerCount] = {};
static EmuNv2aFillChunk g_EmuFillChunk[1 + EmuNv2aQuadWorkerCount] = {};
static EmuNv2aTransformChunk g_EmuTransformChunk[1 + EmuNv2aQuadWorkerCount] = {};
static volatile LONG g_EmuQuadPoolReady = 0;
static bool g_EmuQuadPoolShutdown = false;

static volatile LONG g_EmuPoolWorkKind = EmuNv2aPoolWorkFill;

// Shared per-draw transformed-vertex output storage (per-index writes; draws
// are serialized on the pusher thread). Formerly a function-local static.
static EmuNv2aRasterVertexStorage RasterVertices{};
static int VertexTraceEnabled = -1;
static int ImmediateVertexTraceEnabled = -1;

static void EmuNv2aCopyRasterVertex(ULONG To, ULONG From)
{
    auto& V = RasterVertices;
    V.X[To] = V.X[From];
    V.Y[To] = V.Y[From];
    V.Z[To] = V.Z[From];
    V.W[To] = V.W[From];
    V.DiffuseColor[To] = V.DiffuseColor[From];
    V.SecondaryColor[To] = V.SecondaryColor[From];
    for(ULONG Stage = 0; Stage < EmuNv2aTextureStageCount; ++Stage)
    {
        V.TextureU[Stage][To] = V.TextureU[Stage][From];
        V.TextureV[Stage][To] = V.TextureV[Stage][From];
        V.TextureInverseW[Stage][To] = V.TextureInverseW[Stage][From];
    }
}

// Each worker only reads back vertices already committed within its range.
static void EmuNv2aTransformVertexRange(const EmuNv2aTransformChunk* Ctx)
{
    const EmuNv2aVertexAttributeMemoryContext& AttributeMemory =
        Ctx->AttributeMemory;
    const cxbx::nv2a::PgraphVertexFetchPlan& VertexFetchPlan =
        *Ctx->VertexFetchPlan;
    const cxbx::nv2a::PgraphTransformState& TransformState =
        *Ctx->TransformState;
    const EmuNv2aTextureModes& TextureMode = *Ctx->TextureMode;

    // Repeated indices in a draw reference the same inputs and constants.
    // Scope validity to this worker's range so later draws see guest writes.
    const bool Reuse = Ctx->Indices && !Ctx->Inline &&
                       !EmuNv2aCaptureForFrame(g_EmuNv2aDebugFrame);
    cxbx::nv2a::RasterVertexCache Cache;
    const int InstructionCount = static_cast<int>(TransformState.programInstructionCount);
    const int ProgramStart = static_cast<int>((std::min)(TransformState.programStart,
                                                         TransformState.programInstructionCount));
    const bool Grouped = Ctx->VpActive && Ctx->End - Ctx->Begin >= 4 &&
                         TransformState.programStart < TransformState.programInstructionCount &&
                         !EmuNv2aCaptureForFrame(g_EmuNv2aDebugFrame) &&
                         !(Ctx->Inline && ImmediateVertexTraceEnabled == 1);
    const unsigned GroupSize = Grouped && Ctx->End - Ctx->Begin >= 8 &&
                                       XTL::VshDiagnostics::WideVertexGroupsEnabled()
                                   ? 8u
                                   : 4u;
    cxbx::nv2a::PgraphVertexProgramInput Inputs[8];
    ULONG Destinations[8];
    unsigned Pending = 0;
    const auto RunGroup = [&]<unsigned Width>()
    {
        const float* Lanes[Width];
        for(unsigned Lane = 0; Lane < Width; ++Lane)
        {
            Lanes[Lane] = Inputs[Lane < Pending ? Lane : 0].data();
        }
        XTL::VshDiagnostics::VertexShaderOutput Outputs[Width];
        const auto Program = std::span(TransformState.program).first(TransformState.programInstructionCount * 4u);
        const bool Ran = XTL::VshDiagnostics::ExecuteRasterVertexGroup(
            Program, TransformState.programStart, TransformState.constants.data(), Lanes, Outputs);
        for(unsigned Lane = 0; Lane < Pending; ++Lane)
        {
            const ULONG To = Destinations[Lane];
            auto& Output = Outputs[Lane];
            if(!Ran)
            {
                EmuVshExecuteProgramRaster(Program.data(), InstructionCount, ProgramStart,
                                           TransformState.constants.data(), Lanes[Lane],
                                           Output.position, Output.colors, Output.texCoords);
            }
            const auto Vertex = EmuNv2aBuildVertexProgramRasterVertex(Output, Ctx->AnySamplerReady);
            EmuNv2aCommitRasterVertex(RasterVertices, To, Vertex, EmuNv2aProjectRasterVertexTextures(Vertex, TextureMode));
        }
    };
    const auto FlushGroup = [&]()
    {
        if(Pending > 4)
        {
            RunGroup.operator()<8>();
        }
        else
        {
            RunGroup.operator()<4>();
        }
        Cache.commit(EmuNv2aCopyRasterVertex);
        Pending = 0;
    };
    InterlockedExchangeAdd(&g_EmuPerfVertices, Ctx->End - Ctx->Begin);
    for(ULONG i = Ctx->Begin; i < Ctx->End; i++)
    {
        ULONG Index = Ctx->Indices == nullptr ? Ctx->Start + i : Ctx->Indices[i];
        if(Reuse && Cache.reuse({ Ctx->Indices, Ctx->End }, i, Pending ? Destinations[0] : i,
                                EmuNv2aCopyRasterVertex, FlushGroup))
        {
            continue;
        }
        EmuNv2aRasterVertex Vertex{};
        cxbx::nv2a::PgraphVertexComponents RawPosition{};

        if(Ctx->VpActive)
        {
            // Gather all bound attribute arrays into the 16 vertex-program input
            // registers (x,y,z default 0, w default 1), then transform on the CPU.
            const auto VertexProgramAttributes =
                EmuNv2aCollectVertexProgramAttributes(
                    AttributeMemory, VertexFetchPlan,
                    static_cast<std::uint32_t>(Index));
            const auto Input = cxbx::nv2a::BuildPgraphVertexProgramInput(
                VertexProgramAttributes.Values, VertexProgramAttributes.SuppliedAttributeMask);
            if(Grouped)
            {
                Inputs[Pending] = Input;
                Destinations[Pending++] = i;
                if(Pending == GroupSize)
                {
                    FlushGroup();
                }
                continue;
            }
            XTL::VshDiagnostics::VertexShaderOutput VertexProgram{};
            EmuVshExecuteProgramRaster(
                TransformState.program.data(), InstructionCount, ProgramStart, TransformState.constants.data(), Input.data(),
                VertexProgram.position, VertexProgram.colors, VertexProgram.texCoords);
            if(Ctx->Inline && ImmediateVertexTraceEnabled == 1)
            {
                printf("NVVERT| frame=%lu kind=%s vertex=%lu "
                       "v0=(%g,%g,%g,%g) v3=(%g,%g,%g,%g) "
                       "v9=(%g,%g,%g,%g) opos=(%g,%g,%g,%g) "
                       "od0=(%g,%g,%g,%g) ot0=(%g,%g,%g,%g)\n",
                       g_EmuNv2aDebugFrame, Ctx->DrawKind, i,
                       Input[0],
                       Input[1],
                       Input[2],
                       Input[3],
                       Input[12],
                       Input[13],
                       Input[14],
                       Input[15],
                       Input[36],
                       Input[37],
                       Input[38],
                       Input[39],
                       VertexProgram.position[0],
                       VertexProgram.position[1],
                       VertexProgram.position[2],
                       VertexProgram.position[3],
                       VertexProgram.colors[0],
                       VertexProgram.colors[1],
                       VertexProgram.colors[2],
                       VertexProgram.colors[3],
                       VertexProgram.texCoords[0],
                       VertexProgram.texCoords[1],
                       VertexProgram.texCoords[2],
                       VertexProgram.texCoords[3]);
                fflush(stdout);
            }
            Vertex =
                EmuNv2aBuildVertexProgramRasterVertex(VertexProgram, Ctx->AnySamplerReady);
        }
        else
        {
            const auto FixedAttributes =
                EmuNv2aCollectFixedFunctionAttributes(
                    AttributeMemory, VertexFetchPlan,
                    static_cast<std::uint32_t>(Index));
            if(!FixedAttributes.PositionValid)
            {
                continue;
            }

            const cxbx::nv2a::PgraphFixedFunctionVertexInput
                FixedInput =
                    cxbx::nv2a::BuildPgraphFixedFunctionVertexInput(
                        FixedAttributes.Values, VertexFetchPlan,
                        FixedAttributes.SuppliedAttributeMask);
            RawPosition = FixedInput.position;
            Vertex =
                EmuNv2aBuildFixedFunctionRasterVertex(
                    FixedInput, TransformState);
        }

        const EmuNv2aRasterTextureProjection TextureProjection =
            EmuNv2aProjectRasterVertexTextures(
                Vertex, TextureMode);
        EmuNv2aCommitRasterVertex(
            RasterVertices, static_cast<std::size_t>(i),
            Vertex, TextureProjection);
        if(!Ctx->VpActive)
        {
            if(VertexTraceEnabled == 1 && i < 4)
            {
                const ULONG DrawIndex = g_EmuNv2aDebugDrawIndex != 0
                                            ? g_EmuNv2aDebugDrawIndex - 1
                                            : 0;
                printf("NVVERT| frame=%lu draw=%lu kind=%s vertex=%lu index=%lu "
                       "in=(%g,%g,%g,%g) hom=(%g,%g,%g,%g) "
                       "screen=(%g,%g,%g)\n",
                       g_EmuNv2aDebugFrame, DrawIndex, Ctx->DrawKind, i, Index,
                       RawPosition[0], RawPosition[1], RawPosition[2], RawPosition[3],
                       Vertex.HomogeneousPosition[0],
                       Vertex.HomogeneousPosition[1],
                       Vertex.HomogeneousPosition[2],
                       Vertex.HomogeneousPosition[3],
                       RasterVertices.X[i], RasterVertices.Y[i],
                       RasterVertices.Z[i]);
                fflush(stdout);
            }
        }
    }
    if(Pending)
    {
        FlushGroup();
    }
}

// Fill one quad (with the off-screen pre-filter and the triangle fallback) --
// the single primitive body shared by the serial path and the chunk workers.
static void EmuNv2aRasterizeOneQuad(
    const EmuNv2aRasterTarget* Target,
    const EmuNv2aTextureCoordinateArrays* TexCoords,
    const float* VX, const float* VY, const float* VZ, const float* VW,
    const ULONG* VC, ULONG Base)
{
    float QuadMinX = VX[Base], QuadMaxX = VX[Base];
    float QuadMinY = VY[Base], QuadMaxY = VY[Base];
    for(ULONG Corner = 1; Corner < 4; ++Corner)
    {
        QuadMinX = VX[Base + Corner] < QuadMinX ? VX[Base + Corner] : QuadMinX;
        QuadMaxX = VX[Base + Corner] > QuadMaxX ? VX[Base + Corner] : QuadMaxX;
        QuadMinY = VY[Base + Corner] < QuadMinY ? VY[Base + Corner] : QuadMinY;
        QuadMaxY = VY[Base + Corner] > QuadMaxY ? VY[Base + Corner] : QuadMaxY;
    }
    if(QuadMaxX < static_cast<float>(Target->ClipMinX) ||
       QuadMaxY < static_cast<float>(Target->ClipMinY) ||
       QuadMinX >= static_cast<float>(Target->ClipMaxX) ||
       QuadMinY >= static_cast<float>(Target->ClipMaxY))
    {
        return;
    }
    InterlockedIncrement(&g_EmuPerfQuads);
    // Near-fullscreen quad diagnostic: report the vertex positions and UVs of
    // backdrop-sized quads a few times per window (stage background tracing).
    if(EmuNv2aPerfEnabled() && (QuadMaxX - QuadMinX) >= 500.0f &&
       (QuadMaxY - QuadMinY) >= 380.0f && g_EmuPerfBigDrawLogs < 8)
    {
        InterlockedIncrement(&g_EmuPerfBigDrawLogs);
        printf("NVBIGQ| quad base=%lu pos=(%g,%g)(%g,%g)(%g,%g)(%g,%g) "
               "uv=(%.3f,%.3f)(%.3f,%.3f)(%.3f,%.3f)(%.3f,%.3f)\n",
               Base, VX[Base], VY[Base], VX[Base + 1], VY[Base + 1],
               VX[Base + 2], VY[Base + 2], VX[Base + 3], VY[Base + 3],
               TexCoords->U[0][Base], TexCoords->V[0][Base],
               TexCoords->U[0][Base + 1], TexCoords->V[0][Base + 1],
               TexCoords->U[0][Base + 2], TexCoords->V[0][Base + 2],
               TexCoords->U[0][Base + 3], TexCoords->V[0][Base + 3]);
        fflush(stdout);
    }
    if(!EmuNv2aFillAxisAlignedQuad(
           Target, VX, VY, VZ, VW, TexCoords, VC, Base))
    {
        EmuNv2aFillTriangle(Target, VX, VY, VZ, VW, TexCoords, VC,
                            Base, Base + 1, Base + 2);
        EmuNv2aFillTriangle(Target, VX, VY, VZ, VW, TexCoords, VC,
                            Base, Base + 2, Base + 3);
    }
}

// A guest surface fault must still let the worker signal completion.
static ULONG EmuNv2aRasterizeFillGuarded(const EmuNv2aFillChunk& Chunk)
{
    const auto& Target = Chunk.Target;
    const auto& TextureCoordinates = *Chunk.TexCoords;
    const auto* VX = Chunk.VX;
    const auto* VY = Chunk.VY;
    const auto* VZ = Chunk.VZ;
    const auto* VW = Chunk.VW;
    const auto* VC = Chunk.VC;
    const ULONG BeginOp = Chunk.BeginOp;
    const ULONG Count = Chunk.Count;
    ULONG Triangles = 0;

    __try
    {
        switch(BeginOp)
        {
            case 5: // TRIANGLES
                for(ULONG i = 0; i + 2 < Count; i += 3)
                {
                    EmuNv2aFillTriangle(&Target, VX, VY, VZ, VW,
                                        &TextureCoordinates, VC, i, i + 1, i + 2);
                    Triangles++;
                }
                break;
            case 6: // TRIANGLE_STRIP
                for(ULONG i = 0; i + 2 < Count; i++)
                {
                    EmuNv2aFillTriangle(&Target, VX, VY, VZ, VW,
                                        &TextureCoordinates, VC, i, i + 1, i + 2);
                    Triangles++;
                }
                break;
            case 7:  // TRIANGLE_FAN
            case 10: // POLYGON
                for(ULONG i = 1; i + 1 < Count; i++)
                {
                    EmuNv2aFillTriangle(&Target, VX, VY, VZ, VW,
                                        &TextureCoordinates, VC, 0, i, i + 1);
                    Triangles++;
                }
                break;
            case 8: // QUADS
            {
                for(ULONG i = 0; i + 3 < Count; i += 4)
                {
                    EmuNv2aRasterizeOneQuad(&Target, &TextureCoordinates, VX,
                                            VY, VZ, VW, VC, i);
                    Triangles += 2;
                }
                break;
            }
            case 9: // QUAD_STRIP
                for(ULONG i = 0; i + 3 < Count; i += 2)
                {
                    EmuNv2aFillTriangle(&Target, VX, VY, VZ, VW,
                                        &TextureCoordinates, VC, i, i + 1, i + 3);
                    EmuNv2aFillTriangle(&Target, VX, VY, VZ, VW,
                                        &TextureCoordinates, VC, i, i + 3, i + 2);
                    Triangles += 2;
                }
                break;
            default:
                break;
        }
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        printf("Emu (0x%lX): NV2A raster: fault while filling (surf=0x%.08lX).\n",
               GetCurrentThreadId(), (ULONG)Target.Color);
        fflush(stdout);
    }
    return Triangles;
}

static DWORD WINAPI EmuQuadWorkerThread(LPVOID Param)
{
    const ULONG Slot = static_cast<ULONG>(reinterpret_cast<uintptr_t>(Param));
    while(!g_EmuQuadPoolShutdown)
    {
        WaitForSingleObject(g_EmuQuadWorkStart[Slot], INFINITE);
        if(g_EmuQuadPoolShutdown)
        {
            break;
        }
        if(g_EmuPoolWorkKind == EmuNv2aPoolWorkTransform)
        {
            EmuNv2aTransformVertexRange(&g_EmuTransformChunk[Slot]);
        }
        else
        {
            EmuNv2aRasterizeFillGuarded(g_EmuFillChunk[Slot + 1]);
        }
        ReleaseSemaphore(g_EmuQuadWorkDone[Slot], 1, NULL);
    }
    return 0;
}

// Lazily create the worker pool from the first large draw (the pusher/guest
// thread context; workers run pure host raster code and need no FS swap).
static void EmuNv2aEnsureQuadPool()
{
    if(g_EmuQuadPoolReady != 0)
    {
        return;
    }
    if(InterlockedCompareExchange(&g_EmuQuadPoolReady, 1, 0) != 0)
    {
        return;
    }
    const ULONG Workers = EmuNv2aQuadWorkerCountActiveGet();
    for(ULONG Slot = 0; Slot < Workers; ++Slot)
    {
        g_EmuQuadWorkStart[Slot] = CreateSemaphore(NULL, 0, 1, NULL);
        g_EmuQuadWorkDone[Slot] = CreateSemaphore(NULL, 0, 1, NULL);
        if(g_EmuQuadWorkStart[Slot] && g_EmuQuadWorkDone[Slot])
        {
            g_EmuQuadWorkerThreads[Slot] = CreateThread(
                NULL, 0, EmuQuadWorkerThread,
                reinterpret_cast<LPVOID>(static_cast<uintptr_t>(Slot)), 0, NULL);
        }
        if(!g_EmuQuadWorkerThreads[Slot])
        {
            // Only dispatch to live workers. The caller handles the remaining rows.
            if(g_EmuQuadWorkStart[Slot])
                CloseHandle(g_EmuQuadWorkStart[Slot]);
            if(g_EmuQuadWorkDone[Slot])
                CloseHandle(g_EmuQuadWorkDone[Slot]);
            EmuNv2aQuadWorkerCountActive = Slot;
            break;
        }
    }
}

static bool EmuNv2aIndependentRows(const EmuNv2aRasterTarget& Target)
{
    const int DepthBytes = Target.DepthFormat == 2 ? 4 : 2;
    if(Target.ClipMaxX > Target.PitchPx ||
       (Target.Depth && Target.ClipMaxX > Target.DepthPitchB / DepthBytes))
    {
        return false;
    }
    const auto Color = reinterpret_cast<uintptr_t>(Target.Color);
    const auto Depth = reinterpret_cast<uintptr_t>(Target.Depth);
    const auto ColorSize = Target.PitchPx * sizeof(ULONG) * Target.Height;
    const auto DepthSize = static_cast<size_t>(Target.DepthPitchB) * Target.Height;
    if(cxbx::nv2a::RasterSpansOverlap(Color, ColorSize, Depth, DepthSize))
    {
        return false;
    }
    for(const auto* Sampler : Target.Sampler)
    {
        if(Sampler && Sampler->Source)
        {
            const auto Source = reinterpret_cast<uintptr_t>(Sampler->Source);
            if(cxbx::nv2a::RasterSpansOverlap(Color, ColorSize, Source, Sampler->Size) ||
               cxbx::nv2a::RasterSpansOverlap(Depth, DepthSize, Source, Sampler->Size))
            {
                return false;
            }
        }
    }
    return true;
}

static ULONG EmuNv2aGpuBlend(ULONG F)
{
    if(F < 2)
    {
        return F + 1;
    }
    if(F >= 0x8001 && F <= 0x8004)
    {
        return F - 0x8001 + 14;
    }
    return F >= 0x300 && F <= 0x308 ? F - 0x300 + 3 : 2;
}

static void EmuNv2aGpuDraw(const EmuNv2aFillChunk& Draw)
{
    using namespace cxbx::d3d8;
    const auto& T = Draw.Target;
    HostBackendSetViewport(0, 0, T.Width, T.Height);
    HostBackendSetDepthState(0, T.Depth && T.DepthTest);
    HostBackendSetDepthState(1, T.DepthWrite);
    HostBackendSetDepthState(2, (T.DepthFunc & 7) + 1);
    HostBackendSetRasterState(15, T.AlphaTest);
    HostBackendSetRasterState(24, T.AlphaRef);
    HostBackendSetRasterState(25, (T.AlphaFunc & 7) + 1);
    HostBackendSetRasterState(27, T.BlendEnable);
    HostBackendSetRasterState(19, EmuNv2aGpuBlend(T.BlendSFactor));
    HostBackendSetRasterState(20, EmuNv2aGpuBlend(T.BlendDFactor));
    HostBackendSetRasterState(22, 1);
    HostBackendSetRasterState(72, g_EmuNv2aRenderState.blendColor);
    unsigned BlendOp = 1;
    switch(T.BlendEquation)
    {
        case 0x800A: BlendOp = 2; break;
        case 0x800B: BlendOp = 3; break;
        case 0x8007: BlendOp = 4; break;
        case 0x8008: BlendOp = 5; break;
    }
    HostBackendSetRasterState(168, g_EmuNv2aRenderState.colorWriteMask);
    HostBackendSetRasterState(171, BlendOp);
    HostBackendSetFogColor(g_EmuNv2aRenderState.fogColor);
    // Repack the live PGRAPH register banks in Xbox pixel shader
    // definition order for the backend's register-combiner interpreter.
    const auto& State = g_EmuNv2aCombinerState;
    std::uint32_t Def[60] = {};
    for(int i = 0; i < 8; ++i)
    {
        const auto& Stage = State.stages[i];
        Def[i] = Stage.alphaIcw;
        Def[10 + i] = Stage.factor0;
        Def[18 + i] = Stage.factor1;
        Def[26 + i] = Stage.alphaOcw;
        Def[34 + i] = Stage.colorIcw;
        Def[45 + i] = Stage.colorOcw;
    }
    Def[8] = State.finalCombinerCw0;
    Def[9] = State.finalCombinerCw1;
    Def[53] = State.control;
    Def[54] = State.shaderStageProgram;
    HostBackendSetPixelShader(State.control ? Def : nullptr);
    for(int Stage = 0; Stage < 4; ++Stage)
    {
        const auto* S = T.Sampler[Stage];
        if(!S)
        {
            HostBackendSetTexture(Stage, nullptr, nullptr, 0, 0, 0, 0);
            continue;
        }
        void* Key = reinterpret_cast<void*>(g_EmuNv2aTextureState.stages[Stage].offset);
        const void* Data = S->Pixels;
        unsigned Format = 21;
        unsigned Pitch = S->Width * 4;
        if(S->DxtFormat)
        {
            Data = S->Source;
            Format = S->DxtFormat;
            Pitch = ((S->Width + 3) / 4) * S->BlockBytes;
        }
        else if(S->Kind == 5)
        {
            Format = 41;
            Pitch = S->SourcePitch;
            Data = S->Source;
        }
        HostBackendSetTexture(Stage, Key, Data, Pitch, S->Width, S->Height, Format,
                              S->Kind == 5 ? S->Palette : nullptr,
                              S->Kind == 5 ? S->Pixels : nullptr);
        HostBackendSetSamplerState(Stage, 0, S->Address & 7);
        HostBackendSetSamplerState(Stage, 1, (S->Address >> 8) & 7);
        HostBackendSetSamplerState(Stage, 2, S->Bilinear ? 2 : 1);
        HostBackendSetSamplerState(Stage, 3, S->Bilinear ? 2 : 1);
    }
    // The host vertex shader adds a half pixel and reconstructs W.
    // Kelvin has already transformed these positions into screen space.
    using Vertex = RawRasterVertex;
    static std::vector<Vertex> Vertices;
    const bool Quads = Draw.BeginOp == 8 || Draw.BeginOp == 9;
    const ULONG Step = Draw.BeginOp == 8 ? 4 : 2;
    const ULONG Count = Quads ? (Draw.Count >= 4 ? (1 + (Draw.Count - 4) / Step) * 6 : 0) : Draw.Count;
    if(Count == 0)
    {
        return;
    }
    if(Vertices.size() < Count)
    {
        Vertices.resize(Count);
    }
    for(ULONG i = 0; i < Count; ++i)
    {
        constexpr ULONG Quad[6] = { 0, 1, 2, 0, 2, 3 };
        constexpr ULONG Strip[6] = { 0, 1, 3, 0, 3, 2 };
        const ULONG Src = Quads ? (i / 6) * Step + (Step == 4 ? Quad[i % 6] : Strip[i % 6]) : i;
        auto& V = Vertices[i];
        V.X = Draw.VX[Src] - 0.5f;
        V.Y = Draw.VY[Src] - 0.5f;
        V.Z = std::clamp(Draw.VZ[Src] / (T.DepthFormat == 1 ? 65535.0f : 16777215.0f), 0.0f, 1.0f);
        V.Rhw = 1.0f / Draw.VW[Src];
        // Perspective draws use clip W as an estimate of eye-space depth.
        V.Fog = cxbx::nv2a::PlanarFogFactor(g_EmuNv2aRenderState, Draw.VW[Src]);
        V.Color = Draw.VC[Src];
        V.Secondary = T.SecondaryColor ? T.SecondaryColor[Src] : 0;
        for(int Stage = 0; Stage < 4; ++Stage)
        {
            V.Tex[Stage][0] = Draw.TexCoords->U[Stage][Src];
            V.Tex[Stage][1] = Draw.TexCoords->V[Stage][Src];
            V.Tex[Stage][2] = 0;
            V.Tex[Stage][3] = 1;
        }
    }
    const ULONG Type = Quads || Draw.BeginOp == 5 ? 4 : Draw.BeginOp == 6 ? 5
                                                                          : 6;
    HostBackendDrawUP(Type, Type == 4 ? Count / 3 : Count - 2, Vertices.data(),
                      sizeof(Vertex), offsetof(Vertex, Color), offsetof(Vertex, Tex), 4,
                      offsetof(Vertex, Fog), offsetof(Vertex, Secondary));
}

static ULONG EmuNv2aRasterizeFill(EmuNv2aFillChunk& Draw)
{
    auto& Target = Draw.Target;
    // Small batches are usually sprites. A broad backdrop can be expensive
    // even when submitted as a single triangle pair or quad.
    if(Draw.Count < 512)
    {
        float Left = Draw.VX[0], Right = Left;
        float Top = Draw.VY[0], Bottom = Top;
        for(ULONG i = 1; i < Draw.Count; ++i)
        {
            Left = (std::min)(Left, Draw.VX[i]);
            Right = (std::max)(Right, Draw.VX[i]);
            Top = (std::min)(Top, Draw.VY[i]);
            Bottom = (std::max)(Bottom, Draw.VY[i]);
        }
        Left = (std::max)(Left, static_cast<float>(Target.ClipMinX));
        Right = (std::min)(Right, static_cast<float>(Target.ClipMaxX));
        Top = (std::max)(Top, static_cast<float>(Target.ClipMinY));
        Bottom = (std::min)(Bottom, static_cast<float>(Target.ClipMaxY));
        constexpr float MinParallelPixels = 32 * 1024;
        if(!(Right > Left && Bottom > Top &&
             (Right - Left) * (Bottom - Top) >= MinParallelPixels))
        {
            return EmuNv2aRasterizeFillGuarded(Draw);
        }
    }

    // Pixel tracing records the first hit in submission order.
    if(EmuNv2aPixelStatsEnabled() || !EmuNv2aIndependentRows(Target))
    {
        return EmuNv2aRasterizeFillGuarded(Draw);
    }
    EmuNv2aEnsureQuadPool();
    const ULONG Workers = EmuNv2aQuadWorkerCountActiveGet();
    if(Workers == 0 || Target.ClipMaxY - Target.ClipMinY <= static_cast<int>(Workers))
    {
        return EmuNv2aRasterizeFillGuarded(Draw);
    }

    g_EmuPoolWorkKind = EmuNv2aPoolWorkFill;
    for(ULONG Slot = 0; Slot <= Workers; ++Slot)
    {
        const auto Rows = cxbx::nv2a::PartitionRasterRows(
            Target.ClipMinY, Target.ClipMaxY, Slot, Workers + 1);
        auto& Chunk = g_EmuFillChunk[Slot];
        Chunk = Draw;
        Chunk.Target.ClipMinY = Rows.first;
        Chunk.Target.ClipMaxY = Rows.end;
        if(Slot != 0)
        {
            ReleaseSemaphore(g_EmuQuadWorkStart[Slot - 1], 1, NULL);
        }
    }
    const ULONG Triangles = EmuNv2aRasterizeFillGuarded(g_EmuFillChunk[0]);
    for(ULONG Slot = 0; Slot < Workers; ++Slot)
    {
        WaitForSingleObject(g_EmuQuadWorkDone[Slot], INFINITE);
    }
    for(ULONG Slot = 0; Slot <= Workers; ++Slot)
    {
        Target.ShadedPixels += g_EmuFillChunk[Slot].Target.ShadedPixels;
        Target.BlockPixels += g_EmuFillChunk[Slot].Target.BlockPixels;
    }
    return Triangles;
}

static void EmuNv2aRasterizeDrawArrays(
    const cxbx::nv2a::PgraphVertexFetchPlan& VertexFetchPlan,
    const cxbx::nv2a::PgraphTransformState& TransformState,
    ULONG BeginOp, ULONG Start, ULONG Count,
    const std::uint32_t* Indices,
    std::span<const BYTE> InlineData)
{
    if(!EmuNv2aRasterEnabled() || BeginOp == 0 || Count < 3)
    {
        return;
    }

    // Self-profiling scope (CXBX_NV2A_PERF=1): accumulate rasterization time
    // into the shared window reported by the pusher scope.
    EmuNv2aRasterPerfScope PerfScope(EmuNv2aPerfEnabled());

    const char* DrawKind = g_EmuNv2aRasterizingImmediate ? "immediate"
                                                         : (!InlineData.empty() ? "inline"
                                                                                : (Indices != nullptr ? "elements" : "draw_arrays"));
    if(!EmuNv2aDrawGate(DrawKind, BeginOp, Count))
    {
        return;
    }

    ULONG SurfaceBase = EmuNv2aResolveDmaBase(g_EmuNv2aSurfaceState.contextDmaColor);
    ULONG SurfaceHost = EmuNv2aHostPointer(SurfaceBase + g_EmuNv2aSurfaceState.colorOffset);
    // Fall back to treating the offset as a raw guest pointer (base-0 DMA, the
    // common Xbox case) when the color DMA base did not land on mapped memory.
    if(SurfaceHost == 0 && SurfaceBase != 0 && g_EmuNv2aSurfaceState.colorOffset != 0)
    {
        SurfaceHost = EmuNv2aHostPointer(g_EmuNv2aSurfaceState.colorOffset);
    }
    // Last resort for a real pbkit title whose color-surface DMA object this HLE
    // does not model: render into the displayed framebuffer (the surface the
    // guest last flipped to via NV_PCRTC_START).
    if(SurfaceHost == 0 && g_EmuNv2aScanoutAddress != 0)
    {
        SurfaceHost = EmuNv2aHostPointer(g_EmuNv2aScanoutAddress);
    }
    if(SurfaceHost == 0)
    {
        if(g_EmuNv2aRasterLogCount < EmuNv2aRasterLogBudget(16))
        {
            printf("Emu (0x%lX): NV2A raster: surface unresolved (dma=0x%.08lX off=0x%.08lX).\n",
                   GetCurrentThreadId(),
                   static_cast<ULONG>(
                       g_EmuNv2aSurfaceState.contextDmaColor),
                   static_cast<ULONG>(
                       g_EmuNv2aSurfaceState.colorOffset));
            fflush(stdout);
            g_EmuNv2aRasterLogCount++;
        }
        return;
    }

    int PitchB = (int)g_EmuNv2aSurfaceState.colorPitch;
    if(PitchB <= 0)
    {
        PitchB = 640 * 4;
    }
    const ULONG AaMode = (g_EmuNv2aSurfaceState.format >> 12) & 0x0Fu;
    const bool Rgb565 = (g_EmuNv2aSurfaceState.format & 0xFu) == 3 && AaMode == 0;
    const int PitchPx = PitchB / (Rgb565 ? 2 : 4);
    const int HorizontalSamples = AaMode == 1 || AaMode == 2 ? 2 : 1;
    const int Width = PitchPx / HorizontalSamples;
    int Height = (int)(g_EmuNv2aSurfaceState.clipY + g_EmuNv2aSurfaceState.clipHeight);
    if(Height <= 0 || Height > 4096)
    {
        Height = 480;
    }

    const int ClipMinX = g_EmuNv2aSurfaceState.clipWidth != 0
                             ? min(static_cast<int>(g_EmuNv2aSurfaceState.clipX), Width)
                             : 0;
    const int ClipMinY = g_EmuNv2aSurfaceState.clipHeight != 0
                             ? min(static_cast<int>(g_EmuNv2aSurfaceState.clipY), Height)
                             : 0;
    const int ClipMaxX = g_EmuNv2aSurfaceState.clipWidth != 0
                             ? min(static_cast<int>(g_EmuNv2aSurfaceState.clipX +
                                                    g_EmuNv2aSurfaceState.clipWidth),
                                   Width)
                             : Width;
    const int ClipMaxY = g_EmuNv2aSurfaceState.clipHeight != 0
                             ? min(static_cast<int>(g_EmuNv2aSurfaceState.clipY +
                                                    g_EmuNv2aSurfaceState.clipHeight),
                                   Height)
                             : Height;
    if(Width <= 0 || ClipMinX >= ClipMaxX || ClipMinY >= ClipMaxY)
    {
        return;
    }

    ULONG SurfaceBlockSize = 0;
    const ULONG SurfaceBlockBase =
        EmuContiguousBlockBase(SurfaceHost, &SurfaceBlockSize);
    const ULONGLONG SurfaceEnd =
        static_cast<ULONGLONG>(SurfaceHost) +
        static_cast<ULONGLONG>(PitchB) * static_cast<ULONGLONG>(Height);
    if(SurfaceBlockBase == 0 || SurfaceEnd >
                                    static_cast<ULONGLONG>(SurfaceBlockBase) +
                                        SurfaceBlockSize)
    {
        static ULONG SurfaceBoundsLogCount = 0;
        if(SurfaceBoundsLogCount < 16)
        {
            printf("Emu (0x%lX): NV2A raster: color span rejected host=0x%.08lX bytes=0x%llX block=0x%.08lX+0x%.08lX.\n",
                   GetCurrentThreadId(), SurfaceHost,
                   static_cast<unsigned long long>(SurfaceEnd - SurfaceHost),
                   SurfaceBlockBase, SurfaceBlockSize);
            fflush(stdout);
            ++SurfaceBoundsLogCount;
        }
        return;
    }

    const bool GpuTarget = EmuNv2aGpuTarget(Width, Height);
    EmuNv2aRasterTarget Target = {};
    Target.Color = (ULONG*)(uintptr_t)SurfaceHost;
    Target.PitchPx = PitchPx;
    Target.Width = Width;
    Target.Height = Height;
    Target.ClipMinX = ClipMinX;
    Target.ClipMinY = ClipMinY;
    Target.ScissorTop = ClipMinY;
    Target.ClipMaxX = ClipMaxX;
    Target.ClipMaxY = ClipMaxY;
    Target.BlendEnable = g_EmuNv2aRenderState.blendEnable;
    Target.BlendSFactor = g_EmuNv2aRenderState.blendSourceFactor;
    Target.BlendDFactor = g_EmuNv2aRenderState.blendDestinationFactor;
    Target.BlendEquation = g_EmuNv2aRenderState.blendEquation;
    Target.AlphaTest = g_EmuNv2aRenderState.alphaTest;
    Target.AlphaFunc = g_EmuNv2aRenderState.alphaFunc;
    Target.AlphaRef = g_EmuNv2aRenderState.alphaRef;
    const auto& Stage0Combiner = g_EmuNv2aCombinerState.stages[0];
    Target.CombinerControl = g_EmuNv2aCombinerState.control;
    Target.CombinerColorIcw = Stage0Combiner.colorIcw;
    Target.CombinerAlphaIcw = Stage0Combiner.alphaIcw;
    Target.CombinerColorOcw = Stage0Combiner.colorOcw;
    Target.CombinerAlphaOcw = Stage0Combiner.alphaOcw;
    Target.CombinerFactor0 = Stage0Combiner.factor0;
    Target.CombinerFactor1 = Stage0Combiner.factor1;
    Target.CombinerMode = EmuNv2aClassifyCombiner(&Target);
    Target.FinalCombinerCw0 = g_EmuNv2aCombinerState.finalCombinerCw0;
    Target.FinalCombinerCw1 = g_EmuNv2aCombinerState.finalCombinerCw1;
    Target.FinalCombiner = cxbx::nv2a::IsPgraphFinalCombinerComplete(
                               g_EmuNv2aCombinerState) &&
                           !cxbx::nv2a::IsFinalCombinerPassthroughR0(
                               Target.FinalCombinerCw0,
                               Target.FinalCombinerCw1);

    // Resolve the depth (zeta) surface when depth OR stencil testing is enabled
    // and a zeta surface is bound (same base-0 raw-pointer fallback as color).
    if((g_EmuNv2aRenderState.depthTest || g_EmuNv2aRenderState.stencilTest) &&
       g_EmuNv2aSurfaceState.zetaFormat != 0 && g_EmuNv2aSurfaceState.zetaOffset != 0)
    {
        ULONG ZetaBase = EmuNv2aResolveDmaBase(g_EmuNv2aSurfaceState.contextDmaZeta);
        ULONG ZetaHost = EmuNv2aHostPointer(ZetaBase + g_EmuNv2aSurfaceState.zetaOffset);
        if(ZetaHost == 0 && ZetaBase != 0)
        {
            ZetaHost = EmuNv2aHostPointer(g_EmuNv2aSurfaceState.zetaOffset);
        }
        if(ZetaHost != 0)
        {
            int DepthPitchB = (int)g_EmuNv2aSurfaceState.zetaPitch;
            if(DepthPitchB <= 0)
            {
                DepthPitchB = Width * (g_EmuNv2aSurfaceState.zetaFormat == 2 ? 4 : 2);
            }
            ULONG DepthBlockSize = 0;
            const ULONG DepthBlockBase =
                EmuContiguousBlockBase(ZetaHost, &DepthBlockSize);
            const ULONGLONG DepthEnd =
                static_cast<ULONGLONG>(ZetaHost) +
                static_cast<ULONGLONG>(DepthPitchB) *
                    static_cast<ULONGLONG>(Height);
            if(DepthBlockBase != 0 &&
               DepthEnd <= static_cast<ULONGLONG>(DepthBlockBase) + DepthBlockSize)
            {
                Target.Depth = (void*)(uintptr_t)ZetaHost;
                Target.DepthFormat = g_EmuNv2aSurfaceState.zetaFormat;
                Target.DepthFunc = g_EmuNv2aRenderState.depthFunc;
                Target.DepthTest = g_EmuNv2aRenderState.depthTest;
                Target.DepthWrite = g_EmuNv2aRenderState.depthWrite;
                Target.DepthPitchB = DepthPitchB;
                Target.StencilTest = g_EmuNv2aRenderState.stencilTest && (g_EmuNv2aSurfaceState.zetaFormat == 2);
                Target.StencilFunc = g_EmuNv2aRenderState.stencilFunc;
                Target.StencilRef = g_EmuNv2aRenderState.stencilRef;
                Target.StencilFuncMask = g_EmuNv2aRenderState.stencilFuncMask;
                Target.StencilMask = g_EmuNv2aRenderState.stencilMask;
                Target.StencilOpFail = g_EmuNv2aRenderState.stencilOpFail;
                Target.StencilOpZFail = g_EmuNv2aRenderState.stencilOpZFail;
                Target.StencilOpZPass = g_EmuNv2aRenderState.stencilOpZPass;
            }
        }
    }

    const auto& Pos =
        VertexFetchPlan
            .attributes[cxbx::nv2a::PgraphVertexPositionAttribute];
    ULONG VertexBase = EmuNv2aResolveDmaBase(
        static_cast<ULONG>(VertexFetchPlan.contextDmaVertex));
    const bool Inline = !InlineData.empty();
    BYTE AttributeScratch[cxbx::nv2a::PgraphVertexAttributeCount]
                         [cxbx::nv2a::PgraphImmediateVertexAttributeStride] = {};
    const ULONG PosStride = static_cast<ULONG>(Pos.stride);
    const ULONG PosType = static_cast<ULONG>(Pos.type);
    ULONG TexStride[EmuNv2aTextureStageCount] = {};
    for(ULONG Stage = 0; Stage < EmuNv2aTextureStageCount; ++Stage)
    {
        const ULONG Attribute =
            cxbx::nv2a::PgraphVertexTexcoord0Attribute + Stage;
        TexStride[Stage] = static_cast<ULONG>(
            VertexFetchPlan.attributes[Attribute].stride);
    }
    // Phase 2: run the loaded vertex program when execution mode is PROGRAM.
    // Otherwise the position/diffuse arrays are consumed directly (Phase 0/1),
    // which needs a float position array.
    const bool VpActive =
        TransformState.executionMode == 2 /* PROGRAM */ &&
        TransformState.programInstructionCount > 0;
    if(!VpActive && (PosStride == 0 || PosType != 2 /* TYPE_F */))
    {
        if(g_EmuNv2aRasterLogCount < EmuNv2aRasterLogBudget(16))
        {
            printf("Emu (0x%lX): NV2A raster: position array not float (fmt=0x%.08lX); skipping.\n",
                   GetCurrentThreadId(),
                   static_cast<ULONG>(Pos.rawFormat));
            fflush(stdout);
            g_EmuNv2aRasterLogCount++;
        }
        return;
    }

    EmuNv2aTextureModes TextureMode{};
    bool SamplerReady[EmuNv2aTextureStageCount] = {};
    bool AnySamplerReady = false;
    for(ULONG Stage = 0; Stage < EmuNv2aTextureStageCount; ++Stage)
    {
        TextureMode[Stage] =
            (g_EmuNv2aCombinerState.shaderStageProgram >> (Stage * 5)) &
            0x1Fu;
        const auto& Texture = g_EmuNv2aTextureState.stages[Stage];
        const bool TextureBound = Texture.format != 0 &&
                                  (Texture.control0 & 0x40000000u) != 0 &&
                                  TextureMode[Stage] != 0;
        if(TextureBound && (VpActive || TexStride[Stage] != 0))
        {
            Target.Sampler[Stage] = EmuNv2aGetSampler(Stage);
            SamplerReady[Stage] = Target.Sampler[Stage] != nullptr;
            AnySamplerReady = AnySamplerReady || SamplerReady[Stage];
        }
    }

    // RasterVertices lives at file scope: the parallel transform workers and
    // this function must commit into and read from the same storage.
    RasterVertices.EnsureSize(Count);
    if(Target.CombinerMode == EmuNv2aCombinerSpecularModulate ||
       Target.CombinerMode == EmuNv2aCombinerMaskedModulate)
    {
        Target.SecondaryColor = RasterVertices.SecondaryColor.data();
    }
    float* const VX = RasterVertices.X.data();
    float* const VY = RasterVertices.Y.data();
    float* const VZ = RasterVertices.Z.data();
    float* const VW = RasterVertices.W.data();
    auto& VU = RasterVertices.TextureU;
    auto& VV = RasterVertices.TextureV;
    auto& VIW = RasterVertices.TextureInverseW;
    ULONG* const VC = RasterVertices.DiffuseColor.data();

    if(ImmediateVertexTraceEnabled < 0)
    {
        char Value[8];
        ImmediateVertexTraceEnabled = EmuNv2aGetEnv(
                                          "CXBX_NV2A_IMMEDIATE_TRACE", Value, sizeof(Value))
                                          ? 1
                                          : 0;
    }
    if(VertexTraceEnabled < 0)
    {
        char Value[8];
        VertexTraceEnabled = EmuNv2aGetEnv(
                                 "CXBX_NV2A_VERTEX_TRACE", Value, sizeof(Value))
                                 ? 1
                                 : 0;
    }

    // Transform [0, Count): small draws inline; large draws split contiguously
    // across the worker pool (per-vertex independent, output unchanged).
    if(Count >= 512 && !EmuNv2aCaptureForFrame(g_EmuNv2aDebugFrame))
    {
        EmuNv2aEnsureQuadPool();
        g_EmuPoolWorkKind = EmuNv2aPoolWorkTransform;
        const ULONG Workers = EmuNv2aQuadWorkerCountActiveGet();
        const ULONG ChunkVerts = (Count + Workers) / (Workers + 1);
        ULONG Begin = 0;
        for(ULONG Slot = 0; Slot <= Workers; ++Slot)
        {
            ULONG ChunkEnd = Begin + ChunkVerts;
            if(ChunkEnd > Count || Slot == Workers)
            {
                ChunkEnd = Count;
            }
            EmuNv2aTransformChunk& Chunk = g_EmuTransformChunk[Slot];
            // Each chunk stages attribute bytes through its own scratch: the
            // fetch path writes it per vertex and parallel workers must not
            // share it.
            ZeroMemory(Chunk.AttributeScratch, sizeof(Chunk.AttributeScratch));
            Chunk.AttributeMemory.InlineData = InlineData;
            Chunk.AttributeMemory.VertexBase = VertexBase;
            Chunk.AttributeMemory.AttributeScratch = Chunk.AttributeScratch;
            Chunk.VertexFetchPlan = &VertexFetchPlan;
            Chunk.TransformState = &TransformState;
            Chunk.TextureMode = &TextureMode;
            Chunk.DrawKind = DrawKind;
            Chunk.Indices = Indices;
            Chunk.Start = Start;
            Chunk.Begin = Begin;
            Chunk.End = ChunkEnd;
            Chunk.VpActive = VpActive;
            Chunk.Inline = Inline;
            Chunk.AnySamplerReady = AnySamplerReady;
            if(Slot != 0)
            {
                ReleaseSemaphore(g_EmuQuadWorkStart[Slot - 1], 1, NULL);
            }
            Begin = ChunkEnd;
        }
        // Main thread takes the last chunk (slot order: workers first).
        EmuNv2aTransformVertexRange(&g_EmuTransformChunk[Workers]);
        for(ULONG Slot = 0; Slot < Workers; ++Slot)
        {
            WaitForSingleObject(g_EmuQuadWorkDone[Slot], INFINITE);
        }
    }
    else
    {
        EmuNv2aTransformChunk Serial{};
        Serial.AttributeMemory.InlineData = InlineData;
        Serial.AttributeMemory.VertexBase = VertexBase;
        Serial.AttributeMemory.AttributeScratch = AttributeScratch;
        Serial.VertexFetchPlan = &VertexFetchPlan;
        Serial.TransformState = &TransformState;
        Serial.TextureMode = &TextureMode;
        Serial.DrawKind = DrawKind;
        Serial.Indices = Indices;
        Serial.Start = Start;
        Serial.Begin = 0;
        Serial.End = Count;
        Serial.VpActive = VpActive;
        Serial.Inline = Inline;
        Serial.AnySamplerReady = AnySamplerReady;
        EmuNv2aTransformVertexRange(&Serial);
    }

    // Linear textures use texel coordinates. Normalize before
    // interpolation so wrapping and filtering see the same units as P8.
    for(ULONG Stage = 0; Stage < EmuNv2aTextureStageCount; ++Stage)
    {
        const auto* Sampler = Target.Sampler[Stage];
        if(Sampler != nullptr && (Sampler->Kind == 6 ||
                                  ((GpuTarget || g_EmuSoulCaliburProfile) && !Sampler->Swizzled)))
        {
            for(ULONG Index = 0; Index < Count; ++Index)
            {
                VU[Stage][Index] = cxbx::nv2a::NormalizeLinearTextureCoordinate(
                    VU[Stage][Index], Sampler->Width);
                VV[Stage][Index] = cxbx::nv2a::NormalizeLinearTextureCoordinate(
                    VV[Stage][Index], Sampler->Height);
            }
        }
    }

    // The XDK display-filter pass relies on pixel state restored from its GPU
    // context, which is not present in the direct method stream. Reconstruct
    // only the fully classified linear-source fullscreen triangle; ordinary
    // disabled textures continue through the untextured path above.
    cxbx::nv2a::LinearDisplayFilterPass DisplayFilter = {};
    DisplayFilter.immediate = g_EmuNv2aRasterizingImmediate;
    DisplayFilter.primitive = BeginOp;
    DisplayFilter.vertexCount = Count;
    const auto& DisplayTexture = g_EmuNv2aTextureState.stages[0];
    DisplayFilter.sourceOffset =
        static_cast<std::uint32_t>(DisplayTexture.offset);
    DisplayFilter.sourceFormat =
        static_cast<std::uint32_t>(DisplayTexture.format);
    DisplayFilter.sourceControl0 =
        static_cast<std::uint32_t>(DisplayTexture.control0);
    DisplayFilter.sourceControl1 =
        static_cast<std::uint32_t>(DisplayTexture.control1);
    DisplayFilter.sourceImageRect =
        static_cast<std::uint32_t>(DisplayTexture.imageRect);
    DisplayFilter.destinationOffset =
        static_cast<std::uint32_t>(g_EmuNv2aSurfaceState.colorOffset);
    DisplayFilter.destinationPitch = static_cast<std::uint32_t>(PitchB);
    DisplayFilter.destinationWidth = static_cast<std::uint32_t>(Width);
    DisplayFilter.destinationHeight = static_cast<std::uint32_t>(Height);
    DisplayFilter.shaderStageProgram =
        static_cast<std::uint32_t>(
            g_EmuNv2aCombinerState.shaderStageProgram);
    DisplayFilter.combinerControl =
        static_cast<std::uint32_t>(g_EmuNv2aCombinerState.control);
    DisplayFilter.depthTest = Target.DepthTest;
    DisplayFilter.blend = Target.BlendEnable;
    DisplayFilter.alphaTest = Target.AlphaTest;
    DisplayFilter.stencilTest = Target.StencilTest;
    for(std::size_t VertexIndex = 0; VertexIndex < 3; ++VertexIndex)
    {
        DisplayFilter.x[VertexIndex] = VX[VertexIndex];
        DisplayFilter.y[VertexIndex] = VY[VertexIndex];
        DisplayFilter.u[VertexIndex] = VU[0][VertexIndex];
        DisplayFilter.v[VertexIndex] = VV[0][VertexIndex];
    }
    const cxbx::nv2a::LinearDisplayFilterPlan DisplayFilterPlan =
        cxbx::nv2a::BuildLinearDisplayFilterPlan(DisplayFilter);
    if(DisplayFilterPlan.valid)
    {
        Target.Sampler[0] = EmuNv2aGetSampler(0, true);
        SamplerReady[0] = Target.Sampler[0] != nullptr;
        if(SamplerReady[0])
        {
            for(ULONG VertexIndex = 0; VertexIndex < Count; ++VertexIndex)
            {
                VU[0][VertexIndex] =
                    cxbx::nv2a::NormalizeLinearTextureCoordinate(
                        VU[0][VertexIndex], Target.Sampler[0]->Width);
                VV[0][VertexIndex] =
                    cxbx::nv2a::NormalizeLinearTextureCoordinate(
                        VV[0][VertexIndex], Target.Sampler[0]->Height);
            }
            Target.CombinerMode = EmuNv2aCombinerTexture;
            Target.FinalCombiner = false;

            static ULONG DisplayFilterLogCount = 0;
            if(DisplayFilterLogCount < 8)
            {
                printf(
                    "Emu (0x%lX): NV2A linear display filter "
                    "0x%.08lX %.1fx%.1f -> 0x%.08lX %dx%d.\n",
                    GetCurrentThreadId(),
                    static_cast<ULONG>(DisplayTexture.offset),
                    DisplayFilterPlan.sourceWidth,
                    DisplayFilterPlan.sourceHeight,
                    static_cast<ULONG>(
                        g_EmuNv2aSurfaceState.colorOffset),
                    Width, Height);
                fflush(stdout);
                ++DisplayFilterLogCount;
            }
        }
    }

    cxbx::nv2a::PalettedTextPass PalettedText = {};
    PalettedText.inlineVertices = Inline;
    PalettedText.primitive = BeginOp;
    PalettedText.vertexCount = Count;
    PalettedText.textureOffset =
        static_cast<std::uint32_t>(DisplayTexture.offset);
    PalettedText.textureFormat =
        static_cast<std::uint32_t>(DisplayTexture.format);
    PalettedText.textureControl0 =
        static_cast<std::uint32_t>(DisplayTexture.control0);
    PalettedText.texturePalette =
        static_cast<std::uint32_t>(DisplayTexture.palette);
    PalettedText.shaderStageProgram =
        static_cast<std::uint32_t>(
            g_EmuNv2aCombinerState.shaderStageProgram);
    PalettedText.combinerControl =
        static_cast<std::uint32_t>(g_EmuNv2aCombinerState.control);
    PalettedText.blend = Target.BlendEnable;
    PalettedText.blendSourceFactor =
        static_cast<std::uint32_t>(Target.BlendSFactor);
    PalettedText.blendDestinationFactor =
        static_cast<std::uint32_t>(Target.BlendDFactor);
    PalettedText.blendEquation =
        static_cast<std::uint32_t>(Target.BlendEquation);
    PalettedText.alphaTest = Target.AlphaTest;
    PalettedText.depthTest = Target.DepthTest;
    PalettedText.stencilTest = Target.StencilTest;
    if(cxbx::nv2a::IsLegacyPalettedTextState(PalettedText))
    {
        constexpr float PalettedTextCoordinateEpsilon = 1.0e-4f;
        PalettedText.normalizedCoordinates =
            VU[0][0] >= -PalettedTextCoordinateEpsilon &&
            VU[0][0] <= 1.0f + PalettedTextCoordinateEpsilon &&
            VV[0][0] >= -PalettedTextCoordinateEpsilon &&
            VV[0][0] <= 1.0f + PalettedTextCoordinateEpsilon;
        PalettedText.minU = VU[0][0];
        PalettedText.maxU = VU[0][0];
        PalettedText.minV = VV[0][0];
        PalettedText.maxV = VV[0][0];
        for(ULONG VertexIndex = 1; VertexIndex < Count; ++VertexIndex)
        {
            const float U = VU[0][VertexIndex];
            const float V = VV[0][VertexIndex];
            PalettedText.normalizedCoordinates =
                PalettedText.normalizedCoordinates &&
                U >= -PalettedTextCoordinateEpsilon &&
                U <= 1.0f + PalettedTextCoordinateEpsilon &&
                V >= -PalettedTextCoordinateEpsilon &&
                V <= 1.0f + PalettedTextCoordinateEpsilon;
            PalettedText.minU =
                (std::min)(PalettedText.minU, U);
            PalettedText.maxU =
                (std::max)(PalettedText.maxU, U);
            PalettedText.minV =
                (std::min)(PalettedText.minV, V);
            PalettedText.maxV =
                (std::max)(PalettedText.maxV, V);
        }
        if(cxbx::nv2a::IsLegacyPalettedTextPass(PalettedText))
        {
            Target.Sampler[0] = EmuNv2aGetSampler(0, true);
            SamplerReady[0] = Target.Sampler[0] != nullptr;
            if(SamplerReady[0])
            {
                Target.CombinerMode = EmuNv2aCombinerModulate;
                Target.FinalCombiner = false;

                static ULONG PalettedTextLogCount = 0;
                if(PalettedTextLogCount < 8)
                {
                    printf(
                        "Emu (0x%lX): NV2A restored paletted text sampler "
                        "0x%.08lX palette=0x%.08lX vertices=%lu.\n",
                        GetCurrentThreadId(),
                        static_cast<ULONG>(DisplayTexture.offset),
                        static_cast<ULONG>(DisplayTexture.palette),
                        Count);
                    fflush(stdout);
                    ++PalettedTextLogCount;
                }
            }
        }
    }

    EmuNv2aTextureCoordinateArrays TextureCoordinates = {};
    for(ULONG Stage = 0; Stage < EmuNv2aTextureStageCount; ++Stage)
    {
        TextureCoordinates.U[Stage] = VU[Stage].data();
        TextureCoordinates.V[Stage] = VV[Stage].data();
        TextureCoordinates.InverseW[Stage] =
            VIW[Stage].data();
    }

    if(VertexTraceEnabled == 1 && Count != 0)
    {
        float MinX = VX[0];
        float MaxX = VX[0];
        float MinY = VY[0];
        float MaxY = VY[0];
        float MinZ = VZ[0];
        float MaxZ = VZ[0];
        for(ULONG i = 1; i < Count; ++i)
        {
            MinX = VX[i] < MinX ? VX[i] : MinX;
            MaxX = VX[i] > MaxX ? VX[i] : MaxX;
            MinY = VY[i] < MinY ? VY[i] : MinY;
            MaxY = VY[i] > MaxY ? VY[i] : MaxY;
            MinZ = VZ[i] < MinZ ? VZ[i] : MinZ;
            MaxZ = VZ[i] > MaxZ ? VZ[i] : MaxZ;
        }
        const ULONG DrawIndex = g_EmuNv2aDebugDrawIndex != 0
                                    ? g_EmuNv2aDebugDrawIndex - 1
                                    : 0;
        printf("NVVERT| frame=%lu draw=%lu kind=%s bounds="
               "(%g,%g)-(%g,%g) depth=(%g,%g) vertices=%lu\n",
               g_EmuNv2aDebugFrame, DrawIndex, DrawKind,
               MinX, MinY, MaxX, MaxY, MinZ, MaxZ, Count);
        fflush(stdout);
    }

    ULONG Triangles = 0;
    // Big-draw diagnostic (CXBX_NV2A_PERF=1): oversized QUADS batches dominate
    // the raster profile; report their shape and how much of the batch the
    // homogeneous-W gate rejects, a few times per window.
    if(EmuNv2aPerfEnabled() && BeginOp == 8 && Count >= 64 &&
       g_EmuPerfBigDrawLogs < 24)
    {
        {
            ULONG RejectRuns = 0;
            ULONG FirstReject = 0;
            float RejectW0 = 0.0f, RejectW1 = 0.0f, RejectW2 = 0.0f, RejectW3 = 0.0f;
            ULONG Inspected = Count / 4 < 4096 ? Count / 4 : 4096;
            for(ULONG Quad = 0; Quad < Inspected; ++Quad)
            {
                const ULONG Base = Quad * 4;
                if(!cxbx::nv2a::CanRasterizeHomogeneousTriangle(
                       VW[Base], VW[Base + 1], VW[Base + 2]) ||
                   !cxbx::nv2a::CanRasterizeHomogeneousTriangle(
                       VW[Base], VW[Base + 2], VW[Base + 3]))
                {
                    if(RejectRuns == 0)
                    {
                        RejectW0 = VW[Base];
                        RejectW1 = VW[Base + 1];
                        RejectW2 = VW[Base + 2];
                        RejectW3 = VW[Base + 3];
                    }
                    RejectRuns++;
                    if(FirstReject == 0)
                    {
                        FirstReject = Quad;
                    }
                }
            }
            InterlockedIncrement(&g_EmuPerfBigDrawLogs);
            printf("NVBIGD| kind=%s op=%lu count=%lu start=%lu inspected=%lu "
                   "wrejects=%lu first_reject_quad=%lu w=(%g,%g,%g,%g)\n",
                   DrawKind, BeginOp, Count, Start, Inspected, RejectRuns,
                   FirstReject, RejectW0, RejectW1, RejectW2, RejectW3);
            fflush(stdout);
        }
    }
    if(EmuNv2aPixelStatsEnabled())
    {
        ZeroMemory(&g_EmuNv2aPixelStats, sizeof(g_EmuNv2aPixelStats));
    }
    EmuNv2aFillChunk Draw{ Target, &TextureCoordinates, VX, VY, VZ, VW, VC, BeginOp, Count };
    if(GpuTarget && BeginOp >= 5 && BeginOp <= 10)
    {
        g_EmuNv2aGpuSurface.ClearMirrored = false;
        EmuNv2aGpuDraw(Draw);
        EmuNv2aTrackAaColorSurface(SurfaceHost, PitchB, Width, Height);
        return;
    }
    if(Rgb565)
    {
        // The software filler blends in 32-bit color.
        static std::vector<ULONG> Pixels;
        Pixels.resize(static_cast<size_t>(PitchPx) * Height);
        auto* Packed = reinterpret_cast<WORD*>(SurfaceHost);
        std::transform(Packed, Packed + Pixels.size(), Pixels.begin(),
                       [](WORD Pixel) { return EmuNv2aUnpackTexel(Pixel, 1); });
        Draw.Target.Color = Pixels.data();
        Triangles = EmuNv2aRasterizeFill(Draw);
        std::transform(Pixels.begin(), Pixels.end(), Packed, cxbx::nv2a::PackRgb565);
    }
    else
    {
        Triangles = EmuNv2aRasterizeFill(Draw);
    }
    g_EmuNv2aShadedPixelCount += Draw.Target.ShadedPixels;
    if(g_EmuNv2aReportState.counting)
    {
        g_EmuNv2aReportState.zPassCount += Draw.Target.ShadedPixels;
    }
    g_EmuPerfBlockPx += Draw.Target.BlockPixels;

    if(EmuNv2aPixelStatsEnabled())
    {
        const EmuNv2aPixelStats& P = g_EmuNv2aPixelStats;
        const ULONG DrawIndex = g_EmuNv2aDebugDrawIndex != 0
                                    ? g_EmuNv2aDebugDrawIndex - 1
                                    : 0;
        printf("NVPIX| frame=%lu draw=%lu shaded=%lu texopaque=%lu shadednz=%lu "
               "alphakill=%lu depthkill=%lu wrote=%lu wrotenz=%lu "
               "firsttexel=0x%.08lX firstwrote=0x%.08lX "
               "primrejw=%lu rejw=(%g,%g,%g)\n",
               g_EmuNv2aDebugFrame, DrawIndex, P.Shaded, P.TexelOpaque,
               P.ShadedNonBlack, P.AlphaKilled, P.DepthKilled, P.Written,
               P.WrittenNonBlack, P.FirstOpaqueTexel, P.FirstWritten,
               P.PrimsRejectedW, P.RejectedW[0], P.RejectedW[1], P.RejectedW[2]);
        fflush(stdout);
    }

    if(g_EmuNv2aRasterLogCount < EmuNv2aRasterLogBudget(32))
    {
        int SampleX = Count >= 3 ? (int)((VX[0] + VX[1] + VX[2]) / 3.0f) : 0;
        int SampleY = Count >= 3 ? (int)((VY[0] + VY[1] + VY[2]) / 3.0f) : 0;
        ULONG Sample = 0;
        ULONG TextureSample = 0;
        float V3X = Count > 3 ? VX[3] : 0.0f;
        float V3Y = Count > 3 ? VY[3] : 0.0f;
        float V3U = Count > 3 ? VU[0][3] : 0.0f;
        float V3V = Count > 3 ? VV[0][3] : 0.0f;
        if(SampleX >= 0 && SampleX < Width && SampleY >= 0 && SampleY < Height)
        {
            Sample = Draw.Target.Color[SampleY * Target.PitchPx + SampleX];
        }
        if(SamplerReady[0])
        {
            TextureSample = EmuNv2aSampleTexel(
                Target.Sampler[0], (VU[0][0] + VU[0][1] + VU[0][2]) / 3.0f,
                (VV[0][0] + VV[0][1] + VV[0][2]) / 3.0f);
        }
        printf("Emu (0x%lX): NV2A raster op=%lu start=%lu verts=%lu tris=%lu surf=0x%.08lX %dx%d pitch=%d vp=%s(%lu@%lu) depth=%s(fmt=%lu func=0x%lX) tex=%s(%lux%lu) blend=%u(0x%lX,0x%lX) vp_scale=(%.1f,%.1f,%.1f) vp_off=(%.1f,%.1f,%.1f) v=(%.1f,%.1f,%.1f)(%.1f,%.1f,%.1f)(%.1f,%.1f,%.1f)(%.1f,%.1f,%.1f) uv=(%.3f,%.3f)(%.3f,%.3f)(%.3f,%.3f)(%.3f,%.3f) c0=0x%.08lX texel=0x%.08lX sample[%d,%d]=0x%.08lX\n",
               GetCurrentThreadId(), BeginOp, Start, Count, Triangles,
               SurfaceHost, Width, Height, PitchB,
               VpActive ? "prog" : "raw",
               static_cast<ULONG>(
                   TransformState.programInstructionCount),
               static_cast<ULONG>(TransformState.programStart),
               Target.Depth ? "on" : "off",
               static_cast<ULONG>(g_EmuNv2aSurfaceState.zetaFormat),
               static_cast<ULONG>(g_EmuNv2aRenderState.depthFunc),
               SamplerReady[0] ? "on" : "off",
               SamplerReady[0] ? Target.Sampler[0]->Width : 0,
               SamplerReady[0] ? Target.Sampler[0]->Height : 0,
               Target.BlendEnable ? 1u : 0u, Target.BlendSFactor, Target.BlendDFactor,
               TransformState.viewportScale[0],
               TransformState.viewportScale[1],
               TransformState.viewportScale[2],
               TransformState.viewportOffset[0],
               TransformState.viewportOffset[1],
               TransformState.viewportOffset[2],
               VX[0], VY[0], VZ[0], VX[1], VY[1], VZ[1], VX[2], VY[2], VZ[2],
               V3X, V3Y, Count > 3 ? VZ[3] : 0.0f,
               VU[0][0], VV[0][0], VU[0][1], VV[0][1],
               VU[0][2], VV[0][2], V3U, V3V,
               VC[0], TextureSample, SampleX, SampleY, Sample);
        fflush(stdout);
        g_EmuNv2aRasterLogCount++;
    }

    EmuNv2aTrackAaColorSurface(SurfaceHost, PitchB, Width, Height);
    EmuNv2aDrawPost(
        DrawKind, BeginOp, Count, SurfaceHost, PitchB, Width, Height);
}

static bool EmuNv2aLoadDmaObject(ULONG* BaseAddress, ULONG* Limit)
{
    const ULONG Instance =
        (EmuNv2aCachedRegister(NV_PFIFO_CACHE1_DMA_INSTANCE, 0) &
         0x0000FFFF)
        << 4;
    const auto DmaObject = g_EmuNv2aDeviceState.DecodeDmaObject(
        static_cast<std::uint32_t>(Instance));
    if(!DmaObject)
    {
        return false;
    }

    if(BaseAddress != NULL)
    {
        *BaseAddress =
            static_cast<ULONG>(DmaObject->LegacyPusherAddress());
    }

    if(Limit != NULL)
    {
        *Limit = static_cast<ULONG>(DmaObject->limit);
    }

    return true;
}

static bool EmuNv2aReadDmaWord(ULONG BaseAddress, ULONG Offset, ULONG* Value)
{
    ULONG PhysicalAddress = BaseAddress + Offset;

    if(!EmuIsPhysicalMapAddress(PhysicalAddress))
        PhysicalAddress = EmuPhysicalMapBase + (PhysicalAddress & (EmuPhysicalMapEnd - EmuPhysicalMapBase));

    return EmuReadPhysicalMap(PhysicalAddress, 4, Value);
}

static ULONG g_EmuNv2aPusherRunCount = 0;
// True once the guest has submitted at least one pushbuffer, i.e. it finished
// render-state init and reached its frame loop. The vblank thread waits for this
// before firing the display ISR, so synthetic vblanks never race early GPU init.
extern "C" int EmuNv2aRenderStarted()
{
    return g_EmuNv2aPusherRunCount > 0 ? 1 : 0;
}

// Fetch a pushbuffer word. In host mode the pushbuffer lives in a host
// contiguous block and Address is an absolute host pointer; otherwise it is an
// offset into the DMA object read from the physical-map shadow (probe path).
static bool EmuNv2aFetchPushWord(bool HostMode, ULONG BaseAddress, ULONG Address, ULONG* Value)
{
    if(HostMode)
        return EmuTryReadHost(Address, Value, 4);

    return EmuNv2aReadDmaWord(BaseAddress, Address, Value);
}

static void EmuNv2aSetPusherError(cxbx::nv2a::PfifoPusherError Error)
{
    ULONG State = EmuNv2aCachedRegister(NV_PFIFO_CACHE1_DMA_STATE, 0);
    ULONG Push = EmuNv2aCachedRegister(NV_PFIFO_CACHE1_DMA_PUSH, 1);
    ULONG Intr = EmuNv2aCachedRegister(NV_PFIFO_INTR_0, 0);

    EmuNv2aStoreRegister(NV_PFIFO_CACHE1_DMA_STATE,
                         static_cast<ULONG>(
                             cxbx::nv2a::ApplyPfifoPusherError(
                                 static_cast<std::uint32_t>(State), Error)));
    EmuNv2aStoreRegister(NV_PFIFO_CACHE1_DMA_PUSH,
                         Push | EmuNv2aPfifoDmaPushSuspended);
    EmuNv2aStoreRegister(NV_PFIFO_INTR_0, Intr | EmuNv2aPfifoIntrDmaPusher);
}

static void EmuNv2aRunPusher()
{
    ULONG Push0 = EmuNv2aCachedRegister(NV_PFIFO_CACHE1_PUSH0, 1);
    ULONG DmaPush = EmuNv2aCachedRegister(NV_PFIFO_CACHE1_DMA_PUSH, 1);
    ULONG Get = EmuNv2aCachedRegister(NV_PFIFO_CACHE1_DMA_GET, 0);
    ULONG Put = EmuNv2aCachedRegister(NV_PFIFO_CACHE1_DMA_PUT, 0);

    if((Push0 & 1) == 0 || (DmaPush & 1) == 0 ||
       (DmaPush & EmuNv2aPfifoDmaPushSuspended) != 0)
    {
        return;
    }

    if(Get == Put)
    {
        return;
    }

    // Pusher perf scope: report the shared NVPERF window (raster + pusher +
    // fault counters) at most once per 5 s, from here where pusher and raster
    // work serialize on this thread.
    struct PusherPerfScope
    {
        bool Active;
        LARGE_INTEGER Start;
        explicit PusherPerfScope(bool Enabled) : Active(Enabled)
        {
            if(Active)
            {
                QueryPerformanceCounter(&Start);
            }
        }
        ~PusherPerfScope()
        {
            if(!Active)
            {
                return;
            }
            LARGE_INTEGER End, Freq;
            QueryPerformanceCounter(&End);
            QueryPerformanceFrequency(&Freq);
            InterlockedExchangeAdd64(
                &g_EmuPerfPusherNs,
                static_cast<LONG>((End.QuadPart - Start.QuadPart) * 1000000000 /
                                  Freq.QuadPart));
            InterlockedIncrement(&g_EmuPerfPusherRuns);
            EmuPerfReportWindow(End, Freq);
        }
    } PerfScope(EmuNv2aPerfEnabled());

    // If PUT points into a host contiguous block, the guest built the pushbuffer
    // in host memory and programmed the NV2A with raw host pointers. Read it
    // straight from host memory, anchoring GET at the block base (channel init is
    // stubbed, so GET arrives uninitialized). The physical-map path is preserved
    // for the self-checking probes, which submit through the shadow aperture.
    ULONG BlockSize = 0;
    // Keep GET, PUT, branch targets and capture addresses in GPU space.
    // Only the memory reads use the CPU view of an overflow allocation.
    const ULONG RingAlias = EmuNv2aInAliasWindow(Put) ? EmuPhysicalMapBase : 0;
    const ULONG BlockBase = EmuContiguousBlockBase(Put | RingAlias, &BlockSize) & ~RingAlias;
    bool HostMode = BlockBase != 0;
    ULONG BaseAddress = 0;
    ULONG Limit = 0xFFFFFFFF;

    if(HostMode)
    {
        Get = cxbx::nv2a::PfifoRingStart(Get, BlockBase, BlockSize);
    }
    else if(!EmuNv2aLoadDmaObject(&BaseAddress, &Limit))
    {
        EmuNv2aSetPusherError(
            cxbx::nv2a::PfifoPusherError::Protection);
        return;
    }

    if(g_EmuNv2aPusherRunCount < 4 || (g_EmuNv2aPusherRunCount % 500) == 0)
    {
        printf("Emu (0x%lX): NV2A pusher run #%lu %s base=0x%.08lX GET=0x%.08lX PUT=0x%.08lX.\n",
               GetCurrentThreadId(), g_EmuNv2aPusherRunCount, HostMode ? "host" : "shadow",
               HostMode ? BlockBase : BaseAddress, Get, Put);
        fflush(stdout);
    }
    g_EmuNv2aPusherRunCount++;

    ULONG GuardLimit = HostMode ? 0x100000 : 4096;
    // CALL/JUMP can leave the ring for a long prebuilt command list. Cache
    // the current readable region, refreshing on transitions in either
    // direction so one out-of-ring call does not query every payload word.
    ULONG RunHostBase = 0;
    ULONG RunHostSize = 0;
    // The per-word flight record attaches a thread, reads the tick, and stores
    // into the crash ring -- hundreds of thousands of times per second at frame
    // rate. Unless the nv2a channel is actually tracing, skip it: the ring
    // fills with raw push words either way, evicting the context it exists to
    // keep.
    const bool TracePush =
        cxbx::trace::IsEnabled(cxbx::trace::EventChannel(
            cxbx::trace::Event::Nv2aPush));
    cxbx::nv2a::PfifoPusherState PusherState{
        static_cast<std::uint32_t>(Get),
        static_cast<std::uint32_t>(
            EmuNv2aCachedRegister(NV_PFIFO_CACHE1_DMA_STATE, 0)),
        static_cast<std::uint32_t>(
            EmuNv2aCachedRegister(NV_PFIFO_CACHE1_DMA_DCOUNT, 0)),
        static_cast<std::uint32_t>(
            EmuNv2aCachedRegister(NV_PFIFO_CACHE1_DMA_SUBROUTINE, 0)),
    };
    EmuNv2aConfigureCapture();
    cxbx::nv2a::PushbufferCaptureWriter* Capture =
        EmuNv2aCaptureForFrame(g_EmuNv2aDebugFrame);
    if(Capture != nullptr)
    {
        Capture->RecordPushRun(
            g_EmuNv2aDebugFrame, HostMode,
            HostMode ? BlockBase : BaseAddress, PusherState.get, Put,
            PusherState.methodState, PusherState.dataCount,
            PusherState.subroutine, Limit);
    }
    const bool BatchPayload = HostMode && !CXBX_NV2A_TRACE && !TracePush &&
                              Capture == nullptr && !EmuNv2aMethodStatsEnabled() &&
                              !cxbx::trace::IsEnabled(cxbx::trace::EventChannel(
                                  cxbx::trace::Event::Nv2aMethod));
    for(ULONG Guard = 0; Guard < GuardLimit && PusherState.get != Put;
        Guard++)
    {
        InterlockedIncrement(&g_EmuPerfWords);
        ULONG Word = 0;
        ULONG FetchAddress = static_cast<ULONG>(PusherState.get);
        if(HostMode && FetchAddress - BlockBase < BlockSize)
        {
            FetchAddress |= RingAlias;
        }
        else if(HostMode && EmuNv2aInAliasWindow(FetchAddress))
        {
            FetchAddress = EmuContiguousHostFromPhysical(FetchAddress);
        }
        LARGE_INTEGER WordStart = {}, WordMid = {};
        const bool PerfWord = EmuNv2aPerfEnabled();
        if(PerfWord)
        {
            QueryPerformanceCounter(&WordStart);
        }

        bool Fetched = false;
        if(HostMode)
        {
            if(RunHostSize < sizeof(Word) || FetchAddress < RunHostBase ||
               FetchAddress - RunHostBase > RunHostSize - sizeof(Word))
            {
                MEMORY_BASIC_INFORMATION Info{};
                RunHostSize = 0;
                if(VirtualQuery(reinterpret_cast<LPCVOID>(FetchAddress), &Info, sizeof(Info)) == sizeof(Info) &&
                   Info.State == MEM_COMMIT && (Info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) == 0)
                {
                    RunHostBase = reinterpret_cast<ULONG>(Info.BaseAddress);
                    RunHostSize = Info.RegionSize;
                }
            }
            if(RunHostSize >= sizeof(Word) && FetchAddress >= RunHostBase &&
               FetchAddress - RunHostBase <= RunHostSize - sizeof(Word))
            {
                memcpy(&Word, reinterpret_cast<const void*>(FetchAddress), sizeof(Word));
                Fetched = true;
            }
        }
        if(!Fetched &&
           (!cxbx::nv2a::IsPfifoDmaWordInRange(
                PusherState.get, static_cast<std::uint32_t>(Limit)) ||
            !EmuNv2aFetchPushWord(
                HostMode, BaseAddress, FetchAddress, &Word)))
        {
            EmuNv2aSetPusherError(
                cxbx::nv2a::PfifoPusherError::Protection);
            break;
        }

        if(Capture != nullptr)
        {
            Capture->RecordPushWord(g_EmuNv2aDebugFrame, PusherState.get, Word);
        }
        NV2A_TRACE_PB(Word);
        if(TracePush)
        {
            cxbx::trace::RecordNv2aPush(static_cast<std::uint32_t>(Word));
        }

        const cxbx::nv2a::PfifoPusherStep Step =
            cxbx::nv2a::StepPfifoPusher(
                PusherState, static_cast<std::uint32_t>(Word));
        if(PerfWord)
        {
            LARGE_INTEGER F, WFetch, WStep;
            QueryPerformanceCounter(&WFetch);
            QueryPerformanceFrequency(&F);
            InterlockedExchangeAdd64(&g_EmuPerfFetchNs,
                static_cast<LONG>((WFetch.QuadPart - WordStart.QuadPart) * 1000000000 / F.QuadPart));
            QueryPerformanceCounter(&WStep);
            InterlockedExchangeAdd64(&g_EmuPerfStepNs,
                static_cast<LONG>((WStep.QuadPart - WFetch.QuadPart) * 1000000000 / F.QuadPart));
            WordMid = WStep;
        }
        if(Step.kind == cxbx::nv2a::PfifoPusherStepKind::Method)
        {
            if(Capture != nullptr)
            {
                Capture->RecordMethod(
                    g_EmuNv2aDebugFrame, Step.subchannel, Step.method,
                    Step.data);
            }
            // Temporary bisect knob (CXBX_NV2A_PERF_SKIP_METHODS=1): drop the
            // dispatch to isolate the bare loop cost. Breaks rendering.
            static int s_SkipMethods = -1;
            if(s_SkipMethods < 0)
            {
                char Buffer[8] = {};
                s_SkipMethods =
                    GetEnvironmentVariableA("CXBX_NV2A_PERF_SKIP_METHODS", Buffer, sizeof(Buffer)) != 0
                        ? 1
                        : 0;
            }
            if(s_SkipMethods == 0)
            {
                EmuNv2aHandlePgraphMethod(
                    static_cast<ULONG>(Step.subchannel),
                    static_cast<ULONG>(Step.method),
                    static_cast<ULONG>(Step.data));
                // The first payload word has already reset the callback state.
                // Consume only complete packets within a single method bank
                // and mapped span. Capture and method tracing stay scalar.
                const bool Inline = Step.method == cxbx::nv2a::PgraphVertexSubmissionMethod::InlineArray;
                const bool Packed = Step.method == cxbx::nv2a::PgraphDrawMethod::ArrayElement16;
                constexpr auto Constants = cxbx::nv2a::PgraphTransformMethod::SetTransformConstant0;
                const bool Upload = Step.method == Constants;
                if(BatchPayload && Fetched && (Inline || Packed || Upload) &&
                   g_EmuNv2aSubchannelClass[Step.subchannel] == NV_CLASS_KELVIN &&
                   g_EmuNv2aTextureMethodLogCount >= g_EmuNv2aMethodLogBudget)
                {
                    auto& Vertices = g_EmuNv2aVertexSubmissionState;
                    auto& Draw = g_EmuNv2aDrawState;
                    const ULONG Capacity = Upload   ? cxbx::nv2a::TransformUploadMethodCount - 1
                                           : Inline ? Vertices.inlineWords.size() - Vertices.inlineWordCount
                                                    : (Draw.elementIndices.size() - Draw.elementIndexCount) / 2;
                    const ULONG Next = PusherState.get;
                    const ULONG Remaining = RunHostSize - (FetchAddress - RunHostBase) - sizeof(Word);
                    const auto Available = std::min<ULONG>({ Remaining / sizeof(Word), (Put - Next) / sizeof(Word),
                                                             GuardLimit - Guard - 1, Capacity });
                    const ULONG Words = Upload ? cxbx::nv2a::ConsumePfifoIncreasingWords(PusherState, Available)
                                               : cxbx::nv2a::ConsumePfifoRepeatedWords(PusherState, Available);
                    if(Words != 0)
                    {
                        const auto* Source = reinterpret_cast<const std::uint32_t*>(FetchAddress + sizeof(Word));
                        if(Upload)
                        {
                            // Each alias advances the constant cursor and has
                            // its own readable PGRAPH register.
                            for(ULONG i = 0; i < Words; ++i)
                            {
                                const ULONG Method = Constants + (i + 1) * sizeof(Word);
                                const ULONG Data = Source[i];
                                static_cast<void>(cxbx::nv2a::ApplyPgraphTransformMethod(
                                    g_EmuNv2aTransformState, Method, Data));
                                EmuNv2aStoreRegister(NV_PGRAPH + Method, Data);
                            }
                        }
                        else
                        {
                            if(Inline)
                            {
                                memcpy(Vertices.inlineWords.data() + Vertices.inlineWordCount,
                                       Source, Words * sizeof(Word));
                                Vertices.inlineWordCount += Words;
                            }
                            else
                            {
                                cxbx::nv2a::AppendPackedIndices(Draw, { Source, Words });
                            }
                            EmuNv2aStoreRegister(NV_PGRAPH + Step.method, Source[Words - 1]);
                        }
                        InterlockedExchangeAdd(&g_EmuPerfWords, Words);
                        Guard += Words;
                    }
                }
            }
            if(PerfWord)
            {
                LARGE_INTEGER F, W3;
                QueryPerformanceCounter(&W3);
                QueryPerformanceFrequency(&F);
                InterlockedExchangeAdd64(&g_EmuPerfMethodNs,
                    static_cast<LONG>((W3.QuadPart - WordMid.QuadPart) * 1000000000 / F.QuadPart));
            }
            EmuNv2aStoreRegister(
                NV_PFIFO_CACHE1_DMA_STATE,
                static_cast<ULONG>(PusherState.methodState));
            EmuNv2aStoreRegister(
                NV_PFIFO_CACHE1_DMA_DCOUNT,
                static_cast<ULONG>(PusherState.dataCount));
            continue;
        }

        if(Step.kind == cxbx::nv2a::PfifoPusherStepKind::Header)
        {
            EmuNv2aStoreRegister(
                NV_PFIFO_CACHE1_DMA_STATE,
                static_cast<ULONG>(PusherState.methodState));
            EmuNv2aStoreRegister(
                NV_PFIFO_CACHE1_DMA_DCOUNT,
                static_cast<ULONG>(PusherState.dataCount));
            continue;
        }

        if(Step.kind == cxbx::nv2a::PfifoPusherStepKind::Call ||
           Step.kind == cxbx::nv2a::PfifoPusherStepKind::Return)
        {
            EmuNv2aStoreRegister(
                NV_PFIFO_CACHE1_DMA_SUBROUTINE,
                static_cast<ULONG>(PusherState.subroutine));
            continue;
        }

        if(Step.kind == cxbx::nv2a::PfifoPusherStepKind::Jump)
        {
            continue;
        }

        if(Step.kind == cxbx::nv2a::PfifoPusherStepKind::Error)
        {
            EmuNv2aSetPusherError(Step.error);
            break;
        }
    }

    EmuNv2aStoreRegister(
        NV_PFIFO_CACHE1_DMA_GET, static_cast<ULONG>(PusherState.get));

    if(PusherState.get == Put)
    {
        EmuNv2aStoreRegister(EmuNv2aPfifoCache1Status,
                             EmuNv2aCachedRegister(EmuNv2aPfifoCache1Status, 0) | 0x10);
    }

    // Titles that stall waiting on GPU write-back never reach the EmuCleanup
    // dump, so flush the opt-in histogram after early batches (and periodically
    // once the title is submitting at frame rate) — the interesting stream is
    // often a single early pushbuffer.
    if(g_EmuNv2aPusherRunCount <= 8 || (g_EmuNv2aPusherRunCount % 500) == 0)
    {
        EmuNv2aDumpMethodStats("pusher");
    }
}

// Late-armed physical-access EIP trace: EmuKeConnectInterrupt sets this when a
// title connects the USB (level-1) interrupt so the access trail into a
// USB-init crash is captured without paying the full-boot CXBX_REBOOT_TRACE
// cost. Armed only when CXBX_USB_PHYS_TRACE is set.
extern "C" volatile LONG g_EmuPhysTraceArmed = 0;

static bool EmuTryEmulatePhysicalMapAccess(LPEXCEPTION_POINTERS e)
{
    if(e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION ||
       e->ExceptionRecord->NumberParameters < 2)
    {
        return false;
    }

    ULONG AccessType = (ULONG)e->ExceptionRecord->ExceptionInformation[0];
    ULONG FaultAddress = (ULONG)e->ExceptionRecord->ExceptionInformation[1];
    bool FaultIsPhysicalMap = EmuIsPhysicalMapAddress(FaultAddress);
    bool IsBulkStore = false;
    __try
    {
        const BYTE* FaultInstruction = (const BYTE*)e->ContextRecord->Eip;
        IsBulkStore = AccessType == 1 &&
                      ((FaultInstruction[0] == 0x0F &&
                        (FaultInstruction[1] == 0x2B || FaultInstruction[1] == 0x7F)) ||
                       (FaultInstruction[0] == 0x66 && FaultInstruction[1] == 0x89) ||
                       (FaultInstruction[0] == 0xF3 &&
                        (FaultInstruction[1] == 0xAB || FaultInstruction[1] == 0xAA ||
                         FaultInstruction[1] == 0xA5 || FaultInstruction[1] == 0xA4)));
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
    }
    bool FaultIsBackedAlias = IsBulkStore && FaultAddress >= EmuPhysicalShadowBase &&
                              EmuPhysicalHostSpan(FaultAddress, 1) != NULL;
    bool MayBePhysicalStoreFault = AccessType == 0 && FaultAddress == 0xFFFFFFFF;

    if(!FaultIsPhysicalMap && !FaultIsBackedAlias && !MayBePhysicalStoreFault)
        return false;

    // Keep enough samples to identify new decoder paths without turning large
    // CPU-side resource conversions into a synchronous log workload. Explicit
    // physical tracing retains the complete access stream.
    static volatile LONG s_PhysicalAccessCount = 0;
    static bool s_FullPhysicalAccessTrace = getenv("CXBX_PHYS_TRACE") != NULL;
    const ULONG AccessCount = (ULONG)InterlockedIncrement(&s_PhysicalAccessCount);
    const bool LogAccess = s_FullPhysicalAccessTrace || AccessCount <= 64 ||
                           (AccessCount & (AccessCount - 1)) == 0;

    __try
    {
        BYTE* Instruction = (BYTE*)e->ContextRecord->Eip;

        // Reboot-decision trace (opt-in via CXBX_REBOOT_TRACE): log the guest EIP
        // that performed each kernel/physical read so the read sequence can be
        // correlated back to the exact guest instructions and their branch.
        static bool s_RebootTrace = getenv("CXBX_REBOOT_TRACE") != NULL;
        if(s_RebootTrace || g_EmuPhysTraceArmed != 0)
        {
            printf("Emu (0x%lX): PHYSFAULT eip=0x%.08lX access=%lu addr=0x%.08lX bytes=%02X %02X %02X %02X %02X %02X %02X\n",
                   GetCurrentThreadId(), (ULONG)Instruction, AccessType, FaultAddress,
                   Instruction[0], Instruction[1], Instruction[2], Instruction[3],
                   Instruction[4], Instruction[5], Instruction[6]);
            fflush(stdout);
        }

        if(AccessType == 1 && Instruction[0] == 0xF3 &&
           (Instruction[1] == 0xAB || Instruction[1] == 0xAA) &&
           FaultAddress == e->ContextRecord->Edi)
        {
            ULONG Count = e->ContextRecord->Ecx;
            ULONG Size = Instruction[1] == 0xAB ? 4 : 1;
            bool DirectionDown = (e->ContextRecord->EFlags & 0x400) != 0;

            if(!EmuWritePhysicalMapRepeated(FaultAddress, Count, Size, e->ContextRecord->Eax, DirectionDown))
                return false;

            ULONG TotalSize = Count * Size;
            e->ContextRecord->Ecx = 0;
            if(DirectionDown)
                e->ContextRecord->Edi -= TotalSize;
            else
                e->ContextRecord->Edi += TotalSize;
            e->ContextRecord->Eip += 2;

            if(LogAccess)
            {
                printf("Emu (0x%lX): Emulated physical rep stos%c 0x%.08lX count 0x%.08lX value 0x%.08lX.\n",
                       GetCurrentThreadId(), Size == 4 ? 'd' : 'b', FaultAddress, Count, e->ContextRecord->Eax);
                fflush(stdout);
            }

            return true;
        }

        if(AccessType == 1 && Instruction[0] == 0xF3 &&
           (Instruction[1] == 0xA5 || Instruction[1] == 0xA4) &&
           FaultAddress == e->ContextRecord->Edi)
        {
            ULONG Count = e->ContextRecord->Ecx;
            ULONG Size = Instruction[1] == 0xA5 ? 4 : 1;
            ULONG SourceAddress = e->ContextRecord->Esi;
            bool DirectionDown = (e->ContextRecord->EFlags & 0x400) != 0;

            if(!EmuCopyToPhysicalMapRepeated(FaultAddress, SourceAddress, Count, Size, DirectionDown))
                return false;

            ULONG TotalSize = Count * Size;
            e->ContextRecord->Ecx = 0;
            if(DirectionDown)
            {
                e->ContextRecord->Edi -= TotalSize;
                e->ContextRecord->Esi -= TotalSize;
            }
            else
            {
                e->ContextRecord->Edi += TotalSize;
                e->ContextRecord->Esi += TotalSize;
            }
            e->ContextRecord->Eip += 2;

            if(LogAccess)
            {
                printf("Emu (0x%lX): Emulated physical rep movs%c 0x%.08lX <- 0x%.08lX count 0x%.08lX.\n",
                       GetCurrentThreadId(), Size == 4 ? 'd' : 'b', FaultAddress, SourceAddress, Count);
                fflush(stdout);
            }

            return true;
        }

        if((AccessType == 1 || MayBePhysicalStoreFault) && Instruction[0] == 0x0F && Instruction[1] == 0x2B)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction + 1, &Address, &OperandLength) &&
               (((FaultIsPhysicalMap || FaultIsBackedAlias) && Address == FaultAddress) ||
                (MayBePhysicalStoreFault &&
                 (EmuIsPhysicalMapAddress(Address) || EmuPhysicalHostSpan(Address, 16) != NULL))))
            {
                BYTE Value[16];
                ULONG RegisterIndex = (Instruction[2] >> 3) & 0x07;

                if(!EmuReadContextXmmRegister(e->ContextRecord, RegisterIndex, Value))
                {
                    printf("Emu (0x%lX): physical movntps could not read xmm%lu context flags=0x%.08lX.\n",
                           GetCurrentThreadId(), RegisterIndex, e->ContextRecord->ContextFlags);
                    fflush(stdout);
                    return false;
                }
                if(!EmuWritePhysicalMapBytes(Address, Value, sizeof(Value)))
                {
                    printf("Emu (0x%lX): physical movntps write failed address=0x%.08lX edi=0x%.08lX eax=0x%.08lX.\n",
                           GetCurrentThreadId(), Address,
                           e->ContextRecord->Edi, e->ContextRecord->Eax);
                    fflush(stdout);
                    return false;
                }

                e->ContextRecord->Eip += 1 + OperandLength;

                if(g_EmuPhysicalMovntpsLogCount < 16)
                {
                    printf("Emu (0x%lX): Emulated physical movntps 0x%.08lX <- xmm%lu.\n",
                           GetCurrentThreadId(), Address, RegisterIndex);
                    fflush(stdout);
                }
                else if(g_EmuPhysicalMovntpsLogCount == 16)
                {
                    printf("Emu (0x%lX): Emulated physical movntps logging suppressed.\n",
                           GetCurrentThreadId());
                    fflush(stdout);
                }

                g_EmuPhysicalMovntpsLogCount++;

                return true;
            }
        }

        // 0x0F 0x7F /r = movq m64, mmN : MMX 8-byte store (XGRAPHCL's swizzle
        // copies stream texture data through the 0x80000000 write-combined
        // alias with MMX moves). The MMX registers alias the x87 register
        // file: after any MMX instruction the stack top is 0, so mmN is the
        // low 8 bytes of FloatSave.RegisterArea slot N (10 bytes per slot).
        if((AccessType == 1 || MayBePhysicalStoreFault) && Instruction[0] == 0x0F && Instruction[1] == 0x7F)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction + 1, &Address, &OperandLength) &&
               (((FaultIsPhysicalMap || FaultIsBackedAlias) && Address == FaultAddress) ||
                (MayBePhysicalStoreFault &&
                 (EmuIsPhysicalMapAddress(Address) || EmuPhysicalHostSpan(Address, 8) != NULL))))
            {
                ULONG RegisterIndex = (Instruction[2] >> 3) & 0x07;
                const BYTE* Mm = (const BYTE*)&e->ContextRecord->FloatSave.RegisterArea[RegisterIndex * 10];

                if(!EmuWritePhysicalMapBytes(Address, Mm, 8))
                    return false;

                e->ContextRecord->Eip += 1 + OperandLength;

                static ULONG s_MovqLogCount = 0;
                if(s_MovqLogCount < 8)
                {
                    printf("Emu (0x%lX): Emulated physical movq store 0x%.08lX <- mm%lu.\n",
                           GetCurrentThreadId(), Address, RegisterIndex);
                    fflush(stdout);
                    s_MovqLogCount++;
                }

                return true;
            }
        }

        if(AccessType == 0 && Instruction[0] == 0xA1 && *(ULONG*)&Instruction[1] == FaultAddress)
        {
            ULONG Value = 0;
            if(!EmuReadPhysicalMap(FaultAddress, 4, &Value))
                return false;

            e->ContextRecord->Eax = Value;
            e->ContextRecord->Eip += 5;

            if(LogAccess)
            {
                printf("Emu (0x%lX): Emulated physical read 0x%.08lX = 0x%.08lX.\n",
                       GetCurrentThreadId(), FaultAddress, Value);
                fflush(stdout);
            }

            return true;
        }

        if(AccessType == 0 && Instruction[0] == 0x8B)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Value = 0;
                if(!EmuReadPhysicalMap(FaultAddress, 4, &Value))
                    return false;

                EmuSetContextRegister(e->ContextRecord, (Instruction[1] >> 3) & 0x07, Value);
                e->ContextRecord->Eip += OperandLength;

                if(LogAccess)
                {
                    printf("Emu (0x%lX): Emulated physical read 0x%.08lX = 0x%.08lX.\n",
                           GetCurrentThreadId(), FaultAddress, Value);
                    fflush(stdout);
                }

                return true;
            }
        }

        // D9 /0 = fld m32real. Some titles keep CPU-side working arrays in the
        // Xbox physical alias and compare their values directly with x87 code.
        if(AccessType == 0 && Instruction[0] == 0xD9 &&
           (Instruction[1] & 0x38) == 0)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction,
                                     &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Value = 0;
                if(!EmuReadPhysicalMap(FaultAddress, sizeof(Value), &Value) ||
                   !EmuPushContextFloat32(e->ContextRecord, Value))
                {
                    return false;
                }

                e->ContextRecord->Eip += OperandLength;

                if(LogAccess)
                {
                    printf("Emu (0x%lX): Emulated physical fld dword 0x%.08lX = 0x%.08lX.\n",
                           GetCurrentThreadId(), FaultAddress, Value);
                    fflush(stdout);
                }

                return true;
            }
        }

        if(AccessType == 0 && Instruction[0] == 0x8A)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Value = 0;
                if(!EmuReadPhysicalMap(FaultAddress, 1, &Value))
                    return false;

                EmuSetContextByteRegister(e->ContextRecord, (Instruction[1] >> 3) & 0x07, (BYTE)Value);
                e->ContextRecord->Eip += OperandLength;

                if(LogAccess)
                {
                    printf("Emu (0x%lX): Emulated physical byte read 0x%.08lX = 0x%.02lX.\n",
                           GetCurrentThreadId(), FaultAddress, Value);
                    fflush(stdout);
                }

                return true;
            }
        }

        if(AccessType == 0 && Instruction[0] == 0x0F &&
           (Instruction[1] == 0xB6 || Instruction[1] == 0xB7))
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction + 1, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Size = Instruction[1] == 0xB6 ? 1 : 2;
                ULONG Value = 0;
                if(!EmuReadPhysicalMap(FaultAddress, Size, &Value))
                    return false;

                EmuSetContextRegister(e->ContextRecord, (Instruction[2] >> 3) & 0x07, Value);
                e->ContextRecord->Eip += 1 + OperandLength;

                if(LogAccess)
                {
                    printf("Emu (0x%lX): Emulated physical movzx %s read 0x%.08lX = 0x%.08lX.\n",
                           GetCurrentThreadId(), Size == 1 ? "byte" : "word", FaultAddress, Value);
                    fflush(stdout);
                }

                return true;
            }
        }

        if(AccessType == 0 && Instruction[0] == 0xF7 && (Instruction[1] & 0x38) == 0)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Value = 0;
                ULONG Immediate = *(ULONG*)&Instruction[OperandLength];
                if(!EmuReadPhysicalMap(FaultAddress, 4, &Value))
                    return false;

                EmuSetTestFlags(e->ContextRecord, Value & Immediate, 0x80000000);
                e->ContextRecord->Eip += OperandLength + 4;

                printf("Emu (0x%lX): Emulated physical test 0x%.08lX & 0x%.08lX.\n",
                       GetCurrentThreadId(), FaultAddress, Immediate);
                fflush(stdout);

                return true;
            }
        }

        if(AccessType == 0 && Instruction[0] == 0xF6 && (Instruction[1] & 0x38) == 0)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Value = 0;
                ULONG Immediate = Instruction[OperandLength];
                if(!EmuReadPhysicalMap(FaultAddress, 1, &Value))
                    return false;

                EmuSetTestFlags(e->ContextRecord, (Value & Immediate) & 0xFF, 0x80);
                e->ContextRecord->Eip += OperandLength + 1;

                printf("Emu (0x%lX): Emulated physical byte test 0x%.08lX & 0x%.02lX.\n",
                       GetCurrentThreadId(), FaultAddress, Immediate);
                fflush(stdout);

                return true;
            }
        }

        if(AccessType == 1 && Instruction[0] == 0x80 &&
           ((Instruction[1] & 0x38) == 0x08 || (Instruction[1] & 0x38) == 0x20 ||
            (Instruction[1] & 0x38) == 0x30))
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Value = 0;
                ULONG Immediate = Instruction[OperandLength];
                ULONG Operation = Instruction[1] & 0x38;
                const char* OperationName = "or";

                if(!EmuReadPhysicalMap(FaultAddress, 1, &Value))
                    return false;

                if(Operation == 0x20)
                {
                    Value = (Value & Immediate) & 0xFF;
                    OperationName = "and";
                }
                else if(Operation == 0x30)
                {
                    Value = (Value ^ Immediate) & 0xFF;
                    OperationName = "xor";
                }
                else
                {
                    Value = (Value | Immediate) & 0xFF;
                }

                if(!EmuWritePhysicalMap(FaultAddress, 1, Value))
                    return false;

                EmuSetTestFlags(e->ContextRecord, Value, 0x80);
                e->ContextRecord->Eip += OperandLength + 1;

                printf("Emu (0x%lX): Emulated physical byte %s 0x%.08lX with 0x%.02lX = 0x%.02lX.\n",
                       GetCurrentThreadId(), OperationName, FaultAddress, Immediate, Value);
                fflush(stdout);

                return true;
            }
        }

        if(AccessType == 1 && (Instruction[0] == 0x83 || Instruction[0] == 0x81) &&
           ((Instruction[1] & 0x38) == 0x08 || (Instruction[1] & 0x38) == 0x20 ||
            (Instruction[1] & 0x38) == 0x30))
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Value = 0;
                ULONG Immediate = 0;
                ULONG ImmediateLength = 0;
                ULONG Operation = Instruction[1] & 0x38;
                const char* OperationName = "or";

                if(!EmuReadPhysicalMap(FaultAddress, 4, &Value))
                    return false;

                if(Instruction[0] == 0x83)
                {
                    Immediate = (ULONG)(LONG)(CHAR)Instruction[OperandLength];
                    ImmediateLength = 1;
                }
                else
                {
                    Immediate = *(ULONG*)&Instruction[OperandLength];
                    ImmediateLength = 4;
                }

                if(Operation == 0x20)
                {
                    Value &= Immediate;
                    OperationName = "and";
                }
                else if(Operation == 0x30)
                {
                    Value ^= Immediate;
                    OperationName = "xor";
                }
                else
                {
                    Value |= Immediate;
                }

                if(!EmuWritePhysicalMap(FaultAddress, 4, Value))
                    return false;

                EmuSetTestFlags(e->ContextRecord, Value, 0x80000000);
                e->ContextRecord->Eip += OperandLength + ImmediateLength;

                printf("Emu (0x%lX): Emulated physical %s 0x%.08lX with 0x%.08lX = 0x%.08lX.\n",
                       GetCurrentThreadId(), OperationName, FaultAddress, Immediate, Value);
                fflush(stdout);

                return true;
            }
        }

        if(AccessType == 0 && Instruction[0] == 0x80 && (Instruction[1] & 0x38) == 0x38)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Left = 0;
                ULONG Right = Instruction[OperandLength];
                if(!EmuReadPhysicalMap(FaultAddress, 1, &Left))
                    return false;

                Left &= 0xFF;
                EmuSetSubtractFlags(e->ContextRecord, Left, Right, (Left - Right) & 0xFF, 0x80);
                e->ContextRecord->Eip += OperandLength + 1;

                printf("Emu (0x%lX): Emulated physical byte compare 0x%.08lX with 0x%.02lX.\n",
                       GetCurrentThreadId(), FaultAddress, Right);
                fflush(stdout);

                return true;
            }
        }

        if(AccessType == 0 && Instruction[0] == 0x38)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Left = 0;
                ULONG Right = EmuContextByteRegister(e->ContextRecord, (Instruction[1] >> 3) & 0x07);
                if(!EmuReadPhysicalMap(FaultAddress, 1, &Left))
                    return false;

                Left &= 0xFF;
                EmuSetSubtractFlags(e->ContextRecord, Left, Right, (Left - Right) & 0xFF, 0x80);
                e->ContextRecord->Eip += OperandLength;

                printf("Emu (0x%lX): Emulated physical byte compare 0x%.08lX with 0x%.02lX.\n",
                       GetCurrentThreadId(), FaultAddress, Right);
                fflush(stdout);

                return true;
            }
        }

        if(AccessType == 0 && Instruction[0] == 0x3A)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Left = EmuContextByteRegister(e->ContextRecord, (Instruction[1] >> 3) & 0x07);
                ULONG Right = 0;
                if(!EmuReadPhysicalMap(FaultAddress, 1, &Right))
                    return false;

                Right &= 0xFF;
                EmuSetSubtractFlags(e->ContextRecord, Left, Right, (Left - Right) & 0xFF, 0x80);
                e->ContextRecord->Eip += OperandLength;

                printf("Emu (0x%lX): Emulated physical byte compare 0x%.02lX with 0x%.08lX.\n",
                       GetCurrentThreadId(), Left, FaultAddress);
                fflush(stdout);

                return true;
            }
        }

        if(AccessType == 0 && Instruction[0] == 0x85)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Left = EmuReadMmio(FaultAddress, 4);
                ULONG Right = EmuContextRegister(e->ContextRecord, (Instruction[1] >> 3) & 0x07);
                EmuSetTestFlags(e->ContextRecord, Left & Right, 0x80000000);
                e->ContextRecord->Eip += OperandLength;

                if(EmuMmioTraceEnabled())
                {
                    printf("Emu (0x%lX): Emulated MMIO test 0x%.08lX & 0x%.08lX.\n",
                           GetCurrentThreadId(), FaultAddress, Right);
                    fflush(stdout);
                }

                return true;
            }
        }

        if(AccessType == 0 && Instruction[0] == 0x39)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Left = 0;
                ULONG Right = EmuContextRegister(e->ContextRecord, (Instruction[1] >> 3) & 0x07);
                if(!EmuReadPhysicalMap(FaultAddress, 4, &Left))
                    return false;

                EmuMaybeSatisfyNv2aNotifier(FaultAddress, Right, &Left);

                EmuSetSubtractFlags(e->ContextRecord, Left, Right, Left - Right, 0x80000000);
                e->ContextRecord->Eip += OperandLength;

                printf("Emu (0x%lX): Emulated physical compare 0x%.08lX with 0x%.08lX.\n",
                       GetCurrentThreadId(), FaultAddress, Right);
                fflush(stdout);

                return true;
            }
        }

        if(AccessType == 0 && Instruction[0] == 0x3B)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Left = EmuContextRegister(e->ContextRecord, (Instruction[1] >> 3) & 0x07);
                ULONG Right = 0;
                if(!EmuReadPhysicalMap(FaultAddress, 4, &Right))
                    return false;

                EmuSetSubtractFlags(e->ContextRecord, Left, Right, Left - Right, 0x80000000);
                e->ContextRecord->Eip += OperandLength;

                printf("Emu (0x%lX): Emulated physical compare 0x%.08lX with 0x%.08lX.\n",
                       GetCurrentThreadId(), Left, FaultAddress);
                fflush(stdout);

                return true;
            }
        }

        // 0x2B /r = sub r32, r/m32 : like the register compare above but the
        // difference is written back (ordinal - export->Base in the EvolutionX
        // kernel-export resolver).
        if(AccessType == 0 && Instruction[0] == 0x2B)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Left = EmuContextRegister(e->ContextRecord, (Instruction[1] >> 3) & 0x07);
                ULONG Right = 0;
                if(!EmuReadPhysicalMap(FaultAddress, 4, &Right))
                    return false;

                EmuSetSubtractFlags(e->ContextRecord, Left, Right, Left - Right, 0x80000000);
                EmuSetContextRegister(e->ContextRecord, (Instruction[1] >> 3) & 0x07, Left - Right);
                e->ContextRecord->Eip += OperandLength;

                printf("Emu (0x%lX): Emulated physical subtract 0x%.08lX - [0x%.08lX].\n",
                       GetCurrentThreadId(), Left, FaultAddress);
                fflush(stdout);

                return true;
            }
        }

        if(AccessType == 0 && Instruction[0] == 0x3B)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Left = EmuContextRegister(e->ContextRecord, (Instruction[1] >> 3) & 0x07);
                ULONG Right = EmuReadMmio(FaultAddress, 4);
                const ULONG CompareEip = (ULONG)e->ContextRecord->Eip;
                EmuSetSubtractFlags(e->ContextRecord, Left, Right, Left - Right, 0x80000000);
                e->ContextRecord->Eip += OperandLength;

                if(!cxbx::trace::CompactMmioCompare(CompareEip, FaultAddress, Left, Right))
                {
                    printf("Emu (0x%lX): Emulated MMIO compare 0x%.08lX with [0x%.08lX]=0x%.08lX (eip=0x%.08lX).\n",
                           GetCurrentThreadId(), Left, FaultAddress, Right, CompareEip);
                    fflush(stdout);
                }

                return true;
            }
        }

        if(AccessType == 0 && Instruction[0] == 0x83 && (Instruction[1] & 0x38) == 0x38)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Left = 0;
                ULONG Right = (ULONG)(LONG)(CHAR)Instruction[OperandLength];
                if(!EmuReadPhysicalMap(FaultAddress, 4, &Left))
                    return false;

                EmuSetSubtractFlags(e->ContextRecord, Left, Right, Left - Right, 0x80000000);
                e->ContextRecord->Eip += OperandLength + 1;

                printf("Emu (0x%lX): Emulated physical compare 0x%.08lX with 0x%.08lX.\n",
                       GetCurrentThreadId(), FaultAddress, Right);
                fflush(stdout);

                return true;
            }
        }

        // 0x81 /7 = cmp r/m32, imm32 : same as 0x83 /7 but a full 32-bit immediate.
        // Titles scan low physical memory for a dword signature (e.g. `cmp [eax],
        // 'INIT'`) this way; without it the read faults unemulated.
        if(AccessType == 0 && Instruction[0] == 0x81 && (Instruction[1] & 0x38) == 0x38)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Left = 0;
                ULONG Right = *(ULONG*)&Instruction[OperandLength];
                if(!EmuReadPhysicalMap(FaultAddress, 4, &Left))
                    return false;

                EmuMaybeSatisfyNv2aNotifier(FaultAddress, Right, &Left);

                EmuSetSubtractFlags(e->ContextRecord, Left, Right, Left - Right, 0x80000000);
                e->ContextRecord->Eip += OperandLength + 4;

                printf("Emu (0x%lX): Emulated physical compare 0x%.08lX with 0x%.08lX.\n",
                       GetCurrentThreadId(), FaultAddress, Right);
                fflush(stdout);

                return true;
            }
        }

        // 0x66 0x81 /7 = cmp r/m16, imm16 : the word form of the compare above.
        // The EvolutionX dashboard checks the kernel image's DOS magic this way
        // (`cmp word ptr [ecx], 'MZ'` at 0x80010000).
        if(AccessType == 0 && Instruction[0] == 0x66 && Instruction[1] == 0x81 &&
           (Instruction[2] & 0x38) == 0x38)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction + 1, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Left = 0;
                ULONG Right = *(WORD*)&Instruction[1 + OperandLength];
                if(!EmuReadPhysicalMap(FaultAddress, 2, &Left))
                    return false;

                EmuSetSubtractFlags(e->ContextRecord, Left & 0xFFFF, Right, (Left & 0xFFFF) - Right, 0x8000);
                e->ContextRecord->Eip += 1 + OperandLength + 2;

                printf("Emu (0x%lX): Emulated physical word compare 0x%.08lX with 0x%.04lX.\n",
                       GetCurrentThreadId(), FaultAddress, Right);
                fflush(stdout);

                return true;
            }
        }

        if(AccessType == 1 && Instruction[0] == 0xA3 && *(ULONG*)&Instruction[1] == FaultAddress)
        {
            ULONG Value = e->ContextRecord->Eax;
            if(!EmuWritePhysicalMap(FaultAddress, 4, Value))
                return false;

            e->ContextRecord->Eip += 5;

            if(LogAccess)
            {
                printf("Emu (0x%lX): Emulated physical write 0x%.08lX = 0x%.08lX.\n",
                       GetCurrentThreadId(), FaultAddress, Value);
                fflush(stdout);
            }

            return true;
        }

        if(AccessType == 1 && Instruction[0] == 0x89)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Value = EmuContextRegister(e->ContextRecord, (Instruction[1] >> 3) & 0x07);
                if(!EmuWritePhysicalMap(FaultAddress, 4, Value))
                    return false;

                e->ContextRecord->Eip += OperandLength;

                if(LogAccess)
                {
                    printf("Emu (0x%lX): Emulated physical write 0x%.08lX = 0x%.08lX.\n",
                           GetCurrentThreadId(), FaultAddress, Value);
                    fflush(stdout);
                }

                return true;
            }
        }

        if(AccessType == 1 && Instruction[0] == 0x88)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Value = EmuContextByteRegister(e->ContextRecord, (Instruction[1] >> 3) & 0x07);
                if(!EmuWritePhysicalMap(FaultAddress, 1, Value))
                    return false;

                e->ContextRecord->Eip += OperandLength;

                if(LogAccess)
                {
                    printf("Emu (0x%lX): Emulated physical byte write 0x%.08lX = 0x%.02lX.\n",
                           GetCurrentThreadId(), FaultAddress, Value);
                    fflush(stdout);
                }

                return true;
            }
        }

        // 0x66 0x89 /r = mov r/m16, r16. XGSwizzleRect uses this for the
        // two-byte tail after its MMX copy loop, including resource aliases
        // whose high nibble overlaps a device aperture.
        if(AccessType == 1 && Instruction[0] == 0x66 && Instruction[1] == 0x89)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction + 1, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                const ULONG Value = EmuContextWordRegister(
                    e->ContextRecord, (Instruction[2] >> 3) & 0x07);
                if(!EmuWritePhysicalMap(FaultAddress, 2, Value))
                    return false;

                e->ContextRecord->Eip += 1 + OperandLength;
                return true;
            }
        }

        if(AccessType == 1 && Instruction[0] == 0xC7 && (Instruction[1] & 0x38) == 0)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Value = *(ULONG*)&Instruction[OperandLength];
                if(!EmuWritePhysicalMap(FaultAddress, 4, Value))
                    return false;

                e->ContextRecord->Eip += OperandLength + 4;

                if(LogAccess)
                {
                    printf("Emu (0x%lX): Emulated physical write 0x%.08lX = 0x%.08lX.\n",
                           GetCurrentThreadId(), FaultAddress, Value);
                    fflush(stdout);
                }

                return true;
            }
        }

        if(AccessType == 1 && Instruction[0] == 0x66 && Instruction[1] == 0xC7 &&
           (Instruction[2] & 0x38) == 0)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction + 1, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Value = *(USHORT*)&Instruction[1 + OperandLength];
                if(!EmuWritePhysicalMap(FaultAddress, 2, Value))
                    return false;

                e->ContextRecord->Eip += 1 + OperandLength + 2;

                if(LogAccess)
                {
                    printf("Emu (0x%lX): Emulated physical word write 0x%.08lX = 0x%.04lX.\n",
                           GetCurrentThreadId(), FaultAddress, Value);
                    fflush(stdout);
                }

                return true;
            }
        }

        if(AccessType == 1 && Instruction[0] == 0xC6 && (Instruction[1] & 0x38) == 0)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Value = Instruction[OperandLength];
                if(!EmuWritePhysicalMap(FaultAddress, 1, Value))
                    return false;

                e->ContextRecord->Eip += OperandLength + 1;

                if(LogAccess)
                {
                    printf("Emu (0x%lX): Emulated physical byte write 0x%.08lX = 0x%.02lX.\n",
                           GetCurrentThreadId(), FaultAddress, Value);
                    fflush(stdout);
                }

                return true;
            }
        }
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
    }

    return false;
}

static bool EmuTryEmulatePortIo(LPEXCEPTION_POINTERS e)
{
    if(e->ExceptionRecord->ExceptionCode != EXCEPTION_PRIV_INSTRUCTION)
        return false;

    __try
    {
        BYTE* Instruction = (BYTE*)e->ContextRecord->Eip;
        ULONG Port = e->ContextRecord->Edx & 0xFFFF;

        switch(Instruction[0])
        {
            case 0xEC:
                EmuSetContextByteRegister(e->ContextRecord, 0,
                                          Port == 0x80C0 ? g_EmuDisplayField.load(std::memory_order_relaxed) : 0);
                e->ContextRecord->Eip += 1;
                if(EmuMmioTraceEnabled())
                {
                    printf("Emu (0x%lX): Emulated IN AL, DX port=0x%.04lX.\n", GetCurrentThreadId(), Port);
                    fflush(stdout);
                }
                return true;

            case 0xED:
                e->ContextRecord->Eax = 0;
                e->ContextRecord->Eip += 1;
                printf("Emu (0x%lX): Emulated IN EAX, DX port=0x%.04lX.\n", GetCurrentThreadId(), Port);
                fflush(stdout);
                return true;

            case 0xEE:
                e->ContextRecord->Eip += 1;
                printf("Emu (0x%lX): Emulated OUT DX, AL port=0x%.04lX value=0x%.02X.\n",
                       GetCurrentThreadId(), Port, EmuContextByteRegister(e->ContextRecord, 0));
                fflush(stdout);
                return true;

            case 0xEF:
                e->ContextRecord->Eip += 1;
                printf("Emu (0x%lX): Emulated OUT DX, EAX port=0x%.04lX value=0x%.08lX.\n",
                       GetCurrentThreadId(), Port, e->ContextRecord->Eax);
                fflush(stdout);
                return true;

            case 0xE4:
                EmuSetContextByteRegister(e->ContextRecord, 0, 0);
                e->ContextRecord->Eip += 2;
                printf("Emu (0x%lX): Emulated IN AL, 0x%.02X.\n", GetCurrentThreadId(), Instruction[1]);
                fflush(stdout);
                return true;

            case 0xE5:
                e->ContextRecord->Eax = 0;
                e->ContextRecord->Eip += 2;
                printf("Emu (0x%lX): Emulated IN EAX, 0x%.02X.\n", GetCurrentThreadId(), Instruction[1]);
                fflush(stdout);
                return true;

            case 0xE6:
                e->ContextRecord->Eip += 2;
                printf("Emu (0x%lX): Emulated OUT 0x%.02X, AL value=0x%.02X.\n",
                       GetCurrentThreadId(), Instruction[1], EmuContextByteRegister(e->ContextRecord, 0));
                fflush(stdout);
                return true;

            case 0xE7:
                e->ContextRecord->Eip += 2;
                printf("Emu (0x%lX): Emulated OUT 0x%.02X, EAX value=0x%.08lX.\n",
                       GetCurrentThreadId(), Instruction[1], e->ContextRecord->Eax);
                fflush(stdout);
                return true;

            // CLI / STI: the guest toggles the interrupt flag around kernel
            // patches (e.g. the soft-mod launcher's atomic xchg into kernel code).
            // The HLE has no real interrupt flag, so treat both as no-ops.
            case 0xFA:
                e->ContextRecord->Eip += 1;
                return true;

            case 0xFB:
                e->ContextRecord->Eip += 1;
                return true;
        }
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
    }

    return false;
}

// The soft-mod launcher acquires ring 0 by patching a GDT code-segment descriptor
// (sgdt to find the GDT base, then `xchg` the 8-byte descriptor for selector 8)
// and far-jumping to it. A user-mode process can neither write the real GDT nor
// load a ring-0 selector -- and does not need to: this HLE services kernel calls
// at the export level, so the patch changes nothing. Emulate the faulting steps
// so the title proceeds: the `xchg` into the protected descriptor returns its
// current value and drops the write; the far jump keeps the flat user CS and just
// moves EIP to the target offset.
static bool EmuTryEmulateGdtPatch(LPEXCEPTION_POINTERS e)
{
    if(e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION ||
       e->ExceptionRecord->NumberParameters < 2 ||
       e->ContextRecord->Eip >= 0x04000000)
        return false;

    // A fault on the instruction fetch itself (the guest called through a null
    // or dangling pointer) leaves nothing to decode. The first byte read below
    // is hoisted out of the __try (the compiler raises the try level only
    // after the first compares), so reading an unmapped Eip would fault again
    // inside this filter and replace the real report with the nested fault.
    if((ULONG)e->ExceptionRecord->ExceptionInformation[1] == e->ContextRecord->Eip)
        return false;

    __try
    {
        BYTE* Instruction = (BYTE*)e->ContextRecord->Eip;

        if(Instruction[0] == 0x87) // xchg r/m32, r32
        {
            ULONG Address = 0, Length = 0;
            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &Length))
            {
                // The descriptor lives in the real (no-access) GDT, so neither read
                // nor write it: hand back 0 as the "old" descriptor and step over.
                ULONG Reg = (Instruction[1] >> 3) & 0x07;
                EmuSetContextRegister(e->ContextRecord, Reg, 0);
                e->ContextRecord->Eip += Length;
                printf("Emu (0x%lX): Emulated GDT-patch xchg [0x%.08lX] (skipped).\n",
                       GetCurrentThreadId(), Address);
                fflush(stdout);
                return true;
            }
        }

        if(Instruction[0] == 0xEA) // ljmp ptr16:32
        {
            ULONG Target = *(ULONG*)&Instruction[1];
            e->ContextRecord->Eip = Target;
            printf("Emu (0x%lX): Emulated far jump to 0x%.08lX (flat CS).\n",
                   GetCurrentThreadId(), Target);
            fflush(stdout);
            return true;
        }
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
    }

    return false;
}

// DSOUND submits voice parameters in bursts of absolute MOV stores,
// interleaved with loads from the caller's stack. Dispatch these stores in
// order without taking a Windows access violation for every register.
// Stay on the faulting code page and the current stack page. Other
// instructions and single-stepping continue through the normal handler.
static bool EmuTryApuVoiceBurst(CONTEXT* Context, ULONG FaultAddress)
{
    constexpr ULONG VoicePage = EmuApuMmioBase + EmuApuVpBase;
    constexpr ULONG PageMask = 0xFFFFF000u;
    if((FaultAddress & PageMask) != VoicePage || (Context->EFlags & 0x100u) ||
       EmuMmioTraceEnabled())
    {
        return false;
    }

    const ULONG Start = Context->Eip;
    for(unsigned int i = 0; i < 16; ++i)
    {
        if((Context->Eip & PageMask) != (Start & PageMask) ||
           (Context->Eip & 0xFFFu) > 4096 - 10)
        {
            break;
        }
        const auto* Code = reinterpret_cast<const BYTE*>(Context->Eip);
        ULONG Address = 0;
        ULONG Length = 0;
        if(i && Code[0] == 0x8B)
        {
            const ULONG Register = (static_cast<ULONG>(Code[1]) >> 3u) & 7u;
            if(Register == 4 || !EmuDecodeModRmAddress(Context, Code, &Address, &Length) ||
               Address < Context->Esp || (Address & PageMask) != (Context->Esp & PageMask) ||
               (Address & 0xFFFu) > 4096 - sizeof(ULONG))
            {
                break;
            }
            ULONG Value = 0;
            memcpy(&Value, reinterpret_cast<const void*>(Address), sizeof(Value));
            EmuSetContextRegister(Context, Register, Value);
            Context->Eip += Length;
            continue;
        }

        ULONG Value = 0;
        if(Code[0] == 0xA3)
        {
            memcpy(&Address, Code + 1, sizeof(Address));
            Value = Context->Eax;
            Length = 5;
        }
        else if((Code[0] == 0x89 && (Code[1] & 0xC7u) == 5) ||
                (Code[0] == 0xC7 && Code[1] == 5))
        {
            memcpy(&Address, Code + 2, sizeof(Address));
            if(Code[0] == 0x89)
            {
                Value = EmuContextRegister(Context, (static_cast<ULONG>(Code[1]) >> 3u) & 7u);
                Length = 6;
            }
            else
            {
                memcpy(&Value, Code + 6, sizeof(Value));
                Length = 10;
            }
        }
        else
        {
            break;
        }
        if((Address & (PageMask | 3u)) != VoicePage || (!i && Address != FaultAddress))
        {
            break;
        }
        EmuWriteMmio(Address, 4, Value);
        Context->Eip += Length;
    }
    return Context->Eip != Start;
}

static bool EmuTryEmulateMmioAccess(LPEXCEPTION_POINTERS e)
{
    if(e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION ||
       e->ExceptionRecord->NumberParameters < 2)
    {
        return false;
    }

    ULONG AccessType = (ULONG)e->ExceptionRecord->ExceptionInformation[0];
    ULONG FaultAddress = (ULONG)e->ExceptionRecord->ExceptionInformation[1];
    if(!EmuIsMmioAddress(FaultAddress) && !EmuIsStubMmioAddress(FaultAddress))
        return false;

    if(EmuNv2aPerfEnabled())
    {
        InterlockedIncrement(&g_EmuPerfFaults);
    }

    __try
    {
        BYTE* Instruction = (BYTE*)e->ContextRecord->Eip;

        if(g_EmuSoulCaliburProfile && AccessType == 1 && EmuTryApuVoiceBurst(e->ContextRecord, FaultAddress))
        {
            return true;
        }

        // F3 A5 / F3 A4 = rep movsd/movsb with either side in MMIO space: a
        // block transfer to or from a device aperture (EvolutionX's network
        // stack seeds the NIC at 0xFEF00000 with a 0x100-dword rep movsd).
        // Route each element through the MMIO dispatchers.
        if(Instruction[0] == 0xF3 && (Instruction[1] == 0xA5 || Instruction[1] == 0xA4) &&
           (FaultAddress == e->ContextRecord->Edi || FaultAddress == e->ContextRecord->Esi))
        {
            ULONG Size = Instruction[1] == 0xA5 ? 4 : 1;
            LONG Step = (e->ContextRecord->EFlags & 0x400) != 0 ? -(LONG)Size : (LONG)Size;
            ULONG Count = e->ContextRecord->Ecx;

            for(ULONG i = 0; i < Count; i++)
            {
                ULONG Value;
                if(EmuIsMmioAddress(e->ContextRecord->Esi) ||
                   EmuIsStubMmioAddress(e->ContextRecord->Esi))
                    Value = EmuReadMmio(e->ContextRecord->Esi, Size);
                else
                    Value = Size == 4 ? *(ULONG*)e->ContextRecord->Esi
                                      : *(BYTE*)e->ContextRecord->Esi;

                if(EmuIsMmioAddress(e->ContextRecord->Edi) ||
                   EmuIsStubMmioAddress(e->ContextRecord->Edi))
                    EmuWriteMmio(e->ContextRecord->Edi, Size, Value);
                else if(Size == 4)
                    *(ULONG*)e->ContextRecord->Edi = Value;
                else
                    *(BYTE*)e->ContextRecord->Edi = (BYTE)Value;

                e->ContextRecord->Esi += Step;
                e->ContextRecord->Edi += Step;
            }

            e->ContextRecord->Ecx = 0;
            e->ContextRecord->Eip += 2;

            printf("Emu (0x%lX): Emulated MMIO rep movs%c dst=0x%.08lX src=0x%.08lX count 0x%lX.\n",
                   GetCurrentThreadId(), Size == 4 ? 'd' : 'b',
                   e->ContextRecord->Edi - Count * Step,
                   e->ContextRecord->Esi - Count * Step, Count);
            fflush(stdout);

            return true;
        }

        if(AccessType == 0 && Instruction[0] == 0xA1 && *(ULONG*)&Instruction[1] == FaultAddress)
        {
            e->ContextRecord->Eax = EmuReadMmio(FaultAddress, 4);
            e->ContextRecord->Eip += 5;

            if(EmuMmioTraceEnabled())
            {
                if(EmuMmioTraceEnabled())
                {
                    printf("Emu (0x%lX): Emulated MMIO read 0x%.08lX.\n", GetCurrentThreadId(), FaultAddress);
                    fflush(stdout);
                }
            }

            return true;
        }

        // 0xA0 = mov AL, moffs8 : 8-bit read from an absolute address (used by the
        // VGA/CRTC access in nxdk pbkit, e.g. reading PRMCIO 0xFD6013D5).
        if(AccessType == 0 && Instruction[0] == 0xA0 && *(ULONG*)&Instruction[1] == FaultAddress)
        {
            ULONG Value = EmuReadMmio(FaultAddress, 1);
            e->ContextRecord->Eax = (e->ContextRecord->Eax & ~0xFFul) | (Value & 0xFF);
            e->ContextRecord->Eip += 5;

            printf("Emu (0x%lX): Emulated MMIO byte read 0x%.08lX.\n", GetCurrentThreadId(), FaultAddress);
            fflush(stdout);

            return true;
        }

        // 0x66 0xA1 = mov AX, moffs16 : 16-bit read from an absolute address (what
        // a C `uint16_t` volatile load of a fixed MMIO address compiles to, e.g.
        // reading an AC97 channel status register at 0xFEC00116).
        if(AccessType == 0 && Instruction[0] == 0x66 && Instruction[1] == 0xA1 &&
           *(ULONG*)&Instruction[2] == FaultAddress)
        {
            ULONG Value = EmuReadMmio(FaultAddress, 2);
            e->ContextRecord->Eax = (e->ContextRecord->Eax & ~0xFFFFul) | (Value & 0xFFFF);
            e->ContextRecord->Eip += 6;

            printf("Emu (0x%lX): Emulated MMIO word read 0x%.08lX.\n", GetCurrentThreadId(), FaultAddress);
            fflush(stdout);

            return true;
        }

        if(AccessType == 0 && Instruction[0] == 0x8B)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Value = EmuReadMmio(FaultAddress, 4);
                EmuSetContextRegister(e->ContextRecord, (Instruction[1] >> 3) & 0x07, Value);
                e->ContextRecord->Eip += OperandLength;

                if(EmuMmioTraceEnabled())
                {
                    printf("Emu (0x%lX): Emulated MMIO read 0x%.08lX.\n", GetCurrentThreadId(), FaultAddress);
                    fflush(stdout);
                }

                return true;
            }
        }

        if(AccessType == 0 && Instruction[0] == 0x66 && Instruction[1] == 0x8B)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction + 1, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Value = EmuReadMmio(FaultAddress, 2);
                EmuSetContextWordRegister(e->ContextRecord, (Instruction[2] >> 3) & 0x07, (WORD)Value);
                e->ContextRecord->Eip += 1 + OperandLength;

                printf("Emu (0x%lX): Emulated MMIO word read 0x%.08lX.\n",
                       GetCurrentThreadId(), FaultAddress);
                fflush(stdout);

                return true;
            }
        }

        // 0x0F 0xB6/0xB7 /r = movzx r32, r/m8|r/m16 : zero-extended narrow read
        // (what a C `uint16_t` volatile load into a wider variable compiles to,
        // e.g. the DSOUND ISR reading an AC97 channel status word at 0xFEC00116).
        if(AccessType == 0 && Instruction[0] == 0x0F &&
           (Instruction[1] == 0xB6 || Instruction[1] == 0xB7))
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction + 1, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Size = Instruction[1] == 0xB6 ? 1 : 2;
                ULONG Value = EmuReadMmio(FaultAddress, Size);
                EmuSetContextRegister(e->ContextRecord, (Instruction[2] >> 3) & 0x07, Value);
                e->ContextRecord->Eip += 1 + OperandLength;

                printf("Emu (0x%lX): Emulated MMIO movzx %s read 0x%.08lX.\n",
                       GetCurrentThreadId(), Size == 1 ? "byte" : "word", FaultAddress);
                fflush(stdout);

                return true;
            }
        }

        if(AccessType == 0 && Instruction[0] == 0x8B && Instruction[1] == 0x01 &&
           e->ContextRecord->Ecx == FaultAddress)
        {
            e->ContextRecord->Eax = EmuReadMmio(FaultAddress, 4);
            e->ContextRecord->Eip += 2;

            printf("Emu (0x%lX): Emulated MMIO read 0x%.08lX.\n", GetCurrentThreadId(), FaultAddress);
            fflush(stdout);

            return true;
        }

        if(AccessType == 0 && Instruction[0] == 0x8B && Instruction[1] == 0x08 &&
           e->ContextRecord->Eax == FaultAddress)
        {
            e->ContextRecord->Ecx = EmuReadMmio(FaultAddress, 4);
            e->ContextRecord->Eip += 2;

            printf("Emu (0x%lX): Emulated MMIO read 0x%.08lX.\n", GetCurrentThreadId(), FaultAddress);
            fflush(stdout);

            return true;
        }

        if(AccessType == 0 && Instruction[0] == 0x8B && Instruction[1] == 0x00 &&
           e->ContextRecord->Eax == FaultAddress)
        {
            e->ContextRecord->Eax = EmuReadMmio(FaultAddress, 4);
            e->ContextRecord->Eip += 2;

            printf("Emu (0x%lX): Emulated MMIO read 0x%.08lX.\n", GetCurrentThreadId(), FaultAddress);
            fflush(stdout);

            return true;
        }

        if(AccessType == 0 && Instruction[0] == 0x8A)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Value = EmuReadMmio(FaultAddress, 1);
                EmuSetContextByteRegister(e->ContextRecord, (Instruction[1] >> 3) & 0x07, (BYTE)Value);
                e->ContextRecord->Eip += OperandLength;

                if(EmuMmioTraceEnabled())
                {
                    printf("Emu (0x%lX): Emulated MMIO byte read 0x%.08lX.\n", GetCurrentThreadId(), FaultAddress);
                    fflush(stdout);
                }

                return true;
            }
        }

        if(AccessType == 0 && Instruction[0] == 0x0F && Instruction[1] == 0xB6 &&
           (Instruction[2] & 0xC7) == 0x40 &&
           e->ContextRecord->Eax + (LONG)(CHAR)Instruction[3] == FaultAddress)
        {
            EmuSetContextRegister(e->ContextRecord, (Instruction[2] >> 3) & 0x07,
                                  EmuReadMmio(FaultAddress, 1));
            e->ContextRecord->Eip += 4;

            printf("Emu (0x%lX): Emulated MMIO byte read 0x%.08lX.\n", GetCurrentThreadId(), FaultAddress);
            fflush(stdout);

            return true;
        }

        if(AccessType == 0 && Instruction[0] == 0x8B && Instruction[1] == 0x82 &&
           e->ContextRecord->Edx + *(ULONG*)&Instruction[2] == FaultAddress)
        {
            e->ContextRecord->Eax = EmuReadMmio(FaultAddress, 4);
            e->ContextRecord->Eip += 6;

            printf("Emu (0x%lX): Emulated MMIO read 0x%.08lX.\n", GetCurrentThreadId(), FaultAddress);
            fflush(stdout);

            return true;
        }

        if(AccessType == 0 && Instruction[0] == 0x8B && Instruction[1] == 0x92 &&
           e->ContextRecord->Edx + *(ULONG*)&Instruction[2] == FaultAddress)
        {
            e->ContextRecord->Edx = EmuReadMmio(FaultAddress, 4);
            e->ContextRecord->Eip += 6;

            printf("Emu (0x%lX): Emulated MMIO read 0x%.08lX.\n", GetCurrentThreadId(), FaultAddress);
            fflush(stdout);

            return true;
        }

        if(AccessType == 0 && Instruction[0] == 0x8B && Instruction[1] == 0x87 &&
           e->ContextRecord->Edi + *(ULONG*)&Instruction[2] == FaultAddress)
        {
            e->ContextRecord->Eax = EmuReadMmio(FaultAddress, 4);
            e->ContextRecord->Eip += 6;

            printf("Emu (0x%lX): Emulated MMIO read 0x%.08lX.\n", GetCurrentThreadId(), FaultAddress);
            fflush(stdout);

            return true;
        }

        if(AccessType == 0 && Instruction[0] == 0xF7 && (Instruction[1] & 0x38) == 0)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Immediate = *(ULONG*)&Instruction[OperandLength];
                ULONG Value = EmuReadMmio(FaultAddress, 4);
                EmuSetTestFlags(e->ContextRecord, Value & Immediate, 0x80000000);
                e->ContextRecord->Eip += OperandLength + 4;

                if(EmuMmioTraceEnabled())
                {
                    printf("Emu (0x%lX): Emulated MMIO test 0x%.08lX & 0x%.08lX.\n",
                           GetCurrentThreadId(), FaultAddress, Immediate);
                    fflush(stdout);
                }

                return true;
            }
        }

        if(AccessType == 0 && Instruction[0] == 0xF6 && (Instruction[1] & 0x38) == 0)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Immediate = Instruction[OperandLength];
                ULONG Value = EmuReadMmio(FaultAddress, 1);
                EmuSetTestFlags(e->ContextRecord, (Value & Immediate) & 0xFF, 0x80);
                e->ContextRecord->Eip += OperandLength + 1;

                if(EmuMmioTraceEnabled())
                {
                    printf("Emu (0x%lX): Emulated MMIO byte test 0x%.08lX & 0x%.02lX.\n",
                           GetCurrentThreadId(), FaultAddress, Immediate);
                    fflush(stdout);
                }

                return true;
            }
        }

        if(AccessType == 0 && Instruction[0] == 0x85)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Left = EmuReadMmio(FaultAddress, 4);
                ULONG Right = EmuContextRegister(e->ContextRecord, (Instruction[1] >> 3) & 0x07);
                EmuSetTestFlags(e->ContextRecord, Left & Right, 0x80000000);
                e->ContextRecord->Eip += OperandLength;

                if(EmuMmioTraceEnabled())
                {
                    printf("Emu (0x%lX): Emulated MMIO test 0x%.08lX & 0x%.08lX.\n",
                           GetCurrentThreadId(), FaultAddress, Right);
                    fflush(stdout);
                }

                return true;
            }
        }

        if(AccessType == 0 && Instruction[0] == 0x39)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Left = EmuReadMmio(FaultAddress, 4);
                ULONG Right = EmuContextRegister(e->ContextRecord, (Instruction[1] >> 3) & 0x07);
                const ULONG CompareEip = e->ContextRecord->Eip;
                EmuSetSubtractFlags(e->ContextRecord, Left, Right, Left - Right, 0x80000000);
                e->ContextRecord->Eip += OperandLength;

                if(!cxbx::trace::CompactMmioCompare(CompareEip, FaultAddress, Left, Right))
                {
                    printf("Emu (0x%lX): Emulated MMIO compare 0x%.08lX with 0x%.08lX.\n",
                           GetCurrentThreadId(), FaultAddress, Right);
                    fflush(stdout);
                }

                return true;
            }
        }

        if(AccessType == 0 && Instruction[0] == 0x3B)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Left = EmuContextRegister(e->ContextRecord, (Instruction[1] >> 3) & 0x07);
                ULONG Right = EmuReadMmio(FaultAddress, 4);
                const ULONG CompareEip = (ULONG)e->ContextRecord->Eip;
                EmuSetSubtractFlags(e->ContextRecord, Left, Right, Left - Right, 0x80000000);
                e->ContextRecord->Eip += OperandLength;

                if(!cxbx::trace::CompactMmioCompare(CompareEip, FaultAddress, Left, Right))
                {
                    printf("Emu (0x%lX): Emulated MMIO compare 0x%.08lX with [0x%.08lX]=0x%.08lX (eip=0x%.08lX).\n",
                           GetCurrentThreadId(), Left, FaultAddress, Right, CompareEip);
                    fflush(stdout);
                }

                return true;
            }
        }

        if(AccessType == 0 && Instruction[0] == 0x83 && (Instruction[1] & 0x38) == 0x38)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Left = EmuReadMmio(FaultAddress, 4);
                ULONG Right = (ULONG)(LONG)(CHAR)Instruction[OperandLength];
                const ULONG CompareEip = e->ContextRecord->Eip;
                EmuSetSubtractFlags(e->ContextRecord, Left, Right, Left - Right, 0x80000000);
                e->ContextRecord->Eip += OperandLength + 1;

                if(!cxbx::trace::CompactMmioCompare(CompareEip, FaultAddress, Left, Right))
                {
                    printf("Emu (0x%lX): Emulated MMIO compare 0x%.08lX with 0x%.08lX.\n",
                           GetCurrentThreadId(), FaultAddress, Right);
                    fflush(stdout);
                }

                return true;
            }
        }

        if(AccessType == 1 && Instruction[0] == 0xA3 && *(ULONG*)&Instruction[1] == FaultAddress)
        {
            EmuWriteMmio(FaultAddress, 4, e->ContextRecord->Eax);
            e->ContextRecord->Eip += 5;

            if(EmuMmioTraceEnabled())
            {
                printf("Emu (0x%lX): Emulated MMIO write 0x%.08lX = 0x%.08lX.\n",
                       GetCurrentThreadId(), FaultAddress, e->ContextRecord->Eax);
                fflush(stdout);
            }

            return true;
        }

        // 0xA2 = mov moffs8, AL : 8-bit store to an absolute address (used by the
        // video-DAC / gamma-ramp writes, e.g. XVideoSetGammaRamp to PRMDIO).
        if(AccessType == 1 && Instruction[0] == 0xA2 && *(ULONG*)&Instruction[1] == FaultAddress)
        {
            EmuWriteMmio(FaultAddress, 1, e->ContextRecord->Eax & 0xFF);
            e->ContextRecord->Eip += 5;

            printf("Emu (0x%lX): Emulated MMIO byte write 0x%.08lX = 0x%.02lX.\n",
                   GetCurrentThreadId(), FaultAddress, e->ContextRecord->Eax & 0xFF);
            fflush(stdout);

            return true;
        }

        // 0x66 0xA3 = mov moffs16, AX : 16-bit store to an absolute address (what a
        // C `uint16_t` volatile store of a register value to a fixed MMIO address
        // compiles to; the write counterpart of the 0x66 0xA1 read above).
        if(AccessType == 1 && Instruction[0] == 0x66 && Instruction[1] == 0xA3 &&
           *(ULONG*)&Instruction[2] == FaultAddress)
        {
            ULONG Value = e->ContextRecord->Eax & 0xFFFF;
            EmuWriteMmio(FaultAddress, 2, Value);
            e->ContextRecord->Eip += 6;

            printf("Emu (0x%lX): Emulated MMIO word write 0x%.08lX = 0x%.04lX.\n",
                   GetCurrentThreadId(), FaultAddress, Value);
            fflush(stdout);

            return true;
        }

        if(AccessType == 1 && Instruction[0] == 0x89 && Instruction[1] == 0x01 &&
           e->ContextRecord->Ecx == FaultAddress)
        {
            EmuWriteMmio(FaultAddress, 4, e->ContextRecord->Eax);
            e->ContextRecord->Eip += 2;

            if(EmuMmioTraceEnabled())
            {
                printf("Emu (0x%lX): Emulated MMIO write 0x%.08lX = 0x%.08lX.\n",
                       GetCurrentThreadId(), FaultAddress, e->ContextRecord->Eax);
                fflush(stdout);
            }

            return true;
        }

        if(AccessType == 1 && Instruction[0] == 0xC7 && Instruction[1] == 0x01 &&
           e->ContextRecord->Ecx == FaultAddress)
        {
            ULONG Value = *(ULONG*)&Instruction[2];
            EmuWriteMmio(FaultAddress, 4, Value);
            e->ContextRecord->Eip += 6;

            if(EmuMmioTraceEnabled())
            {
                printf("Emu (0x%lX): Emulated MMIO write 0x%.08lX = 0x%.08lX.\n",
                       GetCurrentThreadId(), FaultAddress, Value);
                fflush(stdout);
            }

            return true;
        }

        if(AccessType == 1 && Instruction[0] == 0x89)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Value = EmuContextRegister(e->ContextRecord, (Instruction[1] >> 3) & 0x07);
                EmuWriteMmio(FaultAddress, 4, Value);
                e->ContextRecord->Eip += OperandLength;

                if(EmuMmioTraceEnabled())
                {
                    printf("Emu (0x%lX): Emulated MMIO write 0x%.08lX = 0x%.08lX.\n",
                           GetCurrentThreadId(), FaultAddress, Value);
                    fflush(stdout);
                }

                return true;
            }
        }

        if(AccessType == 1 && Instruction[0] == 0x66 && Instruction[1] == 0x89)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction + 1, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Value = EmuContextWordRegister(e->ContextRecord, (Instruction[2] >> 3) & 0x07);
                EmuWriteMmio(FaultAddress, 2, Value);
                e->ContextRecord->Eip += 1 + OperandLength;

                printf("Emu (0x%lX): Emulated MMIO word write 0x%.08lX = 0x%.04lX.\n",
                       GetCurrentThreadId(), FaultAddress, Value);
                fflush(stdout);

                return true;
            }
        }

        if(AccessType == 1 && Instruction[0] == 0x88)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Value = EmuContextByteRegister(e->ContextRecord, (Instruction[1] >> 3) & 0x07);
                EmuWriteMmio(FaultAddress, 1, Value);
                e->ContextRecord->Eip += OperandLength;

                if(EmuMmioTraceEnabled())
                {
                    printf("Emu (0x%lX): Emulated MMIO byte write 0x%.08lX = 0x%.02lX.\n",
                           GetCurrentThreadId(), FaultAddress, Value);
                    fflush(stdout);
                }

                return true;
            }
        }

        if(AccessType == 1 && Instruction[0] == 0x66 && Instruction[1] == 0xC7 &&
           (Instruction[2] & 0x38) == 0)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction + 1, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Value = *(WORD*)&Instruction[1 + OperandLength];
                EmuWriteMmio(FaultAddress, 2, Value);
                e->ContextRecord->Eip += 1 + OperandLength + 2;

                printf("Emu (0x%lX): Emulated MMIO word write 0x%.08lX = 0x%.04lX.\n",
                       GetCurrentThreadId(), FaultAddress, Value);
                fflush(stdout);

                return true;
            }
        }

        if(AccessType == 1 && Instruction[0] == 0xC7 &&
           (Instruction[1] & 0x38) == 0)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Value = *(ULONG*)&Instruction[OperandLength];
                EmuWriteMmio(FaultAddress, 4, Value);
                e->ContextRecord->Eip += OperandLength + 4;

                if(EmuMmioTraceEnabled())
                {
                    printf("Emu (0x%lX): Emulated MMIO write 0x%.08lX = 0x%.08lX.\n",
                           GetCurrentThreadId(), FaultAddress, Value);
                    fflush(stdout);
                }

                return true;
            }
        }

        // 0x81 /1 = or r/m32, imm32. Network initialization uses this form
        // for read-modify-write updates to fixed NVNET registers.
        if(AccessType == 1 && Instruction[0] == 0x81 &&
           (Instruction[1] & 0x38) == 0x08)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Immediate = *(ULONG*)&Instruction[OperandLength];
                ULONG Value = EmuReadMmio(FaultAddress, 4) | Immediate;
                EmuWriteMmio(FaultAddress, 4, Value);
                EmuSetTestFlags(e->ContextRecord, Value, 0x80000000);
                e->ContextRecord->Eip += OperandLength + 4;

                printf("Emu (0x%lX): Emulated MMIO or 0x%.08lX with 0x%.08lX.\n",
                       GetCurrentThreadId(), FaultAddress, Immediate);
                fflush(stdout);

                return true;
            }
        }

        // 0x83 /1 = or r/m32, sign-extended imm8.
        if(AccessType == 1 && Instruction[0] == 0x83 &&
           (Instruction[1] & 0x38) == 0x08)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Immediate = (ULONG)(LONG)(CHAR)Instruction[OperandLength];
                ULONG Value = EmuReadMmio(FaultAddress, 4) | Immediate;
                EmuWriteMmio(FaultAddress, 4, Value);
                EmuSetTestFlags(e->ContextRecord, Value, 0x80000000);
                e->ContextRecord->Eip += OperandLength + 1;

                printf("Emu (0x%lX): Emulated MMIO or 0x%.08lX with 0x%.08lX.\n",
                       GetCurrentThreadId(), FaultAddress, Immediate);
                fflush(stdout);

                return true;
            }
        }

        if(AccessType == 1 && Instruction[0] == 0xC6 &&
           (Instruction[1] & 0x38) == 0)
        {
            ULONG Address = 0;
            ULONG OperandLength = 0;

            if(EmuDecodeModRmAddress(e->ContextRecord, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Value = Instruction[OperandLength];
                EmuWriteMmio(FaultAddress, 1, Value);
                e->ContextRecord->Eip += OperandLength + 1;

                printf("Emu (0x%lX): Emulated MMIO byte write 0x%.08lX = 0x%.02lX.\n",
                       GetCurrentThreadId(), FaultAddress, Value);
                fflush(stdout);

                return true;
            }
        }

        if(AccessType == 1 && Instruction[0] == 0xC7 && Instruction[1] == 0x05 &&
           *(ULONG*)&Instruction[2] == FaultAddress)
        {
            ULONG Value = *(ULONG*)&Instruction[6];
            EmuWriteMmio(FaultAddress, 4, Value);
            e->ContextRecord->Eip += 10;

            printf("Emu (0x%lX): Emulated MMIO write 0x%.08lX = 0x%.08lX.\n",
                   GetCurrentThreadId(), FaultAddress, Value);
            fflush(stdout);

            return true;
        }

        if(AccessType == 1 && Instruction[0] == 0xC7 && Instruction[1] == 0x87 &&
           e->ContextRecord->Edi + *(ULONG*)&Instruction[2] == FaultAddress)
        {
            ULONG Value = *(ULONG*)&Instruction[6];
            EmuWriteMmio(FaultAddress, 4, Value);
            e->ContextRecord->Eip += 10;

            printf("Emu (0x%lX): Emulated MMIO write 0x%.08lX = 0x%.08lX.\n",
                   GetCurrentThreadId(), FaultAddress, Value);
            fflush(stdout);

            return true;
        }

        // Nothing above decoded this access. An unemulated MMIO instruction is
        // fatal -- the fault propagates and, with no guest handler, kills the
        // process -- so name it instead of leaving a bare 0xC0000005 to triage.
        // (EvolutionX died ~23 s in on exactly one such instruction.)
        {
            static volatile LONG UnhandledCount = 0;
            if(InterlockedIncrement(&UnhandledCount) <= 16)
            {
                printf("Emu (0x%lX): *UNEMULATED MMIO* eip=0x%.08lX addr=0x%.08lX %s "
                       "bytes=%.02X %.02X %.02X %.02X %.02X %.02X %.02X %.02X\n",
                       GetCurrentThreadId(), (ULONG)e->ContextRecord->Eip, FaultAddress,
                       AccessType == 1 ? "write" : "read",
                       Instruction[0], Instruction[1], Instruction[2], Instruction[3],
                       Instruction[4], Instruction[5], Instruction[6], Instruction[7]);
                fflush(stdout);
            }
        }
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
    }

    return false;
}

// Heuristic: does Address look like a real return address, i.e. is it preceded
// by a CALL instruction? Used to recover from calls/tail-jumps through NULL
// function pointers by finding where control should resume. Recognises call
// rel32 (E8) and the call r/m32 forms (FF /2), where the ModR/M reg field == 2.
static bool EmuLooksLikeReturnAddress(ULONG Address)
{
    // The longest recognized encoding reads six bytes before Address.
    if(Address < 0x00010006 || Address >= 0x10000000)
        return false;
    if(IsBadReadPtr((const void*)(Address - 6), 6))
        return false;

    __try
    {
        const BYTE* p = (const BYTE*)Address;
        if(p[-5] == 0xE8) return true;                           // call rel32
        if(p[-6] == 0xFF && (p[-5] & 0x38) == 0x10) return true; // call r/m32, disp32
        if(p[-3] == 0xFF && (p[-2] & 0x38) == 0x10) return true; // call r/m32, disp8
        if(p[-2] == 0xFF && (p[-1] & 0x38) == 0x10) return true; // call r/m32 / call reg
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
    }

    return false;
}

// The initial (main/render) thread; its unrecoverable faults stay fatal, but a
// worker thread's can be survived (CXBX_SURVIVE_THREAD_FAULT) so an unrelated
// subsystem crash -- e.g. a DSOUND mixing thread NULL-dereferencing an
// uninitialised voice array -- does not tear down a title that is otherwise
// reaching its render loop.
static DWORD g_EmuInitialThreadId = 0;

// CRC32 trace breakpoint state (Turok .tre VFS investigation). Armed only
// when CXBX_CRC_TRACE is set (its value is the guest VA in hex; anything
// unparsable selects the Turok default 0x000267B0). g_Crc32SingleStep is a
// counter, not a flag, so two threads mid-resume cannot strand one another's
// single-step exception on the fatal path.
static uint32_t g_Crc32BpAddr = 0;
static uint8_t g_Crc32OrigByte = 0;
static volatile LONG g_Crc32SingleStep = 0;

// Single-step trace mode (CXBX_SS_TRACE=<count>): each breakpoint hit arms a
// budget of <count> single-stepped instructions logged as "SS| eip esp" lines,
// turning the CRC hook into an instruction tracer. Instructions the fault
// handlers emulate (MMIO/physical accesses) are not logged but the trap flag
// survives them, so the trace continues on the other side.
static LONG g_SsTraceLimit = -1;
static volatile LONG g_SsTraceBudget = 0;

static LONG EmuSsTraceLimit()
{
    if(g_SsTraceLimit < 0)
    {
        const char* Value = getenv("CXBX_SS_TRACE");
        g_SsTraceLimit = Value != NULL ? (LONG)strtoul(Value, NULL, 10) : 0;
    }
    return g_SsTraceLimit;
}

// A single-step chain dies silently when the traced thread enters a blocking
// host syscall (the kernel transition clears TF), leaving the original byte
// in place and the breakpoint disarmed for the rest of the run. Called
// periodically from the timer-DPC thread: when the hook has been "mid-step"
// for a while, declare the chain dead and re-arm the int3 -- the blocked
// thread is already past the hook address, so rewriting it is safe.
static ULONGLONG g_Crc32ArmAtTick = 0; // deferred arming (CXBX_CRC_DELAY)

extern "C" void EmuCrc32TraceRearm()
{
    static ULONGLONG StuckSince = 0;

    if(g_Crc32BpAddr == 0)
        return;

    // Deferred first arming.
    if(g_Crc32ArmAtTick != 0)
    {
        if(GetTickCount64() < g_Crc32ArmAtTick)
            return;
        g_Crc32ArmAtTick = 0;
        *(uint8_t*)g_Crc32BpAddr = 0xCC;
        printf("Emu (0x%lX): CRC32 trace breakpoint now armed at 0x%.08lX.\n",
               GetCurrentThreadId(), (unsigned long)g_Crc32BpAddr);
        fflush(stdout);
        return;
    }

    if(*(volatile uint8_t*)g_Crc32BpAddr == 0xCC || g_Crc32SingleStep <= 0)
    {
        StuckSince = 0;
        return;
    }

    ULONGLONG Now = GetTickCount64();
    if(StuckSince == 0)
    {
        StuckSince = Now;
        return;
    }
    if(Now - StuckSince < 300)
        return;

    InterlockedExchange(&g_Crc32SingleStep, 0);
    g_SsTraceBudget = 0;
    *(uint8_t*)g_Crc32BpAddr = 0xCC;
    StuckSince = 0;
    printf("Emu (0x%lX): CRC trace breakpoint re-armed after a stalled single-step chain.\n",
           GetCurrentThreadId());
    fflush(stdout);
}

// --------------------------------------------------------------------------
// Guest-RAM watchpoints (CXBX_WATCH_ADDR=ADDR[,ADDR...], hex, up to 8 words):
// page-protect each watched dword's page and log every writer as
//   WATCH| write eip=... tid=... addr=... old=... new=...
// via AV -> restore protection -> trap-flag single step -> re-protect (the
// CRC32 hook's re-arm pattern, applied to a page instead of an int3). This
// answers "who should write this guest word" for plain-RAM state nothing
// traps -- GPU-idle poll words, singleton flags -- where MMIO emulation and
// HLE tracing both see nothing. CXBX_WATCH_READS=1 upgrades the pages to
// PAGE_NOACCESS so readers of the watched words are logged too (heavy: a
// polling loop faults per iteration; per-(eip,addr) hits are deduped after
// the first few). A page not yet committed when the emulator boots is
// re-tried from the fault path every 500 ms until it arms.
// Known limits: a second thread's write while a first thread's step holds
// the page open is not logged, and a guest VirtualProtect over a watched
// page disarms it silently.

#define EMU_WATCH_MAX 8

struct EmuWatchWordDef
{
    ULONG Addr; // 4-byte aligned guest VA
    ULONG PageIdx;
};

struct EmuWatchPageDef
{
    ULONG Base;
    DWORD GuardProtect; // protection while armed
    DWORD OpenProtect;  // original protection, restored for the step
    volatile LONG Armed;
};

static EmuWatchWordDef g_WatchWords[EMU_WATCH_MAX];
static ULONG g_WatchWordCount = 0;
static EmuWatchPageDef g_WatchPages[EMU_WATCH_MAX];
static ULONG g_WatchPageCount = 0;
static int g_WatchReads = 0;
static volatile LONG g_WatchPendingPages = 0;

struct EmuWatchStepState
{
    volatile LONG Tid; // 0 = free slot
    ULONG PageIdx;
    ULONG Eip;
    ULONG FaultAddr;
    ULONG AccessType;
    ULONG PrevVals[EMU_WATCH_MAX];
};
static EmuWatchStepState g_WatchSteps[16];

static void EmuWatchLogHit(const char* Kind, ULONG Eip, ULONG Addr,
                           ULONG OldVal, ULONG NewVal, bool ShowNew)
{
    // Dedup per (eip, addr): full lines for the first 8 hits, then every
    // 4096th with the running count -- a poll loop under CXBX_WATCH_READS
    // otherwise floods the log at MHz rates.
    struct Stat
    {
        ULONG Eip;
        ULONG Addr;
        ULONG Count;
    };
    static Stat Stats[64];
    ULONG Count = 1;

    for(ULONG i = 0; i < 64; i++)
    {
        if(Stats[i].Eip == Eip && Stats[i].Addr == Addr)
        {
            Count = ++Stats[i].Count;
            break;
        }
        if(Stats[i].Eip == 0 && Stats[i].Addr == 0)
        {
            Stats[i].Eip = Eip;
            Stats[i].Addr = Addr;
            Stats[i].Count = 1;
            break;
        }
    }
    if(Count > 8 && (Count & 0xFFF) != 0)
    {
        return;
    }

    if(ShowNew)
    {
        printf("WATCH| %s eip=0x%08lX tid=0x%lX addr=0x%08lX old=0x%08lX new=0x%08lX hits=%lu\n",
               Kind, Eip, GetCurrentThreadId(), Addr, OldVal, NewVal, Count);
    }
    else
    {
        printf("WATCH| %s eip=0x%08lX tid=0x%lX addr=0x%08lX val=0x%08lX hits=%lu\n",
               Kind, Eip, GetCurrentThreadId(), Addr, OldVal, Count);
    }
    fflush(stdout);
}

static BOOL EmuWatchArmPage(EmuWatchPageDef* Page)
{
    MEMORY_BASIC_INFORMATION mbi;
    if(VirtualQuery((LPCVOID)Page->Base, &mbi, sizeof(mbi)) != sizeof(mbi) ||
       mbi.State != MEM_COMMIT)
    {
        return FALSE;
    }

    DWORD Cur = mbi.Protect & 0xFF;
    DWORD Guard;
    if(g_WatchReads)
    {
        Guard = PAGE_NOACCESS;
    }
    else if(Cur == PAGE_EXECUTE_READWRITE || Cur == PAGE_EXECUTE_WRITECOPY)
    {
        Guard = PAGE_EXECUTE_READ;
    }
    else
    {
        Guard = PAGE_READONLY;
    }

    DWORD Old = 0;
    if(!VirtualProtect((LPVOID)Page->Base, 0x1000, Guard, &Old))
    {
        return FALSE;
    }
    Page->OpenProtect = Old;
    Page->GuardProtect = Guard;
    InterlockedExchange(&Page->Armed, 1);
    printf("Emu (0x%lX): WATCH page 0x%08lX armed (protect 0x%lX -> 0x%lX).\n",
           GetCurrentThreadId(), Page->Base, Old, Guard);
    fflush(stdout);
    return TRUE;
}

static void EmuWatchRetryArm(void)
{
    static volatile ULONGLONG NextTick = 0;

    if(g_WatchPendingPages <= 0)
    {
        return;
    }
    ULONGLONG Now = GetTickCount64();
    if(Now < NextTick)
    {
        return;
    }
    NextTick = Now + 500;

    for(ULONG i = 0; i < g_WatchPageCount; i++)
    {
        if(g_WatchPages[i].Armed == 0 && EmuWatchArmPage(&g_WatchPages[i]))
        {
            InterlockedDecrement(&g_WatchPendingPages);
        }
    }
}

// ******************************************************************
// * Flash/BIOS aperture.
// *
// * The Xbox maps its flash ROM (256 KiB on retail) at the top of the address
// * space, mirrored so every 256 KiB window through 0xFF000000-0xFFFFFFFF
// * reads the same image. Dashboards and homebrew read it directly rather
// * than through any kernel export -- EvolutionX SHA-1s it to identify and
// * display the running BIOS -- so an unbacked aperture faults the host from
// * a plain `rep movsd` with no kernel call to intercept.
// *
// * Back it with real committed pages. The contents are zero by default,
// * which is honest (no BIOS is bundled or required): a title that hashes it
// * simply finds no known BIOS and reports it as unknown, instead of the
// * emulator dying. CXBX_FLASH_IMAGE=<path> loads a real dump for users who
// * have one; the image is tiled across the aperture to model the mirroring.
// *
// * Only the low 15 MiB of the aperture is committed: the last 64 KiB of the
// * address space cannot be allocated, and no title reads the final mirror.
// ******************************************************************
static const ULONG EmuFlashBase = 0xFF000000;
static const ULONG EmuFlashSize = 0x00F00000;

static void EmuFlashInit(void)
{
    // The launcher fenced this range with a PAGE_NOACCESS reservation; release
    // it so the aperture can be committed as real memory.
    VirtualFree((PVOID)EmuFlashBase, 0, MEM_RELEASE);

    void* Flash = VirtualAlloc((PVOID)EmuFlashBase, EmuFlashSize,
                               MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if(Flash == NULL)
    {
        printf("Emu (0x%lX): flash aperture 0x%.08lX+0x%lX could not be backed "
               "(0x%lX); BIOS reads will still fault.\n",
               GetCurrentThreadId(), EmuFlashBase, EmuFlashSize, GetLastError());
        fflush(stdout);
        return;
    }

    ZeroMemory(Flash, EmuFlashSize);

    ULONG ImageSize = 0;
    char Path[MAX_PATH] = { 0 };
    if(GetEnvironmentVariableA("CXBX_FLASH_IMAGE", Path, sizeof(Path)) != 0)
    {
        FILE* File = fopen(Path, "rb");
        if(File == NULL)
        {
            printf("Emu (0x%lX): flash image \"%s\" could not be opened; "
                   "aperture left zero-filled.\n",
                   GetCurrentThreadId(), Path);
        }
        else
        {
            static BYTE Image[0x100000]; // flash is at most 1 MiB
            ImageSize = (ULONG)fread(Image, 1, sizeof(Image), File);
            fclose(File);

            // Mirror the image across the aperture, exactly as the hardware
            // decode does (the flash chip ignores the high address bits).
            for(ULONG Offset = 0; ImageSize != 0 && Offset < EmuFlashSize; Offset += ImageSize)
            {
                ULONG Chunk = EmuFlashSize - Offset;
                if(Chunk > ImageSize)
                    Chunk = ImageSize;
                memcpy((BYTE*)Flash + Offset, Image, Chunk);
            }
        }
    }

    // Flash is read-only to the guest: a stray write must not silently corrupt
    // the image other code may hash later.
    DWORD OldProtect;
    VirtualProtect(Flash, EmuFlashSize, PAGE_READONLY, &OldProtect);

    printf("Emu (0x%lX): flash aperture backed at 0x%.08lX+0x%lX (%s).\n",
           GetCurrentThreadId(), EmuFlashBase, EmuFlashSize,
           ImageSize != 0 ? "image loaded, mirrored" : "zero-filled");
    fflush(stdout);
}

static void EmuWatchInit(void)
{
    char Value[256];
    if(GetEnvironmentVariableA("CXBX_WATCH_ADDR", Value, sizeof(Value)) == 0)
    {
        return;
    }
    char Reads[8];
    g_WatchReads = GetEnvironmentVariableA("CXBX_WATCH_READS", Reads, sizeof(Reads)) != 0 &&
                           Reads[0] != '0'
                       ? 1
                       : 0;

    char* Cursor = Value;
    while(*Cursor != '\0' && g_WatchWordCount < EMU_WATCH_MAX)
    {
        while(*Cursor == ',' || *Cursor == ';' || *Cursor == ' ')
        {
            Cursor++;
        }
        if(*Cursor == '\0')
        {
            break;
        }
        char* End = Cursor;
        ULONG Addr = (ULONG)strtoul(Cursor, &End, 16) & ~3UL;
        if(End == Cursor || Addr == 0)
        {
            break;
        }
        Cursor = End;

        ULONG PageBase = Addr & ~0xFFFUL;
        ULONG PageIdx = g_WatchPageCount;
        for(ULONG i = 0; i < g_WatchPageCount; i++)
        {
            if(g_WatchPages[i].Base == PageBase)
            {
                PageIdx = i;
                break;
            }
        }
        if(PageIdx == g_WatchPageCount)
        {
            g_WatchPages[g_WatchPageCount].Base = PageBase;
            g_WatchPages[g_WatchPageCount].Armed = 0;
            g_WatchPageCount++;
        }
        g_WatchWords[g_WatchWordCount].Addr = Addr;
        g_WatchWords[g_WatchWordCount].PageIdx = PageIdx;
        g_WatchWordCount++;
    }

    for(ULONG i = 0; i < g_WatchPageCount; i++)
    {
        if(!EmuWatchArmPage(&g_WatchPages[i]))
        {
            InterlockedIncrement(&g_WatchPendingPages);
            printf("Emu (0x%lX): WATCH page 0x%08lX not committed yet -- arming deferred.\n",
                   GetCurrentThreadId(), g_WatchPages[i].Base);
        }
    }
    printf("Emu (0x%lX): WATCH %lu word(s) on %lu page(s), mode=%s.\n",
           GetCurrentThreadId(), g_WatchWordCount, g_WatchPageCount,
           g_WatchReads ? "read+write" : "write");
    fflush(stdout);
}

static bool EmuWatchTryHandleAccessViolation(LPEXCEPTION_POINTERS e)
{
    if(g_WatchWordCount == 0)
    {
        return false;
    }
    EmuWatchRetryArm();
    if(e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION ||
       e->ExceptionRecord->NumberParameters < 2)
    {
        return false;
    }
    const ULONG AccessType = (ULONG)e->ExceptionRecord->ExceptionInformation[0];
    const ULONG FaultAddress = (ULONG)e->ExceptionRecord->ExceptionInformation[1];
    if(AccessType > 1)
    {
        return false; // DEP fault, not a protection trap of ours
    }

    const ULONG PageBase = FaultAddress & ~0xFFFUL;
    EmuWatchPageDef* Page = NULL;
    ULONG PageIdx = 0;
    for(ULONG i = 0; i < g_WatchPageCount; i++)
    {
        if(g_WatchPages[i].Base == PageBase && g_WatchPages[i].Armed != 0)
        {
            Page = &g_WatchPages[i];
            PageIdx = i;
            break;
        }
    }
    if(Page == NULL)
    {
        return false;
    }
    if(!g_WatchReads && AccessType != 1)
    {
        return false; // read fault can't come from a write-only guard
    }
    if(!g_WatchReads && Page->GuardProtect == Page->OpenProtect)
    {
        return false; // page was never writable: a genuine fault, not ours
    }

    LONG Tid = (LONG)GetCurrentThreadId();
    EmuWatchStepState* Slot = NULL;
    for(int i = 0; i < 16; i++)
    {
        if(InterlockedCompareExchange(&g_WatchSteps[i].Tid, Tid, 0) == 0)
        {
            Slot = &g_WatchSteps[i];
            break;
        }
    }
    if(Slot == NULL)
    {
        return false; // table full; fall through to normal fault reporting
    }

    DWORD Old = 0;
    if(!VirtualProtect((LPVOID)Page->Base, 0x1000, Page->OpenProtect, &Old))
    {
        InterlockedExchange(&Slot->Tid, 0);
        return false;
    }
    Slot->PageIdx = PageIdx;
    Slot->Eip = (ULONG)e->ContextRecord->Eip;
    Slot->FaultAddr = FaultAddress;
    Slot->AccessType = AccessType;
    for(ULONG w = 0; w < g_WatchWordCount; w++)
    {
        Slot->PrevVals[w] = g_WatchWords[w].PageIdx == PageIdx ? *(volatile ULONG*)(uintptr_t)g_WatchWords[w].Addr : 0;
    }
    e->ContextRecord->EFlags |= 0x100; // step the access, then re-protect
    return true;
}

static bool EmuWatchTryHandleSingleStep(LPEXCEPTION_POINTERS e)
{
    if(g_WatchWordCount == 0 ||
       e->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP)
    {
        return false;
    }
    LONG Tid = (LONG)GetCurrentThreadId();
    EmuWatchStepState* Slot = NULL;
    for(int i = 0; i < 16; i++)
    {
        if(g_WatchSteps[i].Tid == Tid)
        {
            Slot = &g_WatchSteps[i];
            break;
        }
    }
    if(Slot == NULL)
    {
        return false;
    }

    EmuWatchPageDef* Page = &g_WatchPages[Slot->PageIdx];
    for(ULONG w = 0; w < g_WatchWordCount; w++)
    {
        if(g_WatchWords[w].PageIdx != Slot->PageIdx)
        {
            continue;
        }
        ULONG Addr = g_WatchWords[w].Addr;
        ULONG Cur = *(volatile ULONG*)(uintptr_t)Addr;
        bool InWord = Slot->FaultAddr >= Addr && Slot->FaultAddr < Addr + 4;
        if(Cur != Slot->PrevVals[w])
        {
            EmuWatchLogHit("write", Slot->Eip, Addr, Slot->PrevVals[w], Cur, true);
        }
        else if(InWord && Slot->AccessType == 1)
        {
            EmuWatchLogHit("touch", Slot->Eip, Addr, Cur, Cur, false);
        }
        else if(InWord && Slot->AccessType == 0)
        {
            EmuWatchLogHit("read", Slot->Eip, Addr, Cur, Cur, false);
        }
    }

    DWORD Old = 0;
    VirtualProtect((LPVOID)Page->Base, 0x1000, Page->GuardProtect, &Old);
    InterlockedExchange(&Slot->Tid, 0);
    return true;
}
static const uint32_t crc32_table[256] = {
    0x00000000,
    0x77073096,
    0xEE0E612C,
    0x990951BA,
    0x076DC419,
    0x706AF48F,
    0xE963A535,
    0x9E6495A3,
    0x0EDB8832,
    0x79DCB8A4,
    0xE0D5E91E,
    0x97D2D988,
    0x09B64C2B,
    0x7EB17CBD,
    0xE7B82D07,
    0x90BF1D91,
    0x1DB71064,
    0x6AB020F2,
    0xF3B97148,
    0x84BE41DE,
    0x1ADAD47D,
    0x6DDDE4EB,
    0xF4D4B551,
    0x83D385C7,
    0x136C9856,
    0x646BA8C0,
    0xFD62F97A,
    0x8A65C9EC,
    0x14015C4F,
    0x63066CD9,
    0xFA0F3D63,
    0x8D080DF5,
    0x3B6E20C8,
    0x4C69105E,
    0xD56041E4,
    0xA2677172,
    0x3C03E4D1,
    0x4B04D447,
    0xD20D85FD,
    0xA50AB56B,
    0x35B5A8FA,
    0x42B2986C,
    0xDBBBC9D6,
    0xACBCF940,
    0x32D86CE3,
    0x45DF5C75,
    0xDCD60DCF,
    0xABD13D59,
    0x26D930AC,
    0x51DE003A,
    0xC8D75180,
    0xBFD06116,
    0x21B4F4B5,
    0x56B3C423,
    0xCFBA9599,
    0xB8BDA50F,
    0x2802B89E,
    0x5F058808,
    0xC60CD9B2,
    0xB10BE924,
    0x2F6F7C87,
    0x58684C11,
    0xC1611DAB,
    0xB6662D3D,
    0x76DC4190,
    0x01DB7106,
    0x98D220BC,
    0xEFD5102A,
    0x71B18589,
    0x06B6B51F,
    0x9FBFE4A5,
    0xE8B8D433,
    0x7807C9A2,
    0x0F00F934,
    0x9609A88E,
    0xE10E9818,
    0x7F6A0DBB,
    0x086D3D2D,
    0x91646C97,
    0xE6635C01,
    0x6B6B51F4,
    0x1C6C6162,
    0x856530D8,
    0xF262004E,
    0x6C0695ED,
    0x1B01A57B,
    0x8208F4C1,
    0xF50FC457,
    0x65B0D9C6,
    0x12B7E950,
    0x8BBEB8EA,
    0xFCB9887C,
    0x62DD1DDF,
    0x15DA2D49,
    0x8CD37CF3,
    0xFBD44C65,
    0x4DB26158,
    0x3AB551CE,
    0xA3BC0074,
    0xD4BB30E2,
    0x4ADFA541,
    0x3DD895D7,
    0xA4D1C46D,
    0xD3D6F4FB,
    0x4369E96A,
    0x346ED9FC,
    0xAD678846,
    0xDA60B8D0,
    0x44042D73,
    0x33031DE5,
    0xAA0A4C5F,
    0xDD0D7CC9,
    0x5005713C,
    0x270241AA,
    0xBE0B1010,
    0xC90C2086,
    0x5768B525,
    0x206F85B3,
    0xB966D409,
    0xCE61E49F,
    0x5EDEF90E,
    0x29D9C998,
    0xB0D09822,
    0xC7D7A8B4,
    0x59B33D17,
    0x2EB40D81,
    0xB7BD5C3B,
    0xC0BA6CAD,
    0xEDB88320,
    0x9ABFB3B6,
    0x03B6E20C,
    0x74B1D29A,
    0xEAD54739,
    0x9DD277AF,
    0x04DB2615,
    0x73DC1683,
    0xE3630B12,
    0x94643B84,
    0x0D6D6A3E,
    0x7A6A5AA8,
    0xE40ECF0B,
    0x9309FF9D,
    0x0A00AE27,
    0x7D079EB1,
    0xF00F9344,
    0x8708A3D2,
    0x1E01F268,
    0x6906C2FE,
    0xF762575D,
    0x806567CB,
    0x196C3671,
    0x6E6B06E7,
    0xFED41B76,
    0x89D32BE0,
    0x10DA7A5A,
    0x67DD4ACC,
    0xF9B9DF6F,
    0x8EBEEFF9,
    0x17B7BE43,
    0x60B08ED5,
    0xD6D6A3E8,
    0xA1D1937E,
    0x38D8C2C4,
    0x4FDFF252,
    0xD1BB67F1,
    0xA6BC5767,
    0x3FB506DD,
    0x48B2364B,
    0xD80D2BDA,
    0xAF0A1B4C,
    0x36034AF6,
    0x41047A60,
    0xDF60EFC3,
    0xA867DF55,
    0x316E8EEF,
    0x4669BE79,
    0xCB61B38C,
    0xBC66831A,
    0x256FD2A0,
    0x5268E236,
    0xCC0C7795,
    0xBB0B4703,
    0x220216B9,
    0x5505262F,
    0xC5BA3BBE,
    0xB2BD0B28,
    0x2BB45A92,
    0x5CB36A04,
    0xC2D7FFA7,
    0xB5D0CF31,
    0x2CD99E8B,
    0x5BDEAE1D,
    0x9B64C2B0,
    0xEC63F226,
    0x756AA39C,
    0x026D930A,
    0x9C0906A9,
    0xEB0E363F,
    0x72076785,
    0x05005713,
    0x95BF4A82,
    0xE2B87A14,
    0x7BB12BAE,
    0x0CB61B38,
    0x92D28E9B,
    0xE5D5BE0D,
    0x7CDCEFB7,
    0x0BDBDF21,
    0x86D3D2D4,
    0xF1D4E242,
    0x68DDB3F8,
    0x1FDA836E,
    0x81BE16CD,
    0xF6B9265B,
    0x6FB077E1,
    0x18B74777,
    0x88085AE6,
    0xFF0F6A70,
    0x66063BCA,
    0x11010B5C,
    0x8F659EFF,
    0xF862AE69,
    0x616BFFD3,
    0x166CCF45,
    0xA00AE278,
    0xD70DD2EE,
    0x4E048354,
    0x3903B3C2,
    0xA7672661,
    0xD06016F7,
    0x4969474D,
    0x3E6E77DB,
    0xAED16A4A,
    0xD9D65ADC,
    0x40DF0B66,
    0x37D83BF0,
    0xA9BCAE53,
    0xDEBB9EC5,
    0x47B2CF7F,
    0x30B5FFE9,
    0xBDBDF21C,
    0xCABAC28A,
    0x53B39330,
    0x24B4A3A6,
    0xBAD03605,
    0xCDD70693,
    0x54DE5729,
    0x23D967BF,
    0xB3667A2E,
    0xC4614AB8,
    0x5D681B02,
    0x2A6F2B94,
    0xB40BBE37,
    0xC30C8EA1,
    0x5A05DF1B,
    0x2D02EF8D,
};

// Log the hash function's arguments on a CRC32 trace-breakpoint hit. ESP is
// the guest stack at function entry: [esp+4] is the string pointer and
// [esp+8] is believed to be the length -- when it does not look like one,
// fall back to the NUL terminator. Guarded because the string can cross into
// an unmapped page even when the pointer itself passes the range check.
static void EmuCrc32TraceLog(ULONG Esp, const CONTEXT* Ctx)
{
    __try
    {
        if(Ctx != NULL)
        {
            printf("CRC32| regs eax=0x%08lX ecx=0x%08lX edx=0x%08lX ebx=0x%08lX esp=0x%08lX\n",
                   Ctx->Eax, Ctx->Ecx, Ctx->Edx, Ctx->Ebx, Esp);
            fflush(stdout);
        }

        uint32_t str_ptr = *(uint32_t*)(Esp + 4);
        uint32_t str_len = *(uint32_t*)(Esp + 8);

        if(str_ptr < 0x00010000 || str_ptr >= 0x10000000)
        {
            // Not the CRC-string shape: dump the first six stack args raw so
            // the hook doubles as a generic argument probe for cdecl/stdcall
            // guest functions.
            printf("CRC32| hit at 0x%.08lX args=[0x%08X 0x%08X 0x%08X 0x%08X 0x%08X 0x%08X]\n",
                   (ULONG)g_Crc32BpAddr, str_ptr, str_len,
                   *(uint32_t*)(Esp + 12), *(uint32_t*)(Esp + 16),
                   *(uint32_t*)(Esp + 20), *(uint32_t*)(Esp + 24));
            fflush(stdout);
            return;
        }

        const char* s = (const char*)(uintptr_t)str_ptr;
        char buf[512];
        uint32_t limit = (str_len > 0 && str_len < sizeof(buf)) ? str_len : sizeof(buf) - 1;
        uint32_t n;
        for(n = 0; n < limit && s[n] != '\0'; n++)
            buf[n] = s[n];
        buf[n] = '\0';

        // Hash exactly the bytes printed, so the logged pair is self-consistent.
        uint32_t crc = 0xFFFFFFFF;
        for(uint32_t i = 0; i < n; i++)
            crc = (crc >> 8) ^ crc32_table[(crc ^ (uint8_t)buf[i]) & 0xFF];
        crc ^= 0xFFFFFFFF;

        printf("CRC32| input=\"%s\" len_arg=%u used=%u hash=0x%08X\n", buf, str_len, n, crc);
        fflush(stdout);
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        printf("CRC32| hit at 0x%.08lX but the arguments were unreadable.\n",
               (ULONG)g_Crc32BpAddr);
        fflush(stdout);
    }
}

// Resolve a host-side address to "module.dll+0xOFFSET" for the vectored dump.
// Guest addresses (below Cxbx.dll's 0x10000000 base) and values that are not
// inside a mapped PE image resolve to NULL so callers can skip them.
// VirtualQuery's AllocationBase doubles as the module handle for any address
// inside a loaded image.
static const char* EmuHostAddressToModuleOffset(ULONG Address, char* Buffer, size_t BufferSize)
{
    MEMORY_BASIC_INFORMATION mbi;

    if(Address < 0x10000000)
        return NULL;
    if(VirtualQuery((LPCVOID)Address, &mbi, sizeof(mbi)) != sizeof(mbi))
        return NULL;
    if(mbi.State != MEM_COMMIT || mbi.AllocationBase == NULL)
        return NULL;

    char Path[MAX_PATH];
    if(GetModuleFileNameA((HMODULE)mbi.AllocationBase, Path, sizeof(Path)) == 0)
        return NULL; // committed but not a PE image (heap, stack, file mapping)

    const char* Name = strrchr(Path, '\\');
    Name = (Name != NULL) ? Name + 1 : Path;
    _snprintf(Buffer, BufferSize - 1, "%s+0x%X", Name, Address - (ULONG)mbi.AllocationBase);
    Buffer[BufferSize - 1] = '\0';
    return Buffer;
}

// Fault-free readability probe for the vectored dump: dereferencing a bad
// pointer inside the handler re-enters it, so pointer chains harvested from a
// crashed context must be validated with VirtualQuery instead of __try.
static bool EmuIsReadableRange(ULONG Address, ULONG Bytes)
{
    MEMORY_BASIC_INFORMATION mbi;

    if(Address == 0)
        return false;
    if(VirtualQuery((LPCVOID)Address, &mbi, sizeof(mbi)) != sizeof(mbi))
        return false;
    if(mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0)
        return false;
    return (ULONG)mbi.BaseAddress + mbi.RegionSize >= Address + Bytes;
}

// seh_chain_policy.h's link reader for the handler's chain repair: a record
// counts as readable only when its link is, so the walk never faults on a
// crashed context's chain.
static bool EmuSehReadNextLink(void* /*Context*/, std::uint32_t Record,
                               std::uint32_t* Next)
{
    if(!EmuIsReadableRange((ULONG)Record, sizeof(std::uint32_t)))
        return false;
    *Next = *(const std::uint32_t*)Record;
    return true;
}

// Nested-fault guard for the vectored dump: a fault while dumping (bad
// pointer chain, unreadable stack) must not cascade into a second full dump
// and take down the process before the original dump finishes.
static volatile LONG g_VectoredDumpDepth = 0;

// Repeat collapser: once a title reaches its render loop, a recoverable
// exception at one site (e.g. d3d8's internal per-frame D3DERR throw) fires
// thousands of times; after a few full dumps of the same (code, EIP) pair,
// collapse further repeats to one line each.
static ULONG g_VectoredLastCode = 0;
static ULONG g_VectoredLastEip = 0;
static volatile LONG g_VectoredRepeatCount = 0;

// A stack probe reaches the guard page immediately below StackLimit before
// Windows updates the TIB. Our first-chance handler must resume that access
// without entering the general guest-fault path: logging and FS-role swaps use
// enough stack to turn ordinary growth into a fatal nested exception.
static bool EmuTryContinueStackGuard(LPEXCEPTION_POINTERS e)
{
    static const DWORD StackGuardViolation = 0x80000001UL;

    if(e == NULL || e->ExceptionRecord == NULL || e->ContextRecord == NULL ||
       e->ExceptionRecord->ExceptionCode != StackGuardViolation ||
       e->ExceptionRecord->NumberParameters < 2)
    {
        return false;
    }

    NT_TIB* Tib = (NT_TIB*)NtCurrentTeb();
    const ULONG OldLimit = (ULONG)Tib->StackLimit;
    const ULONG FaultAddress =
        (ULONG)e->ExceptionRecord->ExceptionInformation[1];
    const ULONG Esp = (ULONG)e->ContextRecord->Esp;
    SYSTEM_INFO SystemInfo;
    GetSystemInfo(&SystemInfo);
    const ULONG PageSize = SystemInfo.dwPageSize;

    if(PageSize == 0 || OldLimit < PageSize || Esp < OldLimit ||
       FaultAddress < OldLimit - PageSize || FaultAddress >= OldLimit)
    {
        return false;
    }

    MEMORY_BASIC_INFORMATION mbi;
    if(VirtualQuery((LPCVOID)FaultAddress, &mbi, sizeof(mbi)) != sizeof(mbi) ||
       mbi.State != MEM_COMMIT || (ULONG)mbi.BaseAddress != OldLimit - PageSize)
    {
        return false;
    }

    Tib->StackLimit = mbi.BaseAddress;
    return true;
}

static LONG WINAPI EmuVectoredExceptionHandler(LPEXCEPTION_POINTERS e)
{
    if(EmuTryContinueStackGuard(e))
    {
        return EXCEPTION_CONTINUE_EXECUTION;
    }

    // The fence-dump watchdog probes arbitrary suspended-thread stack words with
    // SEH-guarded reads (EmuLooksLikeReturnAddress) that may land on unmapped or
    // guest-physical-range addresses. Those faults are expected and handled by
    // the probe's own __except; routing them through the physical/MMIO emulator
    // or the dump path below defeats that guard and produces an endless fault
    // storm that burns a core and masquerades as a title hang. Defer any fault
    // on the watchdog thread to frame SEH.
    if(g_EmuWatchdogThreadId != 0 &&
       (LONG)GetCurrentThreadId() == g_EmuWatchdogThreadId)
    {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    // Opt-in pre-dispatch trace. The normal mode omits expected aperture and
    // port-I/O traps so diagnostics do not materially change title timing;
    // CXBX_EXC_TRACE_ALL retains the original one-line-per-exception firehose.
    {
        static int s_ExcTrace = -1;
        static int s_ExcTraceAll = -1;
        if(s_ExcTrace < 0)
            s_ExcTrace = getenv("CXBX_EXC_TRACE") != NULL ? 1 : 0;
        if(s_ExcTraceAll < 0)
            s_ExcTraceAll = getenv("CXBX_EXC_TRACE_ALL") != NULL ? 1 : 0;

        bool ExpectedTrap = e->ExceptionRecord->ExceptionCode == EXCEPTION_PRIV_INSTRUCTION;
        if(e->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION &&
           e->ExceptionRecord->NumberParameters >= 2)
        {
            const ULONG FaultAddress = (ULONG)e->ExceptionRecord->ExceptionInformation[1];
            ExpectedTrap = EmuIsMmioAddress(FaultAddress) ||
                           EmuIsStubMmioAddress(FaultAddress) ||
                           EmuIsPhysicalMapAddress(FaultAddress);
        }

        if(s_ExcTrace &&
           (s_ExcTraceAll || !ExpectedTrap) &&
           e->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP &&
           e->ExceptionRecord->ExceptionCode != EXCEPTION_BREAKPOINT)
        {
            printf("EXC| code=0x%08lX eip=0x%08lX addr=0x%08lX esp=0x%08lX\n",
                   e->ExceptionRecord->ExceptionCode, (ULONG)e->ContextRecord->Eip,
                   e->ExceptionRecord->NumberParameters >= 2 ? (ULONG)e->ExceptionRecord->ExceptionInformation[1] : 0,
                   (ULONG)e->ContextRecord->Esp);
            fflush(stdout);
        }
    }

    // Under the LDT-less content-swap an SEH unwind (e.g. a guest __except
    // catching a fault raised inside a host-side HLE call) skips the balancing
    // EmuSwapFS calls, leaving the shared FS slots in the wrong role for the
    // code that then runs. The faulting EIP says definitively which side was
    // executing (guest image below Cxbx.dll's 0x10000000 base, host above), so
    // re-anchor the role to it: the handler's own swaps below then start from
    // truth, and the eventual resume returns the interrupted side its values.
    EmuFsSwapEnsureRole((ULONG)e->ContextRecord->Eip < 0x10000000);

    // SEH self-heal (host-side exceptions, content-swap mode only):
    // RtlDispatchException walks the FS:[0] chain AFTER this handler returns
    // and rejects it wholesale if a registration record lies outside the
    // TIB's [StackLimit, StackBase], turning any recoverable host C++ throw
    // -- e.g. d3d8's internal D3DERR_INVALIDCALL -- into process death. The
    // chain itself is intact, so recompute the real stack extent from ESP and
    // repair the bounds before dispatch continues.
    //
    // MUST stay gated on the content-swap: in legacy (non-swap) mode
    // NtTib.StackBase permanently holds the guest TLS pointer (fs:[0x04], see
    // EmuGenerateFS), and overwriting it here destroys the thread's XAPI TLS
    // -- the guest's SetLastError then dereferences stack garbage and dies
    // (seen on Turok Evolution and NestopiaX 1.3). Under the swap the slots
    // are re-applied from per-role storage at every boundary, so a backstop
    // repair of the live TIB is safe.
    if(g_bEmuFSContentSwap && (ULONG)e->ContextRecord->Eip >= 0x10000000)
    {
        NT_TIB* Tib = (NT_TIB*)NtCurrentTeb();
        ULONG Esp = e->ContextRecord->Esp;

        if(Esp < (ULONG)Tib->StackLimit || Esp >= (ULONG)Tib->StackBase)
        {
            MEMORY_BASIC_INFORMATION mbi;
            if(VirtualQuery((LPCVOID)Esp, &mbi, sizeof(mbi)) == sizeof(mbi) &&
               mbi.State == MEM_COMMIT)
            {
                // Top of the stack reservation = end of the last region that
                // shares ESP's AllocationBase.
                ULONG AllocBase = (ULONG)mbi.AllocationBase;
                ULONG Top = (ULONG)mbi.BaseAddress + mbi.RegionSize;
                MEMORY_BASIC_INFORMATION next;
                for(ULONG i = 0; i < 64; i++)
                {
                    if(VirtualQuery((LPCVOID)Top, &next, sizeof(next)) != sizeof(next) ||
                       (ULONG)next.AllocationBase != AllocBase || next.State == MEM_FREE)
                        break;
                    Top = (ULONG)next.BaseAddress + next.RegionSize;
                }

                static volatile LONG RepairCount = 0;
                if(InterlockedIncrement(&RepairCount) <= 5)
                {
                    printf("Emu (0x%lX): TIB stack bounds repaired for host dispatch: "
                           "StackBase 0x%p->0x%.08lX StackLimit 0x%p->0x%.08lX (ESP 0x%.08lX)\n",
                           GetCurrentThreadId(), Tib->StackBase, Top,
                           Tib->StackLimit, AllocBase, Esp);
                    fflush(stdout);
                }

                // StackLimit must be permissive: the committed-region base is
                // too tight -- RtlUnwind runs deeper than the throw point via
                // normal guard-page growth, and validating against a tight
                // limit raises STATUS_BAD_STACK mid-unwind. The bottom of the
                // reservation can never falsely reject a live frame.
                Tib->StackLimit = (PVOID)AllocBase;
                Tib->StackBase = (PVOID)Top;
            }
        }

        // Prune stale SEH records: the content-swap can restore a chain
        // head captured when the stack was deeper. Those functions have long
        // returned, and unwinding through their dead records raises
        // STATUS_BAD_STACK (0xC0000028) mid-unwind. The stack grows down, so
        // every live registration of the faulting context sits above its
        // ESP -- in the chain this handler inherited, records below it are
        // the dead ones (seh_chain_policy.h).
        //
        // Rewire this handler's own frame past them; never overwrite
        // TIB->ExceptionList. The frame is the chain head right now (the
        // prologue registered it after the fault, below the faulting ESP
        // like every frame since) and the epilogue restores FS:[0] from its
        // link, so a repair written to the TIB alone is undone on return --
        // and skipping the head unlinks the frame itself, leaving every
        // __try further down this handler unguarded. A wild EIP then killed
        // the process on the instruction-byte read (Arx Fatalis, ~30 s in).
        {
            char FrameFloor = 0;
            struct SehRecord
            {
                SehRecord* Next;
                void* Handler;
            };
            SehRecord* Own = (SehRecord*)Tib->ExceptionList;

            if((ULONG)Own > (ULONG)&FrameFloor && (ULONG)Own < Esp &&
               Esp >= (ULONG)Tib->StackLimit && Esp < (ULONG)Tib->StackBase &&
               EmuIsReadableRange((ULONG)Own, sizeof(SehRecord)))
            {
                const EmuSehPrune Prune =
                    EmuSehPruneStaleRecords((ULONG)Own->Next, Esp,
                                            EmuSehReadNextLink, nullptr);
                if(Prune.Rewire)
                {
                    static volatile LONG PruneCount = 0;
                    if(InterlockedIncrement(&PruneCount) <= 5)
                    {
                        printf("Emu (0x%lX): SEH chain repaired for host dispatch: "
                               "0x%.08lX -> 0x%.08lX (%lu stale records below ESP 0x%.08lX pruned)\n",
                               GetCurrentThreadId(), (ULONG)Own->Next, Prune.Link,
                               Prune.Pruned, Esp);
                        fflush(stdout);
                    }
                    Own->Next = (SehRecord*)Prune.Link;
                }
            }
        }
    }

    // Guest-RAM watchpoints (CXBX_WATCH_ADDR): complete a pending step first
    // -- before the CRC32 single-step block below, so an active CRC trace
    // chain cannot consume a watch thread's step -- then claim new faults on
    // watched pages.
    if(EmuWatchTryHandleSingleStep(e))
    {
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    if(EmuWatchTryHandleAccessViolation(e))
    {
        return EXCEPTION_CONTINUE_EXECUTION;
    }

    // CRC32 trace resume, step 2 of 2: the trap-flag single-step armed below
    // has executed one original instruction past the hook address; put the
    // int3 back. TF was cleared by the exception delivery itself.
    if(e->ExceptionRecord->ExceptionCode == EXCEPTION_SINGLE_STEP &&
       g_Crc32SingleStep > 0)
    {
        // Never step through host code: the trap either dies in a blocking
        // syscall (chain stalls, hook stays disarmed) or grinds each host
        // instruction through SEH repair until an unhandled single-step kills
        // the guest. A host call ends this hit's trace; re-arm for the next.
        if(g_SsTraceBudget > 0 && e->ContextRecord->Eip >= 0x10000000)
        {
            g_SsTraceBudget = 0;
            InterlockedDecrement(&g_Crc32SingleStep);
            *(uint8_t*)g_Crc32BpAddr = 0xCC;
            printf("SS| (host call, trace hit ended)\n");
            fflush(stdout);
            return EXCEPTION_CONTINUE_EXECUTION;
        }

        if(g_SsTraceBudget > 0)
        {
            InterlockedDecrement(&g_SsTraceBudget);
            printf("SS| eip=0x%08lX esp=0x%08lX\n",
                   e->ContextRecord->Eip, e->ContextRecord->Esp);
            cxbx::trace::RecordSingleStep(
                static_cast<std::uint32_t>(e->ContextRecord->Eip),
                static_cast<std::uint32_t>(e->ContextRecord->Esp));
            if((g_SsTraceBudget & 0x3F) == 0)
                fflush(stdout);
            e->ContextRecord->EFlags |= 0x100; // keep stepping
            return EXCEPTION_CONTINUE_EXECUTION;
        }

        InterlockedDecrement(&g_Crc32SingleStep);
        *(uint8_t*)g_Crc32BpAddr = 0xCC;
        fflush(stdout);
        return EXCEPTION_CONTINUE_EXECUTION;
    }

    // Guest breakpoints: debug-build XDK titles trace through a print-then-int3
    // debug service (e.g. the CDX XBApp's "XBApp: Creating Direct3D...") that a
    // devkit's attached kernel debugger swallows and continues. Emulate the
    // debugger being present: step over the int3 and resume. Host-side
    // breakpoints (real debugger / CRT asserts) are left alone.
    if(e->ExceptionRecord->ExceptionCode == EXCEPTION_BREAKPOINT &&
       (ULONG)e->ContextRecord->Eip >= 0x00010000 &&
       (ULONG)e->ContextRecord->Eip < 0x10000000)
    {
        // CRC32 trace hook, step 1 of 2: our int3 sits on the hash function's
        // first instruction byte, and Windows reports EIP rewound to the int3
        // itself (the same convention the devkit skip below relies on). Log
        // the arguments, restore the original byte, and single-step so the
        // check above re-arms the breakpoint after one instruction.
        if(g_Crc32BpAddr != 0 && (ULONG)e->ContextRecord->Eip == g_Crc32BpAddr)
        {
            EmuCrc32TraceLog(e->ContextRecord->Esp, e->ContextRecord);

            if(EmuSsTraceLimit() > 0)
                g_SsTraceBudget = EmuSsTraceLimit();

            *(uint8_t*)g_Crc32BpAddr = g_Crc32OrigByte;
            e->ContextRecord->EFlags |= 0x100; // Trap Flag
            InterlockedIncrement(&g_Crc32SingleStep);
            return EXCEPTION_CONTINUE_EXECUTION;
        }

        printf("Emu (0x%lX): guest breakpoint (int3) at 0x%.08lX skipped (devkit debugger emulation).\n",
               GetCurrentThreadId(), e->ContextRecord->Eip);
        fflush(stdout);
        e->ContextRecord->Eip += 1;
        return EXCEPTION_CONTINUE_EXECUTION;
    }

    bool WasXboxFS = EmuIsXboxFS();

    if(WasXboxFS)
        EmuSwapFS();

    if(EmuTryEmulateRdmsr(e))
    {
        if(WasXboxFS)
            EmuSwapFS();

        return EXCEPTION_CONTINUE_EXECUTION;
    }

    if(EmuTryEmulatePortIo(e))
    {
        if(WasXboxFS)
            EmuSwapFS();

        return EXCEPTION_CONTINUE_EXECUTION;
    }

    if(EmuTryEmulatePhysicalMapAccess(e))
    {
        if(WasXboxFS)
            EmuSwapFS();

        // Keep an active single-step trace alive across the emulated
        // instruction: the AV delivery dropped the trap flag.
        if(g_SsTraceBudget > 0 && g_Crc32SingleStep > 0)
            e->ContextRecord->EFlags |= 0x100;

        return EXCEPTION_CONTINUE_EXECUTION;
    }

    if(EmuTryEmulateMmioAccess(e))
    {
        if(WasXboxFS)
            EmuSwapFS();

        if(g_SsTraceBudget > 0 && g_Crc32SingleStep > 0)
            e->ContextRecord->EFlags |= 0x100;

        return EXCEPTION_CONTINUE_EXECUTION;
    }

    if(EmuTryEmulateGdtPatch(e))
    {
        if(WasXboxFS)
            EmuSwapFS();

        return EXCEPTION_CONTINUE_EXECUTION;
    }

    if(InterlockedIncrement(&g_VectoredDumpDepth) > 1)
    {
        InterlockedDecrement(&g_VectoredDumpDepth);
        printf("Emu (0x%lX): nested exception [0x%.08lX]@0x%.08lX during vectored dump -- suppressed.\n",
               GetCurrentThreadId(), e->ExceptionRecord->ExceptionCode, e->ContextRecord->Eip);
        fflush(stdout);
        if(WasXboxFS)
            EmuSwapFS();
        return EXCEPTION_CONTINUE_SEARCH;
    }

    if(e->ExceptionRecord->ExceptionCode == g_VectoredLastCode &&
       (ULONG)e->ContextRecord->Eip == g_VectoredLastEip)
    {
        if(InterlockedIncrement(&g_VectoredRepeatCount) > 3)
        {
            printf("Emu (0x%lX): Vectored exception [0x%.08lX]@0x%.08lX repeat x%ld -- dump suppressed.\n",
                   GetCurrentThreadId(), e->ExceptionRecord->ExceptionCode, e->ContextRecord->Eip,
                   g_VectoredRepeatCount);
            fflush(stdout);
            InterlockedDecrement(&g_VectoredDumpDepth);
            if(WasXboxFS)
                EmuSwapFS();
            return EXCEPTION_CONTINUE_SEARCH;
        }
    }
    else
    {
        g_VectoredLastCode = e->ExceptionRecord->ExceptionCode;
        g_VectoredLastEip = (ULONG)e->ContextRecord->Eip;
        g_VectoredRepeatCount = 1;
    }

    printf("Emu (0x%lX): Vectored exception [0x%.08lX]@0x%.08lX\n",
           GetCurrentThreadId(), e->ExceptionRecord->ExceptionCode, e->ContextRecord->Eip);
    printf("Emu (0x%lX): Vectored ESP=0x%.08lX EBP=0x%.08lX\n",
           GetCurrentThreadId(), e->ContextRecord->Esp, e->ContextRecord->Ebp);
    printf("Emu (0x%lX): Vectored EAX=0x%.08lX EBX=0x%.08lX ECX=0x%.08lX EDX=0x%.08lX ESI=0x%.08lX EDI=0x%.08lX\n",
           GetCurrentThreadId(), e->ContextRecord->Eax, e->ContextRecord->Ebx,
           e->ContextRecord->Ecx, e->ContextRecord->Edx,
           e->ContextRecord->Esi, e->ContextRecord->Edi);
    // On the log before anything below can go wrong: a wild EIP or ESP
    // leaves the rest of the dump reading unreadable memory.
    fflush(stdout);
    // Crash-scene dump (opt-in via CXBX_CRASH_DUMP=<file>): write the low guest
    // window at the FIRST reported exception, so dynamically unpacked code (an
    // EvolutionX-style self-inflating image) can be disassembled at the exact
    // faulting state. External debuggers cannot capture this here -- the host
    // environment blocks cross-process ReadProcessMemory.
    {
        static volatile LONG s_CrashDumpDone = 0;
        char DumpPath[MAX_PATH] = { 0 };
        if(GetEnvironmentVariableA("CXBX_CRASH_DUMP", DumpPath, sizeof(DumpPath)) != 0 &&
           InterlockedExchange(&s_CrashDumpDone, 1) == 0)
        {
            FILE* Dump = fopen(DumpPath, "wb");
            if(Dump != NULL)
            {
                for(ULONG Cursor = 0x00010000; Cursor < 0x00600000; Cursor += 0x1000)
                {
                    BYTE Page[0x1000];
                    if(IsBadReadPtr((void*)Cursor, 0x1000))
                    {
                        memset(Page, 0, sizeof(Page));
                    }
                    else
                    {
                        memcpy(Page, (void*)Cursor, sizeof(Page));
                    }
                    fwrite(Page, 1, sizeof(Page), Dump);
                }
                fclose(Dump);
                printf("Emu (0x%lX): crash dump written to \"%s\" (0x10000..0x600000).\n",
                       GetCurrentThreadId(), DumpPath);
                fflush(stdout);
            }
        }
    }

    cxbx::trace::RecordFlight(cxbx::trace::Event::Exception,
                              static_cast<std::uint32_t>(e->ExceptionRecord->ExceptionCode));
    cxbx::trace::DumpFlightEmergency();
    {
        const char* last = EmuGetLastD3DCall();
        if(last != NULL)
            printf("Emu (0x%lX): Vectored last D3D call: %s\n",
                   GetCurrentThreadId(), last);
    }

    // TIB sanity: RtlDispatchException rejects the whole SEH chain (and the
    // exception goes unhandled) when a registration record lies outside
    // [StackLimit, StackBase]. Under the FS content-swap on guest-created
    // threads those bounds may not describe the stack actually in use, so
    // print the verdict and walk the chain with module attribution.
    {
        NT_TIB* Tib = (NT_TIB*)NtCurrentTeb();
        ULONG Esp = e->ContextRecord->Esp;
        bool EspInBounds = (Esp >= (ULONG)Tib->StackLimit && Esp < (ULONG)Tib->StackBase);

        printf("Emu (0x%lX): Vectored TIB: StackBase=0x%p StackLimit=0x%p ExceptionList=0x%p (ESP %s bounds)\n",
               GetCurrentThreadId(), Tib->StackBase, Tib->StackLimit, Tib->ExceptionList,
               EspInBounds ? "inside" : "OUTSIDE");

        // Follow saved EBP links only inside the current committed stack.
        // Optimized guest code can reuse EBP. Keep the scan below separate.
        const auto stackBase = reinterpret_cast<ULONG>(Tib->StackBase);
        ULONG frame = e->ContextRecord->Ebp;
        for(ULONG depth = 0; EspInBounds && depth < 24; ++depth)
        {
            ULONG pair[2]{};
            if((frame & 3U) != 0 || frame < Esp || frame >= stackBase ||
               stackBase - frame < sizeof(pair) || !EmuIsReadableRange(frame, sizeof(pair)) ||
               !ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(frame),
                                  pair, sizeof(pair), nullptr) ||
               pair[1] == 0)
            {
                break;
            }
            printf("Emu (0x%lX): Vectored chain[%lu] ebp=0x%08lX next=0x%08lX ret=0x%08lX\n",
                   GetCurrentThreadId(), depth, frame, pair[0], pair[1]);
            if(pair[0] <= frame)
            {
                break;
            }
            frame = pair[0];
        }

        struct SehRecord
        {
            SehRecord* Next;
            void* Handler;
        };
        SehRecord* Rec = (SehRecord*)Tib->ExceptionList;
        char Where[MAX_PATH + 16];
        for(ULONG i = 0; i < 8 && Rec != (SehRecord*)0xFFFFFFFF; i++)
        {
            if(!EmuIsReadableRange((ULONG)Rec, sizeof(SehRecord)))
            {
                printf("Emu (0x%lX): Vectored SEH[%lu] 0x%p UNREADABLE -- chain broken.\n",
                       GetCurrentThreadId(), i, Rec);
                break;
            }

            bool RecInBounds = ((ULONG)Rec >= (ULONG)Tib->StackLimit &&
                                (ULONG)Rec < (ULONG)Tib->StackBase);
            const char* HandlerName =
                EmuHostAddressToModuleOffset((ULONG)Rec->Handler, Where, sizeof(Where));
            printf("Emu (0x%lX): Vectored SEH[%lu] rec=0x%p%s handler=0x%p%s%s\n",
                   GetCurrentThreadId(), i, Rec, RecInBounds ? "" : " (OUTSIDE stack bounds)",
                   Rec->Handler, HandlerName != NULL ? " = " : "",
                   HandlerName != NULL ? HandlerName : "");
            Rec = Rec->Next;
        }
    }
    if(e->ExceptionRecord->NumberParameters >= 2)
    {
        printf("Emu (0x%lX): Vectored access type=%lu address=0x%.08lX\n",
               GetCurrentThreadId(), e->ExceptionRecord->ExceptionInformation[0],
               e->ExceptionRecord->ExceptionInformation[1]);
    }

    // MSVC C++ throw (0xE06D7363): ExceptionInformation = {0x19930520 magic,
    // thrown object, ThrowInfo}. On x86 the ThrowInfo chain holds absolute
    // pointers, so the thrown type's decorated name is reachable directly:
    // ThrowInfo+12 -> CatchableTypeArray, +4 -> CatchableType, +4 ->
    // TypeDescriptor, +8 -> name. Turns an anonymous host abort into e.g.
    // ".?AVbad_alloc@std@@" -- or ".J" for a bare `throw <long>`, where the
    // payload is the object's first dword. Every pointer hop is probed with
    // VirtualQuery: this chain comes from a crashed context, and faulting on
    // it here would nest another exception inside the dump.
    if(e->ExceptionRecord->ExceptionCode == 0xE06D7363 &&
       e->ExceptionRecord->NumberParameters >= 3)
    {
        ULONG ThrowInfo = (ULONG)e->ExceptionRecord->ExceptionInformation[2];
        ULONG Object = (ULONG)e->ExceptionRecord->ExceptionInformation[1];
        const char* TypeName = "(unreadable)";

        if(EmuIsReadableRange(ThrowInfo + 12, 4))
        {
            ULONG CatchableArray = *(ULONG*)(ThrowInfo + 12);
            if(EmuIsReadableRange(CatchableArray + 4, 4))
            {
                ULONG FirstCatchable = *(ULONG*)(CatchableArray + 4);
                if(EmuIsReadableRange(FirstCatchable + 4, 4))
                {
                    ULONG TypeDescriptor = *(ULONG*)(FirstCatchable + 4);
                    if(EmuIsReadableRange(TypeDescriptor + 8, 64))
                        TypeName = (const char*)(TypeDescriptor + 8);
                }
            }
        }

        printf("Emu (0x%lX): Vectored C++ throw type='%.64s' object=0x%.08lX\n",
               GetCurrentThreadId(), TypeName, Object);

        if(EmuIsReadableRange(Object, 16))
        {
            ULONG* Data = (ULONG*)Object;
            printf("Emu (0x%lX): Vectored C++ throw object data: 0x%.08lX 0x%.08lX 0x%.08lX 0x%.08lX\n",
                   GetCurrentThreadId(), Data[0], Data[1], Data[2], Data[3]);
        }
    }

    // A near-null EIP means the guest executed a call/jump through a NULL or
    // uninitialised function pointer (e.g. an un-HLE'd XDK callback slot). If the
    // top of stack holds a plausible guest return address, this was a `call
    // [null]`; simulate the missing callee as a no-op that returns (pop the
    // return address, resume there) so a stubbed callback doesn't kill the title.
    // This is what lets the synthesized display ISR survive callback slots the
    // native XDK left for a driver we don't fully model.
    if(e->ContextRecord->Eip < 0x00010000)
    {
        // Scan the top of stack for the first genuine return address (validated
        // by a preceding CALL). A `call [null]` leaves it at [ESP]; a `jmp [null]`
        // tail call leaves callee args at [ESP..] with the return address a few
        // slots deeper. Resuming there (and discarding the intervening args)
        // makes the missing callee behave like a no-op that returned 0.
        ULONG ResumeAddress = 0;
        ULONG ResumeEsp = 0;
        for(ULONG Slot = 0; Slot < 8; Slot++)
        {
            ULONG SlotAddr = e->ContextRecord->Esp + Slot * 4;
            ULONG Candidate = 0;
            __try
            {
                Candidate = *(ULONG*)SlotAddr;
            }
            __except(EXCEPTION_EXECUTE_HANDLER)
            {
                break;
            }

            if(EmuLooksLikeReturnAddress(Candidate))
            {
                ResumeAddress = Candidate;
                ResumeEsp = SlotAddr + 4;
                break;
            }
        }

        if(ResumeAddress != 0)
        {
            printf("Emu (0x%lX): near-null call recovered -- resuming at 0x%.08lX, ESP 0x%.08lX->0x%.08lX (stubbed callback).\n",
                   GetCurrentThreadId(), ResumeAddress, e->ContextRecord->Esp, ResumeEsp);
            fflush(stdout);
            e->ContextRecord->Eip = ResumeAddress;
            e->ContextRecord->Esp = ResumeEsp;
            e->ContextRecord->Eax = 0; // callback "returned" 0/void
            if(WasXboxFS)
                EmuSwapFS();
            return EXCEPTION_CONTINUE_EXECUTION;
        }

        printf("Emu (0x%lX): Vectored EIP is near-null (0x%.08lX) -- guest called/jumped "
               "through a NULL or uninitialised function pointer.\n",
               GetCurrentThreadId(), e->ContextRecord->Eip);
    }
    else if(e->ContextRecord->Eip == 0x7FFFFFFF)
    {
        printf("Emu (0x%lX): Vectored bytes unavailable (unresolved XRef sentinel).\n",
               GetCurrentThreadId());
    }
    else if(!EmuIsReadableRange((ULONG)e->ContextRecord->Eip, 8))
    {
        // Probed rather than faulted: a read here re-enters this handler,
        // and on a wild EIP it was the read that took the process down.
        printf("Emu (0x%lX): Vectored bytes unavailable (EIP 0x%.08lX unreadable).\n",
               GetCurrentThreadId(), (ULONG)e->ContextRecord->Eip);
    }
    else
        __try
        {
            BYTE* Instruction = (BYTE*)e->ContextRecord->Eip;
            printf("Emu (0x%lX): Vectored bytes: 0x%.02X 0x%.02X 0x%.02X 0x%.02X 0x%.02X 0x%.02X 0x%.02X 0x%.02X\n",
                   GetCurrentThreadId(), Instruction[0], Instruction[1], Instruction[2], Instruction[3],
                   Instruction[4], Instruction[5], Instruction[6], Instruction[7]);
        }
        __except(EXCEPTION_EXECUTE_HANDLER)
        {
            printf("Emu (0x%lX): Vectored bytes unavailable.\n", GetCurrentThreadId());
        }

    if(!EmuIsReadableRange((ULONG)e->ContextRecord->Esp, 20 * sizeof(DWORD)))
    {
        printf("Emu (0x%lX): Vectored stack unavailable (ESP 0x%.08lX unreadable).\n",
               GetCurrentThreadId(), (ULONG)e->ContextRecord->Esp);
    }
    else
        __try
        {
            DWORD* Stack = (DWORD*)e->ContextRecord->Esp;

            printf("Emu (0x%lX): Vectored stack: 0x%.08lX 0x%.08lX 0x%.08lX 0x%.08lX 0x%.08lX 0x%.08lX 0x%.08lX 0x%.08lX 0x%.08lX 0x%.08lX 0x%.08lX 0x%.08lX\n",
                   GetCurrentThreadId(), Stack[0], Stack[1], Stack[2], Stack[3], Stack[4], Stack[5], Stack[6], Stack[7],
                   Stack[8], Stack[9], Stack[10], Stack[11]);
            printf("Emu (0x%lX): Vectored stack+12: 0x%.08lX 0x%.08lX 0x%.08lX 0x%.08lX 0x%.08lX 0x%.08lX 0x%.08lX 0x%.08lX\n",
                   GetCurrentThreadId(), Stack[12], Stack[13], Stack[14], Stack[15], Stack[16], Stack[17], Stack[18], Stack[19]);
        }
        __except(EXCEPTION_EXECUTE_HANDLER)
        {
            printf("Emu (0x%lX): Vectored stack unavailable.\n", GetCurrentThreadId());
        }

    // Attribute host frames: the faulting EIP plus every stack slot that
    // resolves into a loaded module, so a host-side fault names the DLL and
    // offset that raised it instead of bare addresses. Data pointers into a
    // module's rdata resolve too -- noise, but cheap to ignore when reading.
    __try
    {
        char Where[MAX_PATH + 16];

        if(EmuHostAddressToModuleOffset(e->ContextRecord->Eip, Where, sizeof(Where)) != NULL)
            printf("Emu (0x%lX): Vectored EIP = %s\n", GetCurrentThreadId(), Where);

        DWORD* Stack = (DWORD*)e->ContextRecord->Esp;
        for(ULONG Slot = 0; Slot < 256; Slot++)
        {
            if(!EmuIsReadableRange((ULONG)&Stack[Slot], 4))
                break;
            if(EmuHostAddressToModuleOffset(Stack[Slot], Where, sizeof(Where)) != NULL)
                printf("Emu (0x%lX): Vectored stack[%03lu] 0x%.08lX = %s\n",
                       GetCurrentThreadId(), Slot, Stack[Slot], Where);
            else if(Stack[Slot] >= 0x00011000 && Stack[Slot] < 0x00400000)
                printf("Emu (0x%lX): Vectored stack[%03lu] 0x%.08lX = guest\n",
                       GetCurrentThreadId(), Slot, Stack[Slot]);
        }
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
    }

    // Call-validated backtrace. The raw stack scan above lists every slot that
    // merely resolves into a module, including stale data pointers into rdata
    // (e.g. a format-string address), so its "callers" cannot be trusted. Filter
    // to slots that are genuine return addresses -- their immediately preceding
    // bytes decode as a CALL (E8 rel32 or FF /2) -- to name the real host call
    // chain that reached the faulting instruction. Host modules are included
    // (unlike EmuLooksLikeReturnAddress, which is guest-only), so a host-side
    // fault such as the Turok Swap-path 0xC0000005 names its true Cxbx callers.
    __try
    {
        char Where[MAX_PATH + 16];
        DWORD* Stack = (DWORD*)e->ContextRecord->Esp;
        ULONG Frame = 0;
        for(ULONG Slot = 0; Slot < 256 && Frame < 24; Slot++)
        {
            if(!EmuIsReadableRange((ULONG)&Stack[Slot], 4))
                break;

            const ULONG Ret = Stack[Slot];
            if(EmuHostAddressToModuleOffset(Ret, Where, sizeof(Where)) == NULL)
                continue;
            if(Ret < 6 || !EmuIsReadableRange(Ret - 6, 6))
                continue;

            const BYTE* p = (const BYTE*)Ret;
            const bool bAfterCall =
                p[-5] == 0xE8 ||                             // call rel32
                (p[-6] == 0xFF && (p[-5] & 0x38) == 0x10) || // call r/m32 disp32
                (p[-3] == 0xFF && (p[-2] & 0x38) == 0x10) || // call r/m32 disp8
                (p[-2] == 0xFF && (p[-1] & 0x38) == 0x10);   // call r/m32 / reg
            if(bAfterCall)
            {
                printf("Emu (0x%lX): Vectored frame[%02lu] 0x%.08lX = %s (after call)\n",
                       GetCurrentThreadId(), Frame, Ret, Where);
                Frame++;
            }
        }
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
    }

    fflush(stdout);

    InterlockedDecrement(&g_VectoredDumpDepth);

    // Survive a worker thread's unrecoverable fault (opt-in): a fault in HLE
    // code mid-guest-call does not reliably unwind to the PCSTProxy __except
    // (the SEH chain / FS state at the fault is unreliable), so terminating in
    // EmuException is not enough. Redirect the faulting thread's execution to a
    // clean ExitThread instead -- an unrelated subsystem crash (e.g. a DSOUND
    // mixer thread, or a partial-HLE resource helper) then loses only its own
    // thread rather than tearing down a title reaching its render loop. The
    // FS role was re-anchored to the faulting EIP at entry, so ExitThread runs
    // in the correct role.
    if(g_EmuInitialThreadId != 0 && GetCurrentThreadId() != g_EmuInitialThreadId &&
       getenv("CXBX_SURVIVE_THREAD_FAULT") != NULL)
    {
        extern void EmuThreadFaultExit();
        printf("Emu (0x%lX): worker thread fault survived -- exiting this thread only.\n",
               GetCurrentThreadId());
        fflush(stdout);
        e->ContextRecord->Eip = (ULONG)(uintptr_t)&EmuThreadFaultExit;
        return EXCEPTION_CONTINUE_EXECUTION;
    }

    if(WasXboxFS)
        EmuSwapFS();

    return EXCEPTION_CONTINUE_SEARCH;
}

// Redirect target for a survived worker-thread fault: end the thread cleanly.
void EmuThreadFaultExit()
{
    ExitThread(0);
}

static PVOID g_hEmuVectoredExceptionHandler = NULL;

static LONG WINAPI EmuUnhandledExceptionFilter(LPEXCEPTION_POINTERS e)
{
    if(e != NULL && e->ExceptionRecord != NULL && e->ContextRecord != NULL)
    {
        printf("UNHANDLED| code=0x%08lX eip=0x%08lX addr=0x%08lX esp=0x%08lX\n",
               e->ExceptionRecord->ExceptionCode, (ULONG)e->ContextRecord->Eip,
               e->ExceptionRecord->NumberParameters >= 2 ? (ULONG)e->ExceptionRecord->ExceptionInformation[1] : 0,
               (ULONG)e->ContextRecord->Esp);
        fflush(stdout);
    }

    return EXCEPTION_CONTINUE_SEARCH;
}

// ******************************************************************
// * func: DllMain
// ******************************************************************
BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved)
{
    if(fdwReason == DLL_PROCESS_ATTACH)
    {
#ifdef _DEBUG
        _CrtSetReportMode(_CRT_ASSERT, 0);
#endif
        EmuConfigureLogFile();
        SetUnhandledExceptionFilter(EmuUnhandledExceptionFilter);
        printf("--- cxbx runtime attach ---\n");
        cxbx::platform::InitializeSharedRuntime();
    }

    if(fdwReason == DLL_PROCESS_DETACH)
    {
        // Name the ExitProcess caller. A title that dies with an access-violation
        // EXIT CODE but no exception through any handler (no VEH line, no
        // EmuException banner, no WER dump) exited voluntarily -- this runs on
        // ExitProcess (lpvReserved != NULL) but not on TerminateProcess, and the
        // backtrace points at whoever called it.
        {
            PVOID Frames[12] = {};
            const USHORT Captured = CaptureStackBackTrace(0, 12, Frames, NULL);
            printf("DETACH| tid=0x%lX reserved=%p frames:", GetCurrentThreadId(), lpvReserved);
            for(USHORT Index = 0; Index < Captured; Index++)
            {
                MEMORY_BASIC_INFORMATION Memory = {};
                char ModulePath[MAX_PATH] = {};
                const char* ModuleName = "?";
                if(VirtualQuery(Frames[Index], &Memory, sizeof(Memory)) == sizeof(Memory) &&
                   GetModuleFileNameA(static_cast<HMODULE>(Memory.AllocationBase),
                                      ModulePath, sizeof(ModulePath)) != 0)
                {
                    const char* Slash = strrchr(ModulePath, '\\');
                    ModuleName = Slash != NULL ? Slash + 1 : ModulePath;
                }
                printf(" %p(%s+0x%lX)", Frames[Index], ModuleName,
                       (ULONG)((BYTE*)Frames[Index] - (BYTE*)Memory.AllocationBase));
            }
            printf("\n");
            fflush(stdout);
        }
        if(g_hEmuVectoredExceptionHandler != NULL)
        {
            RemoveVectoredExceptionHandler(g_hEmuVectoredExceptionHandler);
            g_hEmuVectoredExceptionHandler = NULL;
        }

        cxbx::platform::ShutdownSharedRuntime();
    }

    return TRUE;
}

// ******************************************************************
// * func: EmuNoFunc
// ******************************************************************
extern "C" CXBXKRNL_API void NTAPI EmuNoFunc()
{
    EmuConfigureLogFile();

    EmuSwapFS(); // Win2k/XP FS

    printf("Emu (0x%X): EmuNoFunc()\n", GetCurrentThreadId());

    EmuSwapFS(); // XBox FS
}

// ******************************************************************
// * func: EmuVerifyVersion
// ******************************************************************
extern "C" CXBXKRNL_API bool NTAPI EmuVerifyVersion(const char* szVersion)
{
    if(strcmp(szVersion, _CXBX_VERSION) != 0)
        return false;

    return true;
}

// ******************************************************************
// * func: EmuCleanThread
// ******************************************************************
extern "C" CXBXKRNL_API void NTAPI EmuCleanThread()
{
    if(EmuIsXboxFS())
        EmuSwapFS(); // Win2k/XP FS

    EmuCleanupFS();

    TerminateThread(GetCurrentThread(), 0);
}

// ******************************************************************
// * Guest thread stack sampler (CXBX_THREAD_SAMPLE_MS=<n>)
// ******************************************************************
// Every <n> milliseconds, suspend each other thread of this process just
// long enough to copy its context and EBP frame chain, resume everything,
// and only then print the symbolized stacks. This answers "which guest
// code is each thread actually running" (the class of question behind
// Samurai Shodown V's never-called XACTEngineDoWork) without an attached
// debugger.
//
// Lock safety: while any thread is suspended, the sampler performs no
// operation that can take a lock -- no printf, no allocation, nothing but
// raw Win32 calls and direct memory reads. Symbolization and printing run
// after every thread has been resumed; a target parked inside the CRT or
// loader lock would otherwise deadlock the sampler against its own output.
struct EmuThreadSample
{
    DWORD Tid;
    ULONG Eip;
    ULONG Frames[24];
    ULONG FrameCount;
    // Guest-image code addresses found by scanning the stack. The EBP chain
    // usually dies in host wait stubs (this build omits frame pointers), so
    // the chain alone cannot see where a parked guest thread came from; the
    // scan recovers its guest call sites.
    ULONG GuestHits[16];
    ULONG GuestHitCount;
};

static EmuThreadSample g_EmuThreadSamples[64];
static ULONG g_EmuThreadSampleCount = 0;
static volatile LONG g_EmuThreadSamplerStarted = 0;

// True when Address lands inside a guest section flagged executable. Xbox
// sections are largely RWX, so memory protection cannot distinguish code from
// data here -- the .data noise on every stack (packed RGB dwords are valid
// image-range values) made the scan useless with a range-only check.
static bool EmuThreadSampleGuestCodeAddress(ULONG Address)
{
    if(g_pXbeHeader == NULL ||
       Address < g_pXbeHeader->dwBaseAddr ||
       Address >= g_pXbeHeader->dwBaseAddr + g_pXbeHeader->dwSizeofImage)
        return false;

    // Cached executable ranges, built once from the shadow section table
    // (see EmuRepairHostPeHeader for why the base-header copy is the live
    // one). The .data/.data1 sections are skipped by NAME: Xbox sections are
    // largely RWX, so their executable flag is set even for pure data, and
    // .data is enormous -- packed RGB and size dwords on every stack drowned
    // the real code pointers until it was excluded.
    struct GuestRange
    {
        ULONG Start;
        ULONG End;
    };
    static GuestRange Ranges[32];
    static ULONG RangeCount = 0;

    if(RangeCount == 0)
    {
        const Xbe::Header* MemHeader = (const Xbe::Header*)g_pXbeHeader->dwBaseAddr;
        const Xbe::SectionHeader* Sections =
            (const Xbe::SectionHeader*)MemHeader->dwSectionHeadersAddr;
        const ULONG Count =
            MemHeader->dwSections < 32 ? MemHeader->dwSections : 32;
        for(ULONG i = 0; i < Count; ++i)
        {
            if(!Sections[i].dwFlags.bExecutable)
                continue;
            const char* Name = (const char*)Sections[i].dwSectionNameAddr;
            if(Name[0] == '.' && Name[1] == 'd' && Name[2] == 'a' &&
               Name[3] == 't' && Name[4] == 'a')
                continue; // .data / .data1

            Ranges[RangeCount].Start = Sections[i].dwVirtualAddr;
            Ranges[RangeCount].End =
                Sections[i].dwVirtualAddr + Sections[i].dwVirtualSize;
            ++RangeCount;
        }
    }

    for(ULONG i = 0; i < RangeCount; ++i)
    {
        if(Address >= Ranges[i].Start && Address < Ranges[i].End)
            return true;
    }
    return false;
}

// Name an address for the sampler print: guest-image offsets (resolvable to
// a section or symbol against the run's symbols.txt sidecar) vs host modules.
static const char* EmuThreadSampleSymbol(ULONG Address, char* Buffer, size_t BufferSize)
{
    if(g_pXbeHeader != NULL &&
       Address >= g_pXbeHeader->dwBaseAddr &&
       Address < g_pXbeHeader->dwBaseAddr + g_pXbeHeader->dwSizeofImage)
    {
        snprintf(Buffer, BufferSize, "guest+0x%.08lX",
                 Address - g_pXbeHeader->dwBaseAddr);
        return Buffer;
    }

    if(EmuHostAddressToModuleOffset(Address, Buffer, BufferSize) != NULL)
        return Buffer;

    snprintf(Buffer, BufferSize, "0x%.08lX", Address);
    return Buffer;
}

// Suspend one thread, copy its context and EBP chain, resume it. Plain data
// only -- the SEH walk forbids unwindable objects in this function.
//
// The current capture's victim handle is published before each suspension so
// the watchdog (EmuThreadSamplerWatchdog) can thaw the victim if a Win32
// call inside this capture blocks forever -- observed on one title, where
// suspending or context-reading a thread caught mid-transition wedged the
// sampler thread permanently.
static HANDLE g_EmuThreadSampleVictim = NULL;
static volatile LONG g_EmuThreadSampleCaptureSeq = 0;
static volatile LONG g_EmuThreadSamplerDisabled = 0;
static DWORD g_EmuThreadSampleVictimTid = 0;
static DWORD g_EmuThreadSampleSkip[16];
static volatile LONG g_EmuThreadSampleSkipCount = 0;
static volatile LONG g_EmuThreadSamplerGeneration = 0;

static bool EmuThreadSampleSkipped(DWORD Tid)
{
    const LONG Count = g_EmuThreadSampleSkipCount;
    for(LONG i = 0; i < Count && i < (LONG)(sizeof(g_EmuThreadSampleSkip) /
                                            sizeof(g_EmuThreadSampleSkip[0]));
        ++i)
    {
        if(g_EmuThreadSampleSkip[i] == Tid)
            return true;
    }
    return false;
}

static bool EmuThreadSampleCapture(DWORD Tid, EmuThreadSample* Out)
{
    HANDLE Thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT,
                               FALSE, Tid);
    if(Thread == NULL)
        return false;

    InterlockedIncrement(&g_EmuThreadSampleCaptureSeq);
    g_EmuThreadSampleVictimTid = Tid;
    g_EmuThreadSampleVictim = Thread;
    MemoryBarrier();

    if(SuspendThread(Thread) == (DWORD)-1)
    {
        g_EmuThreadSampleVictim = NULL;
        CloseHandle(Thread);
        return false;
    }

    CONTEXT Context;
    ZeroMemory(&Context, sizeof(Context));
    Context.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    const bool GotContext = GetThreadContext(Thread, &Context) != FALSE;

    if(GotContext)
    {
        Out->Tid = Tid;
        Out->Eip = (ULONG)Context.Eip;
        Out->FrameCount = 0;
        Out->GuestHitCount = 0;

        ULONG Ebp = (ULONG)Context.Ebp;
        while(Out->FrameCount < sizeof(Out->Frames) / sizeof(Out->Frames[0]))
        {
            // Optimized code can use EBP as a general register. Probing an
            // invalid frame with a direct read invokes the guest exception
            // handler while the sampled thread is still suspended.
            ULONG Frame[2];
            if(Ebp < Context.Esp || Ebp - Context.Esp > 0x00100000 ||
               !ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(Ebp),
                                  Frame, sizeof(Frame), nullptr))
            {
                break;
            }
            const ULONG NextEbp = Frame[0];
            const ULONG ReturnAddress = Frame[1];

            if(ReturnAddress == 0)
                break;
            Out->Frames[Out->FrameCount++] = ReturnAddress;

            if(NextEbp <= Ebp || (NextEbp - Ebp) > 0x00100000 || (NextEbp & 3) != 0)
                break;
            Ebp = NextEbp;
        }

        // Stack scan for guest call sites: walk the dwords from ESP upward
        // and keep verified return addresses. A candidate must point into
        // executable guest sections AND be preceded by an E8 rel32 CALL
        // whose target is also guest code -- data dwords that merely fall in
        // the image range (packed RGB, sizes, ASCII) cannot fake a resolved
        // call site. Pure memory reads inside the __try, so still lock-safe
        // with the thread parked; the guard page (or the scan cap) ends the
        // walk. The LAST distinct hits are kept: scanning upward, the
        // highest addresses hold the oldest frames -- the guest-side code
        // this sampler exists to see, above the host wait stubs.
        __try
        {
            ULONG Found[48];
            ULONG FoundCount = 0;
            // Walk committed pages only: a guest stack's reservation extends
            // past its committed pages, and scanning into the uncommitted tail
            // faults. The fault would be survivable, but the emulator's
            // vectored handler claims host faults before this frame's __except
            // and exits the sampler thread.
            ULONG Scan = Context.Esp & ~0xFFFu;
            const ULONG ScanEnd = Context.Esp + 0x2000; // 32 KB above ESP
            while(Scan < ScanEnd)
            {
                MEMORY_BASIC_INFORMATION Info;
                if(VirtualQuery((LPCVOID)(uintptr_t)Scan, &Info, sizeof(Info)) !=
                       sizeof(Info) ||
                   Info.State != MEM_COMMIT ||
                   (Info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0)
                {
                    break;
                }
                ULONG ChunkEnd = (ULONG)(uintptr_t)Info.BaseAddress +
                                 (ULONG)Info.RegionSize;
                if(ChunkEnd > ScanEnd)
                    ChunkEnd = ScanEnd;
                if(ChunkEnd <= Scan)
                    break;
                while(Scan + sizeof(ULONG) <= ChunkEnd)
                {
                    const ULONG Value = *(const ULONG*)(uintptr_t)Scan;
                    Scan += sizeof(ULONG);
                    if(!EmuThreadSampleGuestCodeAddress(Value) ||
                       Value < g_pXbeHeader->dwBaseAddr + 5)
                        continue;
                    if(*(UCHAR*)(Value - 5) != 0xE8)
                        continue;
                    const ULONG CallTarget =
                        Value + (ULONG) * (const LONG*)(Value - 4);
                    if(!EmuThreadSampleGuestCodeAddress(CallTarget))
                        continue;

                    bool Duplicate = false;
                    for(ULONG i = 0; i < FoundCount; ++i)
                    {
                        if(Found[i] == Value)
                        {
                            Duplicate = true;
                            break;
                        }
                    }
                    if(Duplicate)
                        continue;
                    if(FoundCount < sizeof(Found) / sizeof(Found[0]))
                        Found[FoundCount++] = Value;
                }
            }

            const ULONG Keep = FoundCount > 16 ? FoundCount - 16 : 0;
            for(ULONG i = Keep; i < FoundCount; ++i)
                Out->GuestHits[Out->GuestHitCount++] = Found[i];
        }
        __except(EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }

    ResumeThread(Thread);
    g_EmuThreadSampleVictim = NULL;
    CloseHandle(Thread);
    return GotContext;
}

static void EmuThreadSamplePrint()
{
    printf("THREADS| sample threads=%lu\n", g_EmuThreadSampleCount);
    for(ULONG i = 0; i < g_EmuThreadSampleCount; ++i)
    {
        const EmuThreadSample* Sample = &g_EmuThreadSamples[i];
        char Symbol[96];
        printf("THREADS| tid=0x%.08lX eip=0x%.08lX (%s) frames=%lu guest-hits=%lu\n",
               Sample->Tid, Sample->Eip,
               EmuThreadSampleSymbol(Sample->Eip, Symbol, sizeof(Symbol)),
               Sample->FrameCount, Sample->GuestHitCount);
        for(ULONG g = 0; g < Sample->GuestHitCount; ++g)
            printf("THREADS|   guest=0x%.08lX (%s)\n", Sample->GuestHits[g],
                   EmuThreadSampleSymbol(Sample->GuestHits[g], Symbol, sizeof(Symbol)));
        for(ULONG f = 0; f < Sample->FrameCount; ++f)
            printf("THREADS|   ret=0x%.08lX (%s)\n", Sample->Frames[f],
                   EmuThreadSampleSymbol(Sample->Frames[f], Symbol, sizeof(Symbol)));
    }
    fflush(stdout);
}

static void EmuThreadSampleAll()
{
    g_EmuThreadSampleCount = 0;
    const DWORD SelfTid = GetCurrentThreadId();
    const DWORD Pid = GetCurrentProcessId();

    // Bisection knob (CXBX_THREAD_SAMPLE_MAX=<n>): capture at most the first
    // <n> threads of the enumeration. A thread whose capture hangs the
    // sampler (observed on one title's thread set) can then be isolated by
    // halving <n>; 0 (default) samples everything.
    static LONG s_MaxThreads = -1;
    if(s_MaxThreads < 0)
    {
        char Value[16] = { 0 };
        s_MaxThreads = GetEnvironmentVariableA("CXBX_THREAD_SAMPLE_MAX", Value, sizeof(Value)) != 0
                           ? (LONG)strtoul(Value, NULL, 0)
                           : 0;
    }

    HANDLE Snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if(Snapshot == INVALID_HANDLE_VALUE)
        return;

    // Diagnostic boundary: this line prints AFTER the snapshot and BEFORE the
    // first suspension. A log whose last sampler line is this one means the
    // hang is inside the capture loop (the next tid names the victim); a log
    // that simply stops between complete blocks means the snapshot itself
    // blocked.
    static LONG s_DebugThreads = -1;
    if(s_DebugThreads < 0)
    {
        char Value[8] = { 0 };
        s_DebugThreads = GetEnvironmentVariableA("CXBX_THREAD_SAMPLE_DEBUG", Value, sizeof(Value)) != 0 ? 1 : 0;
    }
    printf("THREADS| pass begin%s\n", s_DebugThreads ? " (per-thread)" : "");
    fflush(stdout);

    THREADENTRY32 Entry;
    Entry.dwSize = sizeof(Entry);
    if(Thread32First(Snapshot, &Entry))
    {
        do
        {
            if(Entry.th32OwnerProcessID != Pid || Entry.th32ThreadID == SelfTid)
                continue;
            if(s_MaxThreads > 0 &&
               g_EmuThreadSampleCount >= (ULONG)s_MaxThreads)
                break;
            if(g_EmuThreadSampleCount >=
               sizeof(g_EmuThreadSamples) / sizeof(g_EmuThreadSamples[0]))
                break;
            if(EmuThreadSampleSkipped(Entry.th32ThreadID))
                continue;
            // Safe to print here: the previous capture has resumed its thread
            // and this one has not suspended yet.
            if(s_DebugThreads)
            {
                printf("THREADS| capture tid=0x%.08lX\n",
                       (ULONG)Entry.th32ThreadID);
                fflush(stdout);
            }
            if(EmuThreadSampleCapture(
                   Entry.th32ThreadID,
                   &g_EmuThreadSamples[g_EmuThreadSampleCount]))
                ++g_EmuThreadSampleCount;
        } while(Thread32Next(Snapshot, &Entry));
    }
    CloseHandle(Snapshot);

    EmuThreadSamplePrint();
}

static DWORD WINAPI EmuThreadSamplerThread(LPVOID)
{
    char Value[16] = { 0 };
    ULONG IntervalMs = 3000;
    if(GetEnvironmentVariableA("CXBX_THREAD_SAMPLE_MS", Value, sizeof(Value)) != 0)
    {
        const ULONG Parsed = strtoul(Value, NULL, 0);
        // Floor the interval: suspending ~20 threads perturbs the guest, and
        // sub-second sampling drowned the log without adding coverage in
        // testing (the sampler itself went quiet at high rates).
        if(Parsed >= 500)
            IntervalMs = Parsed;
    }

    const LONG MyGeneration = g_EmuThreadSamplerGeneration;
    for(;;)
    {
        Sleep(IntervalMs);

        // Each loop thread belongs to a generation; the watchdog bumps the
        // generation when a capture wedges, so this (or any stale) loop exits
        // and a fresh one takes over with the wedging thread skip-listed.
        if(g_EmuThreadSamplerGeneration != MyGeneration ||
           g_EmuThreadSamplerDisabled != 0)
        {
            printf("THREADS| sampler loop exiting (generation superseded).\n");
            fflush(stdout);
            return 0;
        }

        // A fault anywhere in the capture must not take the sampler down
        // permanently -- log it once and keep sampling.
        static volatile LONG Failures = 0;
        __try
        {
            EmuThreadSampleAll();
        }
        __except(EXCEPTION_EXECUTE_HANDLER)
        {
            if(InterlockedIncrement(&Failures) == 1)
                printf("THREADS| sampler pass faulted (0x%08lX); continuing.\n",
                       (ULONG)GetExceptionCode());
            fflush(stdout);
        }
    }
}

// The capture watchdog: a Win32 suspension/context call inside a capture can
// block forever when it catches a thread mid-transition (observed wedging the
// sampler on one title's thread set). The sampler loop itself cannot be
// interrupted, but the VICTIM it holds suspended can: the capture publishes
// the handle, the tid, and a per-capture sequence number; if the same capture
// is still in flight ~1.5 s later, the watchdog resumes the victim, adds the
// wedging tid to the skip list, supersedes the wedged loop with a fresh one
// (the wedged thread stays parked harmlessly in its syscall), and keeps
// watching. A resume of a not-yet-suspended thread is a no-op, so this is
// safe whichever call blocked. Sampling gives up after the skip list fills.
static DWORD WINAPI EmuThreadSamplerWatchdog(LPVOID)
{
    HANDLE LastVictim = NULL;
    LONG LastSeq = 0;
    ULONG StuckChecks = 0;

    for(;;)
    {
        Sleep(250);

        const HANDLE Victim = g_EmuThreadSampleVictim;
        const LONG Seq = g_EmuThreadSampleCaptureSeq;
        if(Victim == NULL || Victim != LastVictim || Seq != LastSeq)
        {
            LastVictim = Victim;
            LastSeq = Seq;
            StuckChecks = 0;
            continue;
        }

        if(++StuckChecks < 6)
            continue;

        const DWORD WedgedTid = g_EmuThreadSampleVictimTid;
        ResumeThread(Victim);

        const LONG Count = g_EmuThreadSampleSkipCount;
        if(Count < (LONG)(sizeof(g_EmuThreadSampleSkip) /
                          sizeof(g_EmuThreadSampleSkip[0])))
        {
            g_EmuThreadSampleSkip[Count] = WedgedTid;
            InterlockedIncrement(&g_EmuThreadSampleSkipCount);
            printf("THREADS| sampler wedged on tid 0x%.08lX; victim resumed, "
                   "thread skip-listed, restarting sampler loop.\n",
                   (ULONG)WedgedTid);
            fflush(stdout);

            InterlockedIncrement(&g_EmuThreadSamplerGeneration);
            CreateThread(NULL, 0, EmuThreadSamplerThread, NULL, 0, NULL);
        }
        else
        {
            InterlockedExchange(&g_EmuThreadSamplerDisabled, 1);
            InterlockedIncrement(&g_EmuThreadSamplerGeneration);
            printf("THREADS| skip list full; sampler giving up.\n");
            fflush(stdout);
            return 0;
        }

        // Keep watching the replacement loop.
        LastVictim = NULL;
        LastSeq = 0;
        StuckChecks = 0;
    }
}

static void EmuStartThreadSampler()
{
    // Opt-in (CXBX_THREAD_SAMPLE_MS): suspending threads perturbs timing and
    // the print volume is high, so the sampler never runs by default.
    char Value[16] = { 0 };
    if(GetEnvironmentVariableA("CXBX_THREAD_SAMPLE_MS", Value, sizeof(Value)) == 0)
        return;

    if(InterlockedExchange(&g_EmuThreadSamplerStarted, 1) == 0)
    {
        printf("Emu (0x%lX): guest thread sampler started.\n", GetCurrentThreadId());
        fflush(stdout);
        CreateThread(NULL, 0, EmuThreadSamplerThread, NULL, 0, NULL);
        CreateThread(NULL, 0, EmuThreadSamplerWatchdog, NULL, 0, NULL);
    }
}

// Retail 5233 and 5849 inline deferred writes into the title. Recover the two
// arrays from the stores in the non-inline setters before installing HLE.
static void EmuLocateDeferredStates(const Xbe::Header* header, unsigned int build)
{
    const uint32 lower = header->dwBaseAddr;
    const uint32 upper = lower + header->dwSizeofImage;
    const auto* tex = static_cast<const uint08*>(EmuLocateFunction(
        reinterpret_cast<OOVPA*>(&IDirect3DDevice8_SetTextureState_TexCoordIndex_1_0_5849), lower, upper));
    const auto* cull = static_cast<const uint08*>(EmuLocateFunction(
        reinterpret_cast<OOVPA*>(&IDirect3DDevice8_SetRenderState_CullMode_1_0_5849), lower, upper));
    // mov [stage * 128 + TEXCOORDINDEX], ebx and mov [CULLMODE], ecx.
    if(!tex || !cull || tex[0x17] != 0x89 || tex[0x18] != 0x98 ||
       cull[0x29] != 0x89 || cull[0x2a] != 0x0d)
    {
        return;
    }
    uint32 texCoordIndex = 0;
    uint32 cullMode = 0;
    memcpy(&texCoordIndex, tex + 0x19, sizeof(texCoordIndex));
    memcpy(&cullMode, cull + 0x2b, sizeof(cullMode));
    constexpr uint32 textureWords = 4 * 32;
    constexpr uint32 fogEnable = 92;
    constexpr uint32 renderWords = 136 - fogEnable;
    const uint32 texture = texCoordIndex - 28 * 4;
    const uint32 render = cullMode - (147 - fogEnable) * 4;
    // The full render state array immediately follows the four texture
    // stages. Require both independent operands to agree before writing.
    if(texture < lower || render >= upper || (texture & 3) != 0 ||
       render < texture || render - texture != (textureWords + fogEnable) * 4 ||
       upper - render < renderWords * 4 || !EmuIsWritableHostRange(texture, textureWords * 4) ||
       !EmuIsWritableHostRange(render, renderWords * 4))
    {
        return;
    }
    XTL::EmuD3DDeferredTextureState = reinterpret_cast<DWORD*>(texture);
    XTL::EmuD3DDeferredRenderState = reinterpret_cast<DWORD*>(render);
    // Inline stage getters also see this storage. Seed the device defaults
    // directly so the guest never reads the HLE's unknown-state marker.
    for(unsigned int stage = 0; stage < 4; ++stage)
    {
        DWORD* state = XTL::EmuD3DDeferredTextureState + stage * 32;
        state[0] = state[1] = state[2] = XTL::D3DTADDRESS_WRAP;
        state[3] = state[4] = XTL::D3DTEXF_POINT;
        state[8] = 1; // max anisotropy
        state[12] = stage == 0 ? XTL::D3DTOP_MODULATE : XTL::D3DTOP_DISABLE;
        state[16] = stage == 0 ? XTL::D3DTOP_SELECTARG1 : XTL::D3DTOP_DISABLE;
        state[14] = state[18] = D3DTA_TEXTURE;
        state[13] = state[15] = state[17] = state[19] = state[20] = D3DTA_CURRENT;
        state[28] = stage; // texcoord index
    }
    // Inline GetRenderState reads these same words. Lighting, fog enable
    // and fog mode start at zero. Fog end and density default to 1.0f.
    XTL::EmuD3DDeferredRenderState[3] = 0x3f800000;
    XTL::EmuD3DDeferredRenderState[4] = 0x3f800000;
    XTL::EmuD3DDeferredRenderState[24] = 0x3f800000; // point size
    XTL::EmuD3DDeferredRenderState[25] = 0x3f800000; // minimum
    XTL::EmuD3DDeferredRenderState[28] = 0x3f800000; // constant attenuation
    XTL::EmuD3DDeferredRenderState[31] = 0x42800000; // maximum (64 pixels)
    printf("Emu (0x%lX): %u deferred states: texture=0x%08lX render=0x%08lX\n",
           GetCurrentThreadId(), build, texture, render);
}

// ******************************************************************
// * func: EmuInit
// ******************************************************************
extern "C" CXBXKRNL_API void NTAPI EmuInit(
    void* pTLSData,
    Xbe::TLS* pTLS,
    Xbe::LibraryVersion* pLibraryVersion,
    DebugMode DbgMode,
    char* szDebugFilename,
    Xbe::Header* pXbeHeader,
    uint32 dwXbeHeaderSize,
    void (*Entry)())
{
    g_pTLS = pTLS;
    g_pTLSData = pTLSData;

    // pXbeHeader points into the .cxbxplg section of the generated module,
    // i.e. into guest-visible address space that a self-relocating title (the
    // EvolutionX dashboard reloads its unpacked image over base..SizeOfImage)
    // may legally overwrite. Everything host-side reads the header through
    // g_pXbeHeader long after boot, so keep it on host storage the guest can
    // never reach.
    {
        Xbe::Header* HeaderCopy = (Xbe::Header*)malloc(dwXbeHeaderSize);
        if(HeaderCopy != NULL)
        {
            memcpy(HeaderCopy, pXbeHeader, dwXbeHeaderSize);
            pXbeHeader = HeaderCopy;
        }
    }
    g_pXbeHeader = pXbeHeader;

    // Fence off low guest address space before anything host-side (the CRT's
    // locale tables, heap segments, mapped views) squats in it. On hardware
    // everything from the image base up belongs to the title; here the OS
    // hands the lowest free 64 KiB region to whoever asks first (C_1252.NLS
    // was observed at 0x000E0000, inside the span the EvolutionX dashboard
    // re-allocates for its unpacked image). Reserve every free hole between
    // the module end and +16 MiB; the XBE-image alias path in
    // NtAllocateVirtualMemory commits guest requests out of this reservation.
    {
        ULONG FenceBase = pXbeHeader->dwBaseAddr + pXbeHeader->dwSizeofImage;
        FenceBase = (FenceBase + 0xFFFF) & ~0xFFFFul;
        const ULONG FenceEnd = pXbeHeader->dwBaseAddr + 0x01000000;

        for(ULONG Cursor = FenceBase; Cursor < FenceEnd;)
        {
            MEMORY_BASIC_INFORMATION Info;
            if(VirtualQuery((PVOID)Cursor, &Info, sizeof(Info)) == 0)
                break;

            ULONG RegionEnd = (ULONG)Info.BaseAddress + Info.RegionSize;
            ULONG PieceEnd = RegionEnd < FenceEnd ? RegionEnd : FenceEnd;

            if(Info.State == MEM_FREE)
            {
                ULONG PieceBase = (Cursor + 0xFFFF) & ~0xFFFFul;
                if(PieceBase < PieceEnd &&
                   VirtualAlloc((PVOID)PieceBase, PieceEnd - PieceBase,
                                MEM_RESERVE, PAGE_NOACCESS) == NULL)
                    printf("Emu (0x%X): guest-low fence: failed to reserve "
                           "0x%.08lX+0x%lX (0x%lX).\n",
                           GetCurrentThreadId(), PieceBase, PieceEnd - PieceBase,
                           GetLastError());
            }
            else if(Info.State != MEM_FREE && Info.Type != 0 && Cursor < FenceEnd)
            {
                printf("Emu (0x%X): guest-low fence: 0x%.08lX+0x%lX already "
                       "occupied (type=0x%lX state=0x%lX).\n",
                       GetCurrentThreadId(), Cursor, PieceEnd - Cursor,
                       (ULONG)Info.Type, (ULONG)Info.State);
            }

            Cursor = PieceEnd;
        }
    }

    // This process runs title code from here on: never persist configuration
    // from it at exit (see EmuShared::Cleanup).
    cxbx::platform::DisableSharedRuntimePersist();

    // For Unicode Conversions
    setlocale(LC_ALL, "English");

    // Back physical page 0 (64 KiB below the kernel image at 0x80010000) with
    // real memory. The XAPI USB stack keeps its device globals there and
    // touches them from inside KeRaiseIrqlToDpcLevel windows: on hardware
    // nothing can preempt that code, so it legitimately relies on the stack
    // below ESP staying intact -- but every trap-and-emulate fault makes the
    // host kernel scribble an EXCEPTION_RECORD+CONTEXT exactly there, and the
    // guest then consumes dispatch residue as data/code (KOF2002 jumped onto
    // its own stack this way after USB port enumeration). A real mapping means
    // those accesses never fault at all. No aliasing is lost: physical page 0
    // has no host-block backing, and the trap-decoded kernel-image shadow
    // starts at 0x80010000. Failure (no large-address space) falls back to the
    // trap path unchanged.
    {
        // Commit into the launcher's trap-fence reservation; fall back to a
        // fresh reserve+commit when launched without the fence.
        PVOID PhysPageZero = VirtualAlloc((LPVOID)0x80000000, 0x10000,
                                          MEM_COMMIT, PAGE_READWRITE);
        if(PhysPageZero == NULL)
            PhysPageZero = VirtualAlloc((LPVOID)0x80000000, 0x10000,
                                        MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        printf("Emu (0x%X): physical page-0 window at 0x80000000 %s.\n",
               GetCurrentThreadId(), PhysPageZero != NULL ? "mapped" : "unavailable (trap path)");
    }

    // ******************************************************************
    // * debug console allocation (if configured)
    // ******************************************************************
    if(DbgMode == DM_CONSOLE)
    {
        if(AllocConsole())
        {
            freopen("CONOUT$", "wt", stdout);

            SetConsoleTitle("cxbx : Kernel Debug Console");

            SetConsoleTextAttribute(GetStdHandle(STD_OUTPUT_HANDLE), FOREGROUND_GREEN | FOREGROUND_BLUE | FOREGROUND_RED);

            printf("Emu (0x%X): Debug console allocated (DM_CONSOLE).\n", GetCurrentThreadId());
        }
    }
    else if(DbgMode == DM_FILE)
    {
        FreeConsole();

        freopen(szDebugFilename, "a", stdout);

        printf("Emu (0x%X): Debug console allocated (DM_FILE).\n", GetCurrentThreadId());
    }
    else
    {
        FreeConsole();

        char buffer[16];

        if(GetConsoleTitle(buffer, 16) != NULL)
            freopen("nul", "w", stdout);
    }

    EmuConfigureLogFile();
    printf("--- cxbx runtime start ---\n");
    cxbx::trace::Initialize(stdout);

    if(g_hEmuVectoredExceptionHandler == NULL)
        g_hEmuVectoredExceptionHandler = AddVectoredExceptionHandler(1, EmuVectoredExceptionHandler);

    // Guest-RAM watchpoints (CXBX_WATCH_ADDR) arm as soon as the handler that
    // services their faults is registered; not-yet-committed pages defer and
    // re-arm from the fault path.
    EmuWatchInit();

    // Flash/BIOS aperture. The Xbox maps its 256 KiB flash at the top of the
    // address space, mirrored through 0xFF000000-0xFFFFFFFF; dashboards read
    // it directly (EvolutionX hashes it to name the running BIOS on screen).
    // Nothing backed it here, so that read faulted the host.
    EmuFlashInit();

    // Thread-EIP watchdog (opt-in via CXBX_FENCE_DUMP=<interval seconds>):
    // periodic snapshots of every thread's EIP so a stalled title's thread
    // landscape can be read. Started here, before FS emulation touches this
    // thread -- a bare CreateThread after the FS content-swap is armed hangs
    // the boot (the loader reads TEB fields the swap has repurposed).
    if(getenv("CXBX_FENCE_DUMP") != NULL)
        CreateThread(NULL, 0, EmuThreadEipWatchdog, NULL, 0, NULL);

    // ******************************************************************
    // * debug trace
    // ******************************************************************
    {
#ifdef _DEBUG_TRACE
        printf("Emu (0x%X): Debug Trace Enabled.\n", GetCurrentThreadId());

        printf("Emu (0x%X): EmuInit\n"
               "(\n"
               "   pTLSData            : 0x%.08X\n"
               "   pTLS                : 0x%.08X\n"
               "   pLibraryVersion     : 0x%.08X\n"
               "   DebugConsole        : 0x%.08X\n"
               "   DebugFilename       : \"%s\"\n"
               "   pXBEHeader          : 0x%.08X\n"
               "   pXBEHeaderSize      : 0x%.08X\n"
               "   Entry               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pTLSData, pTLS, pLibraryVersion, DbgMode, szDebugFilename, pXbeHeader, dwXbeHeaderSize, Entry);

#else
        printf("Emu (0x%X): Debug Trace Disabled.\n", GetCurrentThreadId());
#endif
    }

    // ******************************************************************
    // * Initialize current directory
    // ******************************************************************
    {
        char szBuffer[cxbx::platform::kSharedXbePathCapacity];

        cxbx::platform::GetSharedXbePath(szBuffer);

        char disc[cxbx::platform::kSharedXbePathCapacity];
        cxbx::platform::GetSharedDiscPath(disc);
        if(disc[0] && !cxbx::platform::mount_disc(disc, szBuffer))
        {
            EmuCleanup("Could not mount Xbox disc.\n");
        }

        SetCurrentDirectory(szBuffer);

        g_hCurDir = CreateFile(szBuffer, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);

        if(g_hCurDir == INVALID_HANDLE_VALUE)
            EmuCleanup("Could not map D:\\\n");
    }

    // ******************************************************************
    // * Initialize T:\ and U:\ directories
    // ******************************************************************
    {
        char szBuffer[260]{};
        cxbx::platform::GetSharedDataRoot(szBuffer);
        if(!szBuffer[0])
        {
            const DWORD length = GetModuleFileNameA(nullptr, szBuffer, sizeof(szBuffer));
            char* slash = strrchr(szBuffer, '\\');
            if(!length || length >= sizeof(szBuffer) || !slash)
            {
                EmuCleanup("Could not determine title storage root.");
                return;
            }
            *slash = '\0';
        }
        const size_t spot = strlen(szBuffer);
        if(spot + sizeof("\\CxbxCacheX\\12345678\\CACHE") > sizeof(szBuffer))
        {
            EmuCleanup("Title storage path is too long.");
            return;
        }

        Xbe::Certificate* pCertificate = (Xbe::Certificate*)pXbeHeader->dwCertificateAddr;

        // Create TData Directory
        {
            strcpy(&szBuffer[spot], "\\TDATA");

            CreateDirectory(szBuffer, NULL);

            sprintf(&szBuffer[spot + 6], "\\%08x", pCertificate->dwTitleId);

            CreateDirectory(szBuffer, NULL);

            g_hTDrive = CreateFile(szBuffer, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);

            if(g_hTDrive == INVALID_HANDLE_VALUE)
                EmuCleanup("Could not map T:\\\n");
        }

        // Create UData Directory
        {
            strcpy(&szBuffer[spot], "\\UDATA");

            CreateDirectory(szBuffer, NULL);

            sprintf(&szBuffer[spot + 6], "\\%08x", pCertificate->dwTitleId);

            CreateDirectory(szBuffer, NULL);

            g_hUDrive = CreateFile(szBuffer, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);

            if(g_hUDrive == INVALID_HANDLE_VALUE)
                EmuCleanup("Could not map U:\\\n");
        }

        // Create ZData Directory
        {
            strcpy(&szBuffer[spot], "\\CxbxCache");

            CreateDirectory(szBuffer, NULL);

            //* is it necessary to make this directory title unique?
            sprintf(&szBuffer[spot + 10], "\\%08x", pCertificate->dwTitleId);

            CreateDirectory(szBuffer, NULL);
            //*/

            g_hZDrive = CreateFile(szBuffer, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);

            if(g_hZDrive == INVALID_HANDLE_VALUE)
                EmuCleanup("Could not map Z:\\\n");

            strcat(szBuffer, "\\CACHE");
            CreateDirectory(szBuffer, NULL);
        }

        // Create the X: and Y: cache directories. On hardware X:, Y: and Z:
        // are separate per-title cache partitions that start out empty, so
        // each gets its own host directory: a title scanning x:\ for save or
        // cache containers must not see the XBE directory's content there
        // (Samurai Shodown V's save-device scan loops forever on the phantom
        // "data" entry otherwise).
        {
            strcpy(&szBuffer[spot], "\\CxbxCacheX");

            CreateDirectory(szBuffer, NULL);

            sprintf(&szBuffer[spot + 11], "\\%08x", pCertificate->dwTitleId);

            CreateDirectory(szBuffer, NULL);

            g_hXDrive = CreateFile(szBuffer, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);

            if(g_hXDrive == INVALID_HANDLE_VALUE)
                EmuCleanup("Could not map X:\\\n");
        }

        {
            strcpy(&szBuffer[spot], "\\CxbxCacheY");

            CreateDirectory(szBuffer, NULL);

            sprintf(&szBuffer[spot + 11], "\\%08x", pCertificate->dwTitleId);

            CreateDirectory(szBuffer, NULL);

            g_hYDrive = CreateFile(szBuffer, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);

            if(g_hYDrive == INVALID_HANDLE_VALUE)
                EmuCleanup("Could not map Y:\\\n");
        }
    }

    // ******************************************************************
    // * Initialize OpenXDK emulation
    // ******************************************************************
    if(pLibraryVersion == 0)
        printf("Emu (0x%X): Detected OpenXDK application...\n", GetCurrentThreadId());

    // ******************************************************************
    // * Initialize Microsoft XDK emulation
    // ******************************************************************
    bool soulCalibur = false;
    if(pLibraryVersion != 0)
    {
        printf("Emu (0x%X): Detected Microsoft XDK application...\n", GetCurrentThreadId());

        // Samurai Shodown V and King of Fighters 2002 submit raw NV2A commands
        // through inlined LTCG code. Their XNET consumers require native startup
        // objects. Keep these defaults local to this guest and overridable.
        // The PE still covers the guest certificate at this point. Use the
        // saved XBE header, as for the launch-data page.
        const uint32 certificateOffset = pXbeHeader->dwCertificateAddr - pXbeHeader->dwBaseAddr;
        uint32 titleId = 0;
        if(pXbeHeader->dwCertificateAddr >= pXbeHeader->dwBaseAddr &&
           certificateOffset <= dwXbeHeaderSize &&
           sizeof(Xbe::Certificate) <= dwXbeHeaderSize - certificateOffset)
        {
            memcpy(&titleId, reinterpret_cast<const BYTE*>(pXbeHeader) + certificateOffset + offsetof(Xbe::Certificate, dwTitleId),
                   sizeof(titleId));
        }
        const bool profilesEnabled = GetEnvironmentVariableA("CXBX_NO_TITLE_PROFILE", nullptr, 0) == 0;
        const bool snkProfile = profilesEnabled && (titleId == 0x534E0004u || titleId == 0x534E0006u);
        // Underground submits commands through native CDevice::KickOff. The
        // device, deferred state and command stream must all belong to the guest.
        const bool underground = profilesEnabled && titleId == 0x45410047u;
        soulCalibur = profilesEnabled && titleId == 0x4E4D0003u;
        g_EmuSoulCaliburProfile = soulCalibur;
        const bool whiteOut = profilesEnabled && titleId == cxbx::titles::WhiteOut;
        // Burnout 3 allocates its push buffer after the low RAM window fills.
        // Native D3D submits the low 28 bits of that allocation to PFIFO.
        const bool burnout3 = profilesEnabled && titleId == cxbx::titles::Burnout3;
        // Native XMV schedules frames against the display ISR's field count.
        g_EmuNativeVblank = burnout3;
        g_EmuViewportScaleBakedIn = soulCalibur || whiteOut || burnout3;
        g_EmuUseContiguousAlias = soulCalibur || whiteOut || burnout3;
        if(soulCalibur && !GetEnvironmentVariableA("CXBX_SUSPEND_LOGICAL", nullptr, 0))
        {
            SetEnvironmentVariableA("CXBX_SUSPEND_LOGICAL", "1");
        }
        const bool nativeGpu = underground || soulCalibur || whiteOut || burnout3;
        const bool nativeD3D = (snkProfile && titleId == 0x534E0006u) || nativeGpu;
        char gpu[8] = {};
        g_EmuNv2aGpuEnabled =
            GetEnvironmentVariableA("CXBX_NV2A_GPU", gpu, sizeof(gpu)) ? gpu[0] == '1' : nativeGpu;
        const char* skip = getenv("CXBX_HLE_SKIP");
        if((snkProfile || nativeD3D) && GetEnvironmentVariableA("CXBX_NV2A_RASTER", nullptr, 0) == 0)
        {
            g_bEmuNv2aRaster = true;
            g_bEmuNv2aRasterChecked = true;
        }

        // Install the pattern-scanned bootstraps BEFORE the HLE pass: the OOVPA
        // engine overwrites located functions' prologues (e.g. D3DDevice_Swap,
        // whose first bytes carry the D3D__pDevice address the CDX bootstrap
        // extracts), which destroys the signatures these scans look for.
        EmuInstallNestopiaX13Bootstrap(pXbeHeader);
        EmuInstallFceultraBootstrap(pXbeHeader);
        EmuInstallDsoundDspMailboxPatch(pXbeHeader, soulCalibur);
        EmuInstallCdxLaunchBootstrap(pXbeHeader, nativeD3D || (skip && strstr(skip, "D3D8")));
        EmuInstallDsoundApuAccountingPatch(pXbeHeader);
        EmuInstallDsoundApuContextReleasePatch(pXbeHeader);
        EmuInstallDsoundApuDestructorPatch(pXbeHeader);
        EmuInstallXapiRdtscQpcPatch(pXbeHeader);
        EmuInstallAutoBootLaunchData(pXbeHeader);
        EmuInstallCallTrace(pXbeHeader); // opt-in, last: displaces prologues

        bool nativeOnlineStartup = snkProfile;
        uint32 dwLibraryVersions = pXbeHeader->dwLibraryVersions;
        uint32 dwHLEEntries = HLEDataBaseSize / sizeof(HLEData);

        uint32 LastUnResolvedXRefs = UnResolvedXRefs + 1;
        uint32 OrigUnResolvedXRefs = UnResolvedXRefs;

        for(int p = 0; UnResolvedXRefs < LastUnResolvedXRefs; p++)
        {
            printf("Emu (0x%X): Beginning HLE Pass %d...\n", GetCurrentThreadId(), p);

            LastUnResolvedXRefs = UnResolvedXRefs;

            bool bFoundD3D = false;
            for(uint32 v = 0; v < dwLibraryVersions; v++)
            {
                uint16 MajorVersion = pLibraryVersion[v].wMajorVersion;
                uint16 MinorVersion = pLibraryVersion[v].wMinorVersion;
                uint16 BuildVersion = pLibraryVersion[v].wBuildVersion;

                char szLibraryName[9] = { 0 };

                for(uint32 c = 0; c < 8; c++)
                    szLibraryName[c] = pLibraryVersion[v].szName[c];

                printf("Emu (0x%X): Locating HLE Information for %s %d.%d.%d...", GetCurrentThreadId(), szLibraryName, MajorVersion, MinorVersion, BuildVersion);

                // TODO: HACK: These libraries are packed into one database
                if(strcmp(szLibraryName, "D3DX8") == 0)
                    strcpy(szLibraryName, "D3D8");

                if(strcmp(szLibraryName, "D3D8") == 0)
                {
                    if(bFoundD3D)
                    {
                        printf("Redundant\n");
                        continue;
                    }

                    bFoundD3D = true;
                }

                bool found = false;

                // CXBX_HLE_SKIP holds a comma-separated library list (e.g.
                // "DSOUND" or "DSOUND,XGRAPHC") whose HLE tables are NOT
                // installed, leaving the guest library to run natively.
                // A partially-hooked library is often worse than an unhooked
                // one: an HLE'd create hands out an emulator-owned object and
                // the first un-hooked guest method that receives it faults.
                // The native XOnlineStartup consumer uses the stack object
                // created by XNetStartup. The HLE startup stubs do not own one.
                const bool secureOnline = BuildVersion == 5849 && strcmp(szLibraryName, "XONLINES") == 0;
                if(secureOnline && bXRefFirstPass && !nativeOnlineStartup)
                {
                    nativeOnlineStartup = EmuLocateFunction(
                        reinterpret_cast<OOVPA*>(&XOnlineStartup_1_0_5849),
                        pXbeHeader->dwBaseAddr, pXbeHeader->dwBaseAddr + pXbeHeader->dwSizeofImage) != nullptr;
                }
                const bool nativeNetwork = secureOnline && nativeOnlineStartup;
                // D3DX8 also installs D3D8 wrappers. For KOF 2002 the
                // constant setters must enqueue matrices alongside the draws
                // that use them, before later submissions change the matrix.
                const bool nativeGraphics = nativeD3D && (!snkProfile || BuildVersion == 5849) &&
                                            strcmp(szLibraryName, "D3D8") == 0;
                const bool skipped_by_env = skip && strstr(skip, szLibraryName);

                for(uint32 d = 0; d < dwHLEEntries && !skipped_by_env && !nativeNetwork && !nativeGraphics; d++)
                {
                    if(BuildVersion != HLEDataBase[d].BuildVersion || MinorVersion != HLEDataBase[d].MinorVersion || MajorVersion != HLEDataBase[d].MajorVersion || strcmp(szLibraryName, HLEDataBase[d].Library) != 0)
                        continue;

                    found = true;

                    printf("Found\n");

                    if(bXRefFirstPass && (BuildVersion == 5233 || BuildVersion == 5849) &&
                       strcmp(szLibraryName, "D3D8") == 0 &&
                       !XTL::EmuD3DDeferredTextureState && !XTL::EmuD3DDeferredRenderState)
                    {
                        EmuLocateDeferredStates(pXbeHeader, BuildVersion);
                    }

                    // XDK 5455 moved the process-heap operands relative to
                    // the older XapiInitProcess bodies. Capture them before
                    // EmuInstallWrappers overwrites the function prologue.
                    if(bXRefFirstPass &&
                       strcmp("XAPILIB", szLibraryName) == 0 &&
                       MajorVersion == 1 &&
                       MinorVersion == 0 &&
                       BuildVersion == 5455)
                    {
                        const uint32 lower = pXbeHeader->dwBaseAddr;
                        const uint32 upper =
                            pXbeHeader->dwBaseAddr +
                            pXbeHeader->dwSizeofImage;
                        uint08* pFunc = (uint08*)EmuLocateFunction(
                            (OOVPA*)&XapiInitProcess_1_0_5455,
                            lower,
                            upper);

                        if(pFunc != NULL &&
                           pFunc[0x49] == 0xE8 &&
                           pFunc[0x50] == 0xA3)
                        {
                            const int32 rtlCreateHeapRelative =
                                *(const int32*)(pFunc + 0x4A);
                            XTL::g_pRtlCreateHeap =
                                (XTL::pfRtlCreateHeap)(pFunc +
                                                       0x4E +
                                                       rtlCreateHeapRelative);
                            XTL::EmuXapiProcessHeap =
                                *(PVOID**)(pFunc + 0x51);

                            printf(
                                "Emu (0x%X): 0x%.08X -> "
                                "EmuXapiProcessHeap\n",
                                GetCurrentThreadId(),
                                XTL::EmuXapiProcessHeap);
                            printf(
                                "Emu (0x%X): 0x%.08X -> RtlCreateHeap\n",
                                GetCurrentThreadId(),
                                XTL::g_pRtlCreateHeap);
                        }
                        else
                        {
                            XTL::EmuXapiProcessHeap = NULL;
                            XTL::g_pRtlCreateHeap = NULL;
                            EmuWarning(
                                "XDK 5455 XapiInitProcess operands "
                                "were not found!");
                        }
                    }

                    EmuInstallWrappers(HLEDataBase[d].OovpaTable, HLEDataBase[d].OovpaTableSize,
                                       Entry, pXbeHeader, whiteOut);
                }

                if(skipped_by_env)
                {
                    printf("Skipped (CXBX_HLE_SKIP)\n");
                }
                else if(nativeNetwork)
                {
                    printf("Skipped (native network startup)\n");
                }
                else if(nativeGraphics)
                {
                    printf("Skipped (native D3D submission)\n");
                }
                else if(!found)
                {
                    printf("Skipped\n");
                }

                if(bXRefFirstPass)
                {
                    if(strcmp("XAPILIB", szLibraryName) == 0 && MajorVersion == 1 && MinorVersion == 0 && (BuildVersion == 3911 || BuildVersion == 4034 || BuildVersion == 4134 || BuildVersion == 4361 || BuildVersion == 4627))
                    {
                        uint32 lower = pXbeHeader->dwBaseAddr;
                        uint32 upper = pXbeHeader->dwBaseAddr + pXbeHeader->dwSizeofImage;

                        // ******************************************************************
                        // * Locate XapiProcessHeap
                        // ******************************************************************
                        {
                            void* pFunc = 0;

                            if(BuildVersion >= 4361)
                                pFunc = EmuLocateFunction((OOVPA*)&XapiInitProcess_1_0_4361, lower, upper);
                            else // 3911, 4034, 4134
                                pFunc = EmuLocateFunction((OOVPA*)&XapiInitProcess_1_0_3911, lower, upper);

                            if(pFunc != 0)
                            {
                                XTL::EmuXapiProcessHeap = *(PVOID**)((uint32)pFunc + 0x3E);

                                XTL::g_pRtlCreateHeap = *(XTL::pfRtlCreateHeap*)((uint32)pFunc + 0x37);
                                XTL::g_pRtlCreateHeap = (XTL::pfRtlCreateHeap)((uint32)pFunc + (uint32)XTL::g_pRtlCreateHeap + 0x37 + 0x04);

                                printf("Emu (0x%X): 0x%.08X -> EmuXapiProcessHeap\n", GetCurrentThreadId(), XTL::EmuXapiProcessHeap);
                                printf("Emu (0x%X): 0x%.08X -> RtlCreateHeap\n", GetCurrentThreadId(), XTL::g_pRtlCreateHeap);
                            }
                        }
                    }
                    else if(strcmp("D3D8", szLibraryName) == 0 && MajorVersion == 1 && MinorVersion == 0 && (BuildVersion == 4134 || BuildVersion == 4361 || BuildVersion == 4627))
                    {
                        uint32 lower = pXbeHeader->dwBaseAddr;
                        uint32 upper = pXbeHeader->dwBaseAddr + pXbeHeader->dwSizeofImage;

                        void* pFunc = EmuLocateFunction(
                            BuildVersion == 4627
                                ? (OOVPA*)&IDirect3DDevice8_SetRenderState_CullMode_1_0_4627
                                : (OOVPA*)&IDirect3DDevice8_SetRenderState_CullMode_1_0_4134,
                            lower, upper);

                        // ******************************************************************
                        // * Locate D3DDeferredRenderState
                        // ******************************************************************
                        if(pFunc != 0 && (BuildVersion == 4134 || BuildVersion == 4361 || BuildVersion == 4627))
                        {
                            if(BuildVersion == 4134)
                                XTL::EmuD3DDeferredRenderState = (DWORD*)(*(DWORD*)((uint32)pFunc + 0x2B) - 0x248 + 82 * 4); // TODO: Verify
                            else if(BuildVersion == 4361)
                                XTL::EmuD3DDeferredRenderState = (DWORD*)(*(DWORD*)((uint32)pFunc + 0x2B) - 0x200 + 82 * 4);
                            else if(BuildVersion == 4627)
                                XTL::EmuD3DDeferredRenderState =
                                    (DWORD*)(*(DWORD*)((uint32)pFunc + 0x2B) - 0x27C);

                            for(int v = 0; v < 146; v++)
                                XTL::EmuD3DDeferredRenderState[v] = X_D3DRS_UNK;

                            printf("Emu (0x%X): 0x%.08X -> EmuD3DDeferredRenderState\n", GetCurrentThreadId(), XTL::EmuD3DDeferredRenderState);
                        }
                        else
                        {
                            XTL::EmuD3DDeferredRenderState = 0;
                            EmuWarning("EmuD3DDeferredRenderState was not found!");
                        }

                        // ******************************************************************
                        // * Locate D3DDeferredTextureState
                        // ******************************************************************
                        {
                            if(BuildVersion == 4134)
                                pFunc = EmuLocateFunction((OOVPA*)&IDirect3DDevice8_SetTextureState_TexCoordIndex_1_0_4134, lower, upper);
                            else if(BuildVersion == 4361)
                                pFunc = EmuLocateFunction((OOVPA*)&IDirect3DDevice8_SetTextureState_TexCoordIndex_1_0_4361, lower, upper);
                            else if(BuildVersion == 4627)
                                pFunc = EmuLocateFunction((OOVPA*)&IDirect3DDevice8_SetTextureState_TexCoordIndex_1_0_4627, lower, upper);

                            if(pFunc != 0)
                            {
                                if(BuildVersion == 4134)
                                    XTL::EmuD3DDeferredTextureState = (DWORD*)(*(DWORD*)((uint32)pFunc + 0x18) - 0x70);
                                else
                                    XTL::EmuD3DDeferredTextureState = (DWORD*)(*(DWORD*)((uint32)pFunc + 0x19) - 0x70);

                                for(int v = 0; v < 32 * 4; v++)
                                    XTL::EmuD3DDeferredTextureState[v] = X_D3DTSS_UNK;

                                printf("Emu (0x%X): 0x%.08X -> EmuD3DDeferredTextureState\n", GetCurrentThreadId(), XTL::EmuD3DDeferredTextureState);
                            }
                            else
                            {
                                XTL::EmuD3DDeferredTextureState = 0;
                                EmuWarning("EmuD3DDeferredTextureState was not found!");
                            }
                        }
                    }
                }
            }

            bXRefFirstPass = false;
        }

        // ******************************************************************
        // * Display XRef Summary
        // ******************************************************************
        printf("Emu (0x%X): Resolved %d cross reference(s)\n", GetCurrentThreadId(), OrigUnResolvedXRefs - UnResolvedXRefs);
    }

    // The fake kernel PE image at 0x80010000 is title-agnostic: OpenXDK-style
    // titles that link no XDK libraries (e.g. the EvolutionX dashboard) parse
    // the kernel image at startup just like XDK soft-mod titles do.
    EmuInstallFakeKernelImage();

    // ******************************************************************
    // * Initialize FS Emulation
    // ******************************************************************
    {
        printf("Emu (0x%X): Initializing FS emulation.\n", GetCurrentThreadId());

        EmuInitFS();

        printf("Emu (0x%X): Generating initial FS state.\n", GetCurrentThreadId());

        EmuGenerateFS(pTLS, pTLSData);

        printf("Emu (0x%X): FS emulation initialized.\n", GetCurrentThreadId());
    }

    // CRC32 trace breakpoint (opt-in): install an int3 at a guest hash
    // function to capture the exact strings the title feeds to CRC32. The
    // exception handler logs each call and re-installs the breakpoint.
    // CXBX_CRC_TRACE holds the guest VA in hex; a value that is not a guest
    // address selects the Turok .tre hash function at 0x000267B0.
    if(getenv("CXBX_CRC_TRACE") != NULL)
    {
        uint32 Addr = strtoul(getenv("CXBX_CRC_TRACE"), NULL, 16);
        if(Addr < 0x00010000 || Addr >= 0x10000000)
            Addr = 0x000267B0;

        g_Crc32OrigByte = *(uint8_t*)Addr;
        g_Crc32BpAddr = Addr;

        // CXBX_CRC_DELAY=<ms>: arm later (via the timer-DPC thread) so a
        // hot-at-boot hook doesn't single-step the title to a crawl before
        // the interesting phase is reached.
        const char* DelayValue = getenv("CXBX_CRC_DELAY");
        if(DelayValue != NULL)
        {
            g_Crc32ArmAtTick = GetTickCount64() + strtoul(DelayValue, NULL, 10);
            printf("Emu (0x%X): CRC32 trace breakpoint at 0x%.08X armed in %s ms.\n",
                   GetCurrentThreadId(), Addr, DelayValue);
        }
        else
        {
            *(uint8_t*)Addr = 0xCC;
            printf("Emu (0x%X): CRC32 trace breakpoint installed at 0x%.08X (orig byte 0x%02X).\n",
                   GetCurrentThreadId(), Addr, g_Crc32OrigByte);
        }
    }

    // Initialize the host XInput backend before the guest thread starts.
    // LoadLibrary/GetProcAddress inside the host XInput DLLs uses CRT
    // synchronization whose C++ throws have no catch frame across the
    // patched-call/FS-swap boundary; doing it here (on the init thread,
    // before FS-swap is active) avoids that entirely.
    {
        bool ok = HostInput::Initialize();
        printf("Emu (0x%X): Host XInput backend %s.\n",
               GetCurrentThreadId(), ok ? "initialized" : "unavailable");
    }

    printf("Emu (0x%X): Initializing Direct3D.\n", GetCurrentThreadId());

    XTL::EmuD3DInit(pXbeHeader, dwXbeHeaderSize);

    // Low-level AC97 DMA delivery is opt-in (CXBX_AC97_DMA). HLE DirectSound
    // titles do not program this device, and creating an unnecessary worker at
    // guest entry can perturb their startup ordering.
    EmuAciStartDmaThread();
    EmuApuStartVoiceThread(soulCalibur || EmuIsNestopiaX13(pXbeHeader));
    EmuStartTimerDpcThread();

    printf("Emu (0x%X): Initial thread starting.\n", GetCurrentThreadId());

    g_EmuInitialThreadId = GetCurrentThreadId();

    // The generated PE header overlaps the hardware XBE-header address. Keep
    // the PE fields needed by the Windows loader intact (in particular its
    // data-directory count), while exposing the XBE fields used by native XAPI.
    // Section metadata lives in a relocated shadow because the original XBE
    // section table overlaps the generated PE section table.
    {
        Xbe::Header* MemXbeHeader = (Xbe::Header*)0x00010000;
        const uint32 HeaderBase = pXbeHeader->dwBaseAddr;
        const uint32 SectionOffset = pXbeHeader->dwSectionHeadersAddr - HeaderBase;
        const uint32 SectionBytes = pXbeHeader->dwSections * sizeof(Xbe::SectionHeader);
        DWORD old_protection = 0;

        if(HeaderBase != 0x00010000 || SectionOffset > dwXbeHeaderSize ||
           SectionBytes > dwXbeHeaderSize - SectionOffset)
            EmuCleanup("Invalid XBE section metadata");

        uint08* HeaderShadow = (uint08*)VirtualAlloc(NULL, dwXbeHeaderSize,
                                                     MEM_RESERVE | MEM_COMMIT,
                                                     PAGE_READWRITE);
        if(HeaderShadow == NULL ||
           !VirtualProtect(MemXbeHeader, 0x1000, PAGE_READWRITE, &old_protection))
            EmuCleanup("Could not restore the guest XBE header view");

        memcpy(HeaderShadow, pXbeHeader, dwXbeHeaderSize);
        Xbe::SectionHeader* ShadowSections =
            (Xbe::SectionHeader*)(HeaderShadow + SectionOffset);

        for(uint32 i = 0; i < pXbeHeader->dwSections; i++)
        {
            uint32* HeaderPointers[] = {
                &ShadowSections[i].dwSectionNameAddr,
                &ShadowSections[i].dwHeadSharedRefCountAddr,
                &ShadowSections[i].dwTailSharedRefCountAddr,
            };
            for(uint32 p = 0; p < sizeof(HeaderPointers) / sizeof(HeaderPointers[0]); p++)
            {
                const uint32 Address = *HeaderPointers[p];
                if(Address >= HeaderBase && Address - HeaderBase < dwXbeHeaderSize)
                    *HeaderPointers[p] = (uint32)(HeaderShadow + (Address - HeaderBase));
            }
        }

        MemXbeHeader->dwSizeofHeaders = pXbeHeader->dwSizeofHeaders;
        MemXbeHeader->dwCertificateAddr = pXbeHeader->dwCertificateAddr;
        MemXbeHeader->dwSections = pXbeHeader->dwSections;
        MemXbeHeader->dwSectionHeadersAddr = (uint32)ShadowSections;
        MemXbeHeader->dwPeHeapReserve = pXbeHeader->dwPeHeapReserve;
        MemXbeHeader->dwPeHeapCommit = pXbeHeader->dwPeHeapCommit;
        memcpy(&MemXbeHeader->dwInitFlags, &pXbeHeader->dwInitFlags,
               sizeof(pXbeHeader->dwInitFlags));

        const uint32 CertificateOffset = pXbeHeader->dwCertificateAddr - HeaderBase;
        if(CertificateOffset > dwXbeHeaderSize ||
           sizeof(Xbe::Certificate) > dwXbeHeaderSize - CertificateOffset)
            EmuCleanup("Invalid XBE certificate metadata");
        memcpy((void*)pXbeHeader->dwCertificateAddr,
               (uint08*)pXbeHeader + CertificateOffset, sizeof(Xbe::Certificate));
    }

    // Stash the pristine PE header bytes of the running exe so host thread
    // creation keeps working after a self-relocating title overwrites the
    // header page with its XBE header (see EmuRepairHostPeHeader).
    memcpy(g_EmuHostPeHeaderStash, (void*)pXbeHeader->dwBaseAddr, 0x104);
    g_EmuHostPeHeaderBase = pXbeHeader->dwBaseAddr;

    // ******************************************************************
    // * Entry Point
    // ******************************************************************
    EmuStartThreadSampler();

    __try
    {
        EmuSwapFS(); // XBox FS

        // _USE_XGMATH Disabled in mesh :[
        // halo : dword_0_2E2D18
        //_asm int 3

        Entry();

        EmuSwapFS(); // Win2k/XP FS
    }
    __except(EmuException(GetExceptionInformation()))
    {
        printf("Emu: WARNING!! Problem with ExceptionFilter\n");
    }

    printf("Emu (0x%X): Initial thread ended.\n", GetCurrentThreadId());

    fflush(stdout);

    EmuCleanThread();

    return;
}

// ******************************************************************
// * func: EmuWarning
// ******************************************************************
extern "C" CXBXKRNL_API void NTAPI EmuWarning(const char* szWarningMessage, ...)
{
    // Runtime-gated: CXBX_WARN=1 enables warnings without a rebuild
    // (_DEBUG_WARNINGS builds force them on).
    static int s_WarningsEnabled = -1;
    if(s_WarningsEnabled < 0)
    {
#ifdef _DEBUG_WARNINGS
        s_WarningsEnabled = 1;
#else
        const char* enable = getenv("CXBX_WARN");
        s_WarningsEnabled = (enable != NULL && *enable != '0') ? 1 : 0;
#endif
    }

    if(!s_WarningsEnabled || szWarningMessage == NULL)
    {
        return;
    }

    char szBuffer[512];
    const int prefixLength = snprintf(szBuffer, sizeof(szBuffer),
                                      "Emu (0x%lX): *WARNING* -> ", GetCurrentThreadId());
    if(prefixLength < 0)
    {
        return;
    }

    va_list argp;
    va_start(argp, szWarningMessage);
    const size_t messageOffset = static_cast<size_t>(prefixLength) < sizeof(szBuffer)
                                     ? static_cast<size_t>(prefixLength)
                                     : sizeof(szBuffer) - 1;
    vsnprintf(szBuffer + messageOffset, sizeof(szBuffer) - messageOffset,
              szWarningMessage, argp);
    va_end(argp);

    printf("%s\n", szBuffer);
    fflush(stdout);
}

// ******************************************************************
// * func: EmuCleanup
// ******************************************************************
extern "C" CXBXKRNL_API void NTAPI EmuCleanup(const char* szErrorMessage, ...)
{
    // ******************************************************************
    // * Print out ErrorMessage (if exists)
    // ******************************************************************
    if(szErrorMessage != NULL)
    {
        char szBuffer[512];
        const int prefixLength = snprintf(szBuffer, sizeof(szBuffer),
                                          "Emu (0x%lX): Recieved Fatal Message -> \n\n",
                                          GetCurrentThreadId());

        if(prefixLength >= 0)
        {
            va_list argp;
            va_start(argp, szErrorMessage);
            const size_t messageOffset = static_cast<size_t>(prefixLength) < sizeof(szBuffer)
                                             ? static_cast<size_t>(prefixLength)
                                             : sizeof(szBuffer) - 1;
            vsnprintf(szBuffer + messageOffset, sizeof(szBuffer) - messageOffset,
                      szErrorMessage, argp);
            va_end(argp);

            printf("%s\n", szBuffer);

            char szLogFile[260];
            if(!EmuGetLogFile(szLogFile, sizeof(szLogFile)))
            {
                MessageBox(NULL, szBuffer, "cxbxkrnl", MB_OK | MB_ICONEXCLAMATION);
            }
        }
    }

    EmuNv2aDumpMethodStats("cleanup");

    printf("cxbxkrnl: Terminating Process\n");
    cxbx::trace::Shutdown();
    fflush(stdout);

    // ******************************************************************
    // * Cleanup debug output
    // ******************************************************************
    {
        FreeConsole();

        char buffer[16];

        if(GetConsoleTitle(buffer, 16) != NULL)
            freopen("nul", "w", stdout);
    }

    TerminateProcess(GetCurrentProcess(), 0);

    return;
}

// ******************************************************************
// * func: EmuPanic
// ******************************************************************
extern "C" CXBXKRNL_API void NTAPI EmuPanic()
{
    if(EmuIsXboxFS())
        EmuSwapFS(); // Win2k/XP FS

    printf("Emu (0x%X): EmuPanic()\n", GetCurrentThreadId());

    EmuCleanup("Kernel Panic!");

    EmuSwapFS(); // XBox FS
}

// ******************************************************************
// * func: EmuInstallWrapper
// ******************************************************************
inline void EmuInstallWrapper(void* FunctionAddr, void* WrapperAddr)
{
    uint08* FuncBytes = (uint08*)FunctionAddr;

    *(uint08*)&FuncBytes[0] = 0xE9;
    *(uint32*)&FuncBytes[1] = (uint32)WrapperAddr - (uint32)FunctionAddr - 5;
}

static const uint32 EmuNestopiaX13DSoundApuHeapUsedPointer = 0x00197048;
static const uint32 EmuNestopiaX13DSoundApuHeapCommittedPointer = 0x0019704C;
static const uint32 EmuNestopiaX13DSoundApuHeapUsedCounter = 0x001968DC;
static const uint32 EmuNestopiaX13DSoundApuHeapCommittedCounter = 0x001968D8;

static void EmuInstallNestopiaX13DSoundCounters(bool ResetCounters)
{
    if(ResetCounters)
    {
        *(uint32*)EmuNestopiaX13DSoundApuHeapUsedCounter = 0;
        *(uint32*)EmuNestopiaX13DSoundApuHeapCommittedCounter = 0;
    }

    *(uint32*)EmuNestopiaX13DSoundApuHeapUsedPointer = EmuNestopiaX13DSoundApuHeapUsedCounter;
    *(uint32*)EmuNestopiaX13DSoundApuHeapCommittedPointer = EmuNestopiaX13DSoundApuHeapCommittedCounter;
}

static VOID WINAPI EmuNestopiaX13XapiInitProcess()
{
    EmuSwapFS(); // Win2k/XP FS

    printf("Emu (0x%lX): NestopiaX 1.3 XapiInitProcess skipped.\n", GetCurrentThreadId());

    EmuInstallNestopiaX13DSoundCounters(true);

    EmuSwapFS(); // XBox FS
}

// Optionally seed the kernel LaunchDataPage so a homebrew emulator auto-boots a
// ROM instead of stalling at its menu for controller input we can't supply
// headless. The value comes from CXBX_AUTOBOOT_ROM. Emulator frontends commonly
// expect a filename such as "Battle.nes" and resolve it against their configured
// ROM directory. FCEUltra/z26x/etc. read this in XGetCustomLaunchData via XGetLaunchInfo,
// which wants launch type LDT_TITLE (0) plus a CUSTOM_LAUNCH_DATA carrying magic
// 0xEE456777 and szFilename. Page layout is the XDK's LAUNCH_DATA_PAGE:
// Header.dwLaunchDataType at +0x000, Header.dwTitleId at +0x004, and the 3 KiB
// LaunchData blob at +0x400. XGetLaunchInfo validates the title ID for LDT_TITLE.
// CUSTOM_LAUNCH_DATA is { DWORD magic; char szFilename[300]; ... }.
static void EmuInstallAutoBootLaunchData(Xbe::Header* pXbeHeader)
{
    char rom[300] = { 0 };
    const DWORD romLength = GetEnvironmentVariableA("CXBX_AUTOBOOT_ROM", rom, sizeof(rom));
    if(romLength == 0 || romLength >= sizeof(rom) || rom[0] == '\0')
    {
        return;
    }

    if(pXbeHeader->dwCertificateAddr < pXbeHeader->dwBaseAddr)
    {
        return;
    }
    const uint32 certificateOffset =
        pXbeHeader->dwCertificateAddr - pXbeHeader->dwBaseAddr;
    if(certificateOffset > pXbeHeader->dwSizeofHeaders ||
       sizeof(Xbe::Certificate) > pXbeHeader->dwSizeofHeaders - certificateOffset)
    {
        return;
    }
    const Xbe::Certificate* pCertificate = (Xbe::Certificate*)((uint08*)pXbeHeader +
                                                               certificateOffset);

    unsigned char* Page = (unsigned char*)EmuAllocateContiguousMemoryHost(0x1000, 0x1000);
    if(Page == NULL)
    {
        return;
    }
    memset(Page, 0, 0x1000);

    *(uint32*)(Page + 0x000) = 0;                       // Header.dwLaunchDataType = LDT_TITLE
    *(uint32*)(Page + 0x004) = pCertificate->dwTitleId; // Header.dwTitleId

    unsigned char* LaunchData = Page + 0x400;
    *(uint32*)(LaunchData + 0x000) = 0xEE456777;    // CUSTOM_LAUNCH_DATA.magic
    strncpy((char*)(LaunchData + 0x004), rom, 299); // CUSTOM_LAUNCH_DATA.szFilename[300]

    xboxkrnl::LaunchDataPage = (xboxkrnl::DWORD)(uintptr_t)Page;

    printf("Emu (0x%lX): auto-boot launch data installed rom=\"%s\" title=0x%.08lX page=0x%.08lX.\n",
           GetCurrentThreadId(), rom, (unsigned long)pCertificate->dwTitleId,
           (unsigned long)(uintptr_t)Page);
    fflush(stdout);
}

// Populate a minimal Xbox kernel PE image in the physical-map shadow at guest
// 0x80010000 (the real kernel's fixed base). The soft-mod launcher framework
// shared by FCEUltra/z26x/NestopiaX 2.2 parses the running kernel as a PE --
// e_lfanew at +0x3C, IMAGE_FILE_HEADER at pe+4 (NumberOfSections at pe+6,
// SizeOfOptionalHeader at pe+0x14), section table after the optional header --
// and scans it for the 'INIT' section. Against this HLE's all-zero kernel the
// scan finds nothing and the title QuickReboots before it ever runs; a
// well-formed header + section table (including INIT) lets the parse succeed.
static void EmuInstallFakeKernelImage()
{
    BYTE Image[0x400];
    ZeroMemory(Image, sizeof(Image));

    // IMAGE_DOS_HEADER
    Image[0x00] = 'M';
    Image[0x01] = 'Z';
    *(ULONG*)(Image + 0x3C) = 0xF8; // e_lfanew -> IMAGE_NT_HEADERS

    // IMAGE_NT_HEADERS at 0xF8
    BYTE* Pe = Image + 0xF8;
    *(ULONG*)(Pe + 0x00) = 0x00004550;        // "PE\0\0"
    *(USHORT*)(Pe + 0x04) = 0x014C;           // FileHeader.Machine = i386
    *(USHORT*)(Pe + 0x06) = 6;                // FileHeader.NumberOfSections
    *(USHORT*)(Pe + 0x14) = 0xE0;             // FileHeader.SizeOfOptionalHeader
    *(USHORT*)(Pe + 0x18) = 0x010B;           // OptionalHeader.Magic = PE32
    *(ULONG*)(Pe + 0x18 + 0x1C) = 0x80010000; // OptionalHeader.ImageBase
    *(ULONG*)(Pe + 0x18 + 0x38) = 0x00082000; // OptionalHeader.SizeOfImage
    *(ULONG*)(Pe + 0x18 + 0x5C) = 0x10;       // OptionalHeader.NumberOfRvaAndSizes

    // Data directory 0: the export directory (lives in .edata, RVA 0x76000).
    const ULONG ExportDirRva = 0x00076000;
    const ULONG ExportOrdinalBase = 1;
    const ULONG ExportFunctionCount = 366; // real xboxkrnl exports ordinals 1..366
    *(ULONG*)(Pe + 0x18 + 0x60) = ExportDirRva;
    *(ULONG*)(Pe + 0x18 + 0x64) = 0x28 + ExportFunctionCount * 4;

    // IMAGE_SECTION_HEADERs after the optional header. The XDK XAPI startup scans
    // for the LAST section named 'INIT' (real xboxkrnl keeps INIT last, as it is
    // discarded after boot). Finding it, the title builds a ring-0 code descriptor
    // over INIT, far-jumps to CS 8, verifies CS==8 -- which a user-mode HLE can
    // never satisfy -- and QuickReboots forever. Presenting a kernel whose last
    // section is NOT 'INIT' models the *post-patch* kernel (INIT already discarded):
    // the title's `cmpl [last],'INIT'` fails, it skips the whole ring-0 acquisition,
    // and proceeds straight into the app -- no reboot, valid state, no per-title
    // bootstrap patch needed. Opt-in via CXBX_KERNEL_SKIP_INIT while it is proven
    // out against the title set.
    const bool SkipInit = getenv("CXBX_KERNEL_SKIP_INIT") != NULL;
    BYTE* Sec = Pe + 0x18 + 0xE0;
    struct
    {
        char Name[8];
        ULONG VSize, VAddr;
    } Sects[6] = {
        { { '.', 't', 'e', 'x', 't', 0, 0, 0 }, 0x5D000, 0x00001000 },
        { { '.', 'd', 'a', 't', 'a', 0, 0, 0 }, 0x03000, 0x0005E000 },
        { { 'P', 'A', 'G', 'E', 0, 0, 0, 0 }, 0x10000, 0x00061000 },
        { { '.', 'r', 'd', 'a', 't', 'a', 0, 0 }, 0x05000, 0x00071000 },
        { { '.', 'e', 'd', 'a', 't', 'a', 0, 0 }, 0x02000, 0x00076000 },
        { { 'I', 'N', 'I', 'T', 0, 0, 0, 0 }, 0x0A000, 0x00078000 },
    };
    if(SkipInit)
        memcpy(Sects[5].Name, ".init\0\0\0", 8); // not 'INIT' -> title skips the ring-0 patch+reboot
    for(int i = 0; i < 6; i++)
    {
        BYTE* S = Sec + i * 0x28;
        memcpy(S, Sects[i].Name, 8);
        *(ULONG*)(S + 0x08) = Sects[i].VSize; // VirtualSize
        *(ULONG*)(S + 0x0C) = Sects[i].VAddr; // VirtualAddress
        *(ULONG*)(S + 0x10) = Sects[i].VSize; // SizeOfRawData
        *(ULONG*)(S + 0x14) = Sects[i].VAddr; // PointerToRawData
    }

    // IMAGE_EXPORT_DIRECTORY + AddressOfFunctions in .edata. The Xbox kernel
    // exports by ordinal only (no name table). Each function "RVA" is chosen so
    // that ImageBase + RVA wraps (mod 2^32) to the host EmuKrnl implementation
    // in KernelThunkTable -- an ordinal-resolving guest loader (the EvolutionX
    // dashboard patches its own kernel-thunk markers this way) then calls our
    // kernel functions directly, exactly like the launcher-patched XBE thunks.
    BYTE Edata[0x28 + ExportFunctionCount * 4];
    ZeroMemory(Edata, sizeof(Edata));
    *(ULONG*)(Edata + 0x10) = ExportOrdinalBase;   // Base
    *(ULONG*)(Edata + 0x14) = ExportFunctionCount; // NumberOfFunctions
    *(ULONG*)(Edata + 0x1C) = ExportDirRva + 0x28; // AddressOfFunctions

    ULONG* FunctionRvas = (ULONG*)(Edata + 0x28);
    for(ULONG Ordinal = ExportOrdinalBase; Ordinal < ExportOrdinalBase + ExportFunctionCount; Ordinal++)
        FunctionRvas[Ordinal - ExportOrdinalBase] = KernelThunkTable[Ordinal] - 0x80010000;

    if(EmuWritePhysicalMapBytes(EmuPhysicalMapBase + 0x00010000, Image, sizeof(Image)) &&
       EmuWritePhysicalMapBytes(EmuPhysicalMapBase + 0x00010000 + ExportDirRva, Edata, sizeof(Edata)))
    {
        printf("Emu (0x%lX): fake Xbox kernel PE installed at 0x80010000 (INIT @ RVA 0x61000, %lu exports).\n",
               GetCurrentThreadId(), ExportFunctionCount);
        fflush(stdout);
    }
}

// FCEUltra v17 (title id 0x10152007) is built with the XDK 5344 XAPI startup,
// which acquires ring 0 (GDT descriptor 8 + far-jump to CS 8), verifies it, and
// -- because a user-mode HLE can never satisfy the CS==8 check -- reboot-launches
// itself forever via XLaunchNewImage (guest 0x000AFCC4). Neutralise that function
// to a no-op return so the title stops rebooting and proceeds into its emulator.
// This is the same targeted-patch approach as EmuInstallNestopiaX13Bootstrap.
// DSOUND's IDirectSound_DownloadEffectsImage uploads DSP microcode and then
// hands the audio DSP a command through a mailbox word in ordinary guest RAM:
//
//     mov  [ebx], eax        ; post command (3)
//     cmp  dword ptr [ebx], 0
//     jne  $-5               ; spin until the DSP firmware acknowledges
//
// Real hardware clears the word from the DSP side. This HLE has no DSP, and
// the mailbox is plain memory (observed live at guest 0x01048810, not MMIO),
// so nothing can ever clear it and the spin never ends -- while holding the
// DirectSound critical section, which strands every other DSOUND caller and
// with it the title's boot handshake (NFS Underground: audio init never
// returns, so no frames and no file IO are ever issued).
//
static void EmuInstallDsoundDspMailboxPatch(Xbe::Header* pXbeHeader, bool soulCalibur)
{
    if(pXbeHeader->dwBaseAddr != 0x00010000)
    {
        return;
    }

    constexpr uint08 MailboxSpinSig[] = { 0x89, 0x03, 0x83, 0x3B, 0x00, 0x75, 0xFB };
    if(soulCalibur)
    {
        // DSOUND 5455 also checks the previous command on entry. Complete
        // both the blocking command and deferred updates synchronously.
        constexpr uint32 SpinAddress = 0x00163462;
        constexpr uint32 UpdateAddress = 0x001634E7;
        constexpr uint08 Update[] = { 0xC7, 0x40, 0x10, 0x02, 0, 0, 0 };
        if(EmuBytesMatch(SpinAddress, MailboxSpinSig, sizeof(MailboxSpinSig), pXbeHeader) &&
           EmuBytesMatch(UpdateAddress, Update, sizeof(Update), pXbeHeader))
        {
            constexpr uint08 Ack[] = { 0x83, 0x23, 0x00, 0x90, 0x90 }; // and dword ptr [ebx], 0
            constexpr uint08 Completed = 0;
            EmuWriteBytes(SpinAddress + 2, Ack, sizeof(Ack));
            EmuWriteBytes(UpdateAddress + 3, &Completed, sizeof(Completed));
            printf("Emu (0x%lX): DSOUND DSP mailbox commands acknowledged.\n", GetCurrentThreadId());
            fflush(stdout);
        }
        return;
    }

    const uint32 SpinAddress = 0x001E4E06;

    if(!EmuBytesMatch(SpinAddress, MailboxSpinSig, sizeof(MailboxSpinSig), pXbeHeader))
        return;

    const uint08 MailboxAckPatch[] = { 0x90, 0x90 }; // nop ; nop (was jne -5)
    EmuWriteBytes(SpinAddress + 5, MailboxAckPatch, sizeof(MailboxAckPatch));

    printf("Emu (0x%lX): DSOUND DSP mailbox spin (0x%.08lX) acknowledged on the DSP's behalf.\n",
           GetCurrentThreadId(), SpinAddress + 5);
    fflush(stdout);
}

static bool EmuIsFceultra(Xbe::Header* pXbeHeader)
{
    if(pXbeHeader->dwBaseAddr != 0x00010000)
        return false;

    Xbe::Certificate* pCertificate = (Xbe::Certificate*)pXbeHeader->dwCertificateAddr;
    return pCertificate->dwTitleId == 0x10152007;
}

static void EmuInstallFceultraBootstrap(Xbe::Header* pXbeHeader)
{
    if(!EmuIsFceultra(pXbeHeader))
        return;

    // XLaunchNewImage prologue: push ebp / mov ebp,esp / sub esp,0xC00 / mov eax,[0x10118]
    const uint08 XLaunchNewImageSig[] = {
        0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x00, 0x0C, 0x00,
        0x00, 0xA1, 0x18, 0x01, 0x01, 0x00
    };
    // xor eax,eax ; ret 0x0C  (matches the function's own __stdcall ret 0xC)
    const uint08 XLaunchNewImagePatch[] = { 0x33, 0xC0, 0xC2, 0x0C, 0x00 };

    if(EmuBytesMatch(0x000AFCC4, XLaunchNewImageSig, sizeof(XLaunchNewImageSig), pXbeHeader))
    {
        EmuWriteBytes(0x000AFCC4, XLaunchNewImagePatch, sizeof(XLaunchNewImagePatch));
        printf("Emu (0x%lX): FCEUltra XLaunchNewImage (0x000AFCC4) neutralised (no reboot-to-self).\n",
               GetCurrentThreadId());
    }
    else
    {
        printf("Emu (0x%lX): FCEUltra XLaunchNewImage signature NOT matched at 0x000AFCC4.\n",
               GetCurrentThreadId());
    }

    // DSOUND tracks APU-heap usage through a pointer global at 0x00110E98 that the
    // kernel/APU init would set; on this HLE DSOUND stores NULL there at runtime, so
    // `mov eax,[0x110E98] ; mov ecx,[ebx+8] ; add [eax],ecx` (0x0010C1D7) faults.
    // Rewrite that site to update a scratch counter directly (skipping the null
    // pointer), leaving the accounting a harmless no-op.
    static uint32 s_FceultraApuCounter = 0;
    const uint08 ApuAccountSig[] = { 0xA1, 0x98, 0x0E, 0x11, 0x00, 0x8B, 0x4B, 0x08, 0x01, 0x08 };
    if(EmuBytesMatch(0x0010C1D7, ApuAccountSig, sizeof(ApuAccountSig), pXbeHeader))
    {
        // mov ecx,[ebx+8] ; add [&scratch],ecx ; nop
        uint08 ApuAccountPatch[10] = { 0x8B, 0x4B, 0x08, 0x01, 0x0D, 0, 0, 0, 0, 0x90 };
        *(uint32*)&ApuAccountPatch[5] = (uint32)(uintptr_t)&s_FceultraApuCounter;
        EmuWriteBytes(0x0010C1D7, ApuAccountPatch, sizeof(ApuAccountPatch));
        printf("Emu (0x%lX): FCEUltra DSOUND APU accounting (0x0010C1D7) redirected to scratch.\n",
               GetCurrentThreadId());
    }
    else
    {
        printf("Emu (0x%lX): FCEUltra DSOUND APU accounting signature NOT matched at 0x0010C1D7.\n",
               GetCurrentThreadId());
    }

    fflush(stdout);
}

// Opt-in guest-function call tracer (CXBX_CALL_TRACE="hexva[,hexva...]",
// up to 8). Each listed guest function gets its first 5 bytes replaced by a
// jmp to a per-slot host stub that logs entry (and the caller), runs the
// displaced bytes, and returns. Answers "is this init even called, and does
// it return" for a title whose flow is otherwise invisible -- NFS
// Underground's frame-callback registrar hunt needs exactly this.
//
// Only whole-instruction prologues are safe to displace; the tracer therefore
// requires the first bytes to be a recognised 5-byte-or-longer prologue and
// refuses otherwise rather than corrupt the function.
static const ULONG EmuCallTraceMaxSlots = 8;

struct EmuCallTraceSlot
{
    ULONG GuestAddress;
    ULONG ReturnAddress; // guest address just past the displaced bytes
    uint08 Displaced[16];
    ULONG DisplacedLength;
    volatile LONG Hits;
};

static EmuCallTraceSlot g_EmuCallTraceSlots[EmuCallTraceMaxSlots] = {};
static uint08* g_EmuCallTraceStubs = NULL;

extern "C" void EmuCallTraceReport(ULONG SlotIndex, ULONG CallerAddress)
{
    if(SlotIndex >= EmuCallTraceMaxSlots)
        return;

    EmuCallTraceSlot& Slot = g_EmuCallTraceSlots[SlotIndex];
    const LONG Hit = InterlockedIncrement(&Slot.Hits);
    if(Hit <= 4 || (Hit % 256) == 0)
    {
        printf("CALL| enter guest=0x%.08lX caller=0x%.08lX hit=%ld tid=0x%lX\n",
               Slot.GuestAddress, CallerAddress, Hit, GetCurrentThreadId());
        fflush(stdout);
    }
}

// ModRM-tail length (ModRM byte + SIB + displacement) for a one-byte opcode
// with no immediate. Returns the byte count INCLUDING the ModRM byte itself.
static ULONG EmuCallTraceModRmLength(const uint08* ModRm)
{
    const uint08 Mod = (uint08)(ModRm[0] >> 6);
    const uint08 Rm = (uint08)(ModRm[0] & 7);
    if(Mod == 3)
    {
        return 1; // reg,reg
    }
    if(Mod == 0 && Rm == 5)
    {
        return 5; // [imm32]
    }
    if(Mod == 0 && Rm == 4)
    {
        return 2; // [SIB]
    }
    if(Mod == 0)
    {
        return 1; // [reg]
    }
    if(Mod == 1 && Rm == 4)
    {
        return 3; // [SIB+disp8]
    }
    if(Mod == 1)
    {
        return 2; // [reg+disp8]
    }
    if(Mod == 2 && Rm == 4)
    {
        return 6; // [SIB+disp32]
    }
    return 5; // [reg+disp32]
}

// Length of ONE instruction at Op for the prologue forms the tracer can
// safely displace. 0 = unsupported. LTCG prologues mix plain pushes with
// ALU/mov ModRM forms, absolute-moffs loads and even relative calls, so the
// decoder covers those; the stub builder re-bases any displaced E8/E9.
static ULONG EmuCallTraceInstructionLength(const uint08* Op)
{
    if(Op[0] >= 0x50 && Op[0] <= 0x5F)
    {
        return 1; // push/pop r32
    }
    if(Op[0] == 0x83 || Op[0] == 0x80)
    {
        return 1 + EmuCallTraceModRmLength(Op + 1) + 1; // ALU r/m,imm8
    }
    if(Op[0] == 0x81)
    {
        return 1 + EmuCallTraceModRmLength(Op + 1) + 4; // ALU r/m,imm32
    }
    if(Op[0] >= 0xB8 && Op[0] <= 0xBF)
    {
        return 5; // mov r32,imm32
    }
    if(Op[0] >= 0xB0 && Op[0] <= 0xB7)
    {
        return 2; // mov r8,imm8
    }
    if(Op[0] == 0x6A)
    {
        return 2; // push imm8
    }
    if(Op[0] == 0x68)
    {
        return 5; // push imm32
    }
    if(Op[0] >= 0xA0 && Op[0] <= 0xA3)
    {
        return 5; // mov al/eax,[moffs32] / mov [moffs32],al/eax
    }
    if(Op[0] == 0xE8 || Op[0] == 0xE9)
    {
        return 5; // call/jmp rel32 (stub re-bases the displacement)
    }
    // One-byte-opcode + ModRM forms with no immediate: mov/lea/xor/test/cmp/
    // add/sub in both directions and both widths.
    if(Op[0] == 0x8B || Op[0] == 0x8D || Op[0] == 0x8A || Op[0] == 0x88 || Op[0] == 0x89 ||
       Op[0] == 0x32 || Op[0] == 0x33 || Op[0] == 0x84 || Op[0] == 0x85 ||
       Op[0] == 0x3A || Op[0] == 0x3B || Op[0] == 0x2B || Op[0] == 0x03)
    {
        return 1 + EmuCallTraceModRmLength(Op + 1);
    }
    return 0;
}

// Instruction boundaries of the displaced prologue window (>= 5 bytes).
struct EmuCallTracePrologue
{
    ULONG Length;
    ULONG InstructionOffsets[8];
    ULONG InstructionCount;
};

// Decode instruction starts covering at least 5 bytes at Code. Returns false
// if an unsupported opcode appears before 5 bytes are covered.
static bool EmuCallTraceDecodePrologue(const uint08* Code, EmuCallTracePrologue* Prologue)
{
    Prologue->Length = 0;
    Prologue->InstructionCount = 0;
    while(Prologue->Length < 5 && Prologue->InstructionCount < 8)
    {
        const ULONG InstructionLength = EmuCallTraceInstructionLength(Code + Prologue->Length);
        if(InstructionLength == 0)
        {
            return false;
        }
        Prologue->InstructionOffsets[Prologue->InstructionCount] = Prologue->Length;
        Prologue->InstructionCount += 1;
        Prologue->Length += InstructionLength;
    }
    return Prologue->Length >= 5;
}

// Back-compat length wrapper (kept for existing callers).
static ULONG EmuCallTracePrologueLength(const uint08* Code)
{
    EmuCallTracePrologue Prologue;
    if(!EmuCallTraceDecodePrologue(Code, &Prologue))
    {
        return 0;
    }
    return Prologue.Length;
}

static void EmuInstallCallTrace(Xbe::Header* pXbeHeader)
{
    char Value[256] = {};
    if(GetEnvironmentVariableA("CXBX_CALL_TRACE", Value, sizeof(Value)) == 0)
        return;

    g_EmuCallTraceStubs = (uint08*)VirtualAlloc(
        NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if(g_EmuCallTraceStubs == NULL)
        return;

    ULONG SlotIndex = 0;
    for(char* Token = strtok(Value, ","); Token != NULL && SlotIndex < EmuCallTraceMaxSlots;
        Token = strtok(NULL, ","))
    {
        const ULONG Address = strtoul(Token, NULL, 16);
        if(Address < pXbeHeader->dwBaseAddr ||
           Address >= pXbeHeader->dwBaseAddr + pXbeHeader->dwSizeofImage)
        {
            printf("CALL| skip 0x%.08lX (outside image)\n", Address);
            continue;
        }

        EmuCallTracePrologue Prologue;
        if(!EmuCallTraceDecodePrologue((const uint08*)Address, &Prologue))
        {
            printf("CALL| skip 0x%.08lX (unsupported prologue %.02X %.02X %.02X)\n",
                   Address, ((const uint08*)Address)[0], ((const uint08*)Address)[1],
                   ((const uint08*)Address)[2]);
            continue;
        }
        const ULONG Length = Prologue.Length;

        EmuCallTraceSlot& Slot = g_EmuCallTraceSlots[SlotIndex];
        Slot.GuestAddress = Address;
        Slot.ReturnAddress = Address + Length;
        Slot.DisplacedLength = Length;
        memcpy(Slot.Displaced, (const void*)Address, Length);

        // Stub: pushad ; push [esp+32] (caller) ; push slot ; call report ;
        //       add esp,8 ; popad ; <displaced bytes> ; jmp back
        uint08* Stub = g_EmuCallTraceStubs + SlotIndex * 128;
        ULONG At = 0;
        Stub[At++] = 0x60; // pushad
        Stub[At++] = 0xFF;
        Stub[At++] = 0x74;
        Stub[At++] = 0x24;
        Stub[At++] = 0x20; // push [esp+32] = return addr
        Stub[At++] = 0x68;
        *(ULONG*)&Stub[At] = SlotIndex;
        At += 4;
        Stub[At++] = 0xE8;
        *(LONG*)&Stub[At] = (LONG)((uint08*)&EmuCallTraceReport - (Stub + At + 4));
        At += 4;
        Stub[At++] = 0x83;
        Stub[At++] = 0xC4;
        Stub[At++] = 0x08; // add esp,8
        Stub[At++] = 0x61; // popad
        memcpy(Stub + At, Slot.Displaced, Length);
        // A displaced call/jmp rel32 is position-dependent: re-base its
        // displacement so it still reaches the original target from the stub.
        for(ULONG i = 0; i < Prologue.InstructionCount; i++)
        {
            const ULONG Off = Prologue.InstructionOffsets[i];
            const uint08 Opcode = Slot.Displaced[Off];
            if(Opcode == 0xE8 || Opcode == 0xE9)
            {
                const LONG OriginalDisp = *(LONG*)&Slot.Displaced[Off + 1];
                const ULONG Target = Address + Off + 5 + OriginalDisp;
                const ULONG StubInsn = (ULONG)(uintptr_t)(Stub + At + Off);
                *(LONG*)&Stub[At + Off + 1] = (LONG)(Target - (StubInsn + 5));
            }
        }
        At += Length;
        Stub[At++] = 0xE9;
        *(LONG*)&Stub[At] = (LONG)(Slot.ReturnAddress - (ULONG)(uintptr_t)(Stub + At + 4));
        At += 4;

        uint08 Patch[16];
        memset(Patch, 0x90, Length);
        Patch[0] = 0xE9;
        *(LONG*)&Patch[1] = (LONG)((ULONG)(uintptr_t)Stub - (Address + 5));
        EmuWriteBytes(Address, Patch, Length);

        printf("CALL| traced guest=0x%.08lX displaced=%lu stub=%p\n",
               Address, Length, Stub);
        SlotIndex++;
    }

    fflush(stdout);
}

// Find a unique occurrence of a byte pattern inside the mapped XBE image.
// Returns the guest address of the single match, or 0 when the pattern is
// absent or ambiguous (multiple hits).
static uint32 EmuFindUniquePattern(Xbe::Header* pXbeHeader, const uint08* Bytes, uint32 Count)
{
    uint32 Base = pXbeHeader->dwBaseAddr;
    uint32 End = Base + pXbeHeader->dwSizeofImage;
    uint32 Found = 0;

    for(uint32 Address = Base; Address + Count <= End; Address++)
    {
        if(IsBadReadPtr((void*)Address, Count))
        {
            Address += 0xFFF; // skip toward the next page
            continue;
        }

        if(memcmp((void*)Address, Bytes, Count) == 0)
        {
            if(Found != 0)
                return 0; // ambiguous
            Found = Address;
        }
    }

    return Found;
}

// The XDK DSOUND library accounts APU-heap usage through a pointer global that
// the audio-processor init would set on real hardware; in this HLE it stays
// NULL, so DSOUND's `mov eax,[global] / mov ecx,[ebx+8] / add [eax],ecx`
// accounting faults on the first sound-buffer allocation. Three titles have
// now hit the identical compiler-generated site (FCEUltra 0x0010C1D7, z26x
// 0x0017502F, NestopiaX 1.3): find every occurrence of the pattern in the
// image and rewrite it to bump a scratch counter instead, leaving the
// accounting a harmless no-op.
static void EmuInstallDsoundApuAccountingPatch(Xbe::Header* pXbeHeader)
{
    if(pXbeHeader->dwBaseAddr != 0x00010000)
        return;

    // A1 ?? ?? ?? ?? 8B (4B|4E) 08 (01|29) 08 : mov eax,[global] /
    // mov ecx,[ebx+8 or esi+8] / add-or-sub [eax],ecx. The alloc side uses
    // add (seen via ebx on FCEUltra/z26x/NestopiaX 1.3); the FREE side uses
    // sub via esi (seen on NestopiaX 1.0's CMcpxGPDspManager teardown after
    // GP-DSP init fails against the APU model). The ?? dword is the
    // per-title accounting global; it stays NULL because the DSP-heap init
    // that would set it never succeeds under the HLE.
    const uint08 Head = 0xA1;
    static uint32 s_ApuScratchCounters[4];
    int Patched = 0;

    uint32 Base = pXbeHeader->dwBaseAddr;
    uint32 End = Base + pXbeHeader->dwSizeofImage;
    for(uint32 Address = Base; Address + 10 <= End && Patched < 4; Address++)
    {
        if(IsBadReadPtr((void*)Address, 10))
        {
            Address += 0xFFF; // skip toward the next page
            continue;
        }

        const uint08* p = (const uint08*)Address;
        if(p[0] != Head ||
           p[5] != 0x8B || (p[6] != 0x4B && p[6] != 0x4E) || p[7] != 0x08 ||
           (p[8] != 0x01 && p[8] != 0x29) || p[9] != 0x08)
            continue;

        // The loaded global must live inside the image and still be NULL
        // (never initialised) -- both true only for the DSOUND counter.
        uint32 GlobalAddr = *(uint32*)(Address + 1);
        if(GlobalAddr < Base || GlobalAddr + 4 > End || *(uint32*)GlobalAddr != 0)
            continue;

        // mov ecx,[reg+8] ; add-or-sub [&scratch],ecx ; nop
        // (preserves the original register and add/sub opcode)
        uint08 Patch[10] = { 0x8B, p[6], 0x08, p[8], 0x0D, 0, 0, 0, 0, 0x90 };
        *(uint32*)&Patch[5] = (uint32)(uintptr_t)&s_ApuScratchCounters[Patched];
        EmuWriteBytes(Address, Patch, sizeof(Patch));
        printf("Emu (0x%lX): DSOUND APU accounting (0x%.08lX, %s, global 0x%.08lX) redirected to scratch.\n",
               GetCurrentThreadId(), Address, (p[8] == 0x01) ? "add" : "sub", GlobalAddr);
        Patched++;
    }

    if(Patched != 0)
        fflush(stdout);
}

extern "C" ULONG g_EmuDsoundSingletonAddress; // defined below the patch

// The XDK DSOUND ~CMcpxAPU destructor tears the audio core down: Terminate,
// KeDisconnectInterrupt(m_Interrupt), timer/DPC cancel, shutdown-notification
// deregistration and the ~CMcpxCore chain. Titles that over-release the
// DirectSound refcount under emulation (NestopiaX 1.3's splash->menu audio
// switch) run this while their stream threads still use the core: the APU
// interrupt stays disconnected forever, so no voice completion can ever be
// delivered and every later voice stop hangs. Same philosophy as the 5849
// DSOUND singleton and the context-release patch above: the APU core is
// immortal under the HLE -- locate the destructor by its (reloc-wildcarded)
// entry and neutralise it to `ret`.
static void EmuInstallDsoundApuDestructorPatch(Xbe::Header* pXbeHeader)
{
    if(pXbeHeader->dwBaseAddr != 0x00010000)
        return;

    // 53 55 56 8B F1 57 / C7 06 <vt> / C7 46 08 <vt> / E8 <Terminate> /
    // 83 3D <m_Interrupt+c> 00 / 74 12 / 68 <m_Interrupt> / FF 15 <imp> /
    // 83 25 <m_Interrupt+c> 00
    const uint32 PatternLength = 0x33;

    uint32 Base = pXbeHeader->dwBaseAddr;
    uint32 End = Base + pXbeHeader->dwSizeofImage;
    for(uint32 Address = Base; Address + PatternLength <= End; Address++)
    {
        if(IsBadReadPtr((void*)Address, PatternLength))
        {
            Address += 0xFFF; // skip toward the next page
            continue;
        }

        const uint08* p = (const uint08*)Address;
        if(p[0x00] != 0x53 || p[0x01] != 0x55 || p[0x02] != 0x56 ||
           p[0x03] != 0x8B || p[0x04] != 0xF1 || p[0x05] != 0x57 ||
           p[0x06] != 0xC7 || p[0x07] != 0x06 ||
           p[0x0C] != 0xC7 || p[0x0D] != 0x46 || p[0x0E] != 0x08 ||
           p[0x13] != 0xE8 ||
           p[0x18] != 0x83 || p[0x19] != 0x3D ||
           p[0x1E] != 0x00 || p[0x1F] != 0x74 || p[0x20] != 0x12 ||
           p[0x21] != 0x68 ||
           p[0x26] != 0xFF || p[0x27] != 0x15 ||
           p[0x2C] != 0x83 || p[0x2D] != 0x25 || p[0x32] != 0x00)
            continue;

        // The connected-check, the disconnect argument and the flag clear all
        // reference the one static KINTERRUPT object.
        uint32 InterruptFlag = *(uint32*)(p + 0x1A);
        uint32 InterruptBase = *(uint32*)(p + 0x22);
        uint32 InterruptClear = *(uint32*)(p + 0x2E);
        if(InterruptBase < Base || InterruptBase >= End)
            continue;
        if(InterruptFlag - InterruptBase > 0x100 || InterruptClear - InterruptBase > 0x100)
            continue;

        const uint08 Patch[1] = { 0xC3 }; // thiscall, no args: plain ret
        EmuWriteBytes(Address, Patch, sizeof(Patch));

        // CDirectSound::m_pDirectSound sits 0x58 before the KINTERRUPT static
        // in the 5933 dsound data layout. The final Release NULLs it, making
        // the next DirectSoundCreate build a SECOND core whose interrupt then
        // services different voice lists than existing buffers live on; the
        // keep-alive in the timer thread restores the pointer so the create
        // path's own singleton branch reuses the original instance.
        g_EmuDsoundSingletonAddress = InterruptBase - 0x58;

        printf("Emu (0x%lX): DSOUND ~CMcpxAPU (0x%.08lX, interrupt 0x%.08lX, singleton 0x%.08lX) neutralised.\n",
               GetCurrentThreadId(), Address, InterruptBase, g_EmuDsoundSingletonAddress);

        // ~CDirectSound clears m_pDirectSound and releases the core's members
        // -- the whole multi-instance divergence (a fresh core whose interrupt
        // services different voice lists than existing buffers live on), and
        // resurrecting a partially-destroyed core crashes deferred-command
        // servicing. Locate the destructor by the singleton-clear it contains
        // (entry = clear - 9: 56 8B F1 C7 06 <vt> 83 25 <m_pDirectSound> 00)
        // and neutralise the entire function so the singleton stays fully
        // alive; DirectSoundCreate's own AddRef branch then reuses it.
        const uint08 ClearPattern[7] = {
            0x83, 0x25,
            (uint08)(g_EmuDsoundSingletonAddress),
            (uint08)(g_EmuDsoundSingletonAddress >> 8),
            (uint08)(g_EmuDsoundSingletonAddress >> 16),
            (uint08)(g_EmuDsoundSingletonAddress >> 24),
            0x00
        };
        for(uint32 Clear = Base; Clear + sizeof(ClearPattern) <= End; Clear++)
        {
            if(IsBadReadPtr((void*)Clear, sizeof(ClearPattern)))
            {
                Clear += 0xFFF;
                continue;
            }
            if(memcmp((const void*)Clear, ClearPattern, sizeof(ClearPattern)) != 0)
                continue;

            const uint08* Entry = (const uint08*)(Clear - 9);
            if(Entry[0] != 0x56 || Entry[1] != 0x8B || Entry[2] != 0xF1 ||
               Entry[3] != 0xC7 || Entry[4] != 0x06)
                continue;

            const uint08 Ret[1] = { 0xC3 }; // thiscall, no args
            EmuWriteBytes(Clear - 9, Ret, sizeof(Ret));
            printf("Emu (0x%lX): DSOUND ~CDirectSound (0x%.08lX) neutralised.\n",
                   GetCurrentThreadId(), Clear - 9);
            break;
        }

        fflush(stdout);
        return;
    }
}

// See EmuInstallDsoundApuDestructorPatch: the guest CDirectSound singleton
// pointer, kept alive across over-releases so DirectSoundCreate always
// returns the original core.
extern "C" ULONG g_EmuDsoundSingletonAddress = 0;

extern "C" void EmuDsoundSingletonKeepAlive()
{
    static ULONG Remembered = 0;

    if(g_EmuDsoundSingletonAddress == 0 ||
       IsBadWritePtr((void*)g_EmuDsoundSingletonAddress, 4))
        return;

    ULONG Current = *(ULONG*)g_EmuDsoundSingletonAddress;
    if(Current != 0)
    {
        Remembered = Current;
        return;
    }

    if(Remembered == 0 || IsBadReadPtr((void*)Remembered, 4))
        return;

    *(ULONG*)g_EmuDsoundSingletonAddress = Remembered;
    printf("Emu (0x%lX): DSOUND singleton pointer restored (0x%.08lX).\n",
           GetCurrentThreadId(), Remembered);
    fflush(stdout);
}

// The native XAPI QueryPerformanceCounter is a raw `rdtsc` read (mov ecx,
// [esp+4]; rdtsc; store; ret 4). The Xbox TSC ticks at 733 MHz -- and the
// paired native QueryPerformanceFrequency returns that constant -- but the
// host TSC ticks at multi-GHz, so every QPC-paced title timer runs ~5x fast
// (NestopiaX 1.3's 3-minute menu screensaver blanked the screen ~33s after
// boot). The 17-byte function is byte-stable across XAPI builds and unique in
// the image; redirect it to the 733 MHz-scaled EmuQueryPerformanceCounter.
static void EmuInstallXapiRdtscQpcPatch(Xbe::Header* pXbeHeader)
{
    static const uint08 Signature[] = {
        0x8B, 0x4C, 0x24, 0x04, 0x0F, 0x31, 0x89, 0x01,
        0x89, 0x51, 0x04, 0x33, 0xC0, 0x40, 0xC2, 0x04, 0x00
    };

    uint32 Address = EmuFindUniquePattern(pXbeHeader, Signature, sizeof(Signature));
    if(Address == 0)
        return;

    EmuInstallWrapper((void*)Address, XTL::EmuQueryPerformanceCounter);
    printf("Emu (0x%lX): XAPI rdtsc QueryPerformanceCounter (0x%.08lX) -> EmuQueryPerformanceCounter.\n",
           GetCurrentThreadId(), Address);
    fflush(stdout);
}

// Location of the XDK DSOUND MCPX_ALLOC_CONTEXT table (m_ctxMemory) when the
// context-release scan below matched: entry[3].virt (+0x30) is the APU voice
// structure array (256 voices x 128 bytes) the voice-event model sweeps.
extern "C" ULONG g_EmuDsoundApuContextTable = 0;

// The XDK DSOUND ~CMcpxCore destructor PhysicalFree()s and zeroes the static
// MCPX_ALLOC_CONTEXT table (m_ctxMemory) -- including the APU voice-structure
// array pointer the whole voice engine reads (e.g. CMcpxVoiceClient::SetFilter
// indexes [m_ctxMemory[3].virt + voice*128]). Titles that tear DirectSound
// down and re-create it while a stream thread is still running (NestopiaX 1.3
// switching splash music -> menu music/XMV) leave that thread dereferencing
// the zeroed pointer for the whole (emulation-slow) re-init window -> AV at
// guest SetFilter. On the HLE there is no hardware owning that memory, so the
// bounded fix is the same idea as the committed 5849 DSOUND singleton: never
// release the APU allocation contexts. Locate the destructor's free+zero loop
// by pattern and jump over it (entering after its `push ebx` so the stack
// stays balanced); the next CMcpxCore::Initialize simply refills the same
// contexts via AllocateContext.
static void EmuInstallDsoundApuContextReleasePatch(Xbe::Header* pXbeHeader)
{
    if(pXbeHeader->dwBaseAddr != 0x00010000)
        return;

    // 33 FF 53 / 39 AF <base+0xC> / 74 16 / 8D 9F <base> / 8B 03 3B C5 74 10 /
    // 50 E8 <rel32> / 89 2B EB 06 / 89 AF <base> / 89 AF <base+4> /
    // 89 AF <base+8> / 83 C7 10 / 81 FF 00 01 00 00 / 72 C5
    const uint32 PatternLength = 0x3E;

    uint32 Base = pXbeHeader->dwBaseAddr;
    uint32 End = Base + pXbeHeader->dwSizeofImage;
    for(uint32 Address = Base; Address + PatternLength <= End; Address++)
    {
        if(IsBadReadPtr((void*)Address, PatternLength))
        {
            Address += 0xFFF; // skip toward the next page
            continue;
        }

        const uint08* p = (const uint08*)Address;
        if(p[0x00] != 0x33 || p[0x01] != 0xFF || p[0x02] != 0x53 ||
           p[0x03] != 0x39 || p[0x04] != 0xAF ||
           p[0x09] != 0x74 || p[0x0A] != 0x16 ||
           p[0x0B] != 0x8D || p[0x0C] != 0x9F ||
           p[0x11] != 0x8B || p[0x12] != 0x03 ||
           p[0x13] != 0x3B || p[0x14] != 0xC5 ||
           p[0x15] != 0x74 || p[0x16] != 0x10 ||
           p[0x17] != 0x50 || p[0x18] != 0xE8 ||
           p[0x1D] != 0x89 || p[0x1E] != 0x2B ||
           p[0x1F] != 0xEB || p[0x20] != 0x06 ||
           p[0x21] != 0x89 || p[0x22] != 0xAF ||
           p[0x27] != 0x89 || p[0x28] != 0xAF ||
           p[0x2D] != 0x89 || p[0x2E] != 0xAF ||
           p[0x33] != 0x83 || p[0x34] != 0xC7 || p[0x35] != 0x10 ||
           p[0x36] != 0x81 || p[0x37] != 0xFF ||
           *(uint32*)(p + 0x38) != 0x00000100 ||
           p[0x3C] != 0x72 || p[0x3D] != 0xC5)
            continue;

        // The four displacements must reference one in-image context table.
        uint32 CtxBase = *(uint32*)(p + 0x0D);
        if(CtxBase < Base || CtxBase + 0x100 > End)
            continue;
        if(*(uint32*)(p + 0x05) != CtxBase + 0xC ||
           *(uint32*)(p + 0x23) != CtxBase ||
           *(uint32*)(p + 0x29) != CtxBase + 4 ||
           *(uint32*)(p + 0x2F) != CtxBase + 8)
            continue;

        // jmp +0x39: from after `push ebx` straight past the loop's `jb`.
        const uint08 Patch[2] = { 0xEB, 0x39 };
        EmuWriteBytes(Address + 0x03, Patch, sizeof(Patch));
        g_EmuDsoundApuContextTable = CtxBase;
        printf("Emu (0x%lX): DSOUND APU context release (0x%.08lX, table 0x%.08lX) neutralised.\n",
               GetCurrentThreadId(), Address, CtxBase);
        fflush(stdout);
        return; // one table per DSOUND; first unique match wins
    }
}

// XLaunchNewImageA dispatches registered handlers before its four-argument
// fallback. A standalone CDX return supplies launch data and an empty
// parent path. A null path is a distinct dashboard/boot request.
using CdxLaunchFallback = DWORD(WINAPI*)(LPCSTR, void*, DWORD, DWORD);
static CdxLaunchFallback g_CdxLaunchFallback = nullptr;

static DWORD WINAPI EmuCdxLaunchFallback(LPCSTR path, void* data, DWORD flags, DWORD type)
{
    EmuSwapFS();
    if(data && path && EmuIsReadableRange(reinterpret_cast<ULONG>(path), 1) && *path == '\0')
    {
        printf("Emu: standalone CDX demo returned to launcher.\n");
        EmuCleanup(nullptr);
    }
    EmuSwapFS();
    return g_CdxLaunchFallback(path, data, flags, type);
}

static void EmuInstallCdxReturn(Xbe::Header* header, uint32 wrapper)
{
    const uint32 lower = header->dwBaseAddr;
    const uint32 upper = lower + header->dwSizeofImage;
    auto* launch = static_cast<uint08*>(EmuLocateFunction(
        reinterpret_cast<OOVPA*>(&XLaunchNewImageA_1_0_5849), lower, upper));
    if(!launch || launch[0x2b] != 0xe8)
    {
        return;
    }
    // Verify that the fallback's null-path branch calls the same reboot
    // wrapper identified by the CDX bootstrap.
    uint32 displacement = 0;
    memcpy(&displacement, launch + 0x2c, sizeof(displacement));
    const uint32 returnAddress = reinterpret_cast<uint32>(launch + 0x30);
    const uint32 fallback = returnAddress + displacement;
    if(fallback < lower || fallback >= upper || upper - fallback < 0x33 ||
       !EmuIsReadableRange(fallback, 0x33))
    {
        return;
    }
    const auto* branch = reinterpret_cast<const uint08*>(fallback + 0x2e);
    memcpy(&displacement, branch + 1, sizeof(displacement));
    if(branch[0] != 0xe8 || fallback + 0x33 + displacement != wrapper)
    {
        return;
    }
    g_CdxLaunchFallback = reinterpret_cast<CdxLaunchFallback>(fallback);
    displacement = reinterpret_cast<uint32>(&EmuCdxLaunchFallback) - returnAddress;
    memcpy(launch + 0x2c, &displacement, sizeof(displacement));
    printf("Emu: CDX launch fallback at 0x%08lX handles standalone returns.\n", fallback);
}

// XDK 5849 titles built on the CDX demo framework (the dolphin demo, the CDX
// player, z26x-era launchers) relaunch at startup via an XLaunchNewImage
// wrapper whose success path QuickReboots (HalReturnToFirmware(2)) -- on real
// hardware the reboot re-runs the image with the launch applied. A user-mode
// HLE can't persist that, and letting the reboot return sends the framework
// down an error path that dereferences uninitialised globals. Locate the
// wrapper by its (position-independent) prologue signature anywhere in the
// image and neutralise it to a no-op return -- the same targeted-patch
// approach as EmuInstallFceultraBootstrap, made title-agnostic.
static void EmuInstallCdxLaunchBootstrap(Xbe::Header* pXbeHeader, bool nativeGraphics)
{
    if(pXbeHeader->dwBaseAddr != 0x00010000 || EmuIsNestopiaX13(pXbeHeader))
    {
        return;
    }

    // XLaunchNewImage wrapper prologue: push ebp / mov ebp,esp / push args / push 1
    const uint08 LaunchWrapperSig[] = {
        0x55, 0x8B, 0xEC, 0xFF, 0x75, 0x18, 0xFF, 0x75, 0x14,
        0xFF, 0x75, 0x10, 0x6A, 0x01, 0xFF, 0x75, 0x0C, 0xFF, 0x75, 0x08
    };
    // xor eax,eax ; ret 0x14  (matches the wrapper's own __stdcall ret 0x14)
    const uint08 LaunchWrapperPatch[] = { 0x33, 0xC0, 0xC2, 0x14, 0x00 };

    uint32 WrapperAddr = EmuFindUniquePattern(pXbeHeader, LaunchWrapperSig, sizeof(LaunchWrapperSig));
    if(WrapperAddr == 0)
    {
        return;
    }

    EmuInstallCdxReturn(pXbeHeader, WrapperAddr);
    EmuWriteBytes(WrapperAddr, LaunchWrapperPatch, sizeof(LaunchWrapperPatch));
    printf("Emu (0x%lX): CDX XLaunchNewImage wrapper (0x%.08lX) neutralised (no reboot-to-self).\n",
           GetCurrentThreadId(), WrapperAddr);

    // Native D3D creates its own device and needs LazySetState to emit
    // pending texture, shader and viewport state into the pushbuffer.
    if(nativeGraphics)
    {
        return;
    }

    // The HLE replaces the D3D8 library code that would set its internal device
    // global D3D__pDevice, so un-patched library internals (e.g. present.obj
    // helpers) dereference NULL. The global's per-title address is embedded in
    // D3DDevice_Swap's prologue (`push esi / mov esi,[D3D__pDevice] /
    // mov eax,[esi+8D4h]`); extract it and point it at a zeroed scratch device
    // so those internals read benign state and skip their raw-hardware work,
    // while the patched API surface (Clear/Swap/...) renders through the host
    // device.
    // The device-field offset in the prologue differs per XDK: 5849 reads
    // [esi+8D4h], 5558 reads [esi+0D0h] -- accept either. LTCG titles compile
    // the same prologue with a different head (an extra `push ebx` before
    // `push esi`, and the register argument moved to ebx), so accept both the
    // stock head (56 8B 35) and the LTCG head (53 56 8B 35); the embedded
    // D3D__pDevice global and the [esi+8D4h] tail are byte-identical either
    // way (verified against Samurai Shodown V's Swap at 0x003031B0: its
    // embedded global matches XbSymbolDatabase's D3D_g_pDevice).
    const uint08 SwapPrologueHead[] = { 0x56, 0x8B, 0x35 };
    const uint08 SwapPrologueHeadLtcg[] = { 0x53, 0x56, 0x8B, 0x35 };
    const uint08 SwapPrologueTail5849[] = { 0x8B, 0x86, 0xD4, 0x08, 0x00, 0x00, 0x85, 0xC0 };
    const uint08 SwapPrologueTail5558[] = { 0x8B, 0x86, 0xD0, 0x08, 0x00, 0x00, 0x85, 0xC0 };

    uint32 Base = pXbeHeader->dwBaseAddr;
    uint32 End = Base + pXbeHeader->dwSizeofImage;
    bool DeviceGlobalFound = false;
    for(uint32 Address = Base; Address + 16 <= End; Address++)
    {
        if(IsBadReadPtr((void*)Address, 16))
        {
            Address += 0xFFF;
            continue;
        }

        // For each accepted head, the tail follows the embedded 4-byte global
        // address, optionally after a couple of bytes of LTCG register-arg
        // shuffling (Samurai Shodown V's Swap moves the register argument to
        // ebx with `mov ebx,eax` between the two).
        const uint08* MatchingHead = NULL;
        uint32 GlobalOffset = 0;
        if(memcmp((void*)Address, SwapPrologueHead, sizeof(SwapPrologueHead)) == 0)
        {
            MatchingHead = SwapPrologueHead;
            GlobalOffset = sizeof(SwapPrologueHead);
        }
        else if(memcmp((void*)Address, SwapPrologueHeadLtcg, sizeof(SwapPrologueHeadLtcg)) == 0)
        {
            MatchingHead = SwapPrologueHeadLtcg;
            GlobalOffset = sizeof(SwapPrologueHeadLtcg);
        }

        static const uint32 SwapTailGaps[] = { 0, 2 };
        bool TailMatched = false;
        if(MatchingHead != NULL)
        {
            for(uint32 Gap : SwapTailGaps)
            {
                const uint32 TailOffset = GlobalOffset + 4 + Gap;
                if(Address + TailOffset + sizeof(SwapPrologueTail5849) > End)
                {
                    continue;
                }
                if(memcmp((void*)(Address + TailOffset), SwapPrologueTail5849, sizeof(SwapPrologueTail5849)) == 0 ||
                   memcmp((void*)(Address + TailOffset), SwapPrologueTail5558, sizeof(SwapPrologueTail5558)) == 0)
                {
                    TailMatched = true;
                    break;
                }
            }
        }

        if(TailMatched)
        {
            uint32 DeviceGlobal = *(uint32*)(Address + GlobalOffset);
            if(DeviceGlobal >= Base && DeviceGlobal < End)
            {
                static uint08 s_CdxFakeD3DDevice[0x4000];
                // At least one 5659 D3D internal (Arx Fatalis' post-intro menu
                // setup) fetches a sub-object pointer from device+0x794 and
                // tests a flag byte through it (`test byte [eax+4], 2`); a
                // NULL there is fatal. Point the slot at a zeroed leaf so the
                // flag test reads 0 and the internal takes its early-out path.
                static uint08 s_CdxFakeD3DDeviceLeaf[0x1000];
                *(uint32*)(s_CdxFakeD3DDevice + 0x794) = (uint32)(uintptr_t)s_CdxFakeD3DDeviceLeaf;
                *(uint32*)DeviceGlobal = (uint32)(uintptr_t)s_CdxFakeD3DDevice;
                DeviceGlobalFound = true;
                printf("Emu (0x%lX): CDX D3D__pDevice (0x%.08lX) pointed at a scratch device.\n",
                       GetCurrentThreadId(), DeviceGlobal);
            }
            else
            {
                printf("Emu (0x%lX): CDX D3D__pDevice candidate at 0x%.08lX rejected (global 0x%.08lX out of image).\n",
                       GetCurrentThreadId(), Address, DeviceGlobal);
            }
            break;
        }
    }

    if(!DeviceGlobalFound)
        printf("Emu (0x%lX): CDX D3D__pDevice prologue not located in the image.\n",
               GetCurrentThreadId());

    // D3D::LazySetState is the dirty-flag flush dispatcher: it reads
    // D3D__DirtyFlags, reads D3D__pDevice, and calls per-bit flush handlers
    // that compose raw NV2A pushbuffer commands against device state only the
    // guest's own (HLE-replaced) CreateDevice would have initialised. The
    // title's inlined D3D macros keep setting dirty bits, so the flush runs
    // raw and faults (Arx Fatalis: the bit-9 viewport flush uses MakeSpace's
    // return value as a pushbuffer write pointer). Under HLE every real state
    // change flows through the patched wrappers, so the lazy flush has no
    // work worth doing: neutralise it to `ret`.
    //   push ebx / mov ebx,[D3D__DirtyFlags] / test bh,1 / push esi /
    //   mov esi,[D3D__pDevice] / je +6
    {
        const uint08 LazyHead[] = { 0x53, 0x8B, 0x1D };
        const uint08 LazyMid[] = { 0xF6, 0xC7, 0x01, 0x56, 0x8B, 0x35 };
        const uint08 LazyTail[] = { 0x74, 0x06 };
        uint32 LazyAddr = 0;
        bool LazyAmbiguous = false;

        for(uint32 Address = Base; Address + 19 <= End; Address++)
        {
            if(IsBadReadPtr((void*)Address, 19))
            {
                Address += 0xFFF;
                continue;
            }

            if(memcmp((void*)Address, LazyHead, sizeof(LazyHead)) == 0 &&
               memcmp((void*)(Address + 7), LazyMid, sizeof(LazyMid)) == 0 &&
               memcmp((void*)(Address + 17), LazyTail, sizeof(LazyTail)) == 0)
            {
                if(LazyAddr != 0)
                {
                    LazyAmbiguous = true;
                    break;
                }
                LazyAddr = Address;
            }
        }

        if(LazyAddr != 0 && !LazyAmbiguous)
        {
            const uint08 LazyPatch[] = { 0xC3 }; // ret
            uint32 DirtyFlagsGlobal = *(uint32*)(LazyAddr + 3);
            EmuWriteBytes(LazyAddr, LazyPatch, sizeof(LazyPatch));
            printf("Emu (0x%lX): CDX D3D::LazySetState (0x%.08lX, dirty flags 0x%.08lX) neutralised (no raw pushbuffer flush).\n",
                   GetCurrentThreadId(), LazyAddr, DirtyFlagsGlobal);
        }
    }

    fflush(stdout);
}

static DWORD WINAPI EmuNestopiaX13XLaunchNewImageA(LPCSTR lpTitlePath, PVOID pLaunchData)
{
    EmuSwapFS(); // Win2k/XP FS

    printf("Emu (0x%lX): NestopiaX 1.3 XLaunchNewImageA title=\"%s\" launchData=0x%.08lX.\n",
           GetCurrentThreadId(), lpTitlePath != NULL ? lpTitlePath : "(null)", (uint32)pLaunchData);

    EmuSwapFS(); // XBox FS

    return ERROR_GEN_FAILURE;
}

static PVOID WINAPI EmuNestopiaX13GetXapiProcess()
{
    static uint08 XapiProcess[0x200];
    static bool Logged = false;

    EmuSwapFS(); // Win2k/XP FS

    if(!Logged)
    {
        printf("Emu (0x%lX): NestopiaX 1.3 returning fallback XAPI process 0x%.08lX.\n",
               GetCurrentThreadId(), (uint32)XapiProcess);
        Logged = true;
    }

    EmuSwapFS(); // XBox FS

    return XapiProcess;
}

static VOID WINAPI EmuNestopiaX13D3DDeviceGetCreationParameters(
    XTL::D3DDEVICE_CREATION_PARAMETERS* pParameters)
{
    EmuSwapFS(); // Win2k/XP FS

    if(pParameters != NULL)
    {
        ZeroMemory(pParameters, sizeof(*pParameters));
        pParameters->DeviceType = XTL::D3DDEVTYPE_HAL;
        pParameters->BehaviorFlags = 0x40;
    }

    EmuSwapFS(); // XBox FS
}

static bool EmuBytesMatch(uint32 Address, const uint08* Bytes, uint32 Count, Xbe::Header* pXbeHeader)
{
    if(Address < pXbeHeader->dwBaseAddr)
    {
        return false;
    }

    if(Address + Count > pXbeHeader->dwBaseAddr + pXbeHeader->dwSizeofImage)
    {
        return false;
    }

    return memcmp((void*)Address, Bytes, Count) == 0;
}

static void EmuWriteBytes(uint32 Address, const uint08* Bytes, uint32 Count)
{
    memcpy((void*)Address, Bytes, Count);
}

static bool EmuIsNestopiaX13(Xbe::Header* pXbeHeader)
{
    if(pXbeHeader->dwBaseAddr != 0x00010000 || pXbeHeader->dwSizeofImage != 0x00314240)
    {
        return false;
    }

    if(pXbeHeader->dwCertificateAddr < pXbeHeader->dwBaseAddr)
    {
        return false;
    }
    const uint32 CertificateOffset =
        pXbeHeader->dwCertificateAddr - pXbeHeader->dwBaseAddr;
    if(CertificateOffset > pXbeHeader->dwSizeofHeaders ||
       sizeof(Xbe::Certificate) > pXbeHeader->dwSizeofHeaders - CertificateOffset)
    {
        return false;
    }
    const Xbe::Certificate* pCertificate =
        (const Xbe::Certificate*)((const uint08*)pXbeHeader + CertificateOffset);

    return pCertificate->dwTitleId == 0xFFFF0780;
}

static void EmuInstallNestopiaX13Bootstrap(Xbe::Header* pXbeHeader)
{
    if(!EmuIsNestopiaX13(pXbeHeader))
    {
        return;
    }

    const uint08 XapiThreadStartupBytes[] = {
        0x6A, 0x18, 0x68, 0xC0, 0x57, 0x1D, 0x00, 0xE8,
        0x9F, 0x74, 0x00, 0x00
    };
    const uint08 XapiInitProcessBytes[] = {
        0xA1, 0x04, 0x50, 0x1C, 0x00, 0x8B, 0x00, 0x8B,
        0x0D, 0x0C, 0x50, 0x1C
    };
    const uint08 XLaunchNewImageABytes[] = {
        0xB8, 0x80, 0xFD, 0x1D, 0x00, 0x56, 0x8B, 0xF0,
        0x8B, 0xC8, 0xB8, 0x84
    };
    const uint08 XapiProcessGetterBytes[] = {
        0x64, 0xA1, 0x28, 0x00, 0x00, 0x00, 0x8B, 0x80,
        0x2C, 0x01, 0x00, 0x00, 0xC3
    };
    const uint08 QueryPerformanceCounterBytes[] = {
        0x8B, 0x4C, 0x24, 0x04, 0x0F, 0x31, 0x89, 0x01,
        0x89, 0x51, 0x04, 0x33, 0xC0, 0x40, 0xC2, 0x04,
        0x00
    };
    const uint08 XapiBugCheckGuardBytes[] = {
        0x64, 0x0F, 0xB6, 0x05, 0x24, 0x00, 0x00, 0x00,
        0x3C, 0x02, 0x72, 0x08, 0x6A, 0x0A, 0xFF, 0x15,
        0x9C, 0x50, 0x1C, 0x00
    };
    const uint08 XapiPerThreadDataBytes[] = {
        0x64, 0xA1, 0x28, 0x00, 0x00, 0x00, 0x83, 0x78,
        0x28, 0x00, 0x74, 0x17
    };
    const uint08 XapiFsCallbackBytes[] = {
        0x64, 0xA1, 0x20, 0x00, 0x00, 0x00, 0x8B, 0x80,
        0x50, 0x02, 0x00, 0x00
    };
    const uint08 D3DDeviceGetCreationParametersBytes[] = {
        0x8B, 0x15, 0x48, 0xA0, 0x15, 0x00, 0x8B, 0x44,
        0x24, 0x04, 0x53, 0x56, 0x33, 0xC9, 0x8B, 0xF0
    };
    const uint08 D3DDeviceSetFlickerFilterBytes[] = {
        0x8B, 0x0D, 0x80, 0x8F, 0x15, 0x00, 0x85, 0xC9,
        0xA1, 0x48, 0xA0, 0x15, 0x00, 0x56, 0x8B, 0x74
    };
    const uint08 D3DDeviceSetSoftDisplayFilterBytes[] = {
        0x8B, 0x0D, 0x7C, 0x8F, 0x15, 0x00, 0x85, 0xC9,
        0xA1, 0x48, 0xA0, 0x15, 0x00, 0x56, 0x8B, 0x74
    };
    const uint08 D3DDeviceSetRenderStateNotInlineBytes[] = {
        0x56, 0x8B, 0x74, 0x24, 0x08, 0x83, 0xFE, 0x5C,
        0x7D, 0x1F, 0x8B, 0x0C, 0xB5, 0xC0, 0x51, 0x1C
    };
    const uint08 D3DDeviceSetTextureStageStateNotInlineBytes[] = {
        0x8B, 0x44, 0x24, 0x08, 0x83, 0xF8, 0x0C, 0x7D,
        0x2E, 0x8B, 0x4C, 0x24, 0x04, 0xBA, 0x01, 0x00
    };
    const uint08 DSoundApuHeapAllocateAccountingBytes[] = {
        0xA1, 0x48, 0x70, 0x19, 0x00, 0x8B, 0x4B, 0x08,
        0x01, 0x08
    };
    const uint08 DSoundApuHeapAllocateAccountingPatch[] = {
        0x8B, 0x4B, 0x08, 0x01, 0x0D, 0xDC, 0x68, 0x19,
        0x00, 0x90
    };
    const uint08 DSoundApuHeapFreeAccountingBytes[] = {
        0xA1, 0x48, 0x70, 0x19, 0x00, 0x8B, 0x4E, 0x08,
        0x29, 0x08
    };
    const uint08 DSoundApuHeapFreeAccountingPatch[] = {
        0x8B, 0x4E, 0x08, 0x29, 0x0D, 0xDC, 0x68, 0x19,
        0x00, 0x90
    };
    const uint08 DSoundApuHeapCommitAccountingBytes[] = {
        0xA1, 0x4C, 0x70, 0x19, 0x00, 0x8B, 0x4D, 0x0C,
        0x01, 0x08
    };
    const uint08 DSoundApuHeapCommitAccountingPatch[] = {
        0x8B, 0x4D, 0x0C, 0x01, 0x0D, 0xD8, 0x68, 0x19,
        0x00, 0x90
    };
    const uint08 DSoundApuHeapResetAccountingBytes[] = {
        0xA1, 0x4C, 0x70, 0x19, 0x00, 0x83, 0x20, 0x00,
        0xA1, 0x48, 0x70, 0x19, 0x00, 0x83, 0x20, 0x00
    };
    const uint08 DSoundApuHeapResetAccountingPatch[] = {
        0x83, 0x25, 0xD8, 0x68, 0x19, 0x00, 0x00, 0x90,
        0x83, 0x25, 0xDC, 0x68, 0x19, 0x00, 0x00, 0x90
    };

    struct NestopiaFsCallbackPatch
    {
        const char* Name;
        uint32 From;
        uint32 To;
    };

    const NestopiaFsCallbackPatch XapiFsCallbackPatches[] = {
        { "Xapi thread start FS callback", 0x00132750, 0x00132767 },
        { "Xapi shutdown FS callback", 0x001331D9, 0x001331F2 },
        { "XapiProcessStartup FS notify", 0x001336AE, 0x001336F0 },
        { "Xapi handle FS callback", 0x00133CE9, 0x00133CFF },
        { "Xapi FS callback A", 0x00136B98, 0x00136BB1 },
        { "Xapi FS callback B", 0x00136C0C, 0x00136C25 },
        { "Xapi unwind FS callback A", 0x0013748B, 0x001374AA },
        { "Xapi unwind FS callback B", 0x001374BA, 0x001374D9 },
        { "D3D Present FS callback", 0x00151F25, 0x00151F79 }
    };

    const uint32 XapiThreadStartup = 0x00133215;
    const uint32 XapiInitProcess = 0x001346E6;
    const uint32 XLaunchNewImageA = 0x001325AC;
    const uint32 XapiProcessGetter = 0x0013331B;
    const uint32 QueryPerformanceCounter = 0x00132E0B;
    const uint32 XapiBugCheckGuard = 0x0013BB39;
    const uint32 XapiAfterBugCheckGuard = 0x0013BB4D;
    const uint32 XapiPerThreadData = 0x0013BB4F;
    const uint32 XapiGlobalDataFallback = 0x0013BB72;
    const uint32 D3DDeviceGetCreationParameters = 0x0014A7C0;
    const uint32 D3DDeviceSetFlickerFilter = 0x0014A960;
    const uint32 D3DDeviceSetSoftDisplayFilter = 0x0014A9B0;
    const uint32 D3DDeviceSetRenderStateNotInline = 0x0014BF50;
    const uint32 D3DDeviceSetTextureStageStateNotInline = 0x0014C990;
    const uint32 D3DDeferredRenderState = 0x00159F20;
    const uint32 D3DDeferredTextureState = 0x00159BB0;
    const uint32 DSoundApuHeapAllocateAccounting = 0x0017FB26;
    const uint32 DSoundApuHeapFreeAccounting = 0x0017FCA8;
    const uint32 DSoundApuHeapCommitAccounting = 0x0017FA55;
    const uint32 DSoundApuHeapResetAccounting = 0x0017F9C9;

    if(!EmuBytesMatch(XapiThreadStartup, XapiThreadStartupBytes, sizeof(XapiThreadStartupBytes), pXbeHeader))
    {
        printf("Emu (0x%lX): NestopiaX 1.3 bootstrap skipped; XapiThreadStartup bytes did not match.\n", GetCurrentThreadId());
        return;
    }

    if(!EmuBytesMatch(XapiInitProcess, XapiInitProcessBytes, sizeof(XapiInitProcessBytes), pXbeHeader))
    {
        printf("Emu (0x%lX): NestopiaX 1.3 bootstrap skipped; XapiInitProcess bytes did not match.\n", GetCurrentThreadId());
        return;
    }

    if(!EmuBytesMatch(XLaunchNewImageA, XLaunchNewImageABytes, sizeof(XLaunchNewImageABytes), pXbeHeader))
    {
        printf("Emu (0x%lX): NestopiaX 1.3 bootstrap skipped; XLaunchNewImageA bytes did not match.\n", GetCurrentThreadId());
        return;
    }

    if(!EmuBytesMatch(XapiProcessGetter, XapiProcessGetterBytes, sizeof(XapiProcessGetterBytes), pXbeHeader))
    {
        printf("Emu (0x%lX): NestopiaX 1.3 bootstrap skipped; XapiProcess getter bytes did not match.\n", GetCurrentThreadId());
        return;
    }

    if(!EmuBytesMatch(QueryPerformanceCounter, QueryPerformanceCounterBytes,
                      sizeof(QueryPerformanceCounterBytes), pXbeHeader))
    {
        printf("Emu (0x%lX): NestopiaX 1.3 bootstrap skipped; QueryPerformanceCounter bytes did not match.\n",
               GetCurrentThreadId());
        return;
    }

    if(!EmuBytesMatch(DSoundApuHeapAllocateAccounting, DSoundApuHeapAllocateAccountingBytes,
                      sizeof(DSoundApuHeapAllocateAccountingBytes), pXbeHeader) ||
       !EmuBytesMatch(DSoundApuHeapFreeAccounting, DSoundApuHeapFreeAccountingBytes,
                      sizeof(DSoundApuHeapFreeAccountingBytes), pXbeHeader) ||
       !EmuBytesMatch(DSoundApuHeapCommitAccounting, DSoundApuHeapCommitAccountingBytes,
                      sizeof(DSoundApuHeapCommitAccountingBytes), pXbeHeader) ||
       !EmuBytesMatch(DSoundApuHeapResetAccounting, DSoundApuHeapResetAccountingBytes,
                      sizeof(DSoundApuHeapResetAccountingBytes), pXbeHeader))
    {
        printf("Emu (0x%lX): NestopiaX 1.3 bootstrap skipped; DSOUND APU heap accounting bytes did not match.\n",
               GetCurrentThreadId());
        return;
    }

    if(!EmuBytesMatch(XapiBugCheckGuard, XapiBugCheckGuardBytes, sizeof(XapiBugCheckGuardBytes), pXbeHeader))
    {
        printf("Emu (0x%lX): NestopiaX 1.3 bootstrap skipped; Xapi bugcheck guard bytes did not match.\n", GetCurrentThreadId());
        return;
    }

    if(!EmuBytesMatch(XapiPerThreadData, XapiPerThreadDataBytes, sizeof(XapiPerThreadDataBytes), pXbeHeader))
    {
        printf("Emu (0x%lX): NestopiaX 1.3 bootstrap skipped; Xapi per-thread data bytes did not match.\n", GetCurrentThreadId());
        return;
    }

    if(!EmuBytesMatch(D3DDeviceGetCreationParameters,
                      D3DDeviceGetCreationParametersBytes,
                      sizeof(D3DDeviceGetCreationParametersBytes), pXbeHeader))
    {
        printf("Emu (0x%lX): NestopiaX 1.3 bootstrap skipped; "
               "D3DDevice_GetCreationParameters bytes did not match.\n",
               GetCurrentThreadId());
        return;
    }

    if(!EmuBytesMatch(D3DDeviceSetFlickerFilter,
                      D3DDeviceSetFlickerFilterBytes,
                      sizeof(D3DDeviceSetFlickerFilterBytes), pXbeHeader))
    {
        printf("Emu (0x%lX): NestopiaX 1.3 bootstrap skipped; "
               "D3DDevice_SetFlickerFilter bytes did not match.\n",
               GetCurrentThreadId());
        return;
    }

    if(!EmuBytesMatch(D3DDeviceSetSoftDisplayFilter,
                      D3DDeviceSetSoftDisplayFilterBytes,
                      sizeof(D3DDeviceSetSoftDisplayFilterBytes), pXbeHeader))
    {
        printf("Emu (0x%lX): NestopiaX 1.3 bootstrap skipped; "
               "D3DDevice_SetSoftDisplayFilter bytes did not match.\n",
               GetCurrentThreadId());
        return;
    }

    if(!EmuBytesMatch(D3DDeviceSetRenderStateNotInline,
                      D3DDeviceSetRenderStateNotInlineBytes,
                      sizeof(D3DDeviceSetRenderStateNotInlineBytes), pXbeHeader) ||
       !EmuBytesMatch(D3DDeviceSetTextureStageStateNotInline,
                      D3DDeviceSetTextureStageStateNotInlineBytes,
                      sizeof(D3DDeviceSetTextureStageStateNotInlineBytes), pXbeHeader))
    {
        printf("Emu (0x%lX): NestopiaX 1.3 bootstrap skipped; "
               "D3D deferred-state bytes did not match.\n",
               GetCurrentThreadId());
        return;
    }

    for(uint32 i = 0; i < sizeof(XapiFsCallbackPatches) / sizeof(XapiFsCallbackPatches[0]); i++)
    {
        if(!EmuBytesMatch(XapiFsCallbackPatches[i].From, XapiFsCallbackBytes, sizeof(XapiFsCallbackBytes), pXbeHeader))
        {
            printf("Emu (0x%lX): NestopiaX 1.3 bootstrap skipped; %s bytes did not match.\n",
                   GetCurrentThreadId(), XapiFsCallbackPatches[i].Name);
            return;
        }
    }

    printf("Emu (0x%lX): Installing NestopiaX 1.3 bootstrap HLE patches.\n", GetCurrentThreadId());
    printf("Emu (0x%lX): 0x%.08lX -> EmuXapiThreadStartup\n", GetCurrentThreadId(), XapiThreadStartup);
    printf("Emu (0x%lX): 0x%.08lX -> EmuNestopiaX13XapiInitProcess\n", GetCurrentThreadId(), XapiInitProcess);
    printf("Emu (0x%lX): 0x%.08lX -> EmuNestopiaX13XLaunchNewImageA\n", GetCurrentThreadId(), XLaunchNewImageA);
    printf("Emu (0x%lX): 0x%.08lX -> EmuNestopiaX13GetXapiProcess\n", GetCurrentThreadId(), XapiProcessGetter);
    printf("Emu (0x%lX): 0x%.08lX -> EmuNestopiaX13D3DDeviceGetCreationParameters\n",
           GetCurrentThreadId(), D3DDeviceGetCreationParameters);
    printf("Emu (0x%lX): 0x%.08lX -> EmuIDirect3DDevice8_SetFlickerFilter\n",
           GetCurrentThreadId(), D3DDeviceSetFlickerFilter);
    printf("Emu (0x%lX): 0x%.08lX -> EmuIDirect3DDevice8_SetSoftDisplayFilter\n",
           GetCurrentThreadId(), D3DDeviceSetSoftDisplayFilter);
    printf("Emu (0x%lX): NestopiaX 1.3 D3D deferred render=0x%.08lX "
           "texture=0x%.08lX.\n",
           GetCurrentThreadId(), D3DDeferredRenderState,
           D3DDeferredTextureState);
    printf("Emu (0x%lX): 0x%.08lX -> EmuQueryPerformanceCounter\n", GetCurrentThreadId(), QueryPerformanceCounter);
    printf("Emu (0x%lX): 0x%.08lX -> 0x%.08lX (skip FS bugcheck guard)\n", GetCurrentThreadId(), XapiBugCheckGuard, XapiAfterBugCheckGuard);
    printf("Emu (0x%lX): 0x%.08lX -> 0x%.08lX (use XAPI global data fallback)\n", GetCurrentThreadId(), XapiPerThreadData, XapiGlobalDataFallback);
    printf("Emu (0x%lX): 0x%.08lX -> 0x%.08lX (DSOUND APU heap used counter)\n",
           GetCurrentThreadId(), EmuNestopiaX13DSoundApuHeapUsedPointer, EmuNestopiaX13DSoundApuHeapUsedCounter);
    printf("Emu (0x%lX): 0x%.08lX -> 0x%.08lX (DSOUND APU heap committed counter)\n",
           GetCurrentThreadId(), EmuNestopiaX13DSoundApuHeapCommittedPointer, EmuNestopiaX13DSoundApuHeapCommittedCounter);
    printf("Emu (0x%lX): Patching NestopiaX 1.3 DSOUND APU heap accounting.\n", GetCurrentThreadId());
    for(uint32 i = 0; i < sizeof(XapiFsCallbackPatches) / sizeof(XapiFsCallbackPatches[0]); i++)
    {
        printf("Emu (0x%lX): 0x%.08lX -> 0x%.08lX (skip %s)\n",
               GetCurrentThreadId(), XapiFsCallbackPatches[i].From, XapiFsCallbackPatches[i].To,
               XapiFsCallbackPatches[i].Name);
    }

    EmuInstallWrapper((void*)XapiThreadStartup, XTL::EmuXapiThreadStartup);
    EmuInstallWrapper((void*)XapiInitProcess, EmuNestopiaX13XapiInitProcess);
    EmuInstallWrapper((void*)XLaunchNewImageA, EmuNestopiaX13XLaunchNewImageA);
    EmuInstallWrapper((void*)XapiProcessGetter, EmuNestopiaX13GetXapiProcess);
    EmuInstallWrapper((void*)D3DDeviceGetCreationParameters,
                      EmuNestopiaX13D3DDeviceGetCreationParameters);
    EmuInstallWrapper((void*)D3DDeviceSetFlickerFilter,
                      XTL::EmuIDirect3DDevice8_SetFlickerFilter);
    EmuInstallWrapper((void*)D3DDeviceSetSoftDisplayFilter,
                      XTL::EmuIDirect3DDevice8_SetSoftDisplayFilter);
    EmuInstallWrapper((void*)QueryPerformanceCounter, XTL::EmuQueryPerformanceCounter);
    EmuInstallWrapper((void*)XapiBugCheckGuard, (void*)XapiAfterBugCheckGuard);
    EmuInstallWrapper((void*)XapiPerThreadData, (void*)XapiGlobalDataFallback);
    for(uint32 i = 0; i < sizeof(XapiFsCallbackPatches) / sizeof(XapiFsCallbackPatches[0]); i++)
        EmuInstallWrapper((void*)XapiFsCallbackPatches[i].From, (void*)XapiFsCallbackPatches[i].To);

    XTL::EmuD3DDeferredRenderState = (DWORD*)D3DDeferredRenderState;
    XTL::EmuD3DDeferredTextureState = (DWORD*)D3DDeferredTextureState;
    for(uint32 i = 0; i < 174 - 92; ++i)
    {
        XTL::EmuD3DDeferredRenderState[i] = X_D3DRS_UNK;
    }
    for(uint32 i = 0; i < 4 * 32; ++i)
    {
        XTL::EmuD3DDeferredTextureState[i] = X_D3DTSS_UNK;
    }

    EmuInstallNestopiaX13DSoundCounters(true);
    EmuWriteBytes(DSoundApuHeapAllocateAccounting, DSoundApuHeapAllocateAccountingPatch,
                  sizeof(DSoundApuHeapAllocateAccountingPatch));
    EmuWriteBytes(DSoundApuHeapFreeAccounting, DSoundApuHeapFreeAccountingPatch,
                  sizeof(DSoundApuHeapFreeAccountingPatch));
    EmuWriteBytes(DSoundApuHeapCommitAccounting, DSoundApuHeapCommitAccountingPatch,
                  sizeof(DSoundApuHeapCommitAccountingPatch));
    EmuWriteBytes(DSoundApuHeapResetAccounting, DSoundApuHeapResetAccountingPatch,
                  sizeof(DSoundApuHeapResetAccountingPatch));
}

// ******************************************************************
// * func: EmuLocateFunction
// ******************************************************************
void* EmuLocateFunction(OOVPA* Oovpa, uint32 lower, uint32 upper)
{
    uint32 count = Oovpa->Count;

    // Skip out if this is an unnecessary search
    if(!bXRefFirstPass && Oovpa->XRefCount == 0 && Oovpa->XRefSaveIndex == (uint08)-1)
        return 0;

    // ******************************************************************
    // * Large
    // ******************************************************************
    if(Oovpa->Large == 1)
    {
        LOOVPA<1>* Loovpa = (LOOVPA<1>*)Oovpa;

        upper -= Loovpa->Lovp[count - 1].Offset;

        // ******************************************************************
        // * Search all of the image memory
        // ******************************************************************
        for(uint32 cur = lower; cur < upper; cur++)
        {
            uint32 v;

            // ******************************************************************
            // * check all cross references
            // ******************************************************************
            for(v = 0; v < Loovpa->XRefCount; v++)
            {
                uint32 Offset = Loovpa->Lovp[v].Offset;
                uint32 Value = Loovpa->Lovp[v].Value;

                uint32 RealValue = *(uint32*)(cur + Offset);

                if(XRefDataBase[Value] == -1)
                    goto skipout_L; // Unsatisfied XRef is not acceptable

                if(RealValue + cur + Offset + 4 != XRefDataBase[Value])
                    break;
            }

            // ******************************************************************
            // * check all pairs, moving on if any do not match
            // ******************************************************************
            for(v = 0; v < count; v++)
            {
                uint32 Offset = Loovpa->Lovp[v].Offset;
                uint32 Value = Loovpa->Lovp[v].Value;

                uint08 RealValue = *(uint08*)(cur + Offset);

                if(RealValue != Value)
                    break;
            }

            // ******************************************************************
            // * success if we found all pairs
            // ******************************************************************
            if(v == count)
            {
                if(Loovpa->XRefSaveIndex != (uint08)-1)
                {
                    if(XRefDataBase[Loovpa->XRefSaveIndex] == -1)
                    {
                        UnResolvedXRefs--;
                        XRefDataBase[Loovpa->XRefSaveIndex] = cur;

                        return (void*)cur;
                    }
                    else
                        return 0; // Already Found, no bother patching again
                }

                return (void*)cur;
            }

        skipout_L:;
        }
    }
    // ******************************************************************
    // * Small
    // ******************************************************************
    else
    {
        SOOVPA<1>* Soovpa = (SOOVPA<1>*)Oovpa;

        upper -= Soovpa->Sovp[count - 1].Offset;

        // ******************************************************************
        // * Search all of the image memory
        // ******************************************************************
        for(uint32 cur = lower; cur < upper; cur++)
        {
            uint32 v;

            //            if( (cur == 0x0006A6C6) && (Soovpa->Sovp[v].Value == XREF_SETCURRENTPOSITION2) )
            //                _asm int 3
            // ******************************************************************
            // * check all cross references
            // ******************************************************************
            for(v = 0; v < Soovpa->XRefCount; v++)
            {
                uint32 Offset = Soovpa->Sovp[v].Offset;
                uint32 Value = Soovpa->Sovp[v].Value;

                uint32 RealValue = *(uint32*)(cur + Offset);

                if(XRefDataBase[Value] == -1)
                    goto skipout_S; // Unsatisfied XRef is not acceptable

                if((RealValue + cur + Offset + 4 != XRefDataBase[Value]))
                    break;
            }

            // check OV pairs if all xrefs matched
            if(v == Soovpa->XRefCount)
            {
                // ******************************************************************
                // * check all pairs, moving on if any do not match
                // ******************************************************************
                for(; v < count; v++)
                {
                    uint32 Offset = Soovpa->Sovp[v].Offset;
                    uint32 Value = Soovpa->Sovp[v].Value;

                    uint08 RealValue = *(uint08*)(cur + Offset);

                    if(RealValue != Value)
                        break;
                }
            }

            // ******************************************************************
            // * success if we found all pairs
            // ******************************************************************
            if(v == count)
            {
                if(Soovpa->XRefSaveIndex != (uint08)-1)
                {
                    if(XRefDataBase[Soovpa->XRefSaveIndex] == -1)
                    {
                        UnResolvedXRefs--;
                        XRefDataBase[Soovpa->XRefSaveIndex] = cur;

                        return (void*)cur;
                    }
                    else
                        return 0; // Already Found, no bother patching again
                }

                return (void*)cur;
            }

        skipout_S:;
        }
    }

    return 0;
}

// ******************************************************************
// * func: EmuInstallWrappers
// ******************************************************************
void EmuInstallWrappers(OOVPATable* OovpaTable, uint32 OovpaTableSize, void (*Entry)(), Xbe::Header* pXbeHeader,
                        bool nativeHeap)
{
    uint32 lower = pXbeHeader->dwBaseAddr;
    uint32 upper = pXbeHeader->dwBaseAddr + pXbeHeader->dwSizeofImage;

    // Opt-in install trace (CXBX_HLE_TRACE): one line per patch with the
    // table entry index, so hook installation can be audited in builds
    // without _DEBUG_TRACE (which carries the entry names).
    static int HleTrace = -1;
    if(HleTrace < 0)
        HleTrace = (getenv("CXBX_HLE_TRACE") != NULL) ? 1 : 0;

    // ******************************************************************
    // * traverse the full OOVPA table
    // ******************************************************************
    for(uint32 a = 0; a < OovpaTableSize / sizeof(OOVPATable); a++)
    {
        // WhiteOut uses aligned SSE stores into heap blocks. Keep the whole
        // guest heap API together to preserve the XDK's 16-byte alignment.
        const auto redirect = OovpaTable[a].lpRedirect;
        if(nativeHeap && (redirect == reinterpret_cast<void*>(XTL::EmuRtlCreateHeap) ||
                          redirect == reinterpret_cast<void*>(XTL::EmuRtlAllocateHeap) ||
                          redirect == reinterpret_cast<void*>(XTL::EmuRtlFreeHeap) ||
                          redirect == reinterpret_cast<void*>(XTL::EmuRtlSizeHeap)))
        {
            continue;
        }
        OOVPA* Oovpa = OovpaTable[a].Oovpa;

        uint32 scan = lower;
        uint32 Matches = 0;

        do
        {
            void* pFunc = EmuLocateFunction(Oovpa, scan, upper);

            if(pFunc == 0)
                break;

            Matches++;

#ifdef _DEBUG_TRACE
            printf("Emu (0x%X): 0x%.08X -> %s\n", GetCurrentThreadId(), pFunc, OovpaTable[a].szFuncName);
#endif

            if(HleTrace)
                printf("HLE| patch entry=%u addr=0x%.08X redirect=0x%.08X flags=%u\n",
                       a, (uint32)pFunc, (uint32)OovpaTable[a].lpRedirect, OovpaTable[a].Flags);

            if(OovpaTable[a].lpRedirect == 0)
                EmuInstallWrapper(pFunc, EmuXRefFailure);
            else
                EmuInstallWrapper(pFunc, OovpaTable[a].lpRedirect);

            // A PATCH_ALL entry keeps scanning past the match; the E9 jmp
            // just written makes re-matching the same address impossible.
            scan = (uint32)pFunc + 1;
        } while(OovpaTable[a].Flags & OOVPA_FLAG_PATCH_ALL);

        // The miss side of the report: an entry whose signature found no body
        // in this image (XRef consumers can also legitimately miss on pass 0,
        // before their save slots fill). Without this line the gap between
        // "table Found" and "what actually hooked" is invisible -- the exact
        // blind spot behind the unhooked DSOUND Play chain.
        if(HleTrace && Matches == 0)
            printf("HLE| miss entry=%u\n", a);
    }
}

// ******************************************************************
// * func: EmuXRefFailure
// ******************************************************************
void EmuXRefFailure()
{
    EmuSwapFS(); // Win2k/XP FS

    printf("Emu (0x%lX): XRef-only function called from guest return address 0x%.08lX.\n",
           GetCurrentThreadId(), (ULONG)__builtin_return_address(0));
    fflush(stdout);

    EmuCleanup("XRef-only function body reached. Fatal Error.");
}

// ******************************************************************
// * func: EmuException
// ******************************************************************
int EmuException(LPEXCEPTION_POINTERS e)
{
    // Re-anchor the content-swap role to the faulting EIP (see
    // EmuVectoredExceptionHandler) -- this filter can run after an unwind
    // already skipped balancing EmuSwapFS calls.
    EmuFsSwapEnsureRole((ULONG)e->ContextRecord->Eip < 0x10000000);

    bool WasXboxFS = EmuIsXboxFS();

    if(WasXboxFS)
        EmuSwapFS();

    if(EmuTryEmulateRdmsr(e))
    {
        if(WasXboxFS)
            EmuSwapFS();

        return EXCEPTION_CONTINUE_EXECUTION;
    }

    if(EmuTryEmulatePortIo(e))
    {
        if(WasXboxFS)
            EmuSwapFS();

        return EXCEPTION_CONTINUE_EXECUTION;
    }

    if(EmuTryEmulatePhysicalMapAccess(e))
    {
        if(WasXboxFS)
            EmuSwapFS();

        return EXCEPTION_CONTINUE_EXECUTION;
    }

    if(EmuTryEmulateMmioAccess(e))
    {
        if(WasXboxFS)
            EmuSwapFS();

        return EXCEPTION_CONTINUE_EXECUTION;
    }

    // ******************************************************************
    // * Debugging Information
    // ******************************************************************
    {
        cxbx::trace::RecordFlight(cxbx::trace::Event::Exception,
                                  static_cast<std::uint32_t>(e->ExceptionRecord->ExceptionCode));
        cxbx::trace::DumpFlightEmergency();
        printf("Emu (0x%X): * * * * * EXCEPTION * * * * *\n", GetCurrentThreadId());
        printf("Emu (0x%X): Recieved Exception [0x%.08X]@0x%.08X\n", GetCurrentThreadId(), e->ExceptionRecord->ExceptionCode, e->ContextRecord->Eip);
        printf("Emu (0x%X): ESP=0x%.08X EBP=0x%.08X\n", GetCurrentThreadId(), e->ContextRecord->Esp, e->ContextRecord->Ebp);
        __try
        {
            DWORD* Stack = (DWORD*)e->ContextRecord->Esp;

            printf("Emu (0x%X): Stack: 0x%.08X 0x%.08X 0x%.08X 0x%.08X 0x%.08X 0x%.08X 0x%.08X 0x%.08X\n",
                   GetCurrentThreadId(), Stack[0], Stack[1], Stack[2], Stack[3], Stack[4], Stack[5], Stack[6], Stack[7]);
        }
        __except(EXCEPTION_EXECUTE_HANDLER)
        {
            printf("Emu (0x%X): Stack unavailable.\n", GetCurrentThreadId());
        }
        printf("Emu (0x%X): * * * * * EXCEPTION * * * * *\n", GetCurrentThreadId());
    }

    fflush(stdout);

    // ******************************************************************
    // * Notify User
    // ******************************************************************
    {
        char buffer[256];

        sprintf(buffer, "Recieved Exception [0x%.08X]@0x%.08X\n\nPress 'OK' to terminate emulation.\nPress 'Cancel' to debug.", e->ExceptionRecord->ExceptionCode, e->ContextRecord->Eip);

        char szLogFile[260];

        // Survive a worker thread's unrecoverable fault (opt-in): let the
        // faulting thread unwind to its PCSTProxy __except and die alone,
        // instead of terminating the whole title. The initial/render thread
        // stays fatal so a broken render path is still surfaced.
        if(g_EmuInitialThreadId != 0 && GetCurrentThreadId() != g_EmuInitialThreadId &&
           getenv("CXBX_SURVIVE_THREAD_FAULT") != NULL)
        {
            printf("Emu (0x%X): worker thread fault survived -- terminating this thread only.\n",
                   GetCurrentThreadId());
            fflush(stdout);
            if(WasXboxFS)
                EmuSwapFS();
            return EXCEPTION_EXECUTE_HANDLER;
        }

        if(EmuGetLogFile(szLogFile, sizeof(szLogFile)))
            ExitProcess(e->ExceptionRecord->ExceptionCode);

        if(MessageBox(XTL::g_hEmuWindow, buffer, "cxbx", MB_ICONSTOP | MB_OKCANCEL) == IDOK)
            ExitProcess(1);
    }

    // Restore the role the faulting code held (the entry swap above moved to the
    // host role); without this, declining the search in the Xbox role leaves the
    // slots inverted for whatever handler runs next.
    if(WasXboxFS)
        EmuSwapFS();

    return EXCEPTION_CONTINUE_SEARCH;
}

// ******************************************************************
// * func: ExitException
// ******************************************************************
int ExitException(LPEXCEPTION_POINTERS e)
{
    if(EmuIsXboxFS())
        EmuSwapFS();

    static int count = 0;

    // ******************************************************************
    // * Debugging Information
    // ******************************************************************
    {
        printf("Emu (0x%X): * * * * * EXCEPTION * * * * *\n", GetCurrentThreadId());
        printf("Emu (0x%X): Recieved Exception [0x%.08X]@0x%.08X\n", GetCurrentThreadId(), e->ExceptionRecord->ExceptionCode, e->ContextRecord->Eip);
        printf("Emu (0x%X): * * * * * EXCEPTION * * * * *\n", GetCurrentThreadId());
    }

    fflush(stdout);

    MessageBox(XTL::g_hEmuWindow, "Warning: Could not safely terminate process!", "cxbx", MB_OK);

    count++;

    if(count > 1)
    {
        MessageBox(XTL::g_hEmuWindow, "Warning: Multiple Problems!", "cxbx", MB_OK);
        return EXCEPTION_CONTINUE_SEARCH;
    }

    ExitProcess(1);

    return EXCEPTION_CONTINUE_SEARCH;
}
