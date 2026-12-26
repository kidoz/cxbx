// SPDX-License-Identifier: MIT
#pragma once

#include <mutex>
#include <semaphore>

namespace cxbx::d3d8
{
// Each caller owns its request until the device thread finishes writing
// the result. Serialize callers so only the owner can consume completion.
template <class Request>
class DeviceRequestProxy
{
  public:
    void Submit(Request& request)
    {
        const std::lock_guard lock(m_submit);
        m_pending = &request;
        m_ready.release();
        m_done.acquire();
        m_pending = nullptr;
    }

    template <class Handler>
    void ProcessOne(Handler handler)
    {
        m_ready.acquire();
        handler(*m_pending);
        m_done.release();
    }

  private:
    std::mutex m_submit;
    std::binary_semaphore m_ready{ 0 };
    std::binary_semaphore m_done{ 0 };
    Request* m_pending = nullptr;
};
} // namespace cxbx::d3d8
