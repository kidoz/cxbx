// ******************************************************************
// *
// *    .,-:::::    .,::      .::::::::.    .,::      .:
// *  ,;;;'````'    `;;;,  .,;;  ;;;'';;'   `;;;,  .,;;
// *  [[[             '[[,,[['   [[[__[[\.    '[[,,[['
// *  $$$              Y$$$P     $$""""Y$$     Y$$$P
// *  `88bo,__,o,    oP"``"Yo,  _88o,,od8P   oP"``"Yo,
// *    "YUMMMMMP",m"       "Mm,""YUMMMP" ,m"       "Mm,
// *
// *   cxbx->win32->cxbx->xbe_to_pe_converter.cpp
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
#include "xbe_to_pe_converter.h"
#include "executable_prolog.h"
#include "emulation_runtime.h"

#include <cstdint>
#include <new>

namespace
{
// Upper bound for any section generated from an XBE. Retail images are far
// smaller; the cap keeps malformed sizes from wrapping 32-bit arithmetic or
// starting multi-gigabyte allocations in the launcher.
constexpr uint32 kMaxGeneratedSectionBytes = 256u * 1024u * 1024u;

bool CheckedAdd32(uint32 Left, uint32 Right, uint32& Result)
{
    const std::uint64_t Sum = static_cast<std::uint64_t>(Left) + Right;
    if(Sum > 0xFFFFFFFFull)
    {
        return false;
    }
    Result = static_cast<uint32>(Sum);
    return true;
}

bool CheckedRoundUp32(uint32 Value, uint32 Alignment, uint32& Result)
{
    if(Alignment == 0)
    {
        return false;
    }
    const std::uint64_t Rounded =
        (static_cast<std::uint64_t>(Value) + Alignment - 1u) / Alignment * Alignment;
    if(Rounded > 0xFFFFFFFFull)
    {
        return false;
    }
    Result = static_cast<uint32>(Rounded);
    return true;
}
} // namespace

// ******************************************************************
// * constructor
// ******************************************************************
EmuExe::EmuExe(Xbe* x_Xbe, DebugMode x_debug_mode, char* x_debug_filename) : Exe()
{
    ConstructorInit();

    printf("EmuExe::EmuExe: Generating Exe file...\n");

    // Validate the parsed XBE image before any generated section arithmetic or
    // copy trusts its values.
    if(x_Xbe == NULL || x_Xbe->GetError() != 0 || x_debug_filename == NULL)
    {
        SetError("Cannot convert an invalid XBE.", true);
        return;
    }
    const uint32 XbeSectionCount = x_Xbe->m_Header.dwSections;
    if(XbeSectionCount == 0 || XbeSectionCount > 65533u ||
       x_Xbe->m_SectionHeader == NULL || x_Xbe->m_szSectionName == NULL ||
       x_Xbe->m_bzSection == NULL)
    {
        SetError("XBE section data is incomplete.", true);
        return;
    }
    if(x_Xbe->m_Header.dwSizeofHeaders < sizeof(Xbe::Header) ||
       (x_Xbe->m_Header.dwSizeofHeaders > sizeof(Xbe::Header) &&
        x_Xbe->m_HeaderEx == NULL))
    {
        SetError("XBE header data is incomplete.", true);
        return;
    }
    if(x_Xbe->m_Header.dwLibraryVersions > 1024u ||
       (x_Xbe->m_Header.dwLibraryVersions != 0 && x_Xbe->m_LibraryVersion == NULL))
    {
        SetError("XBE library version data is invalid.", true);
        return;
    }

    // ******************************************************************
    // * generate pe header
    // ******************************************************************
    {
        printf("EmuExe::EmuExe: Generating PE header...");

        m_Header.m_magic = *(uint32*)"PE\0\0";                          // magic number : "PE\0\0"
        m_Header.m_machine = IMAGE_FILE_MACHINE_I386;                   // machine type : i386
        m_Header.m_sections = (uint16)(x_Xbe->m_Header.dwSections + 2); // xbe sections + .cxbximp + .cxbxplg
        m_Header.m_timedate = x_Xbe->m_Header.dwTimeDate;               // time/date stamp
        m_Header.m_symbol_table_addr = 0;                               // unused
        m_Header.m_symbols = 0;                                         // unused
        m_Header.m_sizeof_optional_header = sizeof(OptionalHeader);     // size of optional header
        // 0x010F (relocs stripped, executable, line/local syms stripped,
        // 32-bit) plus IMAGE_FILE_LARGE_ADDRESS_AWARE (0x0020): the emulator
        // backs parts of the Xbox physical window at 0x80000000+ with real
        // mappings (see EmuInit's page-0 window), which the OS only grants to
        // large-address-aware processes. The launcher reserves the trap
        // apertures before the heap can claim them (see win_main.cpp).
        m_Header.m_characteristics = 0x012F;

        printf("OK\n");
    }

    // ******************************************************************
    // * generate optional header
    // ******************************************************************
    {
        printf("EmuExe::EmuExe: Generating Optional Header...");

        m_OptionalHeader.m_magic = 0x010B; // magic number : 0x010B

        // ******************************************************************
        // * abitrary linker version : 6.0
        // ******************************************************************
        m_OptionalHeader.m_linker_version_major = 0x06;
        m_OptionalHeader.m_linker_version_minor = 0x00;

        // ******************************************************************
        // * size of headers
        // ******************************************************************
        m_OptionalHeader.m_sizeof_headers = sizeof(bzDOSStub) + sizeof(m_Header);
        m_OptionalHeader.m_sizeof_headers += sizeof(m_OptionalHeader) + sizeof(*m_SectionHeader) * m_Header.m_sections;
        m_OptionalHeader.m_sizeof_headers = RoundUp(m_OptionalHeader.m_sizeof_headers, PE_FILE_ALIGN);

        m_OptionalHeader.m_image_base = x_Xbe->m_Header.dwBaseAddr;

        m_OptionalHeader.m_section_alignment = PE_SEGM_ALIGN;
        m_OptionalHeader.m_file_alignment = PE_FILE_ALIGN;

        // ******************************************************************
        // * OS version : 4.0
        // ******************************************************************
        m_OptionalHeader.m_os_version_major = 0x0004;
        m_OptionalHeader.m_os_version_minor = 0x0000;

        // ******************************************************************
        // * image version : 0.0
        // ******************************************************************
        m_OptionalHeader.m_image_version_major = 0x0000;
        m_OptionalHeader.m_image_version_minor = 0x0000;

        // ******************************************************************
        // * subsystem version : 4.0
        // ******************************************************************
        m_OptionalHeader.m_subsystem_version_major = 0x0004;
        m_OptionalHeader.m_subsystem_version_minor = 0x0000;

        m_OptionalHeader.m_win32_version = 0x00000000;
        m_OptionalHeader.m_checksum = 0x00000000;
        m_OptionalHeader.m_subsystem = IMAGE_SUBSYSTEM_WINDOWS_GUI;

        // ******************************************************************
        // * no special dll characteristics are necessary
        // ******************************************************************
        m_OptionalHeader.m_dll_characteristics = 0x0000;

        // ******************************************************************
        // * TODO: for each of these, check for bad values and correct them
        // ******************************************************************
        m_OptionalHeader.m_sizeof_stack_reserve = 0x00100000;
        m_OptionalHeader.m_sizeof_stack_commit = x_Xbe->m_Header.dwPeStackCommit;
        m_OptionalHeader.m_sizeof_heap_reserve = x_Xbe->m_Header.dwPeHeapReserve;
        m_OptionalHeader.m_sizeof_heap_commit = x_Xbe->m_Header.dwPeHeapCommit;

        // ******************************************************************
        // * this member is obsolete, so we'll just set it to zero
        // ******************************************************************
        m_OptionalHeader.m_loader_flags = 0x00000000;

        // ******************************************************************
        // * we'll set this to the typical 0x10 (16)
        // ******************************************************************
        m_OptionalHeader.m_data_directories = 0x10;

        // ******************************************************************
        // * clear all data directories (we'll setup some later)
        // ******************************************************************
        for(uint32 d = 0; d < m_OptionalHeader.m_data_directories; d++)
        {
            m_OptionalHeader.m_image_data_directory[d].m_virtual_addr = 0;
            m_OptionalHeader.m_image_data_directory[d].m_size = 0;
        }

        printf("OK\n");
    }

    // ******************************************************************
    // * generate section headers
    // ******************************************************************
    {
        printf("EmuExe::EmuExe: Generating Section Headers...\n");

        m_SectionHeader = new(std::nothrow) SectionHeader[m_Header.m_sections]();
        if(m_SectionHeader == NULL)
        {
            SetError("Out of memory generating section headers.", true);
            return;
        }

        // ******************************************************************
        // * start appending section headers at this point
        // ******************************************************************
        uint32 dwSectionCursor = RoundUp(m_OptionalHeader.m_sizeof_headers, 0x1000);

        // ******************************************************************
        // * generate xbe section headers
        // ******************************************************************
        {
            for(uint32 v = 0; v < XbeSectionCount; v++)
            {
                printf("EmuExe::EmuExe: Generating Section Header 0x%.04X...", v);

                // ******************************************************************
                // * generate xbe section name
                // ******************************************************************
                {
                    memset(m_SectionHeader[v].m_name, 0, 8);

                    for(int c = 0; c < 8; c++)
                    {
                        m_SectionHeader[v].m_name[c] = x_Xbe->m_szSectionName[v][c];

                        if(m_SectionHeader[v].m_name[c] == '\0')
                            break;
                    }
                }

                // ******************************************************************
                // * generate xbe section virtual size / addr
                // ******************************************************************
                uint32 VirtSize = x_Xbe->m_SectionHeader[v].dwVirtualSize;
                if(VirtSize > kMaxGeneratedSectionBytes ||
                   x_Xbe->m_SectionHeader[v].dwVirtualAddr < x_Xbe->m_Header.dwBaseAddr)
                {
                    SetError("XBE section virtual range is invalid.", true);
                    return;
                }
                const uint32 VirtAddr =
                    x_Xbe->m_SectionHeader[v].dwVirtualAddr - x_Xbe->m_Header.dwBaseAddr;
                m_SectionHeader[v].m_virtual_size = VirtSize;
                m_SectionHeader[v].m_virtual_addr = VirtAddr;

                // ******************************************************************
                // * generate xbe section raw size / addr
                // ******************************************************************
                {
                    // TODO: get this working such that m_sizeof_raw can be the actual raw size, not virtual size
                    uint32 RawSize = 0;
                    if(!CheckedRoundUp32(VirtSize, PE_FILE_ALIGN, RawSize) ||
                       RawSize > kMaxGeneratedSectionBytes)
                    {
                        SetError("XBE section raw size is invalid.", true);
                        return;
                    }

                    // The section alignment is sub-page, so Windows maps the exe
                    // flat -- file offset must equal the virtual address. Placing
                    // sections at a running cursor instead only works when the XBE
                    // has no virtual gaps; a title that does (e.g. CDX, whose first
                    // section is at RVA 0x2000 while the packed cursor is 0x1000)
                    // then loads with every section shifted and Windows rejects it
                    // (ERROR_BAD_EXE_FORMAT). Anchor raw address to virtual address.
                    uint32 RawAddr = m_SectionHeader[v].m_virtual_addr;

                    m_SectionHeader[v].m_sizeof_raw = RawSize;
                    m_SectionHeader[v].m_raw_addr = RawAddr;

                    uint32 NextSectionCursor = 0;
                    if(!CheckedAdd32(dwSectionCursor, RawSize, NextSectionCursor))
                    {
                        SetError("Generated section table is too large.", true);
                        return;
                    }
                    dwSectionCursor = NextSectionCursor;
                }

                // ******************************************************************
                // * relocation / line numbers will not exist
                // ******************************************************************
                {
                    m_SectionHeader[v].m_relocations_addr = 0;
                    m_SectionHeader[v].m_linenumbers_addr = 0;

                    m_SectionHeader[v].m_relocations = 0;
                    m_SectionHeader[v].m_linenumbers = 0;
                }

                // ******************************************************************
                // * generate flags for this xbe section
                // ******************************************************************
                {
                    uint32 flags = IMAGE_SCN_MEM_READ;

                    if(x_Xbe->m_SectionHeader[v].dwFlags.bExecutable)
                    {
                        flags |= IMAGE_SCN_MEM_EXECUTE;
                        flags |= IMAGE_SCN_CNT_CODE;
                    }
                    else
                    {
                        flags |= IMAGE_SCN_CNT_INITIALIZED_DATA;
                    }

                    if(x_Xbe->m_SectionHeader[v].dwFlags.bWritable)
                        flags |= IMAGE_SCN_MEM_WRITE;

                    m_SectionHeader[v].m_characteristics = flags;
                }

                printf("OK\n");
            }
        }

        // ******************************************************************
        // * generate .cxbximp section header
        // ******************************************************************
        {
            uint32 i = m_Header.m_sections - 2;

            printf("EmuExe::EmuExe: Generating Section Header 0x%.04X (.cxbximp)...", i);

            memcpy(m_SectionHeader[i].m_name, ".cxbximp", 8);

            // ******************************************************************
            // * generate .cxbximp section virtual size / addr
            // ******************************************************************
            {
                uint32 previousEnd = 0;
                uint32 virt_size = 0;
                uint32 virt_addr = 0;
                uint32 raw_size = 0;
                if(!CheckedAdd32(m_SectionHeader[i - 1].m_virtual_addr,
                                 m_SectionHeader[i - 1].m_virtual_size, previousEnd) ||
                   !CheckedRoundUp32(previousEnd, PE_SEGM_ALIGN, virt_addr) ||
                   !CheckedRoundUp32(0x6E, PE_SEGM_ALIGN, virt_size) ||
                   !CheckedRoundUp32(virt_size, PE_FILE_ALIGN, raw_size) || raw_size < 0x56)
                {
                    SetError("XBE section addresses overflow the generated image.", true);
                    return;
                }

                m_SectionHeader[i].m_virtual_size = virt_size;
                m_SectionHeader[i].m_virtual_addr = virt_addr;
                m_SectionHeader[i].m_sizeof_raw = raw_size;
                m_SectionHeader[i].m_raw_addr = virt_addr; // flat map: raw == VA

                uint32 nextCursor = 0;
                if(!CheckedAdd32(dwSectionCursor, raw_size, nextCursor))
                {
                    SetError("Generated section table is too large.", true);
                    return;
                }
                dwSectionCursor = nextCursor;
            }

            // ******************************************************************
            // * relocation / line numbers will not exist
            // ******************************************************************
            {
                m_SectionHeader[i].m_relocations_addr = 0;
                m_SectionHeader[i].m_linenumbers_addr = 0;

                m_SectionHeader[i].m_relocations = 0;
                m_SectionHeader[i].m_linenumbers = 0;
            }

            // ******************************************************************
            // * make this section readable initialized data
            // ******************************************************************
            m_SectionHeader[i].m_characteristics = IMAGE_SCN_MEM_READ | IMAGE_SCN_CNT_INITIALIZED_DATA;

            // ******************************************************************
            // * update import table directory entry
            // ******************************************************************
            m_OptionalHeader.m_image_data_directory[IMAGE_DIRECTORY_ENTRY_IMPORT].m_virtual_addr = m_SectionHeader[i].m_virtual_addr + 0x08;
            m_OptionalHeader.m_image_data_directory[IMAGE_DIRECTORY_ENTRY_IMPORT].m_size = 0x28;

            // ******************************************************************
            // * update import address table directory entry
            // ******************************************************************
            m_OptionalHeader.m_image_data_directory[IMAGE_DIRECTORY_ENTRY_IAT].m_virtual_addr = m_SectionHeader[i].m_virtual_addr;
            m_OptionalHeader.m_image_data_directory[IMAGE_DIRECTORY_ENTRY_IAT].m_size = 0x08;

            printf("OK\n");
        }

        // ******************************************************************
        // * generate .cxbxplg section header
        // ******************************************************************
        {
            uint32 i = m_Header.m_sections - 1;

            printf("EmuExe::EmuExe: Generating Section Header 0x%.04X (.cxbxplg)...", i);

            memcpy(m_SectionHeader[i].m_name, ".cxbxplg", 8);

            // ******************************************************************
            // * generate .cxbxplg section virtual size / addr
            // ******************************************************************
            {
                // an XBE without a TLS directory (hand-written titles, e.g. the
                // EvolutionX dashboard) has m_TLS == 0; the section body and the
                // entry plug already handle that (pTLS/pTLSData = 0)
                uint32 tls_data_size = 0;
                if(x_Xbe->m_TLS != 0)
                {
                    if(x_Xbe->m_TLS->dwDataEndAddr < x_Xbe->m_TLS->dwDataStartAddr)
                    {
                        SetError("XBE TLS range is invalid.", true);
                        return;
                    }
                    const uint32 Difference =
                        x_Xbe->m_TLS->dwDataEndAddr - x_Xbe->m_TLS->dwDataStartAddr;
                    if(Difference > kMaxGeneratedSectionBytes ||
                       (Difference != 0 &&
                        !x_Xbe->IsValidVirtualRange(x_Xbe->m_TLS->dwDataStartAddr, Difference)))
                    {
                        SetError("XBE TLS data lies outside the image.", true);
                        return;
                    }
                    tls_data_size = Difference;
                }

                const std::uint64_t LibraryBytes =
                    static_cast<std::uint64_t>(sizeof(Xbe::LibraryVersion)) *
                    x_Xbe->m_Header.dwLibraryVersions;
                const std::uint64_t VirtualSize64 =
                    static_cast<std::uint64_t>(m_OptionalHeader.m_image_base) + 0x100ull +
                    x_Xbe->m_Header.dwSizeofHeaders + 260ull + LibraryBytes +
                    sizeof(Xbe::TLS) + tls_data_size;
                if(VirtualSize64 > kMaxGeneratedSectionBytes)
                {
                    SetError("XBE metadata is too large for a generated section.", true);
                    return;
                }

                uint32 previousEnd = 0;
                uint32 virt_size = 0;
                uint32 virt_addr = 0;
                if(!CheckedRoundUp32(static_cast<uint32>(VirtualSize64), 0x1000, virt_size) ||
                   !CheckedAdd32(m_SectionHeader[i - 1].m_virtual_addr,
                                 m_SectionHeader[i - 1].m_virtual_size, previousEnd) ||
                   !CheckedRoundUp32(previousEnd, PE_SEGM_ALIGN, virt_addr))
                {
                    SetError("XBE section addresses overflow the generated image.", true);
                    return;
                }

                // Pad the final section until the module spans the low 16 MiB
                // guest window (the flat 0x20-aligned image the loader maps
                // requires raw size == virtual size, so the generated exe
                // grows by the pad; it is a throwaway under %TEMP%). The NT process
                // bootstrap parks host artifacts in the lowest free region --
                // C_1252.NLS was observed at 0x000E0000 and the initial thread
                // stack at 0x00400000, both mapped before any emulator code
                // runs -- inside address space that on hardware belongs to the
                // title (the EvolutionX dashboard re-allocates and rewrites
                // base..0x597000 for its unpacked image). A module that spans
                // the window makes the kernel place all of those above it, and
                // the XBE-image alias path in NtAllocateVirtualMemory hands
                // the module-backed pages to the guest on request.
                {
                    // Opt-in via CXBX_GUEST_LOW_WINDOW=1: known to unblock the
                    // EvolutionX dashboard, but the raw-pushbuffer (pbkit)
                    // titles fail pb_init with the window spanned -- keep the
                    // suite's layout byte-identical until that interaction is
                    // understood.
                    char guest_window[8] = { 0 };
                    const uint32 guest_window_end =
                        GetEnvironmentVariableA("CXBX_GUEST_LOW_WINDOW", guest_window,
                                                sizeof(guest_window)) != 0 &&
                                guest_window[0] != '0'
                            ? 0x01000000
                            : 0;
                    uint32 image_end = 0;
                    if(!CheckedAdd32(m_OptionalHeader.m_image_base, virt_addr, image_end) ||
                       !CheckedAdd32(image_end, virt_size, image_end))
                    {
                        SetError("XBE section addresses overflow the generated image.", true);
                        return;
                    }
                    uint32 padding = 0;
                    if(image_end < guest_window_end)
                    {
                        padding = guest_window_end - image_end;
                    }
                    else
                    {
                        uint32 paddedEnd = 0;
                        if(!CheckedRoundUp32(image_end, 0x10000, paddedEnd))
                        {
                            SetError("XBE section addresses overflow the generated image.", true);
                            return;
                        }
                        padding = paddedEnd - image_end;
                    }
                    uint32 paddedSize = 0;
                    if(!CheckedAdd32(virt_size, padding, paddedSize) ||
                       paddedSize > kMaxGeneratedSectionBytes)
                    {
                        SetError("Generated section is too large.", true);
                        return;
                    }
                    virt_size = paddedSize;
                }

                const std::uint64_t RequiredBytes =
                    0x100ull + sizeof(Xbe::Header) +
                    (x_Xbe->m_Header.dwSizeofHeaders > sizeof(Xbe::Header)
                         ? x_Xbe->m_Header.dwSizeofHeaders - sizeof(Xbe::Header)
                         : 0ull) +
                    260ull + LibraryBytes +
                    (x_Xbe->m_TLS != 0 ? sizeof(Xbe::TLS) + tls_data_size : 0ull);
                if(RequiredBytes > virt_size)
                {
                    SetError("Generated section is too small for the XBE metadata.", true);
                    return;
                }

                m_SectionHeader[i].m_virtual_size = virt_size;
                m_SectionHeader[i].m_virtual_addr = virt_addr;

                // our entry point should be the first bytes in this section
                m_OptionalHeader.m_entry = virt_addr;
            }

            // ******************************************************************
            // * generate .cxbxplg section raw size / addr
            // ******************************************************************
            {
                uint32 raw_size = 0;
                if(!CheckedRoundUp32(m_SectionHeader[i].m_virtual_size, PE_FILE_ALIGN, raw_size))
                {
                    SetError("Generated section raw size is invalid.", true);
                    return;
                }

                m_SectionHeader[i].m_sizeof_raw = raw_size;
                m_SectionHeader[i].m_raw_addr = m_SectionHeader[i].m_virtual_addr; // flat map: raw == VA

                uint32 nextCursor = 0;
                if(!CheckedAdd32(dwSectionCursor, raw_size, nextCursor))
                {
                    SetError("Generated section table is too large.", true);
                    return;
                }
                dwSectionCursor = nextCursor;
            }

            // ******************************************************************
            // * relocation / line numbers will not exist
            // ******************************************************************
            {
                m_SectionHeader[i].m_relocations_addr = 0;
                m_SectionHeader[i].m_linenumbers_addr = 0;

                m_SectionHeader[i].m_relocations = 0;
                m_SectionHeader[i].m_linenumbers = 0;
            }

            // ******************************************************************
            // * make this section readable and executable
            // ******************************************************************
            m_SectionHeader[i].m_characteristics = IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_CNT_CODE;

            printf("OK\n");
        }
    }

    // ******************************************************************
    // * generate sections
    // ******************************************************************
    {
        printf("EmuExe::EmuExe: Generating Sections...\n");

        m_bzSection = new(std::nothrow) uint08*[m_Header.m_sections]();
        if(m_bzSection == NULL)
        {
            SetError("Out of memory generating sections.", true);
            return;
        }

        // ******************************************************************
        // * generate xbe sections
        // ******************************************************************
        for(uint32 v = 0; v < XbeSectionCount; v++)
        {
            printf("EmuExe::EmuExe: Generating Section 0x%.04X...", v);

            const uint32 SectionSize = m_SectionHeader[v].m_sizeof_raw;
            m_bzSection[v] = new(std::nothrow) uint08[SectionSize]();
            if(m_bzSection[v] == NULL)
            {
                SetError("Out of memory generating a section.", true);
                return;
            }

            uint32 CopySize = x_Xbe->m_SectionHeader[v].dwSizeofRaw;
            if(CopySize > SectionSize)
            {
                CopySize = SectionSize;
            }
            if(CopySize != 0)
            {
                if(x_Xbe->m_bzSection[v] == NULL)
                {
                    SetError("XBE section data is missing.", true);
                    return;
                }
                memcpy(m_bzSection[v], x_Xbe->m_bzSection[v], CopySize);
            }

            printf("OK\n");
        }

        // ******************************************************************
        // * generate .cxbximp section
        // ******************************************************************
        {
            uint32 i = m_Header.m_sections - 2;

            printf("EmuExe::EmuExe: Generating Section 0x%.04X (.cxbximp)...", i);

            uint32 dwVirtAddr = m_SectionHeader[i].m_virtual_addr;
            uint32 dwRawSize = m_SectionHeader[i].m_sizeof_raw;
            if(dwRawSize < 0x56)
            {
                SetError("Generated import section is too small.", true);
                return;
            }

            m_bzSection[i] = new(std::nothrow) uint08[dwRawSize]();
            if(m_bzSection[i] == NULL)
            {
                SetError("Out of memory generating the import section.", true);
                return;
            }

            *(uint32*)&m_bzSection[i][0x00] = dwVirtAddr + 0x38;
            *(uint32*)&m_bzSection[i][0x04] = 0;
            *(uint32*)&m_bzSection[i][0x08] = dwVirtAddr + 0x30;
            *(uint32*)&m_bzSection[i][0x0C] = 0;

            *(uint32*)&m_bzSection[i][0x10] = 0;
            *(uint32*)&m_bzSection[i][0x14] = dwVirtAddr + 0x48;
            *(uint32*)&m_bzSection[i][0x18] = dwVirtAddr + 0x00;
            *(uint32*)&m_bzSection[i][0x1C] = 0;

            *(uint32*)&m_bzSection[i][0x20] = 0;
            *(uint32*)&m_bzSection[i][0x24] = 0;
            *(uint32*)&m_bzSection[i][0x28] = 0;
            *(uint32*)&m_bzSection[i][0x2C] = 0;

            *(uint32*)&m_bzSection[i][0x30] = dwVirtAddr + 0x38;
            *(uint32*)&m_bzSection[i][0x34] = 0;
            *(uint16*)&m_bzSection[i][0x38] = 0x0001;

            memcpy(&m_bzSection[i][0x3A], "_EmuNoFunc@0\0\0Cxbx.dll\0\0\0\0\0\0", 28);
            printf("OK\n");
        }

        // ******************************************************************
        // * generate .cxbxplg section
        // ******************************************************************
        {
            uint32 ep = x_Xbe->m_Header.dwEntryAddr;
            uint32 i = m_Header.m_sections - 1;

            printf("EmuExe::EmuExe: Generating Section 0x%.04X (.cxbxplg)...", i);

            // ******************************************************************
            // * decode entry point
            // ******************************************************************
            if((ep ^ XOR_EP_RETAIL) > 0x01000000)
            {
                ep ^= XOR_EP_DEBUG;
            }
            else
            {
                ep ^= XOR_EP_RETAIL;
            }

            const uint32 SectionRawSize = m_SectionHeader[i].m_sizeof_raw;
            if(PrologSize > 0x100 || SectionRawSize < 0x100)
            {
                SetError("Generated prolog section is too small.", true);
                return;
            }

            m_bzSection[i] = new(std::nothrow) uint08[SectionRawSize]();
            if(m_bzSection[i] == NULL)
            {
                SetError("Out of memory generating the prolog section.", true);
                return;
            }

            std::size_t Cursor = 0x100;
            auto WriteSectionBytes = [&](const void* data, std::size_t size) -> bool
            {
                if(Cursor > SectionRawSize || size > SectionRawSize - Cursor)
                {
                    return false;
                }
                if(size != 0)
                {
                    memcpy(m_bzSection[i] + Cursor, data, size);
                }
                Cursor += size;
                return true;
            };

            // ******************************************************************
            // * append prolog section
            // ******************************************************************
            if(PrologSize != 0)
            {
                memcpy(m_bzSection[i], Prolog, PrologSize);
            }

            // ******************************************************************
            // * append xbe header
            // ******************************************************************
            if(!WriteSectionBytes(&x_Xbe->m_Header, sizeof(Xbe::Header)))
            {
                SetError("Generated prolog section is too small for the header.", true);
                return;
            }

            // ******************************************************************
            // * append xbe extra header bytes
            // ******************************************************************
            if(x_Xbe->m_Header.dwSizeofHeaders > sizeof(Xbe::Header))
            {
                if(!WriteSectionBytes(x_Xbe->m_HeaderEx,
                                      x_Xbe->m_Header.dwSizeofHeaders - sizeof(Xbe::Header)))
                {
                    SetError("Generated prolog section is too small for the headers.", true);
                    return;
                }
            }

            // ******************************************************************
            // * append x_debug_filename
            // ******************************************************************
            if(!WriteSectionBytes(x_debug_filename, 260))
            {
                SetError("Generated prolog section is too small for the debug filename.", true);
                return;
            }

            // ******************************************************************
            // * append library versions
            // ******************************************************************
            if(x_Xbe->m_LibraryVersion != 0)
            {
                const std::size_t LibraryBytes =
                    sizeof(Xbe::LibraryVersion) * x_Xbe->m_Header.dwLibraryVersions;
                if(!WriteSectionBytes(x_Xbe->m_LibraryVersion, LibraryBytes))
                {
                    SetError("Generated prolog section is too small for library versions.", true);
                    return;
                }
            }

            // ******************************************************************
            // * append TLS data
            // ******************************************************************
            if(x_Xbe->m_TLS != 0)
            {
                if(!WriteSectionBytes(x_Xbe->m_TLS, sizeof(Xbe::TLS)))
                {
                    SetError("Generated prolog section is too small for TLS.", true);
                    return;
                }
                const uint32 TlsDataSize =
                    x_Xbe->m_TLS->dwDataEndAddr - x_Xbe->m_TLS->dwDataStartAddr;
                if(TlsDataSize != 0)
                {
                    if(Cursor > SectionRawSize || TlsDataSize > SectionRawSize - Cursor ||
                       !x_Xbe->ReadVirtualBytes(x_Xbe->m_TLS->dwDataStartAddr,
                                                m_bzSection[i] + Cursor, TlsDataSize))
                    {
                        SetError("Generated prolog section is too small for TLS data.", true);
                        return;
                    }
                    Cursor += TlsDataSize;
                }
            }

            // ******************************************************************
            // * patch prolog function parameters
            // ******************************************************************
            const std::uint64_t WriteCursor64 =
                static_cast<std::uint64_t>(m_SectionHeader[i].m_virtual_addr) +
                m_OptionalHeader.m_image_base + 0x100;
            if(WriteCursor64 > 0xFFFFFFFFull)
            {
                SetError("Generated prolog address overflows.", true);
                return;
            }
            uint32 WriteCursor = static_cast<uint32>(WriteCursor64);
            auto AdvanceWriteCursor = [&](uint32 Amount) -> bool
            {
                uint32 Next = 0;
                if(!CheckedAdd32(WriteCursor, Amount, Next))
                {
                    return false;
                }
                WriteCursor = Next;
                return true;
            };

            // Function Pointer
            *(uint32*)(m_bzSection[i] + 1) = (uint32)(uintptr_t)EmuInit;

            // Param 8 : Entry
            *(uint32*)(m_bzSection[i] + 6) = (uint32)ep;

            // Param 7 : dwXbeHeaderSize
            *(uint32*)(m_bzSection[i] + 11) = (uint32)x_Xbe->m_Header.dwSizeofHeaders;

            // Param 6 : pXbeHeader
            *(uint32*)(m_bzSection[i] + 16) = WriteCursor;
            if(!AdvanceWriteCursor(x_Xbe->m_Header.dwSizeofHeaders))
            {
                SetError("Generated prolog layout overflows.", true);
                return;
            }

            // Param 5 : szDebugFilename
            *(uint32*)(m_bzSection[i] + 21) = WriteCursor;
            if(!AdvanceWriteCursor(260))
            {
                SetError("Generated prolog layout overflows.", true);
                return;
            }

            // Param 4 : DbgMode
            *(uint32*)(m_bzSection[i] + 26) = x_debug_mode;

            // Param 3 : pLibraryVersion
            if(x_Xbe->m_LibraryVersion != 0 && x_Xbe->m_KernelLibraryVersion != 0 && x_Xbe->m_XAPILibraryVersion != 0)
            {
                *(uint32*)(m_bzSection[i] + 31) = WriteCursor;
            }
            else
            {
                *(uint32*)(m_bzSection[i] + 31) = 0;
            }

            const uint32 LibraryBytes =
                sizeof(Xbe::LibraryVersion) * x_Xbe->m_Header.dwLibraryVersions;
            if(x_Xbe->m_LibraryVersion != 0)
            {
                if(!AdvanceWriteCursor(LibraryBytes))
                {
                    SetError("Generated prolog layout overflows.", true);
                    return;
                }
            }

            // Param 2 : pTLS
            if(x_Xbe->m_TLS != 0)
            {
                *(uint32*)(m_bzSection[i] + 36) = WriteCursor;
                if(!AdvanceWriteCursor(sizeof(Xbe::TLS)))
                {
                    SetError("Generated prolog layout overflows.", true);
                    return;
                }
            }
            else
            {
                *(uint32*)(m_bzSection[i] + 36) = 0;
            }

            // Param 1 : pTLSData
            if(x_Xbe->m_TLS != 0)
            {
                *(uint32*)(m_bzSection[i] + 41) = WriteCursor;
                const uint32 TlsDataSize =
                    x_Xbe->m_TLS->dwDataEndAddr - x_Xbe->m_TLS->dwDataStartAddr;
                if(!AdvanceWriteCursor(TlsDataSize))
                {
                    SetError("Generated prolog layout overflows.", true);
                    return;
                }
            }
            else
            {
                *(uint32*)(m_bzSection[i] + 41) = 0;
            }

            printf("OK\n");
        }
    }

    // ******************************************************************
    // * patch kernel thunk table
    // ******************************************************************
    {
        printf("EmuExe::EmuExe: Hijacking Kernel Imports...\n");

        uint32 kt = x_Xbe->m_Header.dwKernelImageThunkAddr;

        // ******************************************************************
        // * decode kernel thunk address
        // ******************************************************************
        {
            if((kt ^ XOR_KT_DEBUG) > 0x01000000)
                kt ^= XOR_KT_RETAIL;
            else
                kt ^= XOR_KT_DEBUG;
        }

        // ******************************************************************
        // * locate section containing kernel thunk table
        // ******************************************************************
        bool foundTable = false;
        for(uint32 v = 0; v < XbeSectionCount; v++)
        {
            const uint32 imag_base = m_OptionalHeader.m_image_base;

            const uint32 virt_addr = m_SectionHeader[v].m_virtual_addr;
            const uint32 virt_size = m_SectionHeader[v].m_virtual_size;

            // ******************************************************************
            // * modify kernel thunk table, if found
            // ******************************************************************
            const std::uint64_t section_start =
                static_cast<std::uint64_t>(virt_addr) + imag_base;
            const std::uint64_t section_end = section_start + virt_size;
            if(kt >= section_start && static_cast<std::uint64_t>(kt) < section_end)
            {
                printf("EmuExe::EmuExe: Located Thunk Table in Section 0x%.04X (0x%.08X)...", v, kt);

                const std::uint64_t Offset = static_cast<std::uint64_t>(kt) - section_start;
                const uint32 SectionRawSize = m_SectionHeader[v].m_sizeof_raw;
                if((Offset & 3u) != 0 || Offset >= SectionRawSize ||
                   m_bzSection[v] == NULL)
                {
                    SetError("XBE kernel thunk table is outside its section.", true);
                    return;
                }

                std::size_t WordOffset = static_cast<std::size_t>(Offset);
                bool FoundTerminator = false;
                while(WordOffset + sizeof(uint32) <= SectionRawSize)
                {
                    uint32* kt_tbl = reinterpret_cast<uint32*>(m_bzSection[v] + WordOffset);
                    if(*kt_tbl == 0)
                    {
                        FoundTerminator = true;
                        break;
                    }

                    const uint32 Index = *kt_tbl & 0x7FFFFFFFu;
                    if(Index >= sizeof(KernelThunkTable) / sizeof(KernelThunkTable[0]))
                    {
                        SetError("XBE kernel thunk index is out of range.", true);
                        return;
                    }
                    *kt_tbl = KernelThunkTable[Index];
                    WordOffset += sizeof(uint32);
                }

                if(!FoundTerminator)
                {
                    SetError("XBE kernel thunk table is not terminated.", true);
                    return;
                }

                foundTable = true;
                printf("OK\n");
                break;
            }
        }
        if(!foundTable)
        {
            SetError("XBE kernel thunk table is outside the image sections.", true);
            return;
        }
    }

    // ******************************************************************
    // * update imcomplete header fields
    // ******************************************************************
    {
        printf("EmuExe::EmuExe: Finalizing Exe file...");

        // ******************************************************************
        // * calculate size of code / data / image
        // ******************************************************************
        {
            uint32 sizeof_code = 0;
            uint32 sizeof_data = 0;
            uint32 sizeof_undata = 0;
            uint32 sizeof_image = 0;

            for(uint32 v = 0; v < m_Header.m_sections; v++)
            {
                uint32 characteristics = m_SectionHeader[v].m_characteristics;

                if((characteristics & IMAGE_SCN_MEM_EXECUTE) || (characteristics & IMAGE_SCN_CNT_CODE))
                    sizeof_code += m_SectionHeader[v].m_sizeof_raw;

                if((characteristics & IMAGE_SCN_CNT_INITIALIZED_DATA))
                    sizeof_data += m_SectionHeader[v].m_sizeof_raw;
            }

            // ******************************************************************
            // * calculate size of image
            // *
            // * SizeOfImage must span the highest section's virtual extent
            // * (rounded up to the section alignment). Summing code/data raw
            // * sizes underestimates it -- it ignores sections that are neither
            // * code nor initialized-data and the per-section virtual padding --
            // * which leaves a trailing section beyond SizeOfImage and makes
            // * Windows reject the exe with ERROR_BAD_EXE_FORMAT (e.g. the 44-
            // * section CDX sample).
            // ******************************************************************
            for(uint32 v = 0; v < m_Header.m_sections; v++)
            {
                uint32 end = m_SectionHeader[v].m_virtual_addr + m_SectionHeader[v].m_virtual_size;
                if(end > sizeof_image)
                    sizeof_image = end;
            }
            sizeof_image = RoundUp(sizeof_image, PE_SEGM_ALIGN);

            // ******************************************************************
            // * update optional header as necessary
            // ******************************************************************
            m_OptionalHeader.m_sizeof_code = sizeof_code;
            m_OptionalHeader.m_sizeof_initialized_data = sizeof_data;
            m_OptionalHeader.m_sizeof_uninitialized_data = sizeof_undata;
            m_OptionalHeader.m_sizeof_image = sizeof_image;
        }

        // ******************************************************************
        // * we'll set code base as the virtual address of the first section
        // ******************************************************************
        m_OptionalHeader.m_code_base = m_SectionHeader[0].m_virtual_addr;

        // ******************************************************************
        // * we'll set data base as the virtual address of the first section
        // * that is not marked as containing code or being executable
        // ******************************************************************
        for(uint32 v = 0; v < m_Header.m_sections; v++)
        {
            uint32 characteristics = m_SectionHeader[v].m_characteristics;

            if(!(characteristics & IMAGE_SCN_MEM_EXECUTE) || !(characteristics & IMAGE_SCN_CNT_CODE))
            {
                m_OptionalHeader.m_data_base = m_SectionHeader[v].m_virtual_addr;
                break;
            }
        }

        printf("OK\n");
    }
}
