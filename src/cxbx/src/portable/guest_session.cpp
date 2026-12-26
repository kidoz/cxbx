// SPDX-License-Identifier: MIT
#include "guest_session.h"
#include "guest_files.h"
#include "guest_image.h"
#include "guest_window.h"

#include <unicorn/unicorn.h>
#include <array>
#include <cstdio>
#include <exception>
#include <memory>
#include <stdexcept>
#include <string>

namespace cxbx::portable
{
namespace
{
using Word = std::uint32_t;
constexpr Word Gateway = 0x80010000;
constexpr Word StackBase = 0x70000000;
constexpr Word StackBytes = 1024 * 1024;
constexpr Word InvalidHandle = 0xc0000008;
constexpr Word Unsupported = 0xc00000bb;
constexpr Word InvalidParameter = 0xc000000d;

void Check(uc_err error)
{
    if(error != UC_ERR_OK)
    {
        throw std::runtime_error(uc_strerror(error));
    }
}

// Xbox stdcall pops the arguments on return. DbgPrint is cdecl.
unsigned ArgumentBytes(Word ordinal)
{
    switch(ordinal)
    {
        case 3: return 24;   // AvSetDisplayMode
        case 8: return 0;    // DbgPrint
        case 49: return 4;   // HalReturnToFirmware
        case 187: return 4;  // NtClose
        case 190: return 36; // NtCreateFile
        case 197: return 12; // NtDuplicateObject
        case 202: return 24; // NtOpenFile
        case 219:            // NtReadFile
        case 236: return 32; // NtWriteFile
        default: throw std::runtime_error("Unsupported Xbox kernel ordinal " + std::to_string(ordinal));
    }
}

struct Session
{
    uc_engine* cpu;
    GuestFiles& files;
    GuestWindow& window;
    const Launch& launch;
    bool exited = false;
    std::exception_ptr failure{};

    template <class T>
    T Read(Word address) const
    {
        T value{};
        Check(uc_mem_read(cpu, address, &value, sizeof(value)));
        return value;
    }

    template <class T>
    void Write(Word address, const T& value) const
    {
        Check(uc_mem_write(cpu, address, &value, sizeof(value)));
    }

    Word Open(const Word* args, bool create)
    {
        const auto attributes = Read<std::array<Word, 3>>(args[2]);
        if(attributes[0])
        {
            return Unsupported;
        }
        const auto name = Read<std::array<Word, 2>>(attributes[1]);
        const auto length = name[0] & 0xffff;
        if(!length || length > (name[0] >> 16) || length >= 1024)
        {
            return InvalidParameter;
        }
        std::string text(length, '\0');
        Check(uc_mem_read(cpu, name[1], text.data(), length));
        if(text.find('\0') != std::string::npos)
        {
            return InvalidParameter;
        }
        Word handle = 0;
        const auto result = files.Open(text.c_str(), args[1], create ? args[7] : 1, handle);
        Write(args[3], result);
        if(!result.status)
        {
            Write(args[0], handle);
        }
        return result.status;
    }

    Word Transfer(const Word* args, bool write)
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

    Word Dispatch(Word ordinal)
    {
        Word stack = 0;
        Check(uc_reg_read(cpu, UC_X86_REG_ESP, &stack));
        Word args[9]{};
        Check(uc_mem_read(cpu, std::uint64_t(stack) + 4, args, ordinal == 8 ? 4 : ArgumentBytes(ordinal)));
        switch(ordinal)
        {
            case 3:
            {
                if(args[3] != 0x12 || args[4] != GuestWindow::Width * 4)
                {
                    return Unsupported;
                }
                std::vector<unsigned char> pixels(args[4] * GuestWindow::Height);
                Check(uc_mem_read(cpu, args[5], pixels.data(), pixels.size()));
                window.Present(pixels, launch.capture);
                return 0;
            }
            case 8:
            {
                std::string message;
                for(unsigned i = 0; i < 4096; ++i)
                {
                    const auto ch = Read<char>(args[0] + i);
                    if(!ch)
                    {
                        std::fwrite(message.data(), 1, message.size(), stdout);
                        return 0;
                    }
                    message += ch;
                }
                return InvalidParameter;
            }
            case 49:
                if(args[0] != 2)
                {
                    throw std::runtime_error("Unsupported firmware action");
                }
                exited = true;
                Check(uc_emu_stop(cpu));
                return 0;
            case 187: return files.Close(args[0]);
            case 190: return Open(args, true);
            case 197:
            {
                const auto duplicate = files.Duplicate(args[0], (args[2] & 1) != 0);
                if(!duplicate)
                {
                    return InvalidHandle;
                }
                Write(args[1], duplicate);
                return 0;
            }
            case 202: return Open(args, false);
            case 219: return Transfer(args, false);
            case 236: return Transfer(args, true);
            default: throw std::runtime_error("Unexpected kernel call");
        }
    }

    static void Call(uc_engine* engine, std::uint64_t address, std::uint32_t, void* context) noexcept
    {
        auto& self = *static_cast<Session*>(context);
        try
        {
            if((address - Gateway) % 4)
            {
                throw std::runtime_error("Unaligned kernel call");
            }
            const auto result = self.Dispatch(static_cast<Word>((address - Gateway) / 4));
            Check(uc_reg_write(engine, UC_X86_REG_EAX, &result));
        }
        catch(...)
        {
            self.failure = std::current_exception();
            uc_emu_stop(engine);
        }
    }
};
} // namespace

void Run(const Launch& launch)
{
    const auto image = LoadImage(launch.xbe);
    uc_engine* engine = nullptr;
    Check(uc_open(UC_ARCH_X86, UC_MODE_32, &engine));
    const std::unique_ptr<uc_engine, decltype(&uc_close)> cpu(engine, uc_close);
    Check(uc_mem_map(engine, GuestImage::Base, (image.bytes.size() + 4095) & ~std::size_t(4095), UC_PROT_ALL));
    Check(uc_mem_write(engine, GuestImage::Base, image.bytes.data(), image.bytes.size()));
    Check(uc_mem_map(engine, StackBase, StackBytes, UC_PROT_READ | UC_PROT_WRITE));
    Check(uc_mem_map(engine, Gateway, 4096, UC_PROT_READ | UC_PROT_EXEC));
    const Word stack = StackBase + StackBytes - 16;
    Check(uc_reg_write(engine, UC_X86_REG_ESP, &stack));
    for(std::size_t i = 0; i < image.imports.size(); ++i)
    {
        const auto ordinal = image.imports[i];
        const auto pop = ArgumentBytes(ordinal);
        const Word address = Gateway + ordinal * 4;
        // A hook dispatches the export before the guest executes RET imm16.
        const std::array<unsigned char, 3> instruction{ 0xc2, static_cast<unsigned char>(pop), 0 };
        Check(uc_mem_write(engine, address, instruction.data(), instruction.size()));
        Check(uc_mem_write(engine, image.thunks + i * 4, &address, sizeof(address)));
    }
    GuestFiles files(std::filesystem::absolute(launch.xbe).parent_path(), launch.data, image.title, image.version);
    GuestWindow window(launch.window);
    Session session{ engine, files, window, launch };
    uc_hook hook{};
    Check(uc_hook_add(engine, &hook, UC_HOOK_CODE, reinterpret_cast<void*>(Session::Call), &session, Gateway, Gateway + 4095));
    // A guest may fail to request shutdown. Bound both elapsed work and
    // instruction count so the launcher always gets control back.
    const auto result = uc_emu_start(engine, image.entry, 0, 5'000'000, 10'000'000);
    if(session.failure)
    {
        std::rethrow_exception(session.failure);
    }
    Check(result);
    if(!session.exited)
    {
        throw std::runtime_error("Guest stopped without a firmware exit or reached the execution limit");
    }
}
} // namespace cxbx::portable
