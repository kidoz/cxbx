#pragma once

// Included after the Xbox kernel declarations.
#include <string>

bool EmuObjectStringToStdString(xboxkrnl::PSTRING name, std::string* value);
// Borrowed while the caller holds its guest thread reference.
HANDLE EmuReferencedThreadHandle(xboxkrnl::PKTHREAD thread);
extern "C" NTSTATUS NTAPI EmuObCreateObject(PVOID type, xboxkrnl::POBJECT_ATTRIBUTES attributes,
                                            ULONG size, PVOID* object);
extern "C" NTSTATUS NTAPI EmuObInsertObject(PVOID object, xboxkrnl::POBJECT_ATTRIBUTES attributes,
                                            ULONG bias, PHANDLE handle);
