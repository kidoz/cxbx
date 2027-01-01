// SPDX-License-Identifier: MIT
#include "core/host_sockets.h"

#include <array>
#ifdef _WIN32
#include <winsock2.h>
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <sys/select.h>
#endif

int main()
{
    using namespace cxbx::net;
    constexpr auto current = XNetVersion::Xdk5849;
    constexpr std::array<std::uint8_t, 11> legacy{ 11 };
    constexpr std::array<std::uint8_t, 12> options{ 12, 0, 0, 0, 0, 0, 2, 8, 24 };
    constexpr std::array<std::uint8_t, 12> badSize{ 13 };
    const auto config = DecodeXNetConfig(current, options);
    const auto defaults = DecodeXNetConfig(current, {});
    const auto old = DecodeXNetConfig(XNetVersion::Xdk3911, legacy);
    const auto march = DecodeXNetConfig(XNetVersion::Xdk4361, options);
    if(!config || !defaults || !old || !march || old->qosWords || march->qosWords != 128 ||
       defaults->qosWords != 64 || defaults->maxSockets != 64 || defaults->receiveKiB != 16 ||
       config->poolPages != 12 || config->maxSockets != 2 || config->receiveKiB != 8 || config->sendKiB != 24 ||
       DecodeXNetConfig(current, badSize) || DecodeXNetConfig(current, legacy) ||
       DecodeXNetConfig(XNetVersion::Xdk3911, options))
    {
        return 3;
    }
    constexpr std::array<std::uint8_t, 12> all{ 12, 1, 16, 5, 6, 9, 3, 10, 11, 12, 13, 14 };
    const auto custom = DecodeXNetConfig(current, all);
    if(!custom || custom->flags != 1 || custom->poolPages != 16 || custom->receiveQueue != 5 ||
       custom->fragmentCount != 6 || custom->fragmentSize256 != 9 || custom->maxSockets != 3 ||
       custom->receiveKiB != 10 || custom->sendKiB != 11 || custom->keyLimit != 12 ||
       custom->associationLimit != 13 || custom->qosWords != 14)
    {
        return 9;
    }
    Configure(*config);
    StartupData data{};
    if(Startup(0x0200, data))
    {
        return 1;
    }
    // IPv4 loopback, ephemeral port. No peer or external service is needed.
    constexpr std::array<unsigned char, 16> local{ 2, 0, 0, 0, 127, 0, 0, 1 };
    const Socket stream = Open(2, 1, 0);
    const Socket datagram = Open(2, 2, 0);
    IoValue enabled = 1;
    IoValue bytes = 0;
    const bool success = data.version == 0x0200 && data.highest >= 0x0202 &&
                         stream != Invalid && datagram != Invalid &&
                         Bind(stream, local.data(), local.size()) == 0 && Listen(stream, 1) == 0 &&
                         Bind(datagram, local.data(), local.size()) == 0 &&
                         Control(datagram, NonBlocking, &enabled) == 0 &&
                         Control(datagram, Available, &bytes) == 0 && bytes == 0;
    if(Open(2, 2, 0) != Invalid)
    {
        return 4;
    }
    int receive{}, send{};
#ifdef _WIN32
    const SOCKET native = stream;
    int length = sizeof(int);
    constexpr int multiplier = 1;
#else
    const int native = static_cast<int>(stream);
    socklen_t length = sizeof(int);
    // Linux accounts for the kernel's bookkeeping in the returned size.
#ifdef __linux__
    constexpr int multiplier = 2;
#else
    constexpr int multiplier = 1;
#endif
#endif
    if(getsockopt(native, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<char*>(&receive), &length) ||
       getsockopt(native, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<char*>(&send), &length) ||
       receive != multiplier * 8192 || send != multiplier * 24576)
    {
        return 5;
    }
    if(BufferSize(stream, true) != 8192 || BufferSize(stream, false) != 24576)
    {
        return 7;
    }
    const int closeStream = Close(stream);
    if(Close(stream) != -1 || BufferSize(stream, false) != -1)
    {
        return 8;
    }
    const Socket replacement = Open(2, 2, 0);
    if(replacement == Invalid || Bind(replacement, local.data(), local.size()) ||
       SetBufferSize(replacement, true, 8192) || BufferSize(replacement, true) != 8192 ||
       SetBufferSize(replacement, false, -1) != -1)
        return 10;

    // Two local players, bound to ephemeral loopback ports. Verify packet
    // boundaries and the guest's pending-byte count without a remote peer.
#ifdef _WIN32
    const SOCKET sender = replacement, receiver = datagram;
    int addressSize = sizeof(sockaddr_in);
#else
    const int sender = static_cast<int>(replacement), receiver = static_cast<int>(datagram);
    socklen_t addressSize = sizeof(sockaddr_in);
#endif
    sockaddr_in peer{};
    auto* address = reinterpret_cast<sockaddr*>(&peer);
    constexpr std::array<char, 4> packet{ 'p', 'a', 'd', 1 };
    if(getsockname(receiver, address, &addressSize) ||
       peer.sin_addr.s_addr != htonl(INADDR_LOOPBACK) ||
       SendTo(sender, packet.data(), packet.size(), 0, address, addressSize) != 4)
        return 11;
    fd_set ready;
    FD_ZERO(&ready);
    FD_SET(receiver, &ready);
    timeval timeout{ 1, 0 };
    std::array<char, 4> message{};
    if(select(static_cast<int>(receiver + 1), &ready, nullptr, nullptr, &timeout) != 1 ||
       Control(datagram, Available, &bytes) || bytes != packet.size() ||
       ReceiveFrom(receiver, message.data(), message.size(), 0, nullptr, nullptr) != 4 ||
       message != packet ||
       Control(datagram, Available, &bytes) || bytes != 0)
        return 12;
    if(Close(replacement) != 0 || SetBufferSize(replacement, false, 8192) != -1)
    {
        return 6;
    }
    const int closeDatagram = Close(datagram);
    Cleanup();
    return success && !closeStream && !closeDatagram ? 0 : 2;
}
