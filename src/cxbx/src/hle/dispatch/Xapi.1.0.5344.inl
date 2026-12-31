// Retail 5344 retains the 5233 input bodies and the later clock wrappers.
#ifdef _DEBUG_TRACE
#define XAPI_5344_TRACE_NAME(Name) , #Name
#else
#define XAPI_5344_TRACE_NAME(Name)
#endif

OOVPATable XAPI_1_0_5344[] =
{
    { (OOVPA*)&QueryPerformanceCounter_1_0_5849, XTL::EmuQueryPerformanceCounter XAPI_5344_TRACE_NAME(EmuQueryPerformanceCounter) },
    { (OOVPA*)&QueryPerformanceFrequency_1_0_5849, XTL::EmuQueryPerformanceFrequency XAPI_5344_TRACE_NAME(EmuQueryPerformanceFrequency) },
    { (OOVPA*)&XInputPoll_1_0_4134, XTL::EmuXInputPoll XAPI_5344_TRACE_NAME(EmuXInputPoll) },
    { (OOVPA*)&XGetDevices_1_0_5233, XTL::EmuXGetDevices XAPI_5344_TRACE_NAME(EmuXGetDevices) },
    { (OOVPA*)&XGetDeviceChanges_1_0_5233, XTL::EmuXGetDeviceChanges XAPI_5344_TRACE_NAME(EmuXGetDeviceChanges) },
    { (OOVPA*)&XInputOpen_1_0_5233, XTL::EmuXInputOpen XAPI_5344_TRACE_NAME(EmuXInputOpen) },
    { (OOVPA*)&XInputGetCapabilities_1_0_5233, XTL::EmuXInputGetCapabilities XAPI_5344_TRACE_NAME(EmuXInputGetCapabilities) },
    { (OOVPA*)&XInputGetState_1_0_5233, XTL::EmuXInputGetState XAPI_5344_TRACE_NAME(EmuXInputGetState) },
    { (OOVPA*)&XInputSetState_1_0_5233, XTL::EmuXInputSetState XAPI_5344_TRACE_NAME(EmuXInputSetState) },
    { (OOVPA*)&XInputCloseInternal_1_0_5233, 0 XAPI_5344_TRACE_NAME(XInputCloseInternal) },
    { (OOVPA*)&XInputClose_1_0_5233, XTL::EmuXInputClose XAPI_5344_TRACE_NAME(EmuXInputClose) }
};

#undef XAPI_5344_TRACE_NAME

uint32 XAPI_1_0_5344_SIZE = sizeof(XAPI_1_0_5344);
