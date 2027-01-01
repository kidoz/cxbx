// ******************************************************************
// *
// *    .,-:::::    .,::      .::::::::.    .,::      .:
// *  ,;;;'````'    `;;;,  .,;;  ;;;'';;'   `;;;,  .,;;
// *  [[[             '[[,,[['   [[[__[[\.    '[[,,[['
// *  $$$              Y$$$P     $$""""Y$$     Y$$$P
// *  `88bo,__,o,    oP"``"Yo,  _88o,,od8P   oP"``"Yo,
// *    "YUMMMMMP",m"       "Mm,""YUMMMP" ,m"       "Mm,
// *
// *   Cxbx->Win32->cxbxkrnl->xonline_emulation.cpp
// *
// *  This file is part of the Cxbx project.
// *
// *  Cxbx and cxbe are free software; you can redistribute them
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
#define _XBOXKRNL_LOCAL_

#ifdef _DEBUG_TRACE
#include "core/trace.h"
#include <cstdio>
#endif
#include "fs_emulation.h"
#include "core/host_sockets.h"
#include "guest_memory_range.h"
#include "win32/native_call.h"
#include <array>
#include <cstring>

// ******************************************************************
// * prevent name collisions
// ******************************************************************
namespace XTL
{
#include "xonline_emulation.h"
};

// ******************************************************************
// * func: EmuWSAStartup
// ******************************************************************
int WINAPI XTL::EmuWSAStartup(
    WORD wVersionRequested,
    WSADATA* lpWSAData)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): EmuWSAStartup\n"
               "(\n"
               "   wVersionRequested   : 0x%.08X\n"
               "   lpWSAData           : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), wVersionRequested, lpWSAData);
    }
#endif

    cxbx::net::StartupData data{};
    const int ret = cxbx::net::Startup(wVersionRequested, data);
    if(ret == 0 && lpWSAData != nullptr)
    {
        static_assert(sizeof(data) == sizeof(*lpWSAData));
        std::memcpy(lpWSAData, &data, sizeof(data));
    }

    EmuSwapFS(); // XBox FS

    return ret;
}

// ******************************************************************
// * func: EmuXNetStartup
// ******************************************************************
static int StartNetwork(const void* parameters, cxbx::net::XNetVersion version)
{
    EmuSwapFS();
    constexpr int invalid = 10022; // WSAEINVAL
    constexpr int fault = 10014;   // WSAEFAULT
    const int result = cxbx::platform::NativeCallOr(fault, [&]
                                                    {
        std::array<std::uint8_t, cxbx::net::XNetParameterSize(cxbx::net::XNetVersion::Xdk5849)> bytes{};
        const auto size = parameters ? cxbx::net::XNetParameterSize(version) : 0;
        if(parameters)
        {
            if(*static_cast<const std::uint8_t*>(parameters) != size)
            {
                return invalid;
            }
            std::memcpy(bytes.data(), parameters, size);
        }
        const auto config = cxbx::net::DecodeXNetConfig(version, std::span(bytes).first(size));
        if(!config)
        {
            return invalid;
        }
        cxbx::net::Configure(*config);
        return 0; });
    EmuSwapFS();
    return result;
}

INT WINAPI XTL::EmuXNetStartup(const void* parameters)
{
    return StartNetwork(parameters, cxbx::net::XNetVersion::Xdk5849);
}

INT WINAPI XTL::EmuXNetStartup3911(const void* parameters)
{
    return StartNetwork(parameters, cxbx::net::XNetVersion::Xdk3911);
}

INT WINAPI XTL::EmuXNetStartup4361(const void* parameters)
{
    return StartNetwork(parameters, cxbx::net::XNetVersion::Xdk4361);
}

// ******************************************************************
// * func: EmuXNetGetEthernetLinkStatus
// ******************************************************************
DWORD WINAPI XTL::EmuXNetGetEthernetLinkStatus()
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): EmuXNetGetEthernetLinkStatus();\n", cxbx::trace::HostThreadId());
    }
#endif

    EmuSwapFS(); // XBox FS

    // for now, no ethernet connection is available
    return 0;
}

// ******************************************************************
// * func: EmuThis::Emusocket
// ******************************************************************
SOCKET XTL::EmuThis::Emusocket(
    int af,
    int type,
    int protocol)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): EmuThis::Emusocket\n"
               "(\n"
               "   this                : 0x%p\n"
               "   af                  : 0x%.08X\n"
               "   type                : 0x%.08X\n"
               "   protocol            : 0x%.08X\n"
               ");\n",
               cxbx::trace::HostThreadId(), this, af, type, protocol);
    }
#endif

    SOCKET ret = cxbx::net::Open(af, type, protocol);

    EmuSwapFS(); // XBox FS

    return ret;
}

int XTL::EmuThis::Emuclosesocket(SOCKET handle)
{
    EmuSwapFS();
    const int result = cxbx::net::Close(handle);
    EmuSwapFS();
    return result;
}

int XTL::EmuThis::Emusetsockopt(SOCKET handle, int level, int option, const char* value, int length)
{
    EmuSwapFS();
    int result = -1;
    if(level == 0xffff && (option == 0x1001 || option == 0x1002) &&
       length == sizeof(int) && EmuIsReadableMemoryRange(value, sizeof(int)))
    {
        int bytes;
        std::memcpy(&bytes, value, sizeof(bytes));
        result = cxbx::net::SetBufferSize(handle, option == 0x1002, bytes);
    }
    EmuSwapFS();
    return result;
}

int XTL::EmuThis::Emugetsockopt(SOCKET handle, int level, int option, char* value, int* length)
{
    EmuSwapFS();
    int result = -1;
    if(level == 0xffff && (option == 0x1001 || option == 0x1002) &&
       EmuIsWritableMemoryRange(length, sizeof(int)) && *length >= static_cast<int>(sizeof(int)) &&
       EmuIsWritableMemoryRange(value, sizeof(int)))
    {
        const int size = cxbx::net::BufferSize(handle, option == 0x1002);
        if(size >= 0)
        {
            std::memcpy(value, &size, sizeof(size));
            *length = sizeof(size);
            result = 0;
        }
    }
    EmuSwapFS();
    return result;
}

int XTL::EmuThis::Emusendto(SOCKET s, const char* data, int length, int flags,
                            const struct sockaddr FAR* address, int addressSize)
{
    EmuSwapFS();
    const int result = cxbx::net::SendTo(s, data, length, flags, address, addressSize);
    EmuSwapFS();
    return result;
}

int XTL::EmuThis::Emurecvfrom(SOCKET s, char* data, int length, int flags,
                              struct sockaddr FAR* address, int FAR* addressSize)
{
    EmuSwapFS();
    const int result = cxbx::net::ReceiveFrom(s, data, length, flags, address, addressSize);
    EmuSwapFS();
    return result;
}

// ******************************************************************
// * func: EmuThis::Emubind
// ******************************************************************
int XTL::EmuThis::Emubind(SOCKET s, const struct sockaddr FAR* name, int namelen)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): EmuThis::Emubind\n"
               "(\n"
               "   this                : 0x%p\n"
               "   s                   : 0x%.08X\n"
               "   name                : 0x%p\n"
               "   namelen             : 0x%.08X\n"
               ");\n",
               cxbx::trace::HostThreadId(), this, s, name, namelen);
    }
#endif

    int ret = cxbx::net::Bind(s, name, namelen);

    EmuSwapFS(); // XBox FS

    return ret;
}

// ******************************************************************
// * func: EmuThis::Emulisten
// ******************************************************************
int XTL::EmuThis::Emulisten(SOCKET s, int backlog)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): EmuThis::Emulisten\n"
               "(\n"
               "   this                : 0x%p\n"
               "   s                   : 0x%.08X\n"
               "   listen              : 0x%.08X\n"
               ");\n",
               cxbx::trace::HostThreadId(), this, s, backlog);
    }
#endif

    int ret = cxbx::net::Listen(s, backlog);

    EmuSwapFS(); // XBox FS

    return ret;
}

// ******************************************************************
// * func: EmuThis::Emuioctlsocket
// ******************************************************************
int XTL::EmuThis::Emuioctlsocket(SOCKET s, long cmd, u_long FAR* argp)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): EmuThis::Emuioctlsocket\n"
               "(\n"
               "   this                : 0x%p\n"
               "   s                   : 0x%.08X\n"
               "   cmd                 : 0x%.8lX\n"
               "   argp                : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), this, s, cmd, argp);
    }
#endif

    const int ret = cxbx::net::Control(s, static_cast<std::uint32_t>(cmd), argp);

    EmuSwapFS(); // XBox FS

    return ret;
}
