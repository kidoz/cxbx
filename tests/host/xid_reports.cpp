#include "core/xid_input_report.h"
#include <array>
#include <atomic>
#include <barrier>
#include <thread>

int main(int argc, char**)
{
    using Report = std::array<unsigned char, EmuXidInputReportSize>;
    const Report active{ 0, EmuXidInputReportSize, static_cast<unsigned char>(argc == 1 ? 0x12 : 0x34), 0, 42 };
    const Report neutral{ 0, EmuXidInputReportSize };
    unsigned char output[]{ 0, 6, 0x34, 0x12, 0xCD, 0xAB };
    unsigned short left{}, right{};
    if(EmuXidQueueOutput(4, output, 6) || EmuXidQueueOutput(1, output, 5) ||
       !EmuXidQueueOutput(1, output, 6) || EmuXidTakeOutput(0, &left, &right) ||
       !EmuXidTakeOutput(1, &left, &right) || left != 0x1234 || right != 0xABCD ||
       EmuXidTakeOutput(1, &left, &right))
    {
        return 2;
    }
    EmuXidQueueOutput(1, output, 6);
    EmuXidStopOutput(1);
    output[0] = 1;
    if(EmuXidQueueOutput(1, output, 6) || !EmuXidTakeOutput(1, &left, &right) || left || right)
    {
        return 3;
    }
    // Disconnect cancels an outstanding command on that port only. A
    // reconnect must start silent and accept new output independently.
    output[0] = 0;
    if(!EmuXidQueueOutput(0, output, 6) || !EmuXidQueueOutput(2, output, 6))
        return 4;
    EmuXidStopOutput(0);
    if(!EmuXidTakeOutput(0, &left, &right) || left || right || EmuXidTakeOutput(0, &left, &right) ||
       !EmuXidTakeOutput(2, &left, &right) || left != 0x1234 || right != 0xABCD)
        return 5;
    output[2] = 1;
    if(!EmuXidQueueOutput(0, output, 6) || !EmuXidTakeOutput(0, &left, &right) || left != 0x1201)
        return 6;
    std::barrier start(2);
    std::atomic<bool> failed = false;
    auto exercise = [&](auto refresh)
    {
        start.arrive_and_wait();
        for(int i = 0; i < 1000; ++i)
        {
            refresh(2);
            for(unsigned port = 0; port < 4; ++port)
            {
                Report actual{};
                EmuXidGetInputReport(port, actual.data());
                if(actual != (port < 2 ? active : neutral))
                {
                    failed = true;
                }
            }
        }
    };
    std::thread delivery(exercise, EmuXidRefreshInputReports);
    exercise(EmuXidRefreshInjectedReports);
    delivery.join();
    return failed ? 1 : 0;
}
