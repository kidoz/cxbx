// SPDX-License-Identifier: GPL-2.0-or-later
#define POINTER_64 __ptr64
#include "guest_rtl.h"
#include <windows.h>

extern "C" NTSTATUS NTAPI EmuRtlMultiByteToUnicodeN(USHORT* UnicodeString,
                                                    ULONG MaxBytesInUnicodeString,
                                                    PULONG BytesInUnicodeString,
                                                    const CHAR* MultiByteString,
                                                    ULONG BytesInMultiByteString)
{
    const auto bytes = cxbx::kernel::RtlBufferBytes(true, BytesInMultiByteString, MaxBytesInUnicodeString);
    if(BytesInUnicodeString)
    {
        *BytesInUnicodeString = bytes;
    }
    if(UnicodeString && MultiByteString)
    {
        cxbx::kernel::ConvertRtlUnits(UnicodeString, MultiByteString, bytes / sizeof(*UnicodeString));
    }
    return 0;
}

extern "C" NTSTATUS NTAPI EmuRtlMultiByteToUnicodeSize(PULONG BytesInUnicodeString,
                                                       const CHAR* MultiByteString,
                                                       ULONG BytesInMultiByteString)
{
    if(BytesInUnicodeString == NULL)
    {
        return static_cast<NTSTATUS>(0xc000000du);
    }

    *BytesInUnicodeString = cxbx::kernel::RtlRequiredBytes(true, BytesInMultiByteString);
    return 0;
}

extern "C" NTSTATUS NTAPI EmuRtlUnicodeToMultiByteN(CHAR* MultiByteString,
                                                    ULONG MaxBytesInMultiByteString,
                                                    PULONG BytesInMultiByteString,
                                                    const USHORT* UnicodeString,
                                                    ULONG BytesInUnicodeString)
{
    const auto bytes = cxbx::kernel::RtlBufferBytes(false, BytesInUnicodeString, MaxBytesInMultiByteString);
    if(BytesInMultiByteString)
    {
        *BytesInMultiByteString = bytes;
    }
    if(MultiByteString && UnicodeString)
    {
        cxbx::kernel::ConvertRtlUnits(MultiByteString, UnicodeString, bytes / sizeof(*MultiByteString));
    }
    return 0;
}

extern "C" NTSTATUS NTAPI EmuRtlUnicodeToMultiByteSize(PULONG BytesInMultiByteString,
                                                       const USHORT* UnicodeString,
                                                       ULONG BytesInUnicodeString)
{
    if(BytesInMultiByteString == NULL)
    {
        return static_cast<NTSTATUS>(0xc000000du);
    }

    *BytesInMultiByteString = cxbx::kernel::RtlRequiredBytes(false, BytesInUnicodeString);
    return 0;
}
