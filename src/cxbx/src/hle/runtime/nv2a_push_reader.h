#pragma once

#include <windows.h>

bool EmuTryReadHost(ULONG Address, void* Dst, ULONG Size, bool RecordInput = true);

namespace cxbx::nv2a
{
// One reader per pusher run. CALL and JUMP can move the mapped window in
// either direction. A fallback fetch must never expose an old window.
class PushReader
{
  public:
    bool Read(bool host, ULONG dmaBase, ULONG get, ULONG limit,
              ULONG address, ULONG& word, ULONG& remaining);

  private:
    bool Contains(ULONG address) const;
    ULONG base = 0;
    ULONG size = 0;
};
} // namespace cxbx::nv2a
