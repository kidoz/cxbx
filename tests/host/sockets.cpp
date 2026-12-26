// SPDX-License-Identifier: MIT
#include "core/host_sockets.h"

#include <array>

int main()
{
    using namespace cxbx::net;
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
    const int closeStream = Close(stream);
    const int closeDatagram = Close(datagram);
    Cleanup();
    return success && !closeStream && !closeDatagram ? 0 : 2;
}
