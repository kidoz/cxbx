// SPDX-License-Identifier: MIT
#include "launch_files.h"

#include <fstream>
#include <stdexcept>
#include <string>

namespace cxbx::frontend
{
namespace fs = std::filesystem;

fs::path CreateLaunchDirectory(const fs::path& root, unsigned long processId)
{
    for(unsigned attempt = 0; attempt < 64; ++attempt)
    {
        const auto candidate = root / ("cxbx-" + std::to_string(processId) + "-" + std::to_string(attempt));
        std::error_code error;
        if(fs::create_directory(candidate, error))
        {
            return candidate;
        }
        if(error && error != std::errc::file_exists)
        {
            break;
        }
    }
    throw std::runtime_error("Could not create private launch directory.");
}

void StageRuntime(const fs::path& module, const fs::path& target, unsigned long processId)
{
    std::error_code error;
    if(fs::is_directory(target, error))
    {
        throw std::runtime_error("Could not install the guest runtime.");
    }

    // Only replace the target once an exclusive sibling copy is complete.
    auto staging = target;
    staging += "." + std::to_string(processId) + ".tmp";
    if(!fs::copy_file(module, staging, fs::copy_options::none, error))
    {
        throw std::runtime_error("Could not copy the guest runtime.");
    }
    fs::rename(staging, target, error);
    if(error)
    {
        fs::remove(staging, error);
        throw std::runtime_error("Could not install the guest runtime.");
    }
}

void AppendLogLine(const fs::path& file, std::string_view line)
{
    std::ofstream output(file, std::ios::app | std::ios::binary);
    output << line << "\r\n";
}
} // namespace cxbx::frontend
