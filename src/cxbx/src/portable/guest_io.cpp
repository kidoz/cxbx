// SPDX-License-Identifier: MIT
#include "guest_io.h"
#include "guest_files.h"
#include "guest_threads.h"

#include <algorithm>
#include <array>
#include <vector>

namespace cxbx::portable
{
std::string GuestIo::String(Word descriptor)
{
    if(!descriptor)
    {
        return {};
    }
    const auto name = Read<std::array<Word, 2>>(descriptor);
    const auto length = name[0] & 0xffff;
    if(!length || length > (name[0] >> 16) || length >= 1024)
    {
        return {};
    }
    std::string text(length, '\0');
    Check(uc_mem_read(cpu, name[1], text.data(), length));
    return text.find('\0') == std::string::npos ? text : std::string{};
}

std::string GuestIo::Name(Word address)
{
    const auto attributes = Read<std::array<Word, 3>>(address);
    if(attributes[0] && attributes[0] != 0xfffffffd)
    {
        return {};
    }
    return String(attributes[1]);
}

Word GuestIo::Open(const Word* args, bool create)
{
    const auto text = Name(args[2]);
    if(text.empty())
    {
        return InvalidParameter;
    }
    Word handle = 0;
    const auto result = files.Open(text.c_str(), args[1], create ? args[7] : 1, handle, args[create ? 8 : 5]);
    Write(args[3], result);
    if(!result.status)
    {
        Write(args[0], handle);
    }
    return result.status;
}

Word GuestIo::Transfer(const Word* args, bool write)
{
    if(args[1] || args[2] || args[3] || args[6] > 16 * 1024 * 1024)
    {
        return Unsupported;
    }
    std::optional<std::uint64_t> offset;
    if(args[7])
    {
        offset = Read<std::uint64_t>(args[7]);
        if(*offset == UINT64_MAX - 1) // FILE_USE_FILE_POINTER_POSITION
        {
            offset.reset();
        }
    }
    std::vector<char> bytes(args[6]);
    if(write && !bytes.empty())
    {
        Check(uc_mem_read(cpu, args[5], bytes.data(), bytes.size()));
    }
    const auto result = files.Transfer(args[0], bytes, write, offset);
    if(!write && result.information)
    {
        Check(uc_mem_write(cpu, args[5], bytes.data(), result.information));
    }
    Write(args[4], result);
    return result.status;
}

Word GuestIo::Call(Word ordinal, const Word* args)
{
    switch(ordinal)
    {
        case 187:
            if(threads.handles.ContainsId(args[0]))
            {
                return threads.handles.Remove(args[0]).resource ? 0 : InvalidHandle;
            }
            return files.Close(args[0]);
        case 67:
        {
            const auto target = String(args[1]);
            return files.Link(String(args[0]), &target);
        }
        case 69: return files.Link(String(args[0]), nullptr);
        case 201:
        case 203:
        {
            Word handle{};
            const auto status = files.OpenObject(Name(args[1]), ordinal == 201, handle);
            if(!status)
            {
                Write(args[0], handle);
            }
            return status;
        }
        case 207:
        {
            if(args[2] || args[3] || args[7] != 1)
            {
                return Unsupported;
            }
            std::array<char, 64 + 1024> row{};
            const auto buffer = std::span(row).first(std::min<std::size_t>(args[6], row.size()));
            const auto result = files.Directory(args[0], buffer, String(args[8]), (args[9] & 0xff) != 0);
            if(result.information)
            {
                Check(uc_mem_write(cpu, args[5], row.data(), result.information));
            }
            Write(args[4], result);
            if(args[1])
            {
                const Word signal[]{ args[1], 0 };
                if(const auto status = threads.Call(225, signal))
                {
                    return status;
                }
            }
            return result.status;
        }
        case 208:
        {
            char letter{};
            const auto index = (args[3] & 0xff) ? 0 : Read<Word>(args[4]);
            const auto status = files.NextLink(args[0], index, letter);
            if(status)
            {
                return status;
            }
            constexpr Word length = 15;
            if(args[5])
            {
                Write(args[5], length);
            }
            if(args[2] < length)
            {
                return 0xc0000023;
            }
            Write(args[1], std::array{ 0x30002u, args[1] + 12, 2u });
            Write(args[1] + 12, std::array{ letter, ':', '\0' });
            Write(args[4], index + 1);
            return 0;
        }
        case 190: return Open(args, true);
        case 197:
        {
            const bool close = (args[2] & 1) != 0;
            Word duplicate;
            if(args[0] == 0xfffffffe)
            {
                duplicate = threads.DuplicateCurrent();
            }
            else if(threads.handles.ContainsId(args[0]))
            {
                duplicate = threads.handles.Duplicate(args[0], close);
            }
            else
            {
                duplicate = files.Duplicate(args[0], close);
            }
            if(!duplicate)
            {
                return InvalidHandle;
            }
            Write(args[1], duplicate);
            return 0;
        }
        case 202: return Open(args, false);
        case 210:
        {
            std::array<char, 56> buffer{};
            const auto result = files.Attributes(Name(args[0]).c_str(), buffer);
            if(!result.status)
            {
                Write(args[1], buffer);
            }
            return result.status;
        }
        case 211:
        case 218:
        case 226:
        {
            std::array<char, 56> bytes{};
            auto buffer = std::span(bytes).first(std::min<std::size_t>(bytes.size(), args[3]));
            if(ordinal == 226 && !buffer.empty())
            {
                Check(uc_mem_read(cpu, args[2], bytes.data(), buffer.size()));
            }
            const auto result = files.Information(args[0], args[4], buffer, ordinal == 226, ordinal == 218);
            if(result.information)
            {
                Check(uc_mem_write(cpu, args[2], bytes.data(), result.information));
            }
            Write(args[1], result);
            return result.status;
        }
        case 219: return Transfer(args, false);
        case 236: return Transfer(args, true);
        default: throw std::runtime_error("Unexpected I/O export");
    }
}
} // namespace cxbx::portable
