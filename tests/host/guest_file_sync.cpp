// SPDX-License-Identifier: MIT
#include "guest_file_transfer.h"
#include "guest_sync.h"

using namespace cxbx::kernel;

namespace
{
struct Object
{
    SyncKind kind = SyncKind::Event;
};

bool TestNames()
{
    GuestObjectNames<Object> names;
    auto first = std::make_shared<Object>();
    auto alias = std::make_shared<Object>();
    auto other = std::make_shared<Object>(Object{ SyncKind::Semaphore });
    if(names.InsertOrOpen("Ready", 0, first) || names.Find("ready", 0) ||
       names.InsertOrOpen("ready", 0x40, alias) != ObjectNameCollision ||
       names.InsertOrOpen("Ready", 0x80, other) != WrongObjectType ||
       names.InsertOrOpen("ready", 0xc0, alias) != ObjectNameExists || first != alias)
    {
        return false;
    }
    first.reset();
    if(names.Find("Ready", 0) != alias)
    {
        return false;
    }
    alias.reset();
    return !names.Find("Ready", 0) && !names.InsertOrOpen("Ready", 0, other) &&
           names.Find("Ready", 0) == other && !names.InsertOrOpen("", 0, other) && !names.Find("", 0);
}
} // namespace

int main()
{
    static_assert(ValidSemaphore(0, 1) && ValidSemaphore(1, 1) && !ValidSemaphore(0, 0));
    static_assert(!ValidSemaphore(2, 1) && !ValidSemaphore(1, UINT32_MAX));
    static_assert(ValidWaitSet(64, 0) && ValidWaitSet(1, 1) && !ValidWaitSet(1, 2));
    static_assert(!ValidWaitSet(0, 1) && !ValidWaitSet(65, 0));
    static_assert(FileOptions(0x10, true) == 0x11 && FileOptions(0x40, true) == 0x40);
    static_assert(FileShareAccess(0x20000003u) == 3 && FileShareAccess(7) == 7 && FileShareAccess(0) == 0);
    static_assert(SynchronousFile(0x10) && SynchronousFile(0x20) && !SynchronousFile(1));
    static_assert(FileEvent(0x101) == 0x100 && FileEvent(1) == 0);
    static_assert(FileSegments{ 0, true }.Count() == 0 && FileSegments{ 0, false }.Count() == 0);
    constexpr FileSegments single{ 8193, false };
    static_assert(single.Count() == 1 && single[0].size == 8193);
    constexpr FileSegments pages{ 8193, true };
    static_assert(pages.Count() == 3 && pages[1].size == 4096 && pages[2].offset == 8192 && pages[2].size == 1);
    constexpr FileSegments large{ UINT32_MAX, true };
    static_assert(large.Count() == 1048576 && large[large.Count() - 1].size == 4095);
    return TestNames() ? 0 : 1;
}
