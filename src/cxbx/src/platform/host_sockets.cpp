// SPDX-License-Identifier: MIT
#include "core/host_sockets.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <mutex>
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
namespace
{
std::mutex socketMutex;
XNetConfig settings;
std::array<Socket, UINT8_MAX> sockets{};
std::size_t openCount = 0;
} // namespace

std::optional<XNetConfig> DecodeXNetConfig(XNetVersion version, std::span<const std::uint8_t> bytes)
{
    XNetConfig config;
    if(version == XNetVersion::Xdk3911)
    {
        config.qosWords = 0;
    }
    else if(version == XNetVersion::Xdk4361)
    {
        config.qosWords = 128;
    }
    if(bytes.empty())
    {
        return config;
    }
    if(bytes.size() != XNetParameterSize(version) || bytes.front() != bytes.size())
    {
        return std::nullopt;
    }
    // Zero selects the library default for an individual field. These
    // flags describe guest options and never change host network policy.
    std::uint8_t* fields[] = {
        &config.flags, &config.poolPages, &config.receiveQueue, &config.fragmentCount,
        &config.fragmentSize256, &config.maxSockets, &config.receiveKiB, &config.sendKiB,
        &config.keyLimit, &config.associationLimit, &config.qosWords
    };
    for(std::size_t i = 1; i < bytes.size(); ++i)
    {
        if(bytes[i])
        {
            *fields[i - 1] = bytes[i];
        }
    }
    return config;
}

void Configure(const XNetConfig& config)
{
    const std::lock_guard lock(socketMutex);
    settings = config;
}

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
    if(family != 2 || (type != 1 && type != 2) ||
       (protocol && protocol != (type == 1 ? IPPROTO_TCP : IPPROTO_UDP)))
    {
#ifdef _WIN32
        WSASetLastError(WSAEAFNOSUPPORT);
#else
        errno = EAFNOSUPPORT;
#endif
        return Invalid;
    }
#ifndef _WIN32
    family = AF_INET;
    type = type == 1 ? SOCK_STREAM : SOCK_DGRAM;
#endif
    const std::lock_guard lock(socketMutex);
    if(openCount >= settings.maxSockets)
    {
#ifdef _WIN32
        WSASetLastError(WSAEMFILE);
#else
        errno = EMFILE;
#endif
        return Invalid;
    }
    const auto handle = ::socket(family, type, protocol);
    if(static_cast<Socket>(handle) == Invalid)
    {
        return Invalid;
    }
    const int receive = settings.receiveKiB * 1024;
    const int send = settings.sendKiB * 1024;
    if(setsockopt(handle, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&receive), sizeof(receive)) ||
       setsockopt(handle, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&send), sizeof(send)))
    {
#ifdef _WIN32
        closesocket(handle);
#else
        ::close(handle);
#endif
        return Invalid;
    }
    sockets[openCount++] = static_cast<Socket>(handle);
    return static_cast<Socket>(handle);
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

int SendTo(Socket handle, const char* data, int length, int flags,
           const void* address, int addressSize)
{
#ifdef _WIN32
    return ::sendto(handle, data, length, flags,
                    static_cast<const sockaddr*>(address), addressSize);
#else
    sockaddr_in native{};
    if(!address || addressSize < static_cast<int>(sizeof(native)))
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
    return ::sendto(static_cast<int>(handle), data, length, flags,
                    reinterpret_cast<const sockaddr*>(&native), sizeof(native));
#endif
}

int ReceiveFrom(Socket handle, char* data, int length, int flags,
                void* address, int* addressSize)
{
#ifdef _WIN32
    return ::recvfrom(handle, data, length, flags,
                      static_cast<sockaddr*>(address), addressSize);
#else
    sockaddr_in native{};
    socklen_t nativeSize = sizeof(native);
    const int result = ::recvfrom(static_cast<int>(handle), data, length, flags,
                                  reinterpret_cast<sockaddr*>(&native), &nativeSize);
    if(result >= 0 && address && addressSize)
    {
        native.sin_family = 2;
        const auto bytes = std::min(static_cast<std::size_t>(*addressSize), sizeof(native));
        std::memcpy(address, &native, bytes);
        *addressSize = static_cast<int>(bytes);
    }
    return result;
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

int BufferSize(Socket handle, bool receive)
{
    const std::lock_guard lock(socketMutex);
    auto active = std::span(sockets).first(openCount);
    if(std::find(active.begin(), active.end(), handle) == active.end())
    {
        return -1;
    }
    int bytes = 0;
#ifdef _WIN32
    int length = sizeof(bytes);
    const SOCKET native = handle;
#else
    socklen_t length = sizeof(bytes);
    const int native = static_cast<int>(handle);
#endif
    if(getsockopt(native, SOL_SOCKET, receive ? SO_RCVBUF : SO_SNDBUF,
                  reinterpret_cast<char*>(&bytes), &length))
    {
        return -1;
    }
#ifdef __linux__
    bytes /= 2; // Linux includes kernel bookkeeping in this value.
#endif
    return bytes;
}

int SetBufferSize(Socket handle, bool receive, int bytes)
{
    const std::lock_guard lock(socketMutex);
    auto active = std::span(sockets).first(openCount);
    if(bytes < 0 || std::find(active.begin(), active.end(), handle) == active.end())
        return -1;
#ifdef _WIN32
    const SOCKET native = handle;
#else
    const int native = static_cast<int>(handle);
#endif
    return setsockopt(native, SOL_SOCKET, receive ? SO_RCVBUF : SO_SNDBUF,
                      reinterpret_cast<const char*>(&bytes), sizeof(bytes));
}

int Close(Socket handle)
{
    const std::lock_guard lock(socketMutex);
    auto active = std::span(sockets).first(openCount);
    const auto it = std::find(active.begin(), active.end(), handle);
    if(it == active.end())
    {
        return -1;
    }
#ifdef _WIN32
    const auto result = closesocket(handle);
#else
    const auto result = ::close(static_cast<int>(handle));
#endif
    if(!result)
    {
        *it = sockets[--openCount];
    }
    return result;
}
} // namespace cxbx::net
