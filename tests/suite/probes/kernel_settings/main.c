// SPDX-License-Identifier: MIT
//
// kernel_settings - kernel HLE conformance for the console's non-volatile
// settings: ExQueryNonVolatileSetting and ExSaveNonVolatileSetting (kernel
// ordinals 24 and 29), as the retail kernel answers them.
//
// Expected values are what the retail kernel does, not what the emulator
// returns. Each one comes from one of:
//   K  the retail kernel's code and record tables (identical in 4627 and 5838)
//   E  the default console xemu generates
//   W  the public description of the EEPROM layout
//   C  chosen by the emulator where no observation exists; the check stays
//      inside what W documents
// No check was measured on hardware.

#include "xtrace.h"
#include <windows.h>
#include <xboxkrnl/xboxkrnl.h>
#include <string.h>

// The other statuses come from the kernel headers.
#ifndef STATUS_NAME_NOT_FOUND
#define STATUS_NAME_NOT_FOUND 0xC0000034u
#endif

// The kernel's section checksum: dwords added, each carry counted, the
// carries added back. A valid section sums to FFFFFFFFh.
static ULONG section_sum(const BYTE *section, ULONG size)
{
    ULONG sum = 0, carries = 0, at, dword;
    for(at = 0; at < size; at += 4)
    {
        memcpy(&dword, section + at, 4);
        if(sum + dword < sum)
        {
            carries++;
        }
        sum += dword;
    }
    return sum + carries;
}

// Reads four bytes. `type` and `length` may be NULL.
static ULONG query_dword(ULONG index, ULONG *type, ULONG *length)
{
    ULONG value = 0xDEADBEEFu;
    NTSTATUS status = ExQueryNonVolatileSetting(index, type, &value, 4, length);
    return NT_SUCCESS(status) ? value : 0xDEADBEEFu;
}

// Reads a whole section into `section`.
static NTSTATUS query_section(ULONG index, BYTE *section, ULONG size, ULONG *type, ULONG *length)
{
    return ExQueryNonVolatileSetting(index, type, section, size, length);
}

int main(void)
{
    BYTE user[0x60], factory[0x30], encrypted[0x30], bytes[8], wide[16];
    ULONG type, length, value, dword;
    NTSTATUS status;

    xt_begin("v1", "kernel_settings");
    xt_note("v1: non-volatile settings through ExQueryNonVolatileSetting and ExSaveNonVolatileSetting");

    // --- what the XAPI accessors read: type REG_DWORD, four bytes ----------
    // XGetGameRegion, XGetVideoStandard (bits 8-15), XGetLanguage,
    // XGetVideoFlags (bits 16-22), XGetAudioFlags.
    value = query_dword(XC_FACTORY_GAME_REGION, &type, &length);
    xt_check_u32("settings.region.na", 0x00000001u, value); // E
    xt_check_u32("settings.region.type", 4u, type);        // K
    xt_check_u32("settings.region.length", 4u, length);    // K

    xt_check_u32("settings.video_standard.ntsc_m", 0x00400100u, query_dword(XC_FACTORY_AV_REGION, &type, &length)); // E W
    xt_check_u32("settings.video_standard.type", 4u, type);        // K
    xt_check_u32("settings.video_standard.length", 4u, length);    // K

    xt_check_u32("settings.language.english", 0x00000001u, query_dword(XC_LANGUAGE, NULL, NULL)); // E
    xt_check_u32("settings.video_flags.default", 0x00000000u, query_dword(XC_VIDEO, NULL, NULL)); // E
    xt_check_u32("settings.audio_flags.default", 0x00000000u, query_dword(XC_AUDIO, NULL, NULL)); // E

    // XGetParentalControlSetting reads this one. A default console has no
    // restriction; the retail kernel answers the index instead of refusing it.
    value = 0xDEADBEEFu;
    type = 0xDEADBEEFu;
    status = ExQueryNonVolatileSetting(XC_P_CONTROL_GAMES, &type, &value, 4, NULL);
    xt_check_u32("settings.parental.answered", 0u, (ULONG)status); // K
    xt_check_u32("settings.parental.default", 0u, value);          // E
    xt_check_u32("settings.parental.type", 4u, type);              // K

    // --- every record of the user table answers -----------------------------
    // Time zone (00h-06h), language, video, audio, both parental controls,
    // the online address settings, XC_MISC and the DVD region: indexes 00h to
    // 12h, each four bytes. The time zone records 01h, 02h, 04h and 05h are
    // REG_BINARY; the rest REG_DWORD.
    {
        int all_answer = 1, types_right = 1, lengths_right = 1;
        ULONG index;
        for(index = XC_TIMEZONE_BIAS; index <= XC_DVD_REGION; index++)
        {
            ULONG one = 0xDEADBEEFu, one_type = 0xDEADBEEFu, one_length = 0xDEADBEEFu;
            NTSTATUS one_status = ExQueryNonVolatileSetting(index, &one_type, &one, 4, &one_length);
            const int binary = (index == XC_TZ_STD_NAME || index == XC_TZ_STD_DATE ||
                                index == XC_TZ_DLT_NAME || index == XC_TZ_DLT_DATE);
            if(!NT_SUCCESS(one_status))
            {
                all_answer = 0;
            }
            if(one_type != (binary ? 3u : 4u))
            {
                types_right = 0;
            }
            if(one_length != 4u)
            {
                lengths_right = 0;
            }
        }
        xt_check("settings.user_records.answered", all_answer, "index past %08X", (unsigned)index);
        xt_check("settings.user_records.types", types_right, "types checked");
        xt_check("settings.user_records.lengths", lengths_right, "lengths checked");
    }

    // --- every record of the factory table answers ---------------------------
    // The serial number is 12 bytes, the Ethernet address 6, the online key
    // 16, all REG_BINARY; the video standard is the REG_DWORD read above.
    bytes[0] = 0xEE;
    length = 0xDEADBEEFu;
    type = 0xDEADBEEFu;
    status = ExQueryNonVolatileSetting(XC_FACTORY_ETHERNET_ADDR, &type, bytes, 6, &length);
    xt_check_u32("settings.ethernet.answered", 0u, (ULONG)status); // K
    xt_check_u32("settings.ethernet.type", 3u, type);              // K
    xt_check_u32("settings.ethernet.length", 6u, length);          // K
    xt_check("settings.ethernet.vendor_prefix",
             bytes[0] == 0x00 && bytes[1] == 0x50 && bytes[2] == 0xF2,
             "address=%02X:%02X:%02X:...", bytes[0], bytes[1], bytes[2]); // W

    // The serial number needs its twelve bytes: eight are refused the way a
    // dword is, and the length is not reported on this path.
    type = 0xDEADBEEFu;
    length = 0xDEADBEEFu;
    status = ExQueryNonVolatileSetting(XC_FACTORY_SERIAL_NUMBER, &type, bytes, 8, &length);
    xt_check_u32("settings.serial.buffer_too_small", STATUS_BUFFER_TOO_SMALL, (ULONG)status); // K
    xt_check_u32("settings.serial.buffer_too_small_length", 0xDEADBEEFu, length);             // K

    length = 0xDEADBEEFu;
    type = 0xDEADBEEFu;
    status = ExQueryNonVolatileSetting(XC_FACTORY_SERIAL_NUMBER, &type, wide, 12, &length);
    xt_check_u32("settings.serial.answered", 0u, (ULONG)status); // K
    xt_check_u32("settings.serial.type", 3u, type);              // K
    xt_check_u32("settings.serial.length", 12u, length);         // K

    length = 0xDEADBEEFu;
    type = 0xDEADBEEFu;
    status = ExQueryNonVolatileSetting(XC_FACTORY_ONLINE_KEY, &type, wide, 16, &length);
    xt_check_u32("settings.online_key.answered", 0u, (ULONG)status); // K
    xt_check_u32("settings.online_key.type", 3u, type);              // K
    xt_check_u32("settings.online_key.length", 16u, length);         // K

    // --- a buffer below the record's size ------------------------------------
    // A record query measures the buffer first and writes nothing. The three
    // special indexes (104h, FFFEh, FFFFh) report the length first.
    type = 0xDEADBEEFu;
    length = 0xDEADBEEFu;
    bytes[0] = bytes[1] = 0xEE;
    status = ExQueryNonVolatileSetting(XC_LANGUAGE, &type, bytes, 2, &length);
    xt_check_u32("settings.buffer_too_small.status", STATUS_BUFFER_TOO_SMALL, (ULONG)status); // K
    xt_check_u32("settings.buffer_too_small.type_untouched", 0xDEADBEEFu, type);             // K
    xt_check_u32("settings.buffer_too_small.length_untouched", 0xDEADBEEFu, length);         // K
    xt_check("settings.buffer_too_small.value_untouched", bytes[0] == 0xEE && bytes[1] == 0xEE,
             "bytes=%02X %02X", bytes[0], bytes[1]);                                         // K

    length = 0xDEADBEEFu;
    type = 0xDEADBEEFu;
    status = ExQueryNonVolatileSetting(XC_FACTORY_GAME_REGION, &type, bytes, 2, &length);
    xt_check_u32("settings.buffer_too_small.special_status", STATUS_BUFFER_TOO_SMALL, (ULONG)status); // K
    xt_check_u32("settings.buffer_too_small.length_first", 4u, length);                              // K
    xt_check_u32("settings.buffer_too_small.special_type_untouched", 0xDEADBEEFu, type);             // K

    // --- an index outside the tables ----------------------------------------
    {
        static const ULONG unknown[] = { 0x13, 0xFE, 0x105, 0x1FE, 0x200, 0x10000 };
        int all_refused = 1;
        size_t i;
        for(i = 0; i < sizeof(unknown) / sizeof(unknown[0]); i++)
        {
            if((ULONG)ExQueryNonVolatileSetting(unknown[i], &type, bytes, 4, &length) != STATUS_NAME_NOT_FOUND)
            {
                all_refused = 0;
            }
        }
        xt_check("settings.unknown.refused", all_refused, "count=%u", (unsigned)i); // K
    }

    // --- a record fills the start of the buffer and zeroes the rest ---------
    memset(bytes, 0xFF, sizeof(bytes));
    status = ExQueryNonVolatileSetting(XC_LANGUAGE, &type, bytes, 8, &length);
    memcpy(&dword, bytes, 4);
    xt_check("settings.zero_fill",
             NT_SUCCESS(status) && dword == 1u && bytes[4] == 0 && bytes[5] == 0 &&
                 bytes[6] == 0 && bytes[7] == 0,
             "dword=%08X rest=%02X %02X %02X %02X", (unsigned)dword, bytes[4], bytes[5], bytes[6], bytes[7]); // K

    // --- the whole sections ---------------------------------------------------
    // The settings sections start with a checksum dword; each record is a
    // slice of its section.
    type = length = 0xDEADBEEFu;
    memset(user, 0xEE, sizeof(user));
    status = query_section(XC_MAX_OS, user, sizeof(user), &type, &length);
    xt_check_u32("settings.max_os.status", 0u, (ULONG)status); // K
    xt_check_u32("settings.max_os.type", 3u, type);            // K
    xt_check_u32("settings.max_os.length", 0x60u, length);     // K
    xt_check_u32("settings.max_os.checksum", 0xFFFFFFFFu, section_sum(user, sizeof(user))); // K
    memcpy(&dword, user + 0x30, 4);
    xt_check_u32("settings.max_os.language", 0x00000001u, dword); // K E

    type = length = 0xDEADBEEFu;
    memset(factory, 0xEE, sizeof(factory));
    status = query_section(XC_MAX_FACTORY, factory, sizeof(factory), &type, &length);
    xt_check_u32("settings.max_factory.status", 0u, (ULONG)status); // K
    xt_check_u32("settings.max_factory.type", 3u, type);            // K
    xt_check_u32("settings.max_factory.length", 0x30u, length);     // K
    xt_check_u32("settings.max_factory.checksum", 0xFFFFFFFFu, section_sum(factory, sizeof(factory))); // K
    memcpy(&dword, factory + 0x28, 4);
    xt_check_u32("settings.max_factory.video_standard", 0x00400100u, dword); // K E W

    type = length = 0xDEADBEEFu;
    memset(encrypted, 0xEE, sizeof(encrypted));
    status = query_section(XC_ENCRYPTED_SECTION, encrypted, sizeof(encrypted), &type, &length);
    xt_check_u32("settings.encrypted_section.status", 0u, (ULONG)status); // K
    xt_check_u32("settings.encrypted_section.type", 3u, type);            // K
    xt_check_u32("settings.encrypted_section.length", 0x30u, length);     // K
    memcpy(&dword, encrypted + 0x2C, 4);
    xt_check_u32("settings.encrypted_section.region", 0x00000001u, dword); // K

    // --- saves ---------------------------------------------------------------
    // A user setting can be saved and reads back; the section keeps its
    // checksum. The retail kernel keeps the value in the EEPROM; the emulator
    // keeps it for the running title.
    dword = 3;
    status = ExSaveNonVolatileSetting(XC_LANGUAGE, 4, &dword, 4);
    xt_check_u32("settings.save.user", 0u, (ULONG)status);                              // K
    xt_check_u32("settings.save.readback", 3u, query_dword(XC_LANGUAGE, NULL, NULL));  // K

    type = length = 0xDEADBEEFu;
    status = query_section(XC_MAX_OS, user, sizeof(user), &type, &length);
    xt_check_u32("settings.save.checksum", 0xFFFFFFFFu,
                 NT_SUCCESS(status) ? section_sum(user, sizeof(user)) : 0u);            // K

    dword = 0x11223344u;
    status = ExSaveNonVolatileSetting(XC_LANGUAGE, 4, &dword, 8);
    xt_check_u32("settings.save.too_long", STATUS_INVALID_PARAMETER, (ULONG)status);   // K
    xt_check_u32("settings.save.too_long_unchanged", 3u, query_dword(XC_LANGUAGE, NULL, NULL)); // K

    dword = 4;
    status = ExSaveNonVolatileSetting(XC_FACTORY_GAME_REGION, 4, &dword, 4);
    xt_check_u32("settings.save.factory_refused", STATUS_NAME_NOT_FOUND, (ULONG)status); // K

    dword = 1;
    status = ExSaveNonVolatileSetting(0x13, 4, &dword, 4);
    xt_check_u32("settings.save.unknown_refused", STATUS_NAME_NOT_FOUND, (ULONG)status); // K

    dword = 1;
    status = ExSaveNonVolatileSetting(XC_LANGUAGE, 4, &dword, 4);
    xt_check_u32("settings.save.restore", 0u, (ULONG)status);                          // K
    xt_check_u32("settings.save.restored", 1u, query_dword(XC_LANGUAGE, NULL, NULL));   // K

    return xt_end();
}
