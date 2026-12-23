#include "image_alias.h"

#define POINTER_64 __ptr64
#include <windows.h>
#include <cstdio>

int main()
{
    using namespace cxbx::kernel;
    static_assert(!ValidImageRequest(0x10000, 0, 0x9053EE80));
    static_assert(!ValidImageRequest(0x10000, 0xFFFF, 0x2000));
    static_assert(!ValidImageRequest(0x10000, 0x20000, 0xFFFE0000));
    static_assert(!ValidImageRequest(0x10000, 0xFFFFE000, 0x1001));
    static_assert(ValidImageRequest(0x10000, 0xFFFFE000, 0x1000));
    static_assert(ValidImageRequest(0x10000, 0x10000, 0));
    const auto image = reinterpret_cast<ULONG>(GetModuleHandleW(nullptr));
    if(!IsImageAlias(image, image, 0) || !IsImageAlias(image, image + 0x100, 8) ||
       IsImageAlias(image, 0, 0x9053EE80) || IsImageAlias(image, reinterpret_cast<ULONG>(GetModuleHandleW(L"ntdll.dll")), 1))
        return 1;

    if(AliasImageAllocation(image - 4096, image, 4096, MEM_COMMIT, PAGE_READWRITE) >= 0)
        return 4;

    void* page = VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READONLY);
    if(!page)
        return 2;
    const auto address = reinterpret_cast<ULONG>(page);
    const auto result = AliasImageAllocation(image, address, 4096, MEM_COMMIT, PAGE_READWRITE);
    MEMORY_BASIC_INFORMATION info{};
    const bool unchanged = VirtualQuery(page, &info, sizeof(info)) && info.Protect == PAGE_READONLY;
    VirtualFree(page, 0, MEM_RELEASE);
    if(result >= 0 || !unchanged)
        return 3;
    std::puts("Image reload bounds, mapping identity and private memory protection passed");
}
