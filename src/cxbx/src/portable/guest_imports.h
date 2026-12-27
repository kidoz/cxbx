// SPDX-License-Identifier: MIT
#ifndef CXBX_GUEST_IMPORTS_H
#define CXBX_GUEST_IMPORTS_H

#include "guest_cpu.h"

#include <array>
#include <stdexcept>
#include <string>

namespace cxbx::portable
{
enum class ImportKind
{
    Missing,
    Data,
    Stdcall,
    Fastcall,
    Cdecl
};

using KernelArguments = std::array<Word, 10>;

struct KernelImport
{
    ImportKind kind{};
    Word address{};
    Word stackBytes{};

    constexpr Word PopBytes() const
    {
        return kind == ImportKind::Cdecl ? 0 : stackBytes;
    }
};

// Fastcall handlers read ECX/EDX directly. Only stack arguments are copied.
// DbgPrint consumes the format pointer here and reads varargs in its handler.
inline constexpr auto KernelImports = []
{
    using enum ImportKind;
    std::array<KernelImport, 367> table{};
    const auto add = [&](Word ordinal, ImportKind kind, Word value)
    {
        if(ordinal >= table.size() || table[ordinal].kind != Missing)
        {
            throw std::logic_error("Duplicate or invalid kernel ordinal");
        }
        if(kind == Data)
        {
            table[ordinal] = { kind, value, 0 };
            return;
        }
        if(value % sizeof(Word) || value > KernelArguments{}.size() * sizeof(Word))
        {
            throw std::logic_error("Kernel stack arguments exceed gateway capacity or are misaligned");
        }
        table[ordinal] = { kind, Gateway + ordinal * 4, value };
    };

    add(1, Stdcall, 0);   // AvGetSavedDataAddress
    add(2, Stdcall, 16);  // AvSendTVEncoderOption
    add(3, Stdcall, 24);  // AvSetDisplayMode
    add(4, Stdcall, 4);   // AvSetSavedDataAddress
    add(5, Stdcall, 0);   // DbgBreakPoint
    add(7, Stdcall, 12);  // DbgLoadImageSymbols
    add(8, Cdecl, 4);     // DbgPrint
    add(9, Stdcall, 8);   // HalReadSMCTrayState
    add(11, Stdcall, 12); // DbgUnLoadImageSymbols
    add(15, Stdcall, 8);  // ExAllocatePoolWithTag
    add(16, Data, EventType);
    add(17, Stdcall, 4); // ExFreePool
    add(22, Data, MutantType);
    add(23, Stdcall, 4);  // ExQueryPoolBlockSize
    add(24, Stdcall, 20); // ExQueryNonVolatileSetting
    add(29, Stdcall, 16); // ExSaveNonVolatileSetting
    add(30, Data, SemaphoreType);
    add(31, Data, TimerType);
    add(40, Data, CachePartitions);
    add(44, Stdcall, 8);  // HalGetInterruptVector
    add(45, Stdcall, 16); // HalReadSMBusValue
    add(46, Stdcall, 24); // HalReadWritePCISpace
    add(47, Stdcall, 8);  // HalRegisterShutdownNotification
    add(49, Stdcall, 4);  // HalReturnToFirmware
    add(50, Stdcall, 16); // HalWriteSMBusValue
    add(51, Fastcall, 4); // InterlockedCompareExchange
    add(52, Fastcall, 0); // InterlockedDecrement
    add(53, Fastcall, 0); // InterlockedIncrement
    add(54, Fastcall, 0); // InterlockedExchange
    add(55, Fastcall, 0); // InterlockedExchangeAdd
    add(64, Data, CompletionType);
    add(67, Stdcall, 8);  // IoCreateSymbolicLink
    add(69, Stdcall, 4);  // IoDeleteSymbolicLink
    add(79, Stdcall, 20); // IoSetIoCompletion
    add(88, Data, KernelData + 0x690);
    add(95, Stdcall, 4);   // KeBugCheck
    add(97, Stdcall, 4);   // KeCancelTimer
    add(98, Stdcall, 4);   // KeConnectInterrupt
    add(99, Stdcall, 12);  // KeDelayExecutionThread
    add(100, Stdcall, 4);  // KeDisconnectInterrupt
    add(103, Stdcall, 0);  // KeGetCurrentIrql
    add(104, Stdcall, 0);  // KeGetCurrentThread
    add(107, Stdcall, 12); // KeInitializeDpc
    add(108, Stdcall, 12); // KeInitializeEvent
    add(109, Stdcall, 28); // KeInitializeInterrupt
    add(112, Stdcall, 12); // KeInitializeSemaphore
    add(113, Stdcall, 8);  // KeInitializeTimerEx
    add(119, Stdcall, 12); // KeInsertQueueDpc
    add(120, Data, InterruptTime);
    add(121, Stdcall, 0);  // KeIsExecutingDpc
    add(124, Stdcall, 4);  // KeQueryBasePriorityThread
    add(125, Stdcall, 0);  // KeQueryInterruptTime
    add(126, Stdcall, 0);  // KeQueryPerformanceCounter
    add(127, Stdcall, 0);  // KeQueryPerformanceFrequency
    add(128, Stdcall, 4);  // KeQuerySystemTime
    add(129, Stdcall, 0);  // KeRaiseIrqlToDpcLevel
    add(130, Stdcall, 0);  // KeRaiseIrqlToSynchLevel
    add(132, Stdcall, 16); // KeReleaseSemaphore
    add(137, Stdcall, 4);  // KeRemoveQueueDpc
    add(138, Stdcall, 4);  // KeResetEvent
    add(139, Stdcall, 4);  // KeRestoreFloatingPointState
    add(142, Stdcall, 4);  // KeSaveFloatingPointState
    add(143, Stdcall, 8);  // KeSetBasePriorityThread
    add(145, Stdcall, 12); // KeSetEvent
    add(149, Stdcall, 16); // KeSetTimer
    add(150, Stdcall, 20); // KeSetTimerEx
    add(151, Stdcall, 4);  // KeStallExecutionProcessor
    add(153, Stdcall, 12); // KeSynchronizeExecution
    add(154, Data, SystemTime);
    add(156, Data, TickCount);
    add(157, Data, TimeIncrement);
    add(158, Stdcall, 32); // KeWaitForMultipleObjects
    add(159, Stdcall, 20); // KeWaitForSingleObject
    add(160, Fastcall, 0); // KfRaiseIrql
    add(161, Fastcall, 0); // KfLowerIrql
    add(164, Data, LaunchDataPage);
    add(165, Stdcall, 4);  // MmAllocateContiguousMemory
    add(166, Stdcall, 20); // MmAllocateContiguousMemoryEx
    add(167, Stdcall, 8);  // MmAllocateSystemMemory
    add(168, Stdcall, 8);  // MmClaimGpuInstanceMemory
    add(169, Stdcall, 8);  // MmCreateKernelStack
    add(170, Stdcall, 8);  // MmDeleteKernelStack
    add(171, Stdcall, 4);  // MmFreeContiguousMemory
    add(172, Stdcall, 8);  // MmFreeSystemMemory
    add(173, Stdcall, 4);  // MmGetPhysicalAddress
    add(174, Stdcall, 4);  // MmIsAddressValid
    add(175, Stdcall, 12); // MmLockUnlockBufferPages
    add(176, Stdcall, 8);  // MmLockUnlockPhysicalPage
    add(178, Stdcall, 12); // MmPersistContiguousMemory
    add(179, Stdcall, 4);  // MmQueryAddressProtect
    add(180, Stdcall, 4);  // MmQueryAllocationSize
    add(181, Stdcall, 4);  // MmQueryStatistics
    add(182, Stdcall, 12); // MmSetAddressProtect
    add(184, Stdcall, 20); // NtAllocateVirtualMemory
    add(185, Stdcall, 8);  // NtCancelTimer
    add(186, Stdcall, 4);  // NtClearEvent
    add(187, Stdcall, 4);  // NtClose
    add(188, Stdcall, 8);  // NtCreateDirectoryObject
    add(189, Stdcall, 16); // NtCreateEvent
    add(190, Stdcall, 36); // NtCreateFile
    add(191, Stdcall, 12); // NtCreateIoCompletion
    add(192, Stdcall, 12); // NtCreateMutant
    add(193, Stdcall, 16); // NtCreateSemaphore
    add(194, Stdcall, 12); // NtCreateTimer
    add(195, Stdcall, 4);  // NtDeleteFile
    add(196, Stdcall, 40); // NtDeviceIoControlFile
    add(197, Stdcall, 12); // NtDuplicateObject
    add(198, Stdcall, 8);  // NtFlushBuffersFile
    add(199, Stdcall, 12); // NtFreeVirtualMemory
    add(200, Stdcall, 40); // NtFsControlFile
    add(201, Stdcall, 8);  // NtOpenDirectoryObject
    add(202, Stdcall, 24); // NtOpenFile
    add(203, Stdcall, 8);  // NtOpenSymbolicLinkObject
    add(204, Stdcall, 16); // NtProtectVirtualMemory
    add(205, Stdcall, 8);  // NtPulseEvent
    add(206, Stdcall, 20); // NtQueueApcThread
    add(207, Stdcall, 40); // NtQueryDirectoryFile
    add(208, Stdcall, 24); // NtQueryDirectoryObject
    add(210, Stdcall, 8);  // NtQueryFullAttributesFile
    add(211, Stdcall, 20); // NtQueryInformationFile
    add(212, Stdcall, 20); // NtQueryIoCompletion
    add(215, Stdcall, 12); // NtQuerySymbolicLinkObject
    add(216, Stdcall, 20); // NtQueryTimer
    add(217, Stdcall, 8);  // NtQueryVirtualMemory
    add(218, Stdcall, 20); // NtQueryVolumeInformationFile
    add(219, Stdcall, 32); // NtReadFile
    add(220, Stdcall, 32); // NtReadFileScatter
    add(221, Stdcall, 8);  // NtReleaseMutant
    add(222, Stdcall, 12); // NtReleaseSemaphore
    add(223, Stdcall, 20); // NtRemoveIoCompletion
    add(224, Stdcall, 8);  // NtResumeThread
    add(225, Stdcall, 8);  // NtSetEvent
    add(226, Stdcall, 20); // NtSetInformationFile
    add(227, Stdcall, 20); // NtSetIoCompletion
    add(229, Stdcall, 28); // NtSetTimerEx
    add(230, Stdcall, 20); // NtSignalAndWaitForSingleObjectEx
    add(231, Stdcall, 8);  // NtSuspendThread
    add(232, Stdcall, 12); // NtUserIoApcDispatcher
    add(233, Stdcall, 12); // NtWaitForSingleObject
    add(234, Stdcall, 16); // NtWaitForSingleObjectEx
    add(235, Stdcall, 24); // NtWaitForMultipleObjectsEx
    add(236, Stdcall, 32); // NtWriteFile
    add(237, Stdcall, 32); // NtWriteFileGather
    add(238, Stdcall, 0);  // NtYieldExecution
    add(240, Data, DirectoryType);
    add(244, Stdcall, 12); // ObOpenObjectByPointer
    add(246, Stdcall, 12); // ObReferenceObjectByHandle
    add(247, Stdcall, 20); // ObReferenceObjectByName
    add(250, Fastcall, 0); // ObfDereferenceObject
    add(251, Fastcall, 0); // ObfReferenceObject
    add(254, Stdcall, 20); // PsCreateSystemThread
    add(255, Stdcall, 40); // PsCreateSystemThreadEx
    add(256, Stdcall, 4);  // PsQueryStatistics
    add(258, Stdcall, 4);  // PsTerminateSystemThread
    add(259, Data, ThreadType);
    add(260, Stdcall, 12); // RtlAnsiStringToUnicodeString
    add(264, Stdcall, 16); // RtlAssert
    add(268, Stdcall, 12); // RtlCompareMemory
    add(269, Stdcall, 12); // RtlCompareMemoryUlong
    add(277, Stdcall, 4);  // RtlEnterCriticalSection
    add(279, Stdcall, 12); // RtlEqualString
    add(285, Stdcall, 12); // RtlFillMemoryUlong
    add(286, Stdcall, 4);  // RtlFreeAnsiString
    add(287, Stdcall, 4);  // RtlFreeUnicodeString
    add(289, Stdcall, 8);  // RtlInitAnsiString
    add(290, Stdcall, 8);  // RtlInitUnicodeString
    add(291, Stdcall, 4);  // RtlInitializeCriticalSection
    add(294, Stdcall, 4);  // RtlLeaveCriticalSection
    add(299, Stdcall, 20); // RtlMultiByteToUnicodeN
    add(300, Stdcall, 12); // RtlMultiByteToUnicodeSize
    add(301, Stdcall, 4);  // RtlNtStatusToDosError
    add(302, Stdcall, 4);  // RtlRaiseException
    add(304, Stdcall, 8);  // RtlTimeFieldsToTime
    add(305, Stdcall, 8);  // RtlTimeToTimeFields
    add(306, Stdcall, 4);  // RtlTryEnterCriticalSection
    add(308, Stdcall, 12); // RtlUnicodeStringToAnsiString
    add(310, Stdcall, 20); // RtlUnicodeToMultiByteN
    add(311, Stdcall, 12); // RtlUnicodeToMultiByteSize
    add(312, Stdcall, 16); // RtlUnwind
    add(319, Stdcall, 12); // RtlWalkFrameChain
    add(322, Data, Hardware);
    add(323, Data, HdKey);
    add(324, Data, Version);
    add(326, Data, ImageFileName);
    add(327, Stdcall, 4);  // XeLoadSection
    add(328, Stdcall, 4);  // XeUnloadSection
    add(335, Stdcall, 4);  // XcSHAInit
    add(336, Stdcall, 12); // XcSHAUpdate
    add(337, Stdcall, 8);  // XcSHAFinal
    add(340, Stdcall, 28); // XcHMAC
    add(352, Stdcall, 16); // RtlRip
    add(356, Data, VideoMode);
    add(357, Data, IdeChannel);
    add(358, Stdcall, 0); // HalIsResetOrShutdownPending
    add(360, Stdcall, 0); // HalInitiateShutdown
    add(365, Stdcall, 0); // HalEnableSecureTrayEject
    add(366, Stdcall, 4); // HalWriteSMCScratchRegister
    return table;
}();

static_assert(KernelImports[8].stackBytes == 4 && KernelImports[8].PopBytes() == 0);
static_assert(KernelImports[51].PopBytes() == 4 && KernelImports[52].PopBytes() == 0);
static_assert(KernelImports[156].address == TickCount);

inline const KernelImport& LookupImport(Word ordinal, bool callableOnly = false)
{
    if(ordinal >= KernelImports.size() || KernelImports[ordinal].kind == ImportKind::Missing ||
       (callableOnly && KernelImports[ordinal].kind == ImportKind::Data))
    {
        throw std::runtime_error("Unsupported Xbox kernel ordinal " + std::to_string(ordinal));
    }
    return KernelImports[ordinal];
}
} // namespace cxbx::portable

#endif // CXBX_GUEST_IMPORTS_H
