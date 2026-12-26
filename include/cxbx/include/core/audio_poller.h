// SPDX-License-Identifier: MIT
#ifndef CXBX_CORE_AUDIO_POLLER_H
#define CXBX_CORE_AUDIO_POLLER_H

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <new>
#include <optional>
#include <thread>
#include <vector>

namespace cxbx::audio
{
// One worker per polling interval. The list lock pins entries through a
// complete pass. Callbacks must not change membership or wait for a caller
// that holds an entry lock while changing membership. A callback returning
// false retires the entry until the next Add, e.g. when a stream drains.
template <class T>
class AudioPoller
{
  public:
    AudioPoller(std::chrono::milliseconds interval, bool (*poll)(T&)) noexcept
        : interval_(interval), poll_(poll)
    {
    }

    bool Add(T& entry) noexcept
    {
        const std::lock_guard lock(mutex_);
        if(std::find(entries_.begin(), entries_.end(), &entry) != entries_.end())
        {
            return true;
        }
        try
        {
            entries_.push_back(&entry);
        }
        catch(const std::bad_alloc&)
        {
            return false;
        }
        if(enabled_ && !Start())
        {
            entries_.pop_back();
            return false;
        }
        if(wake_)
        {
            wake_->notify_one();
        }
        return true;
    }

    void Remove(T& entry)
    {
        // Join only after releasing the list lock. The worker may be
        // reacquiring it after its timed wait.
        std::jthread retired;
        const std::lock_guard lock(mutex_);
        std::erase(entries_, &entry);
        if(entries_.empty())
        {
            worker_.request_stop();
            retired.swap(worker_);
        }
    }

    void SetEnabled(bool enabled)
    {
        std::jthread retired;
        const std::lock_guard lock(mutex_);
        enabled_ = enabled;
        if(!enabled)
        {
            worker_.request_stop();
            retired.swap(worker_);
        }
        else if(!entries_.empty())
        {
            (void)Start();
        }
    }

    void PollAll()
    {
        const std::lock_guard lock(mutex_);
        PollLocked();
    }

  private:
    void PollLocked()
    {
        std::erase_if(entries_, [this](T* entry)
                      { return !poll_(*entry); });
    }

    void Run(std::stop_token stop, std::condition_variable_any& wake)
    {
        std::unique_lock lock(mutex_);
        while(wake.wait(lock, stop, [this]
                        { return !entries_.empty(); }))
        {
            wake.wait_for(lock, stop, interval_, []
                          { return false; });
            if(stop.stop_requested())
            {
                return;
            }
            PollLocked();
        }
    }

    bool Start() noexcept
    {
        if(!worker_.joinable())
        {
            try
            {
                // condition_variable_any can allocate. Keep that failure
                // inside registration, away from process initialization.
                auto& wake = wake_ ? *wake_ : wake_.emplace();
                worker_ = std::jthread([this, &wake](std::stop_token stop)
                                       { Run(stop, wake); });
            }
            catch(const std::exception&)
            {
                return false;
            }
        }
        return true;
    }

    const std::chrono::milliseconds interval_;
    bool (*poll_)(T&);
    std::mutex mutex_;
    std::optional<std::condition_variable_any> wake_;
    std::vector<T*> entries_;
    bool enabled_ = true;
    std::jthread worker_;
};
} // namespace cxbx::audio

#endif // CXBX_CORE_AUDIO_POLLER_H
