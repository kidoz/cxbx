#pragma once

#include <windows.h>

bool EmuTryReadHost(ULONG Address, void* Dst, ULONG Size, bool RecordInput = true);

namespace cxbx::nv2a
{
// One submission can visit both the push ring and external command buffers.
// A fallback fetch must never expose an old window.
class PushReader
{
  public:
    void PrepareRing(ULONG get, ULONG put);

    bool Read(bool host, ULONG dmaBase, ULONG get, ULONG limit,
              ULONG address, ULONG& word, ULONG& remaining);

  private:
    bool Contains(ULONG address) const;
    ULONG base = 0;
    ULONG size = 0;
};
} // namespace cxbx::nv2a
