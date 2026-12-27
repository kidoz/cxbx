// SPDX-License-Identifier: MIT
#include "core/environment.h"
#include "core/profile_clock.h"
#include "runtime_options.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#endif

namespace
{
bool SetOption(const char* name, const char* value)
{
#ifdef _WIN32
    // Exercise changes made after the CRT captured its environment.
    return SetEnvironmentVariableA(name, value) != 0;
#else
    return value ? setenv(name, value, 1) == 0 : unsetenv(name) == 0;
#endif
}

bool TestEnvironment()
{
    using namespace cxbx::platform;
    constexpr auto name = "CXBX_TEST_RUNTIME_OPTION";
    char exact[4]{};
    char shortBuffer[3]{ 'x' };
    if(!SetOption(name, "abc") || !HasEnvironment(name) ||
       ReadEnvironment(name, exact) != 3 || std::string_view(exact) != "abc" ||
       ReadEnvironment(name, shortBuffer) != 4 || shortBuffer[0] != 0 ||
       !ReadOption(name, exact) || ReadOption(name, shortBuffer) || ReadOption(nullptr, exact))
    {
        return false;
    }
    if(!SetOption(name, "") || !HasEnvironment(name) || ReadEnvironment(name, exact) || exact[0])
    {
        return false;
    }
    if(!SetOption(name, nullptr) || HasEnvironment(name) || ReadEnvironment(name, exact))
    {
        return false;
    }
    return SetOption("CXBX_SUSPEND_LOGICAL", "1") && SetOption("CXBX_NV2A_GPU", "1") &&
           cxbx::runtime::Configure(0).logicalSuspend && cxbx::runtime::Current().gpu;
}

bool TestClock()
{
    using namespace cxbx;
    static_assert(XapiCounter(0) == 0);
    static_assert(XapiCounter(500000000) == 366666666);
    static_assert(XapiCounter(1000000000) == XapiFrequency);
    static_assert(XapiCounter(86400000000000LL) == 86400 * XapiFrequency);
    std::atomic<ProfileTime> total{};
    {
        const ProfileScope disabled(false, total);
    }
    if(total.load() != 0)
    {
        return false;
    }
    const auto start = ProfileNow();
    const auto tick = Milliseconds64();
    const auto measure = [&]
    {
        const ProfileScope scope(true, total);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    };
    {
        std::jthread worker(measure);
        measure();
    }
    return total.exchange(0) >= 4000000 && ProfileNow() > start && Milliseconds64() >= tick;
}
} // namespace

int main()
{
    if(!TestEnvironment())
    {
        std::puts("Runtime environment or title override failed");
        return 1;
    }
    if(!TestClock())
    {
        std::puts("Runtime clock or profiling scope failed");
        return 1;
    }
    return 0;
}
