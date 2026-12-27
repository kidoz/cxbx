#pragma once

#include <windows.h>

typedef BOOLEAN(NTAPI* EmuInterruptServiceRoutine)(PVOID Interrupt, PVOID ServiceContext);

struct EmuKInterrupt
{
    EmuInterruptServiceRoutine ServiceRoutine;
    PVOID ServiceContext;
    ULONG BusInterruptLevel;
    ULONG Irql;
    BOOLEAN Connected;
    BOOLEAN ShareVector;
    UCHAR Mode;
    UCHAR Padding;
    ULONG ServiceCount;
    ULONG DispatchCode[22];
};

// Xbox KINTERRUPT is caller-owned. A wider Mode shifts the dispatch buffer
// and overwrites the next guest word when KeInitializeInterrupt clears it.
static_assert(offsetof(EmuKInterrupt, Mode) == 0x12);
static_assert(offsetof(EmuKInterrupt, ServiceCount) == 0x14);
static_assert(offsetof(EmuKInterrupt, DispatchCode) == 0x18);
static_assert(sizeof(EmuKInterrupt) == 0x70);

inline constexpr ULONG EmuDisplayInterruptLevel = 3;
bool EmuHasInterrupt(ULONG level);
bool EmuDeliverInterrupt(ULONG level, void (*signal)() = nullptr);
bool EmuNativeVblankEnabled();
extern "C" void EmuStartVblankThread();
extern "C" int EmuNv2aRenderStarted();
