// SPDX-License-Identifier: MIT
#include "device_request.h"

#include <array>
#include <atomic>
#include <barrier>
#include <thread>

int main()
{
    struct Request
    {
        int input;
        int* output;
        int status;
    };
    constexpr int callers = 4;
    constexpr int rounds = 256;
    cxbx::d3d8::DeviceRequestProxy<Request> proxy;
    std::thread worker([&]
                       {
        for(int i = 0; i < callers * rounds; ++i)
            proxy.ProcessOne([](Request& request) {
                *request.output = request.input;
                request.status = -request.input;
            }); });

    std::barrier start(callers);
    std::atomic<bool> valid{ true };
    std::array<std::thread, callers> guests;
    for(int id = 0; id < callers; ++id)
    {
        guests[id] = std::thread([&, id]
                                 {
            for(int i = 0; i < rounds; ++i)
            {
                const int input = 1 + id * rounds + i;
                int output = 0;
                Request request{input, &output, 0};
                start.arrive_and_wait();
                proxy.Submit(request);
                if(output != input || request.status != -input)
                    valid = false;
            } });
    }
    for(auto& guest : guests)
        guest.join();
    worker.join();
    return valid ? 0 : 1;
}
