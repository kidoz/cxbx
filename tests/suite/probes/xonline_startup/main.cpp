// XOnline 5849 startup regression probe (non-secure xonline.lib variant).

#include "xdk_xtrace.h"
#include <winsockx.h>

static void check_udp_loopback(SOCKET sender, SOCKET receiver)
{
    sockaddr_in address;
    ZeroMemory(&address, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons(45678);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    xt_chk("xonline.bind", 0, bind(receiver, (sockaddr*)&address, sizeof(address)));

    u_long nonblocking = 1;
    xt_chk("xonline.nonblocking", 0, ioctlsocket(receiver, FIONBIO, &nonblocking));
    static const char payload[] = "cxbx";
    xt_chk("xonline.sendto", 4, sendto(sender, payload, 4, 0, (sockaddr*)&address, sizeof(address)));

    char received[8] = {};
    int result = SOCKET_ERROR;
    for(int attempt = 0; attempt < 100 && result == SOCKET_ERROR; ++attempt)
    {
        result = recvfrom(receiver, received, sizeof(received), 0, NULL, NULL);
        if(result == SOCKET_ERROR)
        {
            Sleep(1);
        }
    }
    xt_chk("xonline.recvfrom", 4, result);
    xt_chk("xonline.datagram", 1, result == 4 && memcmp(received, payload, 4) == 0);
}

void __cdecl main()
{
    xt_begin("xonline_startup");

    const int xnet_patched = xt_is_hle_patched((const void*)XNetStartup);
    const int wsa_patched = xt_is_hle_patched((const void*)WSAStartup);
    xt_chk("xonline.xnet_startup_hle", 1, xnet_patched);
    xt_chk("xonline.wsa_startup_hle", 1, wsa_patched);
    if(!xnet_patched || !wsa_patched)
    {
        xt_emit("NOTE XONLINE 1.0.5849 startup entry points are not HLE-patched");
        xt_end_and_exit();
    }

    XNetStartupParams params;
    ZeroMemory(&params, sizeof(params));
    xt_chk("xonline.size_required", 1, XNetStartup(&params) != 0);
    params.cfgSizeOfStruct = sizeof(params) - 1;
    xt_chk("xonline.short_struct", 1, XNetStartup(&params) != 0);
    params.cfgSizeOfStruct = sizeof(params);
    params.cfgSockMaxSockets = 2;
    params.cfgSockDefaultRecvBufsizeInK = 8;
    params.cfgSockDefaultSendBufsizeInK = 12;
    xt_chk("xonline.custom_params", 0, XNetStartup(&params));

    WSADATA data;
    ZeroMemory(&data, sizeof(data));
    const INT wsa_result = WSAStartup(MAKEWORD(2, 2), &data);
    xt_chk_u32("xonline.wsa_startup_result", 0, (DWORD)wsa_result);
    xt_chk_u32("xonline.wsa_version", MAKEWORD(2, 2), data.wVersion);

    // These 5849 wrappers load the network instance before a tail jump.
    if(!xt_is_hle_patched((const BYTE*)socket + 6) ||
       !xt_is_hle_patched((const BYTE*)closesocket + 6) ||
       !xt_is_hle_patched((const BYTE*)getsockopt + 10))
    {
        xt_chk("xonline.socket_hooks", 1, 0);
        xt_end_and_exit();
    }
    SOCKET first = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    SOCKET second = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    xt_chk("xonline.socket_pair", 1, first != INVALID_SOCKET && second != INVALID_SOCKET);
    xt_chk("xonline.limit", 1, socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP) == INVALID_SOCKET);
    int size = 0;
    int length = sizeof(size);
    xt_chk("xonline.receive", 1, getsockopt(first, SOL_SOCKET, SO_RCVBUF, (char*)&size, &length) == 0 && size == 8192 && length == sizeof(size));
    xt_chk("xonline.send", 1, getsockopt(first, SOL_SOCKET, SO_SNDBUF, (char*)&size, &length) == 0 && size == 12288);
    if(!xt_is_hle_patched((const BYTE*)setsockopt + 10))
    {
        xt_chk("xonline.setsockopt_hook", 1, 0);
        xt_end_and_exit();
    }
    int requested = 4096;
    xt_chk("xonline.resize", 0, setsockopt(first, SOL_SOCKET, SO_RCVBUF, (const char*)&requested, sizeof(requested)));
    xt_chk("xonline.resized", 1, getsockopt(first, SOL_SOCKET, SO_RCVBUF, (char*)&size, &length) == 0 && size == requested);
    xt_chk("xonline.independent", 1, getsockopt(second, SOL_SOCKET, SO_RCVBUF, (char*)&size, &length) == 0 && size == 8192);
    check_udp_loopback(first, second);
    xt_chk("xonline.close", 0, closesocket(first));
    xt_chk("xonline.closed_option", 1, setsockopt(first, SOL_SOCKET, SO_RCVBUF, (const char*)&requested, sizeof(requested)) == SOCKET_ERROR);
    SOCKET third = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    xt_chk("xonline.reopen", 1, third != INVALID_SOCKET);
    closesocket(second);
    closesocket(third);
    xt_chk_u32("xonline.xnet_startup_result", 0, (DWORD)XNetStartup(NULL));
    SOCKET reset = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    xt_chk("xonline.default_send", 1, reset != INVALID_SOCKET && getsockopt(reset, SOL_SOCKET, SO_SNDBUF, (char*)&size, &length) == 0 && size == 16384);
    closesocket(reset);
    xt_end_and_exit();
}
