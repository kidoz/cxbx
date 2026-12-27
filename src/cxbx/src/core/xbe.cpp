// ******************************************************************
// *
// *    .,-:::::    .,::      .::::::::.    .,::      .:
// *  ,;;;'````'    `;;;,  .,;;  ;;;'';;'   `;;;,  .,;;
// *  [[[             '[[,,[['   [[[__[[\.    '[[,,[['
// *  $$$              Y$$$P     $$""""Y$$     Y$$$P
// *  `88bo,__,o,    oP"``"Yo,  _88o,,od8P   oP"``"Yo,
// *    "YUMMMMMP",m"       "Mm,""YUMMMP" ,m"       "Mm,
// *
// *   cxbx->core->xbe.cpp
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
#include "atomic_output.h"
#include "xbe_logo.h"
#include "core/xbe.h"
#include "core/exe.h"

#include <bit>
#include <clocale>
#include <cstdlib>
#include <ctime>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <new>

namespace
{
// Bounds applied while parsing an untrusted XBE file. The values are far
// above any retail or homebrew XBE while keeping every allocation and
// arithmetic step bounded.
constexpr uint32 kMaxXbeSections = 1024;
constexpr uint32 kMaxXbeLibraryVersions = 1024;
constexpr uint32 kMaxXbeHeaderBytes = 16u * 1024u * 1024u;
constexpr uint32 kMaxXbeSectionRawBytes = 256u * 1024u * 1024u;

bool CheckedRoundUp(uint32 Value, uint32 Alignment, uint32& Result)
{
    const std::uint64_t Rounded =
        (static_cast<std::uint64_t>(Value) + Alignment - 1u) / Alignment * Alignment;
    if(Rounded > 0xFFFFFFFFull)
    {
        return false;
    }
    Result = static_cast<uint32>(Rounded);
    return true;
}

bool XbeReadAt(FILE* File, std::uint64_t Offset, void* Data, size_t Size)
{
    if(File == nullptr)
    {
        return false;
    }
    if(_fseeki64(File, static_cast<__int64>(Offset), SEEK_SET) != 0)
    {
        return false;
    }
    if(Size == 0)
    {
        return true;
    }
    return fread(Data, 1, Size, File) == Size;
}

bool XbeAddressToFileOffset(uint32 Address, uint32 BaseAddress, std::uint64_t Size,
                            std::uint64_t FileBytes, std::uint64_t& Offset)
{
    if(Address < BaseAddress)
    {
        return false;
    }
    Offset = static_cast<std::uint64_t>(Address) - BaseAddress;
    return Offset <= FileBytes && Size <= FileBytes - Offset;
}

void ReadCertificateTitle(const wchar_t (&title)[40], char (&display)[40])
{
    // The certificate may use all 40 code units without a terminator.
    wchar_t terminated[41]{};
    std::memcpy(terminated, title, sizeof(title));
    if(wcstombs_s(nullptr, display, sizeof(display), terminated, sizeof(display) - 1) != 0)
    {
        display[0] = '\0';
    }
}
} // namespace

// ******************************************************************
// * constructor
// ******************************************************************
Xbe::Xbe(const char* x_szFilename)
{
    char szBuffer[260] = {};

    ConstructorInit();

    if(x_szFilename == nullptr || strlen(x_szFilename) >= sizeof(m_szPath))
    {
        SetError("Xbe path is missing or too long.", true);
        return;
    }

    printf("Xbe::Xbe: Opening Xbe file...");
    FILE* XbeFile = nullptr;
    if(fopen_s(&XbeFile, x_szFilename, "rb") != 0)
    {
        SetError("Could not open Xbe file.", true);
        return;
    }
    printf("OK\n");

    // ******************************************************************
    // * remember xbe path
    // ******************************************************************
    {
        printf("Xbe::Xbe Storing Xbe Path...");
        const char* separator = std::strrchr(x_szFilename, '\\');
        const auto length = separator ? separator + 1 - x_szFilename : 0;
        std::memcpy(m_szPath, x_szFilename, length);
        m_szPath[length] = '\0';
        printf("OK\n");
    }

    std::uint64_t FileBytes = 0;
    if(_fseeki64(XbeFile, 0, SEEK_END) != 0)
    {
        SetError("Could not seek to the end of the Xbe file.", true);
        goto cleanup;
    }
    if(const auto fileSize = _ftelli64(XbeFile); fileSize < 0 || _fseeki64(XbeFile, 0, SEEK_SET) != 0)
    {
        SetError("Could not determine the Xbe file size.", true);
        goto cleanup;
    }
    else
    {
        FileBytes = static_cast<std::uint64_t>(fileSize);
    }
    if(FileBytes < sizeof(m_Header))
    {
        SetError("Xbe file is too small for an image header.", true);
        goto cleanup;
    }

    // ******************************************************************
    // * read xbe image header
    // ******************************************************************
    {
        printf("Xbe::Xbe: Reading Image Header...");
        if(!XbeReadAt(XbeFile, 0, &m_Header, sizeof(m_Header)))
        {
            SetError("Unexpected end of file while reading Xbe Image Header", true);
            goto cleanup;
        }
        if(std::memcmp(&m_Header.dwMagic, "XBEH", sizeof(m_Header.dwMagic)) != 0)
        {
            SetError("Invalid magic number in Xbe file", true);
            goto cleanup;
        }
        printf("OK\n");
    }

    // ******************************************************************
    // * read xbe image header extra bytes
    // ******************************************************************
    if(m_Header.dwSizeofHeaders < sizeof(m_Header) ||
       m_Header.dwSizeofHeaders > kMaxXbeHeaderBytes)
    {
        SetError("Invalid Xbe header size.", true);
        goto cleanup;
    }
    if(m_Header.dwSizeofHeaders > sizeof(m_Header))
    {
        printf("Xbe::Xbe: Reading Image Header Extra Bytes...");
        uint32 HeaderRounded = 0;
        if(!CheckedRoundUp(m_Header.dwSizeofHeaders, 0x1000, HeaderRounded) ||
           HeaderRounded > kMaxXbeHeaderBytes ||
           HeaderRounded > FileBytes)
        {
            SetError("Invalid Xbe header size.", true);
            goto cleanup;
        }
        const uint32 ExSize = HeaderRounded - sizeof(m_Header);
        m_HeaderExCapacity = ExSize;
        m_HeaderEx = new(std::nothrow) char[ExSize];
        if(m_HeaderEx == 0)
        {
            SetError("Out of memory reading Xbe Image Header (Ex).", true);
            goto cleanup;
        }
        if(!XbeReadAt(XbeFile, sizeof(m_Header), m_HeaderEx, ExSize))
        {
            SetError("Unexpected end of file while reading Xbe Image Header (Ex)", true);
            goto cleanup;
        }
        printf("OK\n");
    }

    // ******************************************************************
    // * read xbe certificate
    // ******************************************************************
    {
        printf("Xbe::Xbe: Reading Certificate...");
        std::uint64_t CertificateOffset = 0;
        if(!XbeAddressToFileOffset(m_Header.dwCertificateAddr, m_Header.dwBaseAddr,
                                   sizeof(m_Certificate), FileBytes, CertificateOffset) ||
           !XbeReadAt(XbeFile, CertificateOffset, &m_Certificate, sizeof(m_Certificate)))
        {
            SetError("Unexpected end of file while reading Xbe Certificate", true);
            goto cleanup;
        }

        setlocale(LC_ALL, "English");

        ReadCertificateTitle(m_Certificate.wszTitleName, m_szAsciiTitle);
        printf("OK\n");
        printf("Xbe::Xbe: Title identified as %s\n", m_szAsciiTitle);
    }

    // ******************************************************************
    // * read xbe section headers
    // ******************************************************************
    {
        printf("Xbe::Xbe: Reading Section Headers...\n");
        if(m_Header.dwSections == 0 || m_Header.dwSections > kMaxXbeSections)
        {
            SetError("Invalid Xbe section count.", true);
            goto cleanup;
        }

        std::uint64_t SectionTableOffset = 0;
        const std::uint64_t SectionTableBytes =
            static_cast<std::uint64_t>(m_Header.dwSections) * sizeof(SectionHeader);
        if(!XbeAddressToFileOffset(m_Header.dwSectionHeadersAddr, m_Header.dwBaseAddr,
                                   SectionTableBytes, FileBytes, SectionTableOffset))
        {
            SetError("Xbe section header table lies outside the file.", true);
            goto cleanup;
        }

        m_SectionHeader = new(std::nothrow) SectionHeader[m_Header.dwSections];
        if(m_SectionHeader == 0)
        {
            SetError("Out of memory reading Xbe Section Headers.", true);
            goto cleanup;
        }
        if(!XbeReadAt(XbeFile, SectionTableOffset, m_SectionHeader,
                      static_cast<size_t>(SectionTableBytes)))
        {
            SetError("Unexpected end of file while reading Xbe Section Headers", true);
            goto cleanup;
        }
        printf("OK\n");
    }

    // ******************************************************************
    // * read xbe sections before dereferencing section virtual addresses
    // ******************************************************************
    {
        printf("Xbe::Xbe: Reading Sections...\n");
        m_bzSection = new(std::nothrow) uint08*[m_Header.dwSections]();
        if(m_bzSection == 0)
        {
            SetError("Out of memory reading Xbe Sections.", true);
            goto cleanup;
        }

        for(uint32 v = 0; v < m_Header.dwSections; v++)
        {
            printf("Xbe::Xbe: Reading Section 0x%.4lX...", v);

            const uint32 RawSize = m_SectionHeader[v].dwSizeofRaw;
            const uint32 RawAddr = m_SectionHeader[v].dwRawAddr;

            if(RawSize > kMaxXbeSectionRawBytes ||
               static_cast<std::uint64_t>(RawAddr) > FileBytes ||
               static_cast<std::uint64_t>(RawSize) > FileBytes - RawAddr)
            {
                std::snprintf(szBuffer, sizeof(szBuffer), "Xbe section %lu lies outside the file", v);
                SetError(szBuffer, true);
                goto cleanup;
            }

            if(RawSize == 0)
            {
                printf("OK\n");
                continue;
            }

            m_bzSection[v] = new(std::nothrow) uint08[RawSize];
            if(m_bzSection[v] == 0)
            {
                SetError("Out of memory reading Xbe Section.", true);
                goto cleanup;
            }
            if(!XbeReadAt(XbeFile, RawAddr, m_bzSection[v], RawSize))
            {
                std::snprintf(szBuffer, sizeof(szBuffer), "Unexpected end of file while reading Xbe Section %lu (%lXh)", v, v);
                SetError(szBuffer, true);
                goto cleanup;
            }
            printf("OK\n");
        }
    }

    // ******************************************************************
    // * read xbe section names
    // ******************************************************************
    {
        printf("Xbe::Xbe: Reading Section Names...\n");

        m_szSectionName = reinterpret_cast<char (*)[9]>(
            new(std::nothrow) char[static_cast<size_t>(m_Header.dwSections) * 9]());
        if(m_szSectionName == 0)
        {
            SetError("Out of memory reading Xbe Section Names.", true);
            goto cleanup;
        }

        for(uint32 v = 0; v < m_Header.dwSections; v++)
        {
            printf("Xbe::Xbe: Reading Section Name 0x%.4lX...", v);
            uint08* sn = GetAddrRange(m_SectionHeader[v].dwSectionNameAddr, 8);
            if(sn != 0)
            {
                for(int b = 0; b < 8; b++)
                {
                    m_szSectionName[v][b] = static_cast<char>(sn[b]);
                    if(m_szSectionName[v][b] == '\0')
                    {
                        break;
                    }
                }
            }
            printf("OK (%s)\n", m_szSectionName[v]);
        }
    }

    // ******************************************************************
    // * read xbe library versions
    // ******************************************************************
    if(m_Header.dwLibraryVersionsAddr != 0)
    {
        printf("Xbe::Xbe: Reading Library Versions...\n");

        if(m_Header.dwLibraryVersions > kMaxXbeLibraryVersions)
        {
            SetError("Invalid Xbe library version count.", true);
            goto cleanup;
        }

        if(m_Header.dwLibraryVersions != 0)
        {
            std::uint64_t VersionsOffset = 0;
            const std::uint64_t VersionsBytes =
                static_cast<std::uint64_t>(m_Header.dwLibraryVersions) * sizeof(LibraryVersion);
            if(!XbeAddressToFileOffset(m_Header.dwLibraryVersionsAddr, m_Header.dwBaseAddr,
                                       VersionsBytes, FileBytes, VersionsOffset))
            {
                SetError("Xbe library versions lie outside the file.", true);
                goto cleanup;
            }

            m_LibraryVersion = new(std::nothrow) LibraryVersion[m_Header.dwLibraryVersions];
            if(m_LibraryVersion == 0)
            {
                SetError("Out of memory reading Xbe Library Versions.", true);
                goto cleanup;
            }
            if(!XbeReadAt(XbeFile, VersionsOffset, m_LibraryVersion,
                          static_cast<size_t>(VersionsBytes)))
            {
                SetError("Unexpected end of file while reading Xbe Library Versions", true);
                goto cleanup;
            }
        }

        // ******************************************************************
        // * read xbe kernel library version
        // ******************************************************************
        {
            printf("Xbe::Xbe: Reading Kernel Library Version...");
            if(m_Header.dwKernelLibraryVersionAddr == 0)
            {
                printf("None\n");
            }
            else
            {
                std::uint64_t Offset = 0;
                if(!XbeAddressToFileOffset(m_Header.dwKernelLibraryVersionAddr, m_Header.dwBaseAddr,
                                           sizeof(LibraryVersion), FileBytes, Offset))
                {
                    SetError("Xbe kernel library version lies outside the file.", true);
                    goto cleanup;
                }
                m_KernelLibraryVersion = new(std::nothrow) LibraryVersion;
                if(m_KernelLibraryVersion == 0)
                {
                    SetError("Out of memory reading Xbe Kernel Version.", true);
                    goto cleanup;
                }
                if(!XbeReadAt(XbeFile, Offset, m_KernelLibraryVersion, sizeof(LibraryVersion)))
                {
                    SetError("Unexpected end of file while reading Xbe Kernel Version", true);
                    goto cleanup;
                }
                printf("OK\n");
            }
        }

        // ******************************************************************
        // * read xbe xapi library version
        // ******************************************************************
        {
            printf("Xbe::Xbe: Reading Xapi Library Version...");
            if(m_Header.dwXAPILibraryVersionAddr == 0)
            {
                printf("None\n");
            }
            else
            {
                std::uint64_t Offset = 0;
                if(!XbeAddressToFileOffset(m_Header.dwXAPILibraryVersionAddr, m_Header.dwBaseAddr,
                                           sizeof(LibraryVersion), FileBytes, Offset))
                {
                    SetError("Xbe Xapi library version lies outside the file.", true);
                    goto cleanup;
                }
                m_XAPILibraryVersion = new(std::nothrow) LibraryVersion;
                if(m_XAPILibraryVersion == 0)
                {
                    SetError("Out of memory reading Xbe Xapi Version.", true);
                    goto cleanup;
                }
                if(!XbeReadAt(XbeFile, Offset, m_XAPILibraryVersion, sizeof(LibraryVersion)))
                {
                    SetError("Unexpected end of file while reading Xbe Xapi Version", true);
                    goto cleanup;
                }
                printf("OK\n");
            }
        }
    }

    // ******************************************************************
    // * read xbe thread local storage
    // ******************************************************************
    if(m_Header.dwTLSAddr != 0)
    {
        printf("Xbe::Xbe: Reading Thread Local Storage...");

        void* Addr = GetAddrRange(m_Header.dwTLSAddr, sizeof(TLS));
        if(Addr == 0)
        {
            SetError("Could not locate Thread Local Storage", true);
            goto cleanup;
        }

        m_TLS = new(std::nothrow) TLS;
        if(m_TLS == 0)
        {
            SetError("Out of memory reading Thread Local Storage.", true);
            goto cleanup;
        }
        memcpy(m_TLS, Addr, sizeof(*m_TLS));
        printf("OK\n");
    }

cleanup:

    if(GetError() != 0)
    {
        printf("FAILED!\n");
        printf("Xbe::Xbe: ERROR -> %s\n", GetError());
    }

    fclose(XbeFile);
    return;
}

// ******************************************************************
// * constructor
// ******************************************************************
Xbe::Xbe(class Exe* x_Exe, const char* x_szTitle, bool x_bRetail)
{
    ConstructorInit();

    time_t CurrentTime;

    time(&CurrentTime);

    printf("Xbe::Xbe: Pass 1 (Simple Pass)...");

    // ******************************************************************
    // * Pass 1
    // ******************************************************************
    {
        // ******************************************************************
        // * standard xbe magic number
        // ******************************************************************
        std::memcpy(&m_Header.dwMagic, "XBEH", sizeof(m_Header.dwMagic));

        // ******************************************************************
        // * nobody has the private key yet, so zero this out
        // ******************************************************************
        memset(m_Header.pbDigitalSignature, 0, 256);

        // ******************************************************************
        // * we'll only allow 0x00010000 for now
        // ******************************************************************
        m_Header.dwBaseAddr = 0x00010000;

        // ******************************************************************
        // * this is a constant
        // ******************************************************************
        m_Header.dwSizeofImageHeader = sizeof(m_Header);

        // ******************************************************************
        // * we'll have the same number of sections as the .exe,
        // ******************************************************************
        m_Header.dwSections = x_Exe->m_Header.m_sections;

        // ******************************************************************
        // * TODO: allow configuration
        // ******************************************************************
        {
            memset(&m_Header.dwInitFlags, 0, sizeof(m_Header.dwInitFlags));

            m_Header.dwInitFlags.bLimit64MB = true;
            m_Header.dwInitFlags.bDontSetupHarddisk = false;
            m_Header.dwInitFlags.bMountUtilityDrive = true;
        }

        // ******************************************************************
        // * various pe copies
        // ******************************************************************
        {
            m_Header.dwPeStackCommit = 0x00010000; // x_Exe->m_OptionalHeader.m_sizeof_stack_commit;
            m_Header.dwPeHeapReserve = x_Exe->m_OptionalHeader.m_sizeof_heap_reserve;
            m_Header.dwPeHeapCommit = x_Exe->m_OptionalHeader.m_sizeof_heap_commit;
            m_Header.dwPeSizeofImage = x_Exe->m_OptionalHeader.m_sizeof_image;
            m_Header.dwPeChecksum = 0x00000000;
            m_Header.dwPeTimeDate = x_Exe->m_Header.m_timedate;
        }

        // ******************************************************************
        // * build time/date
        // ******************************************************************
        m_Header.dwTimeDate = CurrentTime;

        // ******************************************************************
        // * TODO: generate valid addr if necessary
        // ******************************************************************
        m_Header.dwNonKernelImportDirAddr = 0;

        // ******************************************************************
        // * TODO: generate these values
        // ******************************************************************
        m_Header.dwLibraryVersions = 0;
        m_Header.dwLibraryVersionsAddr = 0;
        m_Header.dwKernelLibraryVersionAddr = 0;
        m_Header.dwXAPILibraryVersionAddr = 0;
    }

    printf("OK\n");

    printf("Xbe::Xbe: Pass 2 (Calculating Requirements)...");

    // ******************************************************************
    // * Pass 2
    // ******************************************************************
    {
        // ******************************************************************
        // * make room cursor
        // ******************************************************************
        uint32 mrc = m_Header.dwBaseAddr + sizeof(m_Header);

        // ******************************************************************
        // * make room for certificate
        // ******************************************************************
        {
            m_Header.dwCertificateAddr = mrc;

            mrc += sizeof(m_Certificate);
        }

        // ******************************************************************
        // * make room for section headers
        // ******************************************************************
        {
            m_Header.dwSectionHeadersAddr = mrc;

            mrc += m_Header.dwSections * (sizeof(*m_SectionHeader));

            // ******************************************************************
            // * make room for head / tail reference count words
            // ******************************************************************
            mrc += (m_Header.dwSections + 1) * 2;

            // ******************************************************************
            // * make room for section names
            // ******************************************************************
            for(uint32 v = 0; v < m_Header.dwSections; v++)
            {
                uint32 s = 0;

                while(s < 8 && x_Exe->m_SectionHeader[v].m_name[s] != '\0')
                    s++;

                mrc += s + 1;
            }
        }

        // ******************************************************************
        // * TODO: make room for library versions
        // ******************************************************************
        {
        }

        // ******************************************************************
        // * make room for debug path / debug file names
        // ******************************************************************
        {
            // TODO: allow this to be configured, right now we will just null out these values
            m_Header.dwDebugUnicodeFilenameAddr = mrc;
            m_Header.dwDebugPathnameAddr = mrc;
            m_Header.dwDebugFilenameAddr = mrc;

            mrc += 2;
        }

        // ******************************************************************
        // * make room for largest possible logo bitmap
        // ******************************************************************
        {
            mrc = RoundUp(mrc, 0x10);

            m_Header.dwLogoBitmapAddr = mrc;
            m_Header.dwSizeofLogoBitmap = 100 * 17; // Max Possible

            mrc += m_Header.dwSizeofLogoBitmap;
        }

        // ******************************************************************
        // * update size of headers
        // ******************************************************************
        m_Header.dwSizeofHeaders = mrc - m_Header.dwBaseAddr;
    }

    printf("OK\n");

    printf("Xbe::Xbe: Pass 3 (Generating Xbe)...\n");

    // ******************************************************************
    // * Pass 3
    // ******************************************************************
    {
        m_Header.dwPeBaseAddr = m_Header.dwBaseAddr + RoundUp(m_Header.dwSizeofHeaders, 0x1000) - x_Exe->m_SectionHeader[0].m_virtual_addr;

        // ******************************************************************
        // * encode entry point
        // ******************************************************************
        {
            printf("Xbe::Xbe: Encoding %s Entry Point...", x_bRetail ? "Retail" : "Debug");

            uint32 ep = x_Exe->m_OptionalHeader.m_entry + m_Header.dwPeBaseAddr;

            if(x_bRetail)
                ep ^= XOR_EP_RETAIL;
            else
                ep ^= XOR_EP_DEBUG;

            m_Header.dwEntryAddr = ep;

            printf("OK (0x%.8lX)\n", ep);
        }

        // ******************************************************************
        // * header write cursor
        // ******************************************************************
        uint32 hwc = m_Header.dwBaseAddr + sizeof(m_Header);

        // ******************************************************************
        // * check if we need to store extra header bytes (we always will)
        // ******************************************************************
        if(m_Header.dwSizeofHeaders > sizeof(m_Header))
        {
            printf("Xbe::Xbe: Found Extra Header Bytes...");

            uint32 ExSize = RoundUp(m_Header.dwSizeofHeaders - sizeof(m_Header), 0x1000);

            m_HeaderExCapacity = ExSize;
            m_HeaderEx = new char[ExSize]();

            printf("OK\n");
        }

        // ******************************************************************
        // * start a write buffer inside header_ex
        // ******************************************************************
        char* szBuffer = m_HeaderEx;

        // ******************************************************************
        // * write certificate
        // ******************************************************************
        {
            // ******************************************************************
            // * certificate size is a constant
            // ******************************************************************
            m_Certificate.dwSize = sizeof(m_Certificate);

            m_Certificate.dwTimeDate = CurrentTime;

            // ******************************************************************
            // * TODO: generate in the form CX-9999
            // ******************************************************************
            m_Certificate.dwTitleId = 0xFFFF0002;

            // ******************************************************************
            // * title name
            // ******************************************************************
            {
                wchar_t title[41]{};
                if(!x_szTitle || mbstowcs_s(nullptr, title, std::size(title), x_szTitle, std::size(m_Certificate.wszTitleName)) != 0)
                {
                    SetError("Could not convert Xbe title.", true);
                    return;
                }
                std::memcpy(m_Certificate.wszTitleName, title, sizeof(m_Certificate.wszTitleName));
            }

            // ******************************************************************
            // * zero out alternate ids
            // ******************************************************************
            {
                for(uint32 c = 0; c < 0x10; c++)
                    m_Certificate.dwAlternateTitleId[c] = 0;
            }

            // ******************************************************************
            // * for now we'll just allow any media you could want
            // ******************************************************************
            m_Certificate.dwAllowedMedia = XBEIMAGE_MEDIA_TYPE_HARD_DISK | XBEIMAGE_MEDIA_TYPE_DVD_CD | XBEIMAGE_MEDIA_TYPE_MEDIA_BOARD;

            // ******************************************************************
            // * TODO: allow configuration
            // ******************************************************************
            m_Certificate.dwGameRegion = XBEIMAGE_GAME_REGION_MANUFACTURING | XBEIMAGE_GAME_REGION_NA | XBEIMAGE_GAME_REGION_JAPAN | XBEIMAGE_GAME_REGION_RESTOFWORLD;

            // ******************************************************************
            // * TODO: allow configuration
            // ******************************************************************
            m_Certificate.dwGameRatings = 0xFFFFFFFF;

            // ******************************************************************
            // * always disk 0, AFAIK
            // ******************************************************************
            m_Certificate.dwDiskNumber = 0;

            // ******************************************************************
            // * TODO: allow configuration
            // ******************************************************************
            m_Certificate.dwVersion = 0;

            // ******************************************************************
            // * generate blank lan, signature, and alternate signature keys
            // ******************************************************************
            {
                for(uint32 v = 0; v < 0x10; v++)
                    m_Certificate.bzLanKey[v] = m_Certificate.bzSignatureKey[v] = 0;

                for(uint32 x = 0; x < 0x10; x++)
                    for(uint32 y = 0; y < 0x10; y++)
                        m_Certificate.bzTitleAlternateSignatureKey[x][y] = 0;
            }

            // ******************************************************************
            // * write certificate
            // ******************************************************************
            {
                memcpy(szBuffer, &m_Certificate, sizeof(m_Certificate));

                szBuffer += sizeof(m_Certificate);

                hwc += sizeof(m_Certificate);
            }
        }

        // ******************************************************************
        // * generate ascii title from certificate title name
        // ******************************************************************
        {
            setlocale(LC_ALL, "English");

            ReadCertificateTitle(m_Certificate.wszTitleName, m_szAsciiTitle);
        }

        // ******************************************************************
        // * write section headers / section names
        // ******************************************************************
        {
            m_szSectionName = new char[m_Header.dwSections][9];

            m_SectionHeader = new SectionHeader[m_Header.dwSections]();

            uint32 SectionCursor = RoundUp(m_Header.dwSizeofHeaders, 0x1000);

            // ******************************************************************
            // * head / tail reference count write buffer
            // ******************************************************************
            uint16* htrc = (uint16*)(szBuffer + m_Header.dwSections * sizeof(*m_SectionHeader));

            // ******************************************************************
            // * section write buffer
            // ******************************************************************
            char* secn = (char*)((uint32)htrc + (m_Header.dwSections + 1) * 2);

            // ******************************************************************
            // * head / tail reference count write cursor
            // ******************************************************************
            uint32 hwc_htrc = hwc + m_Header.dwSections * sizeof(*m_SectionHeader);

            // ******************************************************************
            // * section write cursor
            // ******************************************************************
            uint32 hwc_secn = hwc_htrc + (m_Header.dwSections + 1) * 2;

            printf("Xbe::Xbe: Generating Section Headers...\n");

            for(uint32 v = 0; v < m_Header.dwSections; v++)
            {
                printf("Xbe::Xbe: Generating Section Header %.4lX...", v);

                const uint32 characteristics = x_Exe->m_SectionHeader[v].m_characteristics;
                constexpr uint32 executable = uint32{ IMAGE_SCN_MEM_EXECUTE } | uint32{ IMAGE_SCN_CNT_CODE };

                memset(&m_SectionHeader[v].dwFlags, 0, sizeof(m_SectionHeader->dwFlags));

                m_SectionHeader[v].dwFlags.bWritable = (characteristics & IMAGE_SCN_MEM_WRITE) != 0;
                m_SectionHeader[v].dwFlags.bExecutable = (characteristics & executable) != 0;
                m_SectionHeader[v].dwFlags.bPreload = true;
                m_SectionHeader[v].dwVirtualAddr = x_Exe->m_SectionHeader[v].m_virtual_addr + m_Header.dwPeBaseAddr;

                if(v < m_Header.dwSections - 1)
                    m_SectionHeader[v].dwVirtualSize = x_Exe->m_SectionHeader[v + 1].m_virtual_addr - x_Exe->m_SectionHeader[v].m_virtual_addr;
                else
                    m_SectionHeader[v].dwVirtualSize = RoundUp(x_Exe->m_SectionHeader[v].m_virtual_size, 4);

                m_SectionHeader[v].dwRawAddr = SectionCursor;

                // ******************************************************************
                // * calculate sizeof_raw...this is done by locating the last non-
                // * -zero value in the raw section data
                // ******************************************************************
                {
                    uint32 used = x_Exe->m_SectionHeader[v].m_sizeof_raw;
                    while(used != 0 && x_Exe->m_bzSection[v][used - 1] == 0)
                    {
                        --used;
                    }
                    m_SectionHeader[v].dwSizeofRaw = RoundUp(used, 4);
                }

                SectionCursor += RoundUp(m_SectionHeader[v].dwSizeofRaw, 0x1000);

                // ******************************************************************
                // * head / tail reference count
                // ******************************************************************
                {
                    m_SectionHeader[v].dwHeadSharedRefCountAddr = hwc_htrc;
                    htrc[v] = 0;

                    hwc_htrc += 2;

                    m_SectionHeader[v].dwTailSharedRefCountAddr = hwc_htrc;
                    htrc[v + 1] = 0;
                }

                // ******************************************************************
                // * section name
                // ******************************************************************
                {
                    uint32 s = 0;

                    m_SectionHeader[v].dwSectionNameAddr = hwc_secn;
                    while(s < 8 && x_Exe->m_SectionHeader[v].m_name[s] != '\0')
                    {
                        m_szSectionName[v][s] = secn[s] = x_Exe->m_SectionHeader[v].m_name[s];
                        s++;
                    }

                    m_szSectionName[v][s] = secn[s] = '\0';

                    secn += s + 1;
                    hwc_secn += s + 1;
                }

                m_SectionHeader[v].dwSectionRefCount = 0;

                // ******************************************************************
                // * write section digest (just zeros)
                // ******************************************************************
                memset(m_SectionHeader[v].bzSectionDigest, 0, 20);

                // ******************************************************************
                // * write section header
                // ******************************************************************
                memcpy(szBuffer, &m_SectionHeader[v], sizeof(*m_SectionHeader));

                szBuffer += sizeof(*m_SectionHeader);

                printf("OK\n");
            }
        }

        // ******************************************************************
        // * write default "OpenXDK" logo bitmap
        // ******************************************************************
        {
            printf("Xbe::Xbe: Generating \"OpenXDK\" Logo Bitmap...");

            uint08* RawAddr = GetAddrRange(m_Header.dwLogoBitmapAddr, 100 * 17);
            if(!RawAddr || dwSizeOfOpenXDK > 100 * 17)
            {
                SetError("Invalid default logo size.", true);
                goto cleanup;
            }

            memset(RawAddr, 0, 100 * 17);

            memcpy(RawAddr, OpenXDK, dwSizeOfOpenXDK);

            m_Header.dwSizeofLogoBitmap = dwSizeOfOpenXDK;

            printf("OK\n");
        }

        // ******************************************************************
        // * write sections
        // ******************************************************************
        {
            printf("Xbe::Xbe: Generating Sections...\n");

            m_bzSection = new uint08*[m_Header.dwSections]();

            for(uint32 v = 0; v < m_Header.dwSections; v++)
            {
                printf("Xbe::Xbe: Generating Section %.4lX...", v);

                uint32 RawSize = m_SectionHeader[v].dwSizeofRaw;

                if(RawSize != 0)
                {
                    m_bzSection[v] = new(std::nothrow) uint08[RawSize]();
                    if(!m_bzSection[v])
                    {
                        SetError("Could not allocate converted PE section.", true);
                        goto cleanup;
                    }
                    const uint32 sourceBytes = x_Exe->m_SectionHeader[v].m_sizeof_raw;
                    memcpy(m_bzSection[v], x_Exe->m_bzSection[v], sourceBytes < RawSize ? sourceBytes : RawSize);
                }

                printf("OK\n");
            }
        }
    }

    printf("Xbe::Xbe: Pass 4 (Finalizing)...\n");

    // ******************************************************************
    // * Pass 4
    // ******************************************************************
    {
        m_Header.dwSizeofImage = m_SectionHeader[m_Header.dwSections - 1].dwVirtualAddr + m_SectionHeader[m_Header.dwSections - 1].dwVirtualSize - m_Header.dwBaseAddr;

        m_Header.dwTLSAddr = 0;

        // ******************************************************************
        // * Relocate to base : 0x00010000
        // ******************************************************************
        {
            printf("Xbe::Xbe: Relocating to Base 0x00010000...");

            uint32 fixCount = 0;

            uint32 relo_addr = x_Exe->m_OptionalHeader.m_image_data_directory[5].m_virtual_addr;
            uint32 relo_size = x_Exe->m_OptionalHeader.m_image_data_directory[5].m_size;

            uint32 dwBaseDiff = m_Header.dwPeBaseAddr - x_Exe->m_OptionalHeader.m_image_base;

            // Resolve the directory in the input PE. Conversion drops trailing
            // zeroes, which can include a relocation block's padding entries.
            const uint08* reloc = nullptr;
            for(uint32 i = 0; relo_size && i < x_Exe->m_Header.m_sections; ++i)
            {
                const auto& section = x_Exe->m_SectionHeader[i];
                if(relo_addr < section.m_virtual_addr)
                {
                    continue;
                }
                const uint32 offset = relo_addr - section.m_virtual_addr;
                if(offset < section.m_sizeof_raw && relo_size <= section.m_sizeof_raw - offset)
                {
                    reloc = x_Exe->m_bzSection[i] + offset;
                    break;
                }
            }

            uint32 cursor = 0;
            while(cursor < relo_size)
            {
                if(!reloc || relo_size - cursor < 8)
                {
                    SetError("Incomplete PE relocation directory.", true);
                    goto cleanup;
                }
                uint32 page = 0, bytes = 0;
                memcpy(&page, reloc + cursor, sizeof(page));
                memcpy(&bytes, reloc + cursor + 4, sizeof(bytes));
                if(bytes < 8 || bytes > relo_size - cursor || bytes % 2 != 0)
                {
                    SetError("Invalid PE relocation block.", true);
                    goto cleanup;
                }
                const uint32 end = cursor + bytes;
                for(cursor += 8; cursor < end; cursor += 2)
                {
                    uint16 entry = 0;
                    memcpy(&entry, reloc + cursor, sizeof(entry));
                    const uint32 type = static_cast<uint32>(entry) >> 12u;
                    if(type == 0)
                    {
                        continue;
                    }
                    if(type != IMAGE_REL_BASED_HIGHLOW)
                    {
                        SetError("Unsupported relocation type", true);
                        goto cleanup;
                    }
                    const auto address = static_cast<std::uint64_t>(m_Header.dwPeBaseAddr) +
                                         page + (static_cast<uint32>(entry) & 0xfffu);
                    auto* target = address <= UINT32_MAX && address >= m_Header.dwBaseAddr + m_Header.dwSizeofHeaders
                                       ? GetAddrRange(static_cast<uint32>(address), sizeof(uint32))
                                       : nullptr;
                    if(!target)
                    {
                        SetError("PE relocation target outside section data.", true);
                        goto cleanup;
                    }
                    uint32 value = 0;
                    memcpy(&value, target, sizeof(value));
                    value += dwBaseDiff;
                    memcpy(target, &value, sizeof(value));
                    ++fixCount;
                }
            }

            printf("OK (%lu Fixups)\n", fixCount);
        }

        // ******************************************************************
        // * Locate kernel thunk table
        // ******************************************************************
        {
            uint32 kt = x_Exe->m_OptionalHeader.m_image_data_directory[12].m_virtual_addr + m_Header.dwPeBaseAddr;

            if(x_bRetail)
                kt ^= XOR_KT_RETAIL;
            else
                kt ^= XOR_KT_DEBUG;

            m_Header.dwKernelImageThunkAddr = kt;
        }
    }

cleanup:

    if(GetError() != 0)
    {
        printf("FAILED!\n");
        printf("Xbe::Xbe: ERROR -> %s\n", GetError());
    }

    return;
}

// ******************************************************************
// * deconstructor
// ******************************************************************
Xbe::~Xbe()
{
    if(m_bzSection != 0)
    {
        for(uint32 v = 0; v < m_Header.dwSections; v++)
            delete[] m_bzSection[v];

        delete[] m_bzSection;
    }

    delete m_XAPILibraryVersion;
    delete m_KernelLibraryVersion;
    delete[] m_LibraryVersion;
    delete m_TLS;
    delete[] m_szSectionName;
    delete[] m_SectionHeader;
    delete[] m_HeaderEx;
}

// ******************************************************************
// * Export
// ******************************************************************
void Xbe::Export(const char* x_szXbeFilename)
{
    if(GetError() != nullptr)
    {
        return;
    }
    if(m_Header.dwSizeofHeaders < sizeof(m_Header) ||
       m_Header.dwSizeofHeaders - sizeof(m_Header) > m_HeaderExCapacity ||
       (m_Header.dwSizeofHeaders > sizeof(m_Header) && m_HeaderEx == nullptr))
    {
        SetError("Invalid XBE header length.", false);
        return;
    }

    cxbx::core::AtomicOutput output(x_szXbeFilename);
    FILE* file = output.Stream();
    if(file == nullptr)
    {
        SetError("Could not create temporary XBE file.", false);
        return;
    }

    const auto writeAt = [file](uint32 offset, const void* data, size_t length)
    {
        return length == 0 || (data != nullptr && _fseeki64(file, offset, SEEK_SET) == 0 &&
                               fwrite(data, 1, length, file) == length);
    };
    if(!writeAt(0, &m_Header, sizeof(m_Header)) ||
       !writeAt(sizeof(m_Header), m_HeaderEx, m_Header.dwSizeofHeaders - sizeof(m_Header)) ||
       m_Header.dwCertificateAddr < m_Header.dwBaseAddr ||
       !writeAt(m_Header.dwCertificateAddr - m_Header.dwBaseAddr, &m_Certificate, sizeof(m_Certificate)) ||
       m_Header.dwSectionHeadersAddr < m_Header.dwBaseAddr ||
       !writeAt(m_Header.dwSectionHeadersAddr - m_Header.dwBaseAddr, m_SectionHeader,
                sizeof(*m_SectionHeader) * m_Header.dwSections))
    {
        SetError("Could not write XBE headers.", false);
        return;
    }

    for(uint32 i = 0; i < m_Header.dwSections; ++i)
    {
        const auto& section = m_SectionHeader[i];
        if(!writeAt(section.dwRawAddr, m_bzSection[i], section.dwSizeofRaw))
        {
            SetError("Could not write XBE section.", false);
            return;
        }
    }

    const auto end = _fseeki64(file, 0, SEEK_END) == 0 ? _ftelli64(file) : -1;
    constexpr unsigned char zeros[4096] = {};
    const size_t padding = (sizeof(zeros) - static_cast<size_t>(end) % sizeof(zeros)) % sizeof(zeros);
    if(end < 0 || fwrite(zeros, 1, padding, file) != padding || !output.Commit())
    {
        SetError("Could not finish saving the XBE.", false);
    }
}

// ******************************************************************
// * ConstructorInit
// ******************************************************************
void Xbe::ConstructorInit()
{
    m_HeaderEx = 0;
    m_SectionHeader = 0;
    m_szSectionName = 0;
    m_LibraryVersion = 0;
    m_KernelLibraryVersion = 0;
    m_XAPILibraryVersion = 0;
    m_TLS = 0;
    m_bzSection = 0;
}

// ******************************************************************
// * BetterTime
// ******************************************************************
static const char* BetterTime(uint32 timestamp)
{
    // XBE timestamps are 32-bit; the host CRT's time_t can be 64-bit.
    const time_t host_time = static_cast<time_t>(timestamp);
    static thread_local char text[26]{};
    if(ctime_s(text, sizeof(text), &host_time) != 0)
    {
        return "Invalid timestamp";
    }
    text[strcspn(text, "\n")] = '\0';
    return text;
}

// ******************************************************************
// * DumpInformation
// ******************************************************************
void Xbe::DumpInformation(FILE* x_file)
{
    if(GetError() != 0)
        return;

    fprintf(x_file, "XBE information generated by CXBX (Version " _CXBX_VERSION ")\n");
    fprintf(x_file, "\n");
    fprintf(x_file, "Title identified as \"%s\"\n", m_szAsciiTitle);
    fprintf(x_file, "\n");
    fprintf(x_file, "Dumping XBE file header...\n");
    fprintf(x_file, "\n");
    fprintf(x_file, "Magic Number                     : XBEH\n");

    // ******************************************************************
    // * print digital signature
    // ******************************************************************
    {
        fprintf(x_file, "Digitial Signature               : <Hex Dump>");
        for(int y = 0; y < 16; y++)
        {
            fprintf(x_file, "\n                                   ");
            for(int x = 0; x < 16; x++)
                fprintf(x_file, "%.02X", m_Header.pbDigitalSignature[y * 16 + x]);
        }
        fprintf(x_file, "\n                                   </Hex Dump>\n");
    }

    fprintf(x_file, "Base Address                     : 0x%.8lX\n", m_Header.dwBaseAddr);
    fprintf(x_file, "Size of Headers                  : 0x%.8lX\n", m_Header.dwSizeofHeaders);
    fprintf(x_file, "Size of Image                    : 0x%.8lX\n", m_Header.dwSizeofImage);
    fprintf(x_file, "Size of Image Header             : 0x%.8lX\n", m_Header.dwSizeofImageHeader);
    fprintf(x_file, "TimeDate Stamp                   : 0x%.8lX (%s)\n", m_Header.dwTimeDate, BetterTime(m_Header.dwTimeDate));
    fprintf(x_file, "Certificate Address              : 0x%.8lX\n", m_Header.dwCertificateAddr);
    fprintf(x_file, "Number of Sections               : 0x%.8lX\n", m_Header.dwSections);
    fprintf(x_file, "Section Headers Address          : 0x%.8lX\n", m_Header.dwSectionHeadersAddr);

    // ******************************************************************
    // * print init flags
    // ******************************************************************
    {
        fprintf(x_file, "Init Flags                       : 0x%.08X ", std::bit_cast<unsigned>(m_Header.dwInitFlags));

        if(m_Header.dwInitFlags.bMountUtilityDrive)
            fprintf(x_file, "[Mount Utility Drive] ");

        if(m_Header.dwInitFlags.bFormatUtilityDrive)
            fprintf(x_file, "[Format Utility Drive] ");

        if(m_Header.dwInitFlags.bLimit64MB)
            fprintf(x_file, "[Limit Devkit Run Time Memory to 64MB] ");

        if(!m_Header.dwInitFlags.bDontSetupHarddisk)
            fprintf(x_file, "[Setup Harddisk] ");

        fprintf(x_file, "\n");
    }

    // Bound every debug string by its backing data and the display buffer.
    const auto readText = [this](uint32 address, auto& text)
    {
        for(size_t i = 0; i + 1 < std::size(text); ++i)
        {
            const auto offset = address + static_cast<std::uint64_t>(i) * sizeof(text[0]);
            if(offset > UINT32_MAX)
            {
                break;
            }
            const auto* value = GetAddrRange(static_cast<uint32>(offset), sizeof(text[0]));
            if(!value)
            {
                break;
            }
            memcpy(&text[i], value, sizeof(text[i]));
            if(!text[i])
            {
                break;
            }
        }
    };
    char debugPath[260]{}, debugFile[260]{}, AsciiFilename[40]{};
    wchar_t wideFile[40]{};
    readText(m_Header.dwDebugPathnameAddr, debugPath);
    readText(m_Header.dwDebugFilenameAddr, debugFile);
    readText(m_Header.dwDebugUnicodeFilenameAddr, wideFile);

    setlocale(LC_ALL, "English");

    if(wcstombs_s(nullptr, AsciiFilename, sizeof(AsciiFilename), wideFile, sizeof(AsciiFilename) - 1) != 0)
    {
        AsciiFilename[0] = '\0';
    }

    fprintf(x_file, "Entry Point                      : 0x%.8lX (Retail: 0x%.8lX, Debug: 0x%.8lX)\n", m_Header.dwEntryAddr, m_Header.dwEntryAddr ^ XOR_EP_RETAIL, m_Header.dwEntryAddr ^ XOR_EP_DEBUG);
    fprintf(x_file, "TLS Address                      : 0x%.8lX\n", m_Header.dwTLSAddr);
    fprintf(x_file, "(PE) Stack Commit                : 0x%.8lX\n", m_Header.dwPeStackCommit);
    fprintf(x_file, "(PE) Heap Reserve                : 0x%.8lX\n", m_Header.dwPeHeapReserve);
    fprintf(x_file, "(PE) Heap Commit                 : 0x%.8lX\n", m_Header.dwPeHeapCommit);
    fprintf(x_file, "(PE) Base Address                : 0x%.8lX\n", m_Header.dwPeBaseAddr);
    fprintf(x_file, "(PE) Size of Image               : 0x%.8lX\n", m_Header.dwPeSizeofImage);
    fprintf(x_file, "(PE) Checksum                    : 0x%.8lX\n", m_Header.dwPeChecksum);
    fprintf(x_file, "(PE) TimeDate Stamp              : 0x%.8lX (%s)\n", m_Header.dwPeTimeDate, BetterTime(m_Header.dwPeTimeDate));
    fprintf(x_file, "Debug Pathname Address           : 0x%.8lX (\"%s\")\n", m_Header.dwDebugPathnameAddr, debugPath);
    fprintf(x_file, "Debug Filename Address           : 0x%.8lX (\"%s\")\n", m_Header.dwDebugFilenameAddr, debugFile);
    fprintf(x_file, "Debug Unicode filename Address   : 0x%.8lX (L\"%s\")\n", m_Header.dwDebugUnicodeFilenameAddr, AsciiFilename);
    fprintf(x_file, "Kernel Image Thunk Address       : 0x%.8lX (Retail: 0x%.8lX, Debug: 0x%.8lX)\n", m_Header.dwKernelImageThunkAddr, m_Header.dwKernelImageThunkAddr ^ XOR_KT_RETAIL, m_Header.dwKernelImageThunkAddr ^ XOR_KT_DEBUG);
    fprintf(x_file, "NonKernel Import Dir Address     : 0x%.8lX\n", m_Header.dwNonKernelImportDirAddr);
    fprintf(x_file, "Library Versions                 : 0x%.8lX\n", m_Header.dwLibraryVersions);
    fprintf(x_file, "Library Versions Address         : 0x%.8lX\n", m_Header.dwLibraryVersionsAddr);
    fprintf(x_file, "Kernel Library Version Address   : 0x%.8lX\n", m_Header.dwKernelLibraryVersionAddr);
    fprintf(x_file, "XAPI Library Version Address     : 0x%.8lX\n", m_Header.dwXAPILibraryVersionAddr);
    fprintf(x_file, "Logo Bitmap Address              : 0x%.8lX\n", m_Header.dwLogoBitmapAddr);
    fprintf(x_file, "Logo Bitmap Size                 : 0x%.8lX\n", m_Header.dwSizeofLogoBitmap);
    fprintf(x_file, "\n");
    fprintf(x_file, "Dumping XBE Certificate...\n");
    fprintf(x_file, "\n");
    fprintf(x_file, "Size of Certificate              : 0x%.8lX\n", m_Certificate.dwSize);
    fprintf(x_file, "TimeDate Stamp                   : 0x%.8lX (%s)\n", m_Certificate.dwTimeDate, BetterTime(m_Certificate.dwTimeDate));
    fprintf(x_file, "Title ID                         : 0x%.8lX\n", m_Certificate.dwTitleId);
    fprintf(x_file, "Title                            : L\"%s\"\n", m_szAsciiTitle);

    // ******************************************************************
    // * print alternate titles
    // ******************************************************************
    {
        fprintf(x_file, "Alternate Titles IDs             : ");

        for(int v = 0; v < 0x10; v++)
        {
            if(v != 0)
                fprintf(x_file, "                                   ");
            fprintf(x_file, "0x%.8lX", m_Certificate.dwAlternateTitleId[v]);
            if(v != 0x0F)
                fprintf(x_file, "\n");
        }

        fprintf(x_file, "\n");
    }

    fprintf(x_file, "Allowed Media                    : 0x%.8lX\n", m_Certificate.dwAllowedMedia);
    fprintf(x_file, "Game Region                      : 0x%.8lX\n", m_Certificate.dwGameRegion);
    fprintf(x_file, "Game Ratings                     : 0x%.8lX\n", m_Certificate.dwGameRatings);
    fprintf(x_file, "Disk Number                      : 0x%.8lX\n", m_Certificate.dwDiskNumber);
    fprintf(x_file, "Version                          : 0x%.8lX\n", m_Certificate.dwVersion);

    // ******************************************************************
    // * print lan key
    // ******************************************************************
    {
        fprintf(x_file, "LAN Key                          : ");
        for(int x = 0; x < 16; x++)
            fprintf(x_file, "%.02X", m_Certificate.bzLanKey[x]);
        fprintf(x_file, "\n");
    }

    // ******************************************************************
    // * print signature key
    // ******************************************************************
    {
        fprintf(x_file, "Signature Key                    : ");
        for(int x = 0; x < 16; x++)
            fprintf(x_file, "%.02X", m_Certificate.bzSignatureKey[x]);
        fprintf(x_file, "\n");
    }

    // ******************************************************************
    // * print alternative signature keys
    // ******************************************************************
    {
        fprintf(x_file, "Title Alternative Signature Keys : <Hex Dump>");
        for(int y = 0; y < 16; y++)
        {
            fprintf(x_file, "\n                                   ");
            for(int x = 0; x < 16; x++)
                fprintf(x_file, "%.02X", m_Certificate.bzTitleAlternateSignatureKey[y][x]);
        }
        fprintf(x_file, "\n                                   </Hex Dump>\n");
    }

    fprintf(x_file, "\n");
    fprintf(x_file, "Dumping XBE Section Headers...\n");
    fprintf(x_file, "\n");

    // ******************************************************************
    // * print section headers
    // ******************************************************************
    {
        for(uint32 v = 0; v < m_Header.dwSections; v++)
        {
            fprintf(x_file, "Section Name                     : 0x%.8lX (\"%s\")\n", m_SectionHeader[v].dwSectionNameAddr, m_szSectionName[v]);

            // ******************************************************************
            // * print flags
            // ******************************************************************
            {
                fprintf(x_file, "Flags                            : 0x%.08X ", std::bit_cast<unsigned>(m_SectionHeader[v].dwFlags));

                if(m_SectionHeader[v].dwFlags.bWritable)
                    fprintf(x_file, "(Writable) ");

                if(m_SectionHeader[v].dwFlags.bPreload)
                    fprintf(x_file, "(Preload) ");

                if(m_SectionHeader[v].dwFlags.bExecutable)
                    fprintf(x_file, "(Executable) ");

                if(m_SectionHeader[v].dwFlags.bInsertedFile)
                    fprintf(x_file, "(Inserted File) ");

                if(m_SectionHeader[v].dwFlags.bHeadPageRO)
                    fprintf(x_file, "(Head Page RO) ");

                if(m_SectionHeader[v].dwFlags.bTailPageRO)
                    fprintf(x_file, "(Tail Page RO) ");

                fprintf(x_file, "\n");
            }

            fprintf(x_file, "Virtual Address                  : 0x%.8lX\n", m_SectionHeader[v].dwVirtualAddr);
            fprintf(x_file, "Virtual Size                     : 0x%.8lX\n", m_SectionHeader[v].dwVirtualSize);
            fprintf(x_file, "Raw Address                      : 0x%.8lX\n", m_SectionHeader[v].dwRawAddr);
            fprintf(x_file, "Size of Raw                      : 0x%.8lX\n", m_SectionHeader[v].dwSizeofRaw);
            fprintf(x_file, "Section Name Address             : 0x%.8lX\n", m_SectionHeader[v].dwSectionNameAddr);
            fprintf(x_file, "Section Reference Count          : 0x%.8lX\n", m_SectionHeader[v].dwSectionRefCount);
            fprintf(x_file, "Head Shared Reference Count Addr : 0x%.8lX\n", m_SectionHeader[v].dwHeadSharedRefCountAddr);
            fprintf(x_file, "Tail Shared Reference Count Addr : 0x%.8lX\n", m_SectionHeader[v].dwTailSharedRefCountAddr);

            // ******************************************************************
            // * print section digest
            // ******************************************************************
            {
                fprintf(x_file, "Section Digest                   : ");
                for(int s = 0; s < 20; s++)
                    fprintf(x_file, "%.02X", m_SectionHeader[v].bzSectionDigest[s]);
                fprintf(x_file, "\n");
            }

            fprintf(x_file, "\n");
        }
    }

    fprintf(x_file, "Dumping XBE Library Versions...\n");
    fprintf(x_file, "\n");

    // ******************************************************************
    // * print library versions
    // ******************************************************************
    {
        if(m_LibraryVersion == 0 || m_Header.dwLibraryVersions == 0)
        {
            fprintf(x_file, "(This XBE contains no Library Versions)\n");
            fprintf(x_file, "\n");
        }
        else
        {
            for(uint32 v = 0; v < m_Header.dwLibraryVersions; v++)
            {
                char tmp[9];

                for(uint32 c = 0; c < 8; c++)
                    tmp[c] = m_LibraryVersion[v].szName[c];

                tmp[8] = '\0';

                fprintf(x_file, "Library Name                     : %s\n", tmp);
                fprintf(x_file, "Version                          : %d.%d.%d\n", m_LibraryVersion[v].wMajorVersion, m_LibraryVersion[v].wMinorVersion, m_LibraryVersion[v].wBuildVersion);

                // ******************************************************************
                // * print flags
                // ******************************************************************
                {
                    fprintf(x_file, "Flags                            : ");

                    fprintf(x_file, "QFEVersion : 0x%.04X, ", m_LibraryVersion[v].dwFlags.QFEVersion);

                    if(m_LibraryVersion[v].dwFlags.bDebugBuild)
                        fprintf(x_file, "Debug, ");
                    else
                        fprintf(x_file, "Retail, ");

                    switch(m_LibraryVersion[v].dwFlags.Approved)
                    {
                        case 0:
                            fprintf(x_file, "Unapproved");
                            break;
                        case 1:
                            fprintf(x_file, "Possibly Approved");
                            break;
                        case 2:
                            fprintf(x_file, "Approved");
                            break;
                        default:
                            fprintf(x_file, "Unknown");
                            break;
                    }

                    fprintf(x_file, "\n");
                }

                fprintf(x_file, "\n");
            }
        }
    }

    fprintf(x_file, "Dumping XBE TLS...\n");
    fprintf(x_file, "\n");

    // ******************************************************************
    // * print thread local storage
    // ******************************************************************
    if(m_TLS != 0)
    {
        fprintf(x_file, "Data Start Address               : 0x%.8lX\n", m_TLS->dwDataStartAddr);
        fprintf(x_file, "Data End Address                 : 0x%.8lX\n", m_TLS->dwDataEndAddr);
        fprintf(x_file, "TLS Index Address                : 0x%.8lX\n", m_TLS->dwTLSIndexAddr);
        fprintf(x_file, "TLS Callback Address             : 0x%.8lX\n", m_TLS->dwTLSCallbackAddr);
        fprintf(x_file, "Size of Zero Fill                : 0x%.8lX\n", m_TLS->dwSizeofZeroFill);
        fprintf(x_file, "Characteristics                  : 0x%.8lX\n", m_TLS->dwCharacteristics);
    }
    else
    {
        fprintf(x_file, "(This XBE contains no TLS)\n");
    }
}

// ******************************************************************
// * ImportLogoBitmap
// ******************************************************************
void Xbe::ImportLogoBitmap(const uint08 x_Gray[100 * 17])
{
    uint08 LogoBuffer[cxbx::core::LogoPixels]{};
    const auto LogoSize = cxbx::core::EncodeLogo(
        std::span<const uint08, cxbx::core::LogoPixels>(x_Gray, cxbx::core::LogoPixels), LogoBuffer);

    // ******************************************************************
    // * check if there is room to save this, it not then throw an error
    // ******************************************************************
    {
        uint08* RLE = GetLogoBitmap(LogoSize);

        if(RLE == 0)
        {
            if(GetError() == 0)
                SetError("Logo bitmap could not be imported (not enough space in file?)", false);

            return;
        }

        memcpy(RLE, LogoBuffer, LogoSize);
    }

    return;
}

// ******************************************************************
// * ExportLogoBitmap
// ******************************************************************
// *
// * This algorithm was originally discovered by superfro. I couldnt
// * figure out what the hell the encoding format was before he gave
// * me the information:
// *
// * basically what is going on here is a single pass through the
// * bitmap data, with 2 possible encodings per rle chunk. data is
// * stored as 4 bit grayscale, so the logical approach is to expand
// * this to 8 bit using a simple 4 bit left shift (*16). However, it
// * has been suggested to me by superfro that you might calculate a
// * slightly darker image by multiplying by 15 and adding .5. It's
// * a toss up, but i've choosen a simple bit shift left.
// *
// ******************************************************************
void Xbe::ExportLogoBitmap(uint08 x_Gray[100 * 17])
{
    const auto size = m_Header.dwSizeofLogoBitmap;
    const auto* encoded = GetError() ? nullptr : GetAddrRange(m_Header.dwLogoBitmapAddr, size);
    cxbx::core::DecodeLogo({ encoded, encoded ? size : 0 },
        std::span<uint08, cxbx::core::LogoPixels>(x_Gray, cxbx::core::LogoPixels));
}

// ******************************************************************
// * GetAddr
// ******************************************************************
uint08* Xbe::GetAddrRange(uint32 x_dwVirtualAddress, uint32 x_dwSize)
{
    if(x_dwSize == 0)
    {
        return 0;
    }

    if(x_dwVirtualAddress < m_Header.dwBaseAddr)
    {
        return 0;
    }
    const std::uint64_t Offset =
        static_cast<std::uint64_t>(x_dwVirtualAddress) - m_Header.dwBaseAddr;

    // ******************************************************************
    // * offset in image header
    // ******************************************************************
    if(Offset < sizeof(m_Header))
    {
        if(static_cast<std::uint64_t>(x_dwSize) > sizeof(m_Header) - Offset)
        {
            return 0;
        }
        return &((uint08*)&m_Header)[Offset];
    }

    // ******************************************************************
    // * offset in image header extra bytes
    // ******************************************************************
    if(Offset < m_Header.dwSizeofHeaders)
    {
        if(m_HeaderEx == 0)
        {
            return 0;
        }
        const std::uint64_t ExtraOffset = Offset - sizeof(m_Header);
        const std::uint64_t ExtraBytes =
            static_cast<std::uint64_t>(m_Header.dwSizeofHeaders) - sizeof(m_Header);
        if(ExtraBytes > m_HeaderExCapacity || ExtraOffset > ExtraBytes ||
           static_cast<std::uint64_t>(x_dwSize) > ExtraBytes - ExtraOffset)
        {
            return 0;
        }
        return reinterpret_cast<uint08*>(m_HeaderEx) + ExtraOffset;
    }

    // ******************************************************************
    // * offset in some section
    // ******************************************************************
    if(m_SectionHeader == 0 || m_bzSection == 0)
    {
        return 0;
    }
    for(uint32 v = 0; v < m_Header.dwSections; v++)
    {
        const uint32 VirtAddr = m_SectionHeader[v].dwVirtualAddr;
        const uint32 VirtSize = m_SectionHeader[v].dwVirtualSize;
        const uint32 RawSize = m_SectionHeader[v].dwSizeofRaw;
        if(x_dwVirtualAddress < VirtAddr)
        {
            continue;
        }
        const std::uint64_t Relative =
            static_cast<std::uint64_t>(x_dwVirtualAddress) - VirtAddr;
        if(Relative >= VirtSize)
        {
            continue;
        }
        if(Relative > RawSize || static_cast<std::uint64_t>(x_dwSize) > RawSize - Relative)
        {
            return 0;
        }
        if(m_bzSection[v] == 0)
        {
            return 0;
        }
        return &m_bzSection[v][Relative];
    }

    return 0;
}

uint08* Xbe::GetAddr(uint32 x_dwVirtualAddress)
{
    return GetAddrRange(x_dwVirtualAddress, 1);
}

bool Xbe::IsValidVirtualRange(uint32 x_dwVirtualAddress, uint32 x_dwSize) const
{
    if(x_dwSize == 0)
    {
        return true;
    }
    if(x_dwVirtualAddress < m_Header.dwBaseAddr)
    {
        return false;
    }

    std::uint64_t Current = x_dwVirtualAddress;
    std::uint64_t Remaining = x_dwSize;
    const std::uint64_t HeadersEnd =
        static_cast<std::uint64_t>(m_Header.dwBaseAddr) + m_Header.dwSizeofHeaders;
    while(Remaining != 0)
    {
        if(Current >= m_Header.dwBaseAddr && Current < HeadersEnd)
        {
            const std::uint64_t Take =
                (HeadersEnd - Current) < Remaining ? (HeadersEnd - Current) : Remaining;
            const std::uint64_t Offset = Current - m_Header.dwBaseAddr;
            if(Offset >= sizeof(m_Header) && m_HeaderEx == 0)
            {
                return false;
            }
            Current += Take;
            Remaining -= Take;
            continue;
        }

        bool Found = false;
        for(uint32 v = 0; v < m_Header.dwSections; ++v)
        {
            if(m_SectionHeader == 0)
            {
                return false;
            }
            const std::uint64_t Start = m_SectionHeader[v].dwVirtualAddr;
            const std::uint64_t End = Start + m_SectionHeader[v].dwVirtualSize;
            if(Current >= Start && Current < End)
            {
                const std::uint64_t Take =
                    (End - Current) < Remaining ? (End - Current) : Remaining;
                Current += Take;
                Remaining -= Take;
                Found = true;
                break;
            }
        }
        if(!Found)
        {
            return false;
        }
    }
    return true;
}

bool Xbe::ReadVirtualBytes(uint32 x_dwVirtualAddress, uint08* x_Destination,
                           uint32 x_dwSize) const
{
    if(x_Destination == 0 || !IsValidVirtualRange(x_dwVirtualAddress, x_dwSize))
    {
        return false;
    }
    if(x_dwSize == 0)
    {
        return true;
    }

    std::uint64_t Current = x_dwVirtualAddress;
    std::uint64_t Remaining = x_dwSize;
    uint08* Destination = x_Destination;
    const std::uint64_t HeadersEnd =
        static_cast<std::uint64_t>(m_Header.dwBaseAddr) + m_Header.dwSizeofHeaders;
    while(Remaining != 0)
    {
        if(Current >= m_Header.dwBaseAddr && Current < HeadersEnd)
        {
            const std::uint64_t Offset = Current - m_Header.dwBaseAddr;
            // Each copy must stay within one of the two backing allocations.
            std::uint64_t Take = (HeadersEnd - Current) < Remaining ? (HeadersEnd - Current) : Remaining;
            if(Offset < sizeof(m_Header) && Take > sizeof(m_Header) - Offset)
            {
                Take = sizeof(m_Header) - Offset;
            }
            const uint08* Source = 0;
            if(Offset < sizeof(m_Header))
            {
                Source = reinterpret_cast<const uint08*>(&m_Header) + Offset;
            }
            else
            {
                if(m_HeaderEx == 0)
                {
                    return false;
                }
                Source = reinterpret_cast<const uint08*>(m_HeaderEx) +
                         (Offset - sizeof(m_Header));
            }
            memcpy(Destination, Source, static_cast<size_t>(Take));
            Destination += Take;
            Current += Take;
            Remaining -= Take;
            continue;
        }

        bool Found = false;
        for(uint32 v = 0; v < m_Header.dwSections; ++v)
        {
            if(m_SectionHeader == 0)
            {
                return false;
            }
            const uint32 VirtAddr = m_SectionHeader[v].dwVirtualAddr;
            const std::uint64_t VirtEnd =
                static_cast<std::uint64_t>(VirtAddr) + m_SectionHeader[v].dwVirtualSize;
            if(Current < VirtAddr || Current >= VirtEnd)
            {
                continue;
            }

            const std::uint64_t Take =
                (VirtEnd - Current) < Remaining ? (VirtEnd - Current) : Remaining;
            const std::uint64_t Relative = Current - VirtAddr;
            const uint32 RawSize = m_SectionHeader[v].dwSizeofRaw;
            std::uint64_t RawCopied = 0;
            if(Relative < RawSize)
            {
                if(m_bzSection == 0 || m_bzSection[v] == 0)
                {
                    return false;
                }
                RawCopied = (RawSize - Relative) < Take ? (RawSize - Relative) : Take;
                memcpy(Destination, &m_bzSection[v][Relative],
                       static_cast<size_t>(RawCopied));
            }
            if(Take > RawCopied)
            {
                memset(Destination + RawCopied, 0, static_cast<size_t>(Take - RawCopied));
            }
            Destination += Take;
            Current += Take;
            Remaining -= Take;
            Found = true;
            break;
        }
        if(!Found)
        {
            return false;
        }
    }
    return true;
}

// ******************************************************************
// * GetLogoBitmap
// ******************************************************************
uint08* Xbe::GetLogoBitmap(uint32 x_dwSize)
{
    uint32 dwOffs = m_Header.dwLogoBitmapAddr - m_Header.dwBaseAddr;
    uint32 dwLength = m_Header.dwSizeofLogoBitmap;

    if(dwOffs >= sizeof(m_Header) && dwOffs < m_Header.dwSizeofHeaders &&
       dwLength != 0 && dwLength <= m_Header.dwSizeofHeaders - dwOffs &&
       x_dwSize <= dwLength)
    {
        // Only a trailing logo may shrink the header. Other data can follow it.
        if(dwLength == m_Header.dwSizeofHeaders - dwOffs)
        {
            m_Header.dwSizeofHeaders = dwOffs + x_dwSize;
        }
        m_Header.dwSizeofLogoBitmap = x_dwSize;
        return GetAddr(m_Header.dwLogoBitmapAddr);
    }
    return 0;
}
