// ******************************************************************
// *
// *    .,-:::::    .,::      .::::::::.    .,::      .:
// *  ,;;;'````'    `;;;,  .,;;  ;;;'';;'   `;;;,  .,;;
// *  [[[             '[[,,[['   [[[__[[\.    '[[,,[['
// *  $$$              Y$$$P     $$""""Y$$     Y$$$P
// *  `88bo,__,o,    oP"``"Yo,  _88o,,od8P   oP"``"Yo,
// *    "YUMMMMMP",m"       "Mm,""YUMMMP" ,m"       "Mm,
// *
// *   cxbx->core->exe.cpp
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
#include "core/exe.h"

#include <cstdio>
#include <cstdint>
#include <new>
#include <memory.h>

// ******************************************************************
// * constructor
// ******************************************************************
Exe::Exe(const char* x_szFilename)
{
    ConstructorInit();

    printf("Exe::Exe: Opening Exe file...");

    FILE* ExeFile = fopen(x_szFilename, "rb");

    // ******************************************************************
    // * verify exe file was opened
    // ******************************************************************
    if(ExeFile == 0)
    {
        SetError("Could not open Exe file.", true);
        return;
    }

    const auto fileBytes = _fseeki64(ExeFile, 0, SEEK_END) == 0 ? _ftelli64(ExeFile) : -1;
    if(fileBytes < 0 || _fseeki64(ExeFile, 0, SEEK_SET) != 0)
    {
        SetError("Could not measure PE file.", true);
        goto cleanup;
    }
    printf("OK\n");

    // ******************************************************************
    // * ignore dos stub (if it exists)
    // ******************************************************************
    {
        printf("Exe::Exe: Reading DOS stub...");

        if(fread(&m_DOSHeader.m_magic, sizeof(m_DOSHeader.m_magic), 1, ExeFile) != 1)
        {
            SetError("Unexpected read error while reading magic number", true);
            goto cleanup;
        }

        if(m_DOSHeader.m_magic == *(uint16*)"MZ")
        {
            printf("Found, Ignoring...");

            if(fread(&m_DOSHeader.m_cblp, sizeof(m_DOSHeader) - 2, 1, ExeFile) != 1)
            {
                SetError("Unexpected read error while reading DOS stub", true);
                goto cleanup;
            }

            if(m_DOSHeader.m_lfanew > fileBytes ||
               _fseeki64(ExeFile, m_DOSHeader.m_lfanew, SEEK_SET) != 0)
            {
                SetError("Invalid PE header offset.", true);
                goto cleanup;
            }

            printf("OK\n");
        }
        else
        {
            if(_fseeki64(ExeFile, 0, SEEK_SET) != 0)
            {
                SetError("Could not seek to PE signature.", true);
                goto cleanup;
            }
            printf("None (OK)\n");
        }
    }

    // ******************************************************************
    // * read pe header
    // ******************************************************************
    {
        printf("Exe::Exe: Reading PE header...");

        if(fread(&m_Header, sizeof(m_Header), 1, ExeFile) != 1)
        {
            SetError("Unexpected read error while reading PE header", true);
            goto cleanup;
        }

        if(m_Header.m_magic != *(uint32*)"PE\0\0")
        {
            SetError("Invalid file (could not locate PE header)", true);
            goto cleanup;
        }

        printf("OK\n");
    }

    // ******************************************************************
    // * read optional header
    // ******************************************************************
    {
        printf("Exe::Exe: Reading Optional Header...");

        if(fread(&m_OptionalHeader, sizeof(m_OptionalHeader), 1, ExeFile) != 1)
        {
            SetError("Unexpected read error while reading PE optional header", true);
            goto cleanup;
        }

        if(m_OptionalHeader.m_magic != 0x010B)
        {
            SetError("Invalid file (could not locate PE optional header)", true);
            goto cleanup;
        }

        printf("OK\n");
    }

    // ******************************************************************
    // * read section headers
    // ******************************************************************
    {
        // Match the section limit of the XBE reader. The converter needs
        // a first section and expects the fixed-size PE32 optional header.
        if(m_Header.m_sections == 0 || m_Header.m_sections > 1024 ||
           m_Header.m_sizeof_optional_header != sizeof(m_OptionalHeader))
        {
            SetError("Unsupported PE section table or optional header.", true);
            goto cleanup;
        }
        m_SectionHeader = new(std::nothrow) SectionHeader[m_Header.m_sections];
        if(!m_SectionHeader)
        {
            SetError("Could not allocate PE section headers.", true);
            goto cleanup;
        }

        printf("Exe::Exe: Reading Section Headers...\n");

        for(uint32 v = 0; v < m_Header.m_sections; v++)
        {
            printf("Exe::Exe: Reading Section Header 0x%.04X...", v);

            if(fread(&m_SectionHeader[v], sizeof(SectionHeader), 1, ExeFile) != 1)
            {
                char buffer[255];
                sprintf(buffer, "Could not read PE section header %d (%Xh)", v, v);
                SetError(buffer, true);
                goto cleanup;
            }

            printf("OK\n", v);
        }
    }

    // ******************************************************************
    // * read sections
    // ******************************************************************
    {
        printf("Exe::Exe: Reading Sections...\n");

        m_bzSection = new(std::nothrow) uint08*[m_Header.m_sections]();
        if(!m_bzSection)
        {
            SetError("Could not allocate PE section table.", true);
            goto cleanup;
        }
        std::uint64_t totalBytes = 0;

        for(uint32 v = 0; v < m_Header.m_sections; v++)
        {
            printf("Exe::Exe: Reading Section 0x%.04X...", v);

            const uint32 raw_size = m_SectionHeader[v].m_sizeof_raw;
            const uint32 raw_addr = m_SectionHeader[v].m_raw_addr;
            if(raw_size == 0)
            {
                printf("OK\n");
                continue;
            }

            // Both the PE and its converted XBE reside in the 32-bit process.
            totalBytes += raw_size;
            if(raw_size > 256u * 1024u * 1024u || totalBytes > 512ull * 1024u * 1024u ||
               static_cast<std::uint64_t>(raw_addr) + raw_size > static_cast<std::uint64_t>(fileBytes))
            {
                SetError("PE section exceeds file or import limits.", true);
                goto cleanup;
            }
            m_bzSection[v] = new(std::nothrow) uint08[raw_size];
            if(!m_bzSection[v])
            {
                SetError("Could not allocate PE section.", true);
                goto cleanup;
            }

            // ******************************************************************
            // * read current section from file (if raw_size > 0)
            // ******************************************************************
            {
                if(_fseeki64(ExeFile, raw_addr, SEEK_SET) != 0 ||
                   fread(m_bzSection[v], raw_size, 1, ExeFile) != 1)
                {
                    char buffer[255];
                    sprintf(buffer, "Could not read PE section %d (%Xh)", v, v);
                    SetError(buffer, true);
                    goto cleanup;
                }
            }

            printf("OK\n");
        }
    }

    printf("Exe::Exe: Exe was successfully opened.\n", x_szFilename);

cleanup:

    if(GetError() != 0)
    {
        printf("FAILED!\n");
        printf("Exe::Exe: ERROR -> %s\n", GetError());
    }

    fclose(ExeFile);
}

// ******************************************************************
// * ConstructorInit
// ******************************************************************
void Exe::ConstructorInit()
{
    m_SectionHeader = 0;
    m_bzSection = 0;
}

// ******************************************************************
// * deconstructor
// ******************************************************************
Exe::~Exe()
{
    if(m_bzSection != 0)
    {
        for(uint32 v = 0; v < m_Header.m_sections; v++)
            delete[] m_bzSection[v];

        delete[] m_bzSection;
    }

    delete[] m_SectionHeader;
}

// ******************************************************************
// * Export
// ******************************************************************
void Exe::Export(const char* x_szExeFilename)
{
    if(GetError() != 0)
        return;

    printf("Exe::Export: Opening Exe file...");

    cxbx::core::AtomicOutput output(x_szExeFilename);
    FILE* ExeFile = output.Stream();

    // ******************************************************************
    // * verify that file was opened
    // ******************************************************************
    if(ExeFile == 0)
    {
        SetError("Could not open .exe file.", false);
        return;
    }

    printf("OK\n");

    // ******************************************************************
    // * write dos stub
    // ******************************************************************
    {
        printf("Exe::Export: Writing DOS stub...");

        if(fwrite(bzDOSStub, sizeof(bzDOSStub), 1, ExeFile) != 1)
        {
            SetError("Could not write dos stub", false);
            goto cleanup;
        }

        printf("OK\n");
    }

    // ******************************************************************
    // * write pe header
    // ******************************************************************
    {
        printf("Exe::Export: Writing PE Header...");

        if(fwrite(&m_Header, sizeof(Header), 1, ExeFile) != 1)
        {
            SetError("Could not write PE header", false);
            goto cleanup;
        }

        printf("OK\n");
    }

    // ******************************************************************
    // * write optional header
    // ******************************************************************
    {
        printf("Exe::Export: Writing Optional Header...");

        if(fwrite(&m_OptionalHeader, sizeof(OptionalHeader), 1, ExeFile) != 1)
        {
            SetError("Could not write PE optional header", false);
            goto cleanup;
        }

        printf("OK\n");
    }

    // ******************************************************************
    // * write section headers
    // ******************************************************************
    {
        printf("Exe::Export: Writing Section Headers...\n");

        for(uint32 v = 0; v < m_Header.m_sections; v++)
        {
            printf("Exe::Export: Writing Section Header 0x%.04X...", v);

            if(fwrite(&m_SectionHeader[v], sizeof(SectionHeader), 1, ExeFile) != 1)
            {
                char buffer[255];
                sprintf(buffer, "Could not write PE section header %d (%Xh)", v, v);
                SetError(buffer, false);
                goto cleanup;
            }

            printf("OK\n");
        }
    }

    // ******************************************************************
    // * write sections
    // ******************************************************************
    {
        printf("Exe::Export: Writing Sections...\n");

        for(uint32 v = 0; v < m_Header.m_sections; v++)
        {
            printf("Exe::Export: Writing Section 0x%.04X...", v);

            uint32 RawSize = m_SectionHeader[v].m_sizeof_raw;
            uint32 RawAddr = m_SectionHeader[v].m_raw_addr;

            if(_fseeki64(ExeFile, RawAddr, SEEK_SET) != 0)
            {
                SetError("Could not seek to PE section.", false);
                goto cleanup;
            }

            if(RawSize == 0)
            {
                printf("OK\n");
                continue;
            }

            if(fwrite(m_bzSection[v], RawSize, 1, ExeFile) != 1)
            {
                char buffer[255];
                sprintf(buffer, "Could not write PE section %d (%Xh)", v, v);
                SetError(buffer, false);
                goto cleanup;
            }


            printf("OK\n");
        }
    }

    // ******************************************************************
    // * pad file out to SizeOfImage
    // *
    // * The section alignment is smaller than a page (XBE-native), so Windows
    // * maps the file flat -- the in-memory image is the file. A trailing section
    // * whose virtual size exceeds its raw size (bss) then extends past the file,
    // * and the loader rejects the exe with ERROR_BAD_EXE_FORMAT (e.g. the CDX
    // * sample). Pad the file with zeros up to SizeOfImage so the mapped image is
    // * fully backed.
    // ******************************************************************
    {
        const auto dwFileSize = _fseeki64(ExeFile, 0, SEEK_END) == 0 ? _ftelli64(ExeFile) : -1;
        if(dwFileSize < 0)
        {
            SetError("Could not measure PE file.", false);
            goto cleanup;
        }
        if(dwFileSize < m_OptionalHeader.m_sizeof_image)
        {
            static const uint08 zbuf[4096] = { 0 };
            uint32 dwPad = m_OptionalHeader.m_sizeof_image - (uint32)dwFileSize;
            while(dwPad > 0)
            {
                uint32 chunk = dwPad > sizeof(zbuf) ? (uint32)sizeof(zbuf) : dwPad;
                if(fwrite(zbuf, 1, chunk, ExeFile) != chunk)
                {
                    SetError("Could not pad PE file.", false);
                    goto cleanup;
                }
                dwPad -= chunk;
            }
        }
    }

cleanup:

    if(GetError() != 0)
    {
        printf("FAILED!\n");
        printf("Exe::Export: ERROR -> %s\n", GetError());
    }

    else if(!output.Commit())
    {
        SetError("Could not finish saving the EXE.", false);
    }

    return;
}

// ******************************************************************
// * GetAddr
// ******************************************************************
uint08* Exe::GetAddr(uint32 x_dwVirtualAddress)
{
    for(uint32 v = 0; v < m_Header.m_sections; v++)
    {
        uint32 virt_addr = m_SectionHeader[v].m_virtual_addr;
        uint32 virt_size = m_SectionHeader[v].m_virtual_size;

        if((x_dwVirtualAddress >= virt_addr) && (x_dwVirtualAddress < (virt_addr + virt_size)))
            return &m_bzSection[v][x_dwVirtualAddress - virt_addr];
    }

    return 0;
}
