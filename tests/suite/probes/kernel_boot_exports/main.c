// SPDX-License-Identifier: MIT
// Verify boot-time kernel data exports and their guest-visible layouts.

#include "xtrace.h"
#include <windows.h>
#include <xboxkrnl/xboxkrnl.h>
#include <stdio.h>
#include <string.h>

static int valid_short_string(const STRING* value)
{
    return value->Length > 0 && value->Length < 32 &&
           value->MaximumLength == value->Length + 1 && value->Buffer != NULL;
}

static void check_short_string(const char* name, const STRING* value, const char* expected)
{
    char check_name[64];
    const int layout_ok = valid_short_string(value);

    snprintf(check_name, sizeof(check_name), "%s.layout", name);
    xt_check_bool(check_name, 1, layout_ok);
    snprintf(check_name, sizeof(check_name), "%s.contents", name);
    if(layout_ok)
    {
        xt_check_str(check_name, expected, value->Buffer);
    }
    else
    {
        xt_check_bool(check_name, 1, 0);
    }
}

int main(void)
{
    xt_begin("v1", "kernel_boot_exports");
    xt_note("v1: retail-compatible boot data exports and virtual console contents");

    xt_check_u32("disk.cache_partitions", 3, HalDiskCachePartitionCount);
    check_short_string("disk.model", &HalDiskModelNumber, "Cxbx Virtual Disk");
    check_short_string("disk.serial", &HalDiskSerialNumber, "CXBX000000000001");

    xt_check_bool("exports.public_key.rsa1", 1, memcmp(XePublicKeyData, "RSA1", 4) == 0);
    xt_check_bool("exports.image_name.layout", 1,
                  XeImageFileName->Length > 0 &&
                      XeImageFileName->MaximumLength == XeImageFileName->Length + 1 &&
                      XeImageFileName->Buffer != NULL &&
                      XeImageFileName->Length == strlen(XeImageFileName->Buffer));
    xt_check_str("exports.image_name.contents", "D:\\xboxkrnl.exe", XeImageFileName->Buffer);

    return xt_end();
}
