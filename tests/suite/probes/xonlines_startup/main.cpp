// XOnline 5849 startup regression probe (secure xonlines.lib variant).

#include "xdk_xtrace.h"
#include <winsockx.h>

void __cdecl main()
{
    xt_begin("xonlines_startup");

    const int xnet_patched = xt_is_hle_patched((const void*)XNetStartup);
    const int wsa_patched = xt_is_hle_patched((const void*)WSAStartup);
    xt_chk("xonlines.xnet_startup_hle", 1, xnet_patched);
    xt_chk("xonlines.wsa_startup_hle", 1, wsa_patched);
    if(!xnet_patched || !wsa_patched)
    {
        xt_emit("NOTE XONLINES 1.0.5849 startup entry points are not HLE-patched");
        xt_end_and_exit();
    }

    XNetStartupParams params;
    ZeroMemory(&params, sizeof(params));
    xt_chk("xonlines.size_required", 1, XNetStartup(&params) != 0);
    params.cfgSizeOfStruct = sizeof(params) - 1;
    xt_chk("xonlines.short_struct", 1, XNetStartup(&params) != 0);
    params.cfgSizeOfStruct = sizeof(params);
    params.cfgSockMaxSockets = 2;
    params.cfgSockDefaultRecvBufsizeInK = 8;
    params.cfgSockDefaultSendBufsizeInK = 12;
    xt_chk("xonlines.custom_params", 0, XNetStartup(&params));

    WSADATA data;
    ZeroMemory(&data, sizeof(data));
    const INT wsa_result = WSAStartup(MAKEWORD(2, 2), &data);
    xt_chk_u32("xonlines.wsa_startup_result", 0, (DWORD)wsa_result);
    xt_chk_u32("xonlines.wsa_version", MAKEWORD(2, 2), data.wVersion);

    // These 5849 wrappers load the network instance before a tail jump.
    if(!xt_is_hle_patched((const BYTE*)socket + 6) ||
       !xt_is_hle_patched((const BYTE*)closesocket + 6) ||
       !xt_is_hle_patched((const BYTE*)getsockopt + 10))
    {
        xt_chk("xonlines.socket_hooks", 1, 0);
        xt_end_and_exit();
    }
    SOCKET first = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    SOCKET second = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    xt_chk("xonlines.socket_pair", 1, first != INVALID_SOCKET && second != INVALID_SOCKET);
    xt_chk("xonlines.limit", 1, socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP) == INVALID_SOCKET);
    int size = 0;
    int length = sizeof(size);
    xt_chk("xonlines.receive", 1, getsockopt(first, SOL_SOCKET, SO_RCVBUF, (char*)&size, &length) == 0 &&
           size == 8192 && length == sizeof(size));
    xt_chk("xonlines.send", 1, getsockopt(first, SOL_SOCKET, SO_SNDBUF, (char*)&size, &length) == 0 &&
           size == 12288);
    if(!xt_is_hle_patched((const BYTE*)setsockopt + 10))
    {
        xt_chk("xonlines.setsockopt_hook", 1, 0);
        xt_end_and_exit();
    }
    int requested = 4096;
    xt_chk("xonlines.resize", 0, setsockopt(first, SOL_SOCKET, SO_RCVBUF, (const char*)&requested, sizeof(requested)));
    xt_chk("xonlines.resized", 1, getsockopt(first, SOL_SOCKET, SO_RCVBUF, (char*)&size, &length) == 0 &&
           size == requested);
    xt_chk("xonlines.independent", 1, getsockopt(second, SOL_SOCKET, SO_RCVBUF, (char*)&size, &length) == 0 &&
           size == 8192);
    xt_chk("xonlines.close", 0, closesocket(first));
    xt_chk("xonlines.closed_option", 1, setsockopt(first, SOL_SOCKET, SO_RCVBUF, (const char*)&requested,
           sizeof(requested)) == SOCKET_ERROR);
    SOCKET third = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    xt_chk("xonlines.reopen", 1, third != INVALID_SOCKET);
    closesocket(second);
    closesocket(third);
    xt_chk_u32("xonlines.xnet_startup_result", 0, (DWORD)XNetStartup(NULL));
    SOCKET reset = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    xt_chk("xonlines.default_send", 1, reset != INVALID_SOCKET &&
           getsockopt(reset, SOL_SOCKET, SO_SNDBUF, (char*)&size, &length) == 0 && size == 16384);
    closesocket(reset);
    xt_end_and_exit();
}
