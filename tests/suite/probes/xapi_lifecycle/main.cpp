// Launch data, section lifetime, and extended physical allocation contracts.

#include "xdk_xtrace.h"

#pragma data_seg(".probe")
__declspec(allocate(".probe")) static volatile DWORD marker = 0x1234ABCD;
#pragma data_seg()

static void check_launch_data()
{
    LAUNCH_DATA data;
    DWORD type = 0x12345678;
    ZeroMemory(&data, sizeof(data));
    FillMemory(&data, sizeof(data), 0xA5);

    const DWORD result = XGetLaunchInfo(&type, &data);
    xt_chk("launch.no_data_status", ERROR_NOT_FOUND, result);
    xt_chk("launch.no_data_type_unchanged", 0x12345678, type);
    xt_chk("launch.no_data_first_unchanged", 0xA5, data.Data[0]);
    xt_chk("launch.no_data_last_unchanged", 0xA5, data.Data[MAX_LAUNCH_DATA_SIZE - 1]);
}

static void check_sections()
{
    HANDLE section = XGetSectionHandle(".probe");
    xt_chk("section.handle", 1, section != NULL);
    if(section == NULL)
    {
        return;
    }

    xt_chk("section.size", 1, XGetSectionSize(section) >= sizeof(marker));
    const DWORD initial_references = *reinterpret_cast<volatile DWORD*>(
        reinterpret_cast<BYTE*>(section) + 0x18);
    xt_chk("section.same_handle", 1, XGetSectionHandle(".probe") == section);
    const DWORD looked_up_references = *reinterpret_cast<volatile DWORD*>(
        reinterpret_cast<BYTE*>(section) + 0x18);
    xt_chk("section.lookup_does_not_load", initial_references, looked_up_references);

    void* first = XLoadSectionByHandle(section);
    void* second = XLoadSectionByHandle(section);
    xt_chk("section.load_first", 1, first != NULL);
    xt_chk("section.load_second_same", 1, second == first);
    xt_chk("section.original_marker", 0x1234ABCD, marker);
    marker = 0xFEDCBA98;
    xt_chk("section.loaded_marker", 0xFEDCBA98, marker);
    xt_chk("section.free_first", TRUE, XFreeSectionByHandle(section));
    xt_chk("section.free_second", TRUE, XFreeSectionByHandle(section));
    const DWORD restored_references = *reinterpret_cast<volatile DWORD*>(
        reinterpret_cast<BYTE*>(section) + 0x18);
    xt_chk("section.refcount_restored", initial_references, restored_references);
    xt_chk("section.free_preloaded", TRUE, XFreeSectionByHandle(section));
    xt_chk("section.free_unbalanced", FALSE, XFreeSectionByHandle(section));
}

static void check_physical_allocation()
{
    BYTE* allocation = static_cast<BYTE*>(
        XPhysicalAllocEx(1, 0, 0x03FFFFFF, 0x1000, PAGE_READWRITE));
    xt_chk("physical.ex_allocated", 1, allocation != NULL);
    if(allocation == NULL)
    {
        return;
    }

    xt_chk("physical.ex_page_aligned", 0, reinterpret_cast<DWORD>(allocation) & 0xFFF);
    xt_chk("physical.ex_rounded_size", 0x1000, XPhysicalSize(allocation));
    allocation[0] = 0x5A;
    xt_chk("physical.ex_writable", 0x5A, allocation[0]);
    XPhysicalFree(allocation);
}

void __cdecl main()
{
    xt_begin("xapi_lifecycle");
    check_launch_data();
    check_sections();
    check_physical_allocation();
    xt_end_and_exit();
}
