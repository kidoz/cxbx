// SPDX-License-Identifier: MIT
#include "guest_io.h"
#include "guest_files.h"
#include "guest_threads.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <array>
#include <vector>

namespace cxbx::portable
{
Word GuestIo::DosError(Word status)
{
    switch(status)
    {
        case 0: return 0;
        case 0x102: return 1460;
        case 0x8000001a: return 18;
        case 0xc0000008: return 6;
        case 0xc000000d: return 87;
        case 0xc0000011: return 38;
        case 0xc0000017: return 8;
        case 0xc0000022: return 5;
        case 0xc0000023: return 122;
        case 0xc0000034: return 2;
        case 0xc0000035: return 183;
        case 0xc000003a: return 3;
        case 0xc0000043: return 32;
        case 0xc00000bb: return 50;
        case 0xc0000185: return 1117;
        default: return 317;
    }
}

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
    if(std::getenv("CXBX_PORTABLE_TRACE"))
    {
        std::fprintf(stderr, "open root=%x %s\n", Read<Word>(args[2]), text.c_str());
    }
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

Word GuestIo::Complete(const Word* args, Word status, Word count, std::size_t owner)
{
    Write(args[4], IoResult{ status, count });
    if(args[1])
    {
        const Word signal[]{ args[1], 0 };
        if(const auto error = threads.Call(225, signal))
        {
            return error;
        }
    }
    if(args[2])
    {
        threads.QueueIo(owner, args[2], args[3], args[4]);
    }
    return status;
}

Word GuestIo::Transfer(const Word* args, bool write, bool segmented)
{
    if(args[6] > 16 * 1024 * 1024)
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
    Request request;
    std::copy_n(args, request.args.size(), request.args.begin());
    request.bytes.resize(args[6]);
    request.owner = threads.ActiveIndex();
    request.write = write;
    request.stride = segmented ? 4096 : args[6];
    for(Word pos = 0; pos < args[6]; pos += request.stride)
    {
        request.addresses.push_back(segmented ? Read<Word>(args[5] + pos / 4096 * 4) : args[5]);
    }
    if(write)
    {
        Copy(request, args[6]);
    }
    // Only the scheduler accesses guest memory. A single host operation
    // may run between kernel calls while other guest threads make progress.
    if((args[1] || args[2]) && files.Asynchronous(args[0]))
    {
        if(args[1])
        {
            const Word event[]{ args[1] };
            if(const auto status = threads.Call(186, event))
            {
                return status;
            }
        }
        pending = std::move(request);
        Write(args[4], IoResult{ 0x103, 0 });
        transfer = std::async(std::launch::async, [this, offset]
                              { return files.Transfer(pending.args[0], pending.bytes, pending.write, offset); });
        return 0x103; // STATUS_PENDING
    }
    const auto result = files.Transfer(args[0], request.bytes, write, offset);
    if(!write)
    {
        Copy(request, result.information);
    }
    return Complete(args, result.status, result.information, request.owner);
}

void GuestIo::Copy(Request& request, Word length)
{
    for(Word pos = 0; pos < length; pos += request.stride)
    {
        const auto size = std::min(request.stride, length - pos);
        const auto address = request.addresses[pos / request.stride];
        auto* buffer = request.bytes.data() + pos;
        Check(request.write ? uc_mem_read(cpu, address, buffer, size) : uc_mem_write(cpu, address, buffer, size));
    }
}

bool GuestIo::Poll(bool wait)
{
    if(!transfer.valid())
    {
        return false;
    }
    if(!wait && transfer.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
    {
        return true;
    }
    const auto result = transfer.get();
    if(!pending.write)
    {
        Copy(pending, result.information);
    }
    Complete(pending.args.data(), result.status, result.information, pending.owner);
    pending = {};
    return false;
}

Word GuestIo::Call(Word ordinal, const Word* args)
{
    // Serialize the file table, including duplicate and close, with the
    // outstanding host stream operation. Event IDs remain valid until here.
    Poll(true);
    switch(ordinal)
    {
        case 188:
        case 189:
        case 191:
        case 192:
        case 193:
        case 194:
        {
            const bool named = args[1] && Read<Word>(args[1] + 4);
            return threads.CreateObject(ordinal, args, named ? Name(args[1]) : std::string{}, args[1] ? Read<Word>(args[1] + 8) : 0u);
        }
        case 247: return threads.ReferenceName(String(args[0]), args[4], args[2], args[1]);
        case 256:
            if(Read<Word>(args[0]) != 12)
            {
                return 0xc0000004;
            }
            Write(args[0], std::array{ 12u, threads.LiveCount(), threads.handles.PublishedCount() + files.Count() });
            return 0;
        case 195:
        {
            Word handle{};
            const auto open = files.Open(Name(args[0]).c_str(), 0x10000, 1, handle);
            if(open.status)
            {
                return open.status;
            }
            std::array<char, 1> remove{ 1 };
            const auto result = files.Information(handle, 13, remove, true, false);
            const auto close = files.Close(handle);
            return result.status ? result.status : close;
        }
        case 198:
        {
            const auto result = files.Flush(args[0]);
            Write(args[1], result);
            return result.status;
        }
        case 196:
        case 200:
        {
            std::array<char, 24> data{};
            const auto result = files.Control(args[0], args[5], std::span(data).first(std::min<std::size_t>(data.size(), args[9])));
            if(result.information)
            {
                Check(uc_mem_write(cpu, args[8], data.data(), result.information));
            }
            return Complete(args, result.status, result.information, threads.ActiveIndex());
        }
        case 215:
        {
            const auto target = files.LinkTarget(args[0]);
            if(!target)
            {
                return InvalidHandle;
            }
            const auto length = static_cast<Word>(target->size());
            const auto capacity = Read<std::uint16_t>(args[1] + 2);
            if(args[2])
            {
                Write(args[2], length);
            }
            if(length > capacity)
            {
                return 0xc0000023;
            }
            Check(uc_mem_write(cpu, Read<Word>(args[1] + 4), target->c_str(), length + (capacity > length)));
            Write(args[1], static_cast<std::uint16_t>(length));
            return 0;
        }
        case 220: return Transfer(args, false, true);
        case 237: return Transfer(args, true, true);
        case 232:
        {
            const auto result = Read<IoResult>(args[1]);
            const auto stack = Reg(UC_X86_REG_ESP) - 16;
            Write(stack, std::array{ Reg(UC_X86_REG_EIP), DosError(result.status), result.information, args[1] });
            Set(UC_X86_REG_ESP, stack);
            Set(UC_X86_REG_EIP, args[0]);
            return 0;
        }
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
            if(args[7] != 1)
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
            return Complete(args, result.status, result.information, threads.ActiveIndex());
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
