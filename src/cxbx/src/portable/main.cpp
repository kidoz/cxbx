// SPDX-License-Identifier: MIT
#include "guest_session.h"

#include <cstdio>
#include <exception>
#include <string_view>

int main(int argc, char** argv)
{
    cxbx::portable::Launch launch;
    for(int i = 1; i < argc; ++i)
    {
        const std::string_view option(argv[i]);
        if(option == "--data" && i + 1 < argc)
        {
            launch.data = argv[++i];
        }
        else if(option == "--capture" && i + 1 < argc)
        {
            launch.capture = argv[++i];
        }
        else if(option == "--pcm" && i + 1 < argc)
        {
            launch.pcm = argv[++i];
        }
        else if(option == "--overlay")
        {
            launch.overlay = true;
        }
        else if(option == "--audio")
        {
            launch.audio = true;
        }
        else if(option == "--window")
        {
            launch.window = true;
        }
        else if(option == "--repeat")
        {
            launch.repeat = true;
        }
        else if(!option.starts_with('-') && launch.xbe.empty())
        {
            launch.xbe = argv[i];
        }
        else
        {
            std::fprintf(stderr, "Unexpected or incomplete argument %s\n", argv[i]);
            return 2;
        }
    }
    if(launch.data.empty() || launch.xbe.empty())
    {
        std::fputs("Usage: cxbx-portable FILE.xbe --data DIR [--overlay] [--window] [--audio] [--pcm FILE.raw] [--capture FILE.bmp] [--repeat]\n", stderr);
        return 2;
    }
    try
    {
        cxbx::portable::Run(launch);
        return 0;
    }
    catch(const std::exception& error)
    {
        std::fprintf(stderr, "Guest stopped: %s\n", error.what());
        return 1;
    }
}
