// Publish a complete file only after every write and the final close succeed.
#pragma once

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>

namespace cxbx::core
{
class AtomicOutput final
{
  public:
    explicit AtomicOutput(const std::filesystem::path& destination) : destination_(destination)
    {
        const auto id = std::chrono::steady_clock::now().time_since_epoch().count();
        for(unsigned attempt = 0; attempt < 32; ++attempt)
        {
            temporary_ = destination.parent_path() /
                         ("cx" + std::to_string(id + attempt) + ".tmp");
            if(temporary_ == destination)
            {
                continue;
            }
#ifdef _WIN32
            const int error = _wfopen_s(&stream_, temporary_.c_str(), L"wbx");
#else
            stream_ = std::fopen(temporary_.c_str(), "wbx");
            const int error = stream_ ? 0 : errno;
#endif
            if(error != EEXIST)
            {
                break;
            }
        }
    }

    AtomicOutput(const AtomicOutput&) = delete;
    AtomicOutput& operator=(const AtomicOutput&) = delete;

    ~AtomicOutput()
    {
        if(stream_ != nullptr)
        {
            std::fclose(stream_);
            Discard();
        }
    }

    [[nodiscard]] FILE* Stream() const noexcept { return stream_; }

    [[nodiscard]] bool Commit()
    {
        if(stream_ == nullptr)
        {
            return false;
        }
        const bool flushed = std::fflush(stream_) == 0 && !std::ferror(stream_);
        const bool closed = std::fclose(stream_) == 0;
        stream_ = nullptr;
        if(flushed && closed)
        {
            std::error_code error;
            std::filesystem::rename(temporary_, destination_, error);
            if(!error)
            {
                return true;
            }
        }
        Discard();
        return false;
    }

  private:
    void Discard() noexcept
    {
        std::error_code error;
        std::filesystem::remove(temporary_, error);
    }

    std::filesystem::path destination_;
    std::filesystem::path temporary_;
    FILE* stream_ = nullptr;
};
} // namespace cxbx::core
