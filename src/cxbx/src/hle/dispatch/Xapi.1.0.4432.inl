// Retail titles sharing the same startup and controller layouts. Keep
// the 4039 open, state and close entries separate from the 4361 variants.
#ifdef _DEBUG_TRACE
#define XAPI_INPUT_TRACE(Name) , #Name
#else
#define XAPI_INPUT_TRACE(Name)
#endif

static OOVPATable XapiInput4039[] = {
    { (OOVPA*)&XapiInitProcess_1_0_3911, XTL::EmuXapiInitProcess XAPI_INPUT_TRACE(EmuXapiInitProcess) },
    { (OOVPA*)&XInitDevices_1_0_3911, XTL::EmuXInitDevices XAPI_INPUT_TRACE(EmuXInitDevices) },
    { (OOVPA*)&XGetDevices_1_0_4134, XTL::EmuXGetDevices XAPI_INPUT_TRACE(EmuXGetDevices) },
    { (OOVPA*)&XGetDeviceChanges_1_0_4361, XTL::EmuXGetDeviceChanges XAPI_INPUT_TRACE(EmuXGetDeviceChanges) },
    { (OOVPA*)&XInputOpen_1_0_4134, XTL::EmuXInputOpen XAPI_INPUT_TRACE(EmuXInputOpen) },
    { (OOVPA*)&XInputGetState_1_0_4134, XTL::EmuXInputGetState XAPI_INPUT_TRACE(EmuXInputGetState) },
    { (OOVPA*)&XID_fCloseDevice_1_0_4134, 0 XAPI_INPUT_TRACE(XID_fCloseDevice) },
    { (OOVPA*)&XInputClose_1_0_4361, XTL::EmuXInputClose XAPI_INPUT_TRACE(EmuXInputClose) },
};

static OOVPATable XapiInput4432[] = {
    { (OOVPA*)&XapiInitProcess_1_0_4361, XTL::EmuXapiInitProcess XAPI_INPUT_TRACE(EmuXapiInitProcess) },
    { (OOVPA*)&XInitDevices_1_0_3911, XTL::EmuXInitDevices XAPI_INPUT_TRACE(EmuXInitDevices) },
    { (OOVPA*)&XGetDevices_1_0_4134, XTL::EmuXGetDevices XAPI_INPUT_TRACE(EmuXGetDevices) },
    { (OOVPA*)&XGetDeviceChanges_1_0_4361, XTL::EmuXGetDeviceChanges XAPI_INPUT_TRACE(EmuXGetDeviceChanges) },
    { (OOVPA*)&XInputOpen_1_0_4361, XTL::EmuXInputOpen XAPI_INPUT_TRACE(EmuXInputOpen) },
    { (OOVPA*)&XInputGetState_1_0_4361, XTL::EmuXInputGetState XAPI_INPUT_TRACE(EmuXInputGetState) },
    { (OOVPA*)&XInputSetState_1_0_4361, XTL::EmuXInputSetState XAPI_INPUT_TRACE(EmuXInputSetState) },
    { (OOVPA*)&XInputGetCapabilities_1_0_4361, XTL::EmuXInputGetCapabilities XAPI_INPUT_TRACE(EmuXInputGetCapabilities) },
    { (OOVPA*)&XInputPoll_1_0_4134, XTL::EmuXInputPoll XAPI_INPUT_TRACE(EmuXInputPoll) },
    { (OOVPA*)&XID_fCloseDevice_1_0_4361, 0 XAPI_INPUT_TRACE(XID_fCloseDevice) },
    { (OOVPA*)&XInputClose_1_0_4361, XTL::EmuXInputClose XAPI_INPUT_TRACE(EmuXInputClose) },
};

#undef XAPI_INPUT_TRACE
