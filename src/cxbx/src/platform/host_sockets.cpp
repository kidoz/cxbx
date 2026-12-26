// SPDX-License-Identifier: MIT
#include "core/host_sockets.h"

#include <cstddef>
#include <cstring>
#ifdef _WIN32
#include <winsock2.h>
#else
#include <cerrno>
#include <netinet/in.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace cxbx::net
{
int Startup(std::uint16_t requested, StartupData& data)
{
#ifdef _WIN32
    WSADATA host{};
    const int result = WSAStartup(MAKEWORD(2, 2), &host);
    if(result)
    {
        return result;
    }
    // Win64 places the vendor pointer before the text fields.
    data = {};
    data.highest = host.wHighVersion;
    data.maxSockets = host.iMaxSockets;
    data.maxDatagram = host.iMaxUdpDg;
    std::memcpy(data.description, host.szDescription, sizeof(data.description));
    std::memcpy(data.status, host.szSystemStatus, sizeof(data.status));
    if constexpr(sizeof(void*) == sizeof(data.vendor))
    {
        data.vendor = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(host.lpVendorInfo));
    }
#else
    data = {};
    data.highest = 0x0202;
#endif
    // Titles can request a version such as 0x0200. The Xbox reports it back
    // unchanged, independently of native version negotiation.
    data.version = requested;
    return 0;
}

void Cleanup()
{
#ifdef _WIN32
    WSACleanup();
#endif
}

Socket Open(int family, int type, int protocol)
{
#ifndef _WIN32
    // Map only the guest IPv4 stream and datagram socket types.
    if(family != 2 || (type != 1 && type != 2))
    {
        errno = EAFNOSUPPORT;
        return Invalid;
    }
    family = AF_INET;
    type = type == 1 ? SOCK_STREAM : SOCK_DGRAM;
#endif
    return static_cast<Socket>(::socket(family, type, protocol));
}

int Bind(Socket handle, const void* address, int size)
{
#ifdef _WIN32
    return ::bind(handle, static_cast<const sockaddr*>(address), size);
#else
    sockaddr_in native{};
    if(!address || size < static_cast<int>(sizeof(native)))
    {
        errno = EINVAL;
        return -1;
    }
    std::memcpy(&native, address, sizeof(native));
    if(native.sin_family != 2)
    {
        errno = EAFNOSUPPORT;
        return -1;
    }
    native.sin_family = AF_INET;
    return ::bind(static_cast<int>(handle), reinterpret_cast<const sockaddr*>(&native), sizeof(native));
#endif
}

int Listen(Socket handle, int backlog)
{
#ifdef _WIN32
    return ::listen(handle, backlog);
#else
    return ::listen(static_cast<int>(handle), backlog);
#endif
}

int Control(Socket handle, std::uint32_t command, IoValue* value)
{
#ifdef _WIN32
    return ioctlsocket(handle, static_cast<long>(command), value);
#else
    if(!value)
    {
        errno = EFAULT;
        return -1;
    }
    if(command != NonBlocking && command != Available)
    {
        errno = EINVAL;
        return -1;
    }
    int argument = command == NonBlocking && *value != 0;
    const int status = ioctl(static_cast<int>(handle), command == NonBlocking ? FIONBIO : FIONREAD, &argument);
    if(!status && command == Available)
    {
        *value = static_cast<std::uint32_t>(argument);
    }
    return status;
#endif
}

int Close(Socket handle)
{
#ifdef _WIN32
    return closesocket(handle);
#else
    return ::close(static_cast<int>(handle));
#endif
}
} // namespace cxbx::net
