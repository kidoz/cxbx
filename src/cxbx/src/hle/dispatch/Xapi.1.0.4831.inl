// Retail 4831 input entries verified in Blinx. Match the close wrapper
// through its internal target to distinguish other one-argument calls.

#ifdef _DEBUG_TRACE
#define XAPI_4831_TRACE_NAME(Name) , #Name
#else
#define XAPI_4831_TRACE_NAME(Name)
#endif

OOVPATable XAPI_1_0_4831[] = {
    { (OOVPA*)&XInitDevices_1_0_3911, XTL::EmuXInitDevices XAPI_4831_TRACE_NAME(EmuXInitDevices) },
    { (OOVPA*)&XGetDevices_1_0_5233, XTL::EmuXGetDevices XAPI_4831_TRACE_NAME(EmuXGetDevices) },
    { (OOVPA*)&XGetDeviceChanges_1_0_5233, XTL::EmuXGetDeviceChanges XAPI_4831_TRACE_NAME(EmuXGetDeviceChanges) },
    { (OOVPA*)&XInputOpen_1_0_5233, XTL::EmuXInputOpen XAPI_4831_TRACE_NAME(EmuXInputOpen) },
    { (OOVPA*)&XInputGetCapabilities_1_0_5233, XTL::EmuXInputGetCapabilities XAPI_4831_TRACE_NAME(EmuXInputGetCapabilities) },
    { (OOVPA*)&XInputPoll_1_0_4134, XTL::EmuXInputPoll XAPI_4831_TRACE_NAME(EmuXInputPoll) },
    { (OOVPA*)&XInputGetState_1_0_5233, XTL::EmuXInputGetState XAPI_4831_TRACE_NAME(EmuXInputGetState) },
    { (OOVPA*)&XInputSetState_1_0_5233, XTL::EmuXInputSetState XAPI_4831_TRACE_NAME(EmuXInputSetState) },
    { (OOVPA*)&XInputCloseInternal_1_0_5233, 0 XAPI_4831_TRACE_NAME(XInputCloseInternal) },
    { (OOVPA*)&XInputClose_1_0_5233, XTL::EmuXInputClose XAPI_4831_TRACE_NAME(EmuXInputClose) },
};

#undef XAPI_4831_TRACE_NAME

uint32 XAPI_1_0_4831_SIZE = sizeof(XAPI_1_0_4831);
