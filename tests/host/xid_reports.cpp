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
