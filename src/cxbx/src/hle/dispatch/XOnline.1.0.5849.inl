// Detection only. Native XOnlineStartup requires the native XNet and WSA objects.
// _XOnlineStartup@4 (xonlines.lib, 253 bytes)
SOOVPA<12> XOnlineStartup_1_0_5849 = {
    0, 12, -1, 0, { { 0x00, 0x55 }, { 0x16, 0x00 }, { 0x2D, 0xFF }, { 0x45, 0x85 }, { 0x5B, 0xFF }, { 0x72, 0x85 }, { 0x89, 0xA0 }, { 0xA0, 0x75 }, { 0xB7, 0xFF }, { 0xCD, 0x35 }, { 0xE5, 0x15 }, { 0xFC, 0x00 } }
};

// _XNetStartup@4 (xonlines.lib 5849, 23 bytes)
SOOVPA<13> XNetStartup_1_0_5849 = {
    0, 13, -1, 0, { { 0x00, 0x33 }, { 0x01, 0xC0 }, { 0x02, 0x50 }, { 0x03, 0x50 }, { 0x04, 0x50 }, { 0x05, 0xFF }, { 0x06, 0x74 }, { 0x07, 0x24 }, { 0x09, 0x50 }, { 0x0A, 0x68 }, { 0x0F, 0xE8 }, { 0x14, 0xC2 }, { 0x16, 0x00 } }
};

// _WSAStartup@8 (xonlines.lib 5849, 27 bytes)
SOOVPA<13> WSAStartup_1_0_5849 = {
    0, 13, -1, 0, { { 0x00, 0xFF }, { 0x01, 0x74 }, { 0x02, 0x24 }, { 0x03, 0x08 }, { 0x04, 0xFF }, { 0x06, 0x24 }, { 0x08, 0x6A }, { 0x0A, 0x6A }, { 0x0D, 0x00 }, { 0x0E, 0x68 }, { 0x13, 0xE8 }, { 0x18, 0xC2 }, { 0x1A, 0x00 } }
};

// ?socket@CXnSock@@QAEIHHH@Z (xonline.lib, 311 bytes)
SOOVPA<8> CXnSock_socket_1_0_5849 = {
    0, 8, -1, 0, { { 0x00, 0x51 }, { 0x24, 0x83 }, { 0x48, 0x01 }, { 0x6D, 0x3B }, { 0x91, 0x0B }, { 0xB8, 0x83 }, { 0xDA, 0x00 }, { 0xFF, 0x05 } }
};

// ?closesocket@CXnSock@@QAEHI@Z (xonline.lib, 145 bytes)
SOOVPA<8> CXnSock_closesocket_1_0_5849 = {
    0, 8, -1, 0, { { 0x00, 0x57 }, { 0x14, 0x00 }, { 0x2A, 0x8B }, { 0x3D, 0x46 }, { 0x52, 0x68 }, { 0x68, 0x8B }, { 0x79, 0x15 }, { 0x90, 0x00 } }
};

// ?getsockopt@CXnSock@@QAEHIHHPADPAH@Z (xonline.lib, 396 bytes)
SOOVPA<8> CXnSock_getsockopt_1_0_5849 = {
    0, 8, -1, 0, { { 0x00, 0x55 }, { 0x24, 0x59 }, { 0x48, 0x0C }, { 0x6D, 0xE9 }, { 0x91, 0xF8 }, { 0xB6, 0x42 }, { 0xDA, 0x42 }, { 0xFF, 0x06 } }
};

// ?setsockopt@CXnSock@@QAEHIHHPBDH@Z (xonline.lib, 571 bytes)
SOOVPA<8> CXnSock_setsockopt_1_0_5849 = {
    0, 8, -1, 0, { { 0x00, 0x55 }, { 0x24, 0xF8 }, { 0x48, 0x8B }, { 0x6D, 0x15 }, { 0x91, 0xFF }, { 0xB6, 0x0C }, { 0xDA, 0x95 }, { 0xFF, 0x04 } }
};

SOOVPA<8> bindInternal_1_0_5849 = {
    0, 8, XREF_XONLINE5849_BIND, 0, { { 0x00, 0x56 }, { 0x12, 0x68 }, { 0x25, 0xF6 }, { 0x38, 0x10 }, { 0x4A, 0x02 }, { 0x5D, 0xC0 }, { 0x70, 0x74 }, { 0x83, 0x00 } }
};

SOOVPA<8> ioctlsocketInternal_1_0_5849 = {
    0, 8, XREF_XONLINE5849_IOCTLSOCKET, 0, { { 0x00, 0x55 }, { 0x1D, 0x83 }, { 0x39, 0x00 }, { 0x55, 0x57 }, { 0x72, 0x85 }, { 0x8E, 0x10 }, { 0xAB, 0x85 }, { 0xC8, 0x00 } }
};

SOOVPA<4> bind_1_0_5849 = {
    0, 4, -1, 1, { { 0x07, XREF_XONLINE5849_BIND }, { 0x00, 0x8B }, { 0x01, 0x0D }, { 0x06, 0xE9 } }
};

SOOVPA<4> ioctlsocket_1_0_5849 = {
    0, 4, -1, 1, { { 0x07, XREF_XONLINE5849_IOCTLSOCKET }, { 0x00, 0x8B }, { 0x01, 0x0D }, { 0x06, 0xE9 } }
};

SOOVPA<8> sendtoInternal_1_0_5849 = {
    0, 8, XREF_XONLINE5849_SENDTO, 0, { { 0x00, 0x55 }, { 0x09, 0x00 }, { 0x12, 0xFF }, { 0x1B, 0x89 }, { 0x24, 0x8D }, { 0x2B, 0xE8 }, { 0x36, 0x10 }, { 0x3F, 0x00 } }
};

SOOVPA<8> recvfromInternal_1_0_5849 = {
    0, 8, XREF_XONLINE5849_RECVFROM, 0, { { 0x00, 0x55 }, { 0x09, 0x00 }, { 0x12, 0xFF }, { 0x1B, 0x8D }, { 0x24, 0x01 }, { 0x2C, 0xE8 }, { 0x36, 0x45 }, { 0x40, 0x00 } }
};

SOOVPA<7> sendto_1_0_5849 = {
    0, 7, -1, 1, { { 0x0B, XREF_XONLINE5849_SENDTO }, { 0x00, 0x55 }, { 0x01, 0x8B }, { 0x02, 0xEC }, { 0x03, 0x8B }, { 0x09, 0x5D }, { 0x0A, 0xE9 } }
};

SOOVPA<7> recvfrom_1_0_5849 = {
    0, 7, -1, 1, { { 0x0B, XREF_XONLINE5849_RECVFROM }, { 0x00, 0x55 }, { 0x01, 0x8B }, { 0x02, 0xEC }, { 0x03, 0x8B }, { 0x09, 0x5D }, { 0x0A, 0xE9 } }
};

OOVPATable XOnline_1_0_5849[] = {
    { (OOVPA*)&sendtoInternal_1_0_5849, 0,
#ifdef _DEBUG_TRACE
      "CXnSock::sendto (XREF)"
#endif
    },
    { (OOVPA*)&recvfromInternal_1_0_5849, 0,
#ifdef _DEBUG_TRACE
      "CXnSock::recvfrom (XREF)"
#endif
    },
    { (OOVPA*)&bindInternal_1_0_5849, 0,
#ifdef _DEBUG_TRACE
      "CXnSock::bind (XREF)"
#endif
    },
    { (OOVPA*)&ioctlsocketInternal_1_0_5849, 0,
#ifdef _DEBUG_TRACE
      "CXnSock::ioctlsocket (XREF)"
#endif
    },
    { (OOVPA*)&bind_1_0_5849,
      MFPtoFP<XTL::EmuThis>(&XTL::EmuThis::Emubind),
#ifdef _DEBUG_TRACE
      "Emubind"
#endif
    },
    { (OOVPA*)&ioctlsocket_1_0_5849,
      MFPtoFP<XTL::EmuThis>(&XTL::EmuThis::Emuioctlsocket),
#ifdef _DEBUG_TRACE
      "Emuioctlsocket"
#endif
    },
    { (OOVPA*)&sendto_1_0_5849,
      MFPtoFP<XTL::EmuThis>(&XTL::EmuThis::Emusendto),
#ifdef _DEBUG_TRACE
      "Emusendto"
#endif
    },
    { (OOVPA*)&recvfrom_1_0_5849,
      MFPtoFP<XTL::EmuThis>(&XTL::EmuThis::Emurecvfrom),
#ifdef _DEBUG_TRACE
      "Emurecvfrom"
#endif
    },
    { (OOVPA*)&CXnSock_socket_1_0_5849,
      MFPtoFP<XTL::EmuThis>(&XTL::EmuThis::Emusocket),
#ifdef _DEBUG_TRACE
      "Emusocket"
#endif
    },
    { (OOVPA*)&CXnSock_closesocket_1_0_5849,
      MFPtoFP<XTL::EmuThis>(&XTL::EmuThis::Emuclosesocket),
#ifdef _DEBUG_TRACE
      "Emuclosesocket"
#endif
    },
    { (OOVPA*)&CXnSock_setsockopt_1_0_5849,
      MFPtoFP<XTL::EmuThis>(&XTL::EmuThis::Emusetsockopt),
#ifdef _DEBUG_TRACE
      "Emusetsockopt"
#endif
    },
    { (OOVPA*)&CXnSock_getsockopt_1_0_5849,
      MFPtoFP<XTL::EmuThis>(&XTL::EmuThis::Emugetsockopt),
#ifdef _DEBUG_TRACE
      "Emugetsockopt"
#endif
    },
    { (OOVPA*)&XNetStartup_1_0_5849,
      XTL::EmuXNetStartup,
#ifdef _DEBUG_TRACE
      "EmuXNetStartup"
#endif
    },
    { (OOVPA*)&WSAStartup_1_0_5849,
      XTL::EmuWSAStartup,
#ifdef _DEBUG_TRACE
      "EmuWSAStartup"
#endif
    },
};

uint32 XOnline_1_0_5849_SIZE = sizeof(XOnline_1_0_5849);

OOVPATable XNetStartup4361_1_0_5849[] = {
    { (OOVPA*)&XNetStartup_1_0_5849,
      XTL::EmuXNetStartup4361,
#ifdef _DEBUG_TRACE
      "EmuXNetStartup"
#endif
    },
};

uint32 XNetStartup4361_1_0_5849_SIZE = sizeof(XNetStartup4361_1_0_5849);

OOVPATable XNetStartup5849_1_0_5849[] = {
    { (OOVPA*)&XNetStartup_1_0_5849,
      XTL::EmuXNetStartup,
#ifdef _DEBUG_TRACE
      "EmuXNetStartup"
#endif
    },
};

uint32 XNetStartup5849_1_0_5849_SIZE = sizeof(XNetStartup5849_1_0_5849);
