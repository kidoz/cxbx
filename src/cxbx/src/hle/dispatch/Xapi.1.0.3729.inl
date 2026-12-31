// _XapiInitProcess@0 (xapilib.lib, 245 bytes)
SOOVPA<8> XapiInitProcess_1_0_3729 =
{
    0, 8, -1, 0,
    {
        { 0x00, 0x55 },
        { 0x22, 0x50 },
        { 0x43, 0xA3 },
        { 0x68, 0x8B },
        { 0x8B, 0x00 },
        { 0xAE, 0x24 },
        { 0xD2, 0xFF },
        { 0xF4, 0xC3 }
    }
};

OOVPATable XAPI_1_0_3729[] =
{
    {
        (OOVPA*)&XapiInitProcess_1_0_3729,
        XTL::EmuXapiInitProcess,
        #ifdef _DEBUG_TRACE
        "EmuXapiInitProcess"
        #endif
    },
};

uint32 XAPI_1_0_3729_SIZE = sizeof(XAPI_1_0_3729);

OOVPATable XAPI_1_0_3823[] =
{
    {
        (OOVPA*)&XapiInitProcess_1_0_3911,
        XTL::EmuXapiInitProcess,
        #ifdef _DEBUG_TRACE
        "EmuXapiInitProcess"
        #endif
    },
};

uint32 XAPI_1_0_3823_SIZE = sizeof(XAPI_1_0_3823);
