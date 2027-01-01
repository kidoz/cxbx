// SPDX-License-Identifier: MIT
//
// fileio_vfs - virtual file-system directory/metadata semantics on D:.
//
// Check metadata through the same guest drive mapping as file operations.

#include "xtrace.h"
#include <windows.h>
#include <xboxkrnl/xboxkrnl.h>
#include <string.h>

static void check_mount(void)
{
    OBJECT_STRING volume, link, root, target;
    RtlInitAnsiString(&volume, "\\??\\q:");
    RtlInitAnsiString(&link, "\\??\\r:");
    RtlInitAnsiString(&root, "\\Device\\Harddisk0\\partition1");
    RtlInitAnsiString(&target, "\\Device\\Harddisk0\\Partition1\\xtest_mount");
    xt_check_u32("mount.volume", 0, IoCreateSymbolicLink(&volume, &root));
    CreateDirectory("Q:\\xtest_mount", NULL);
    xt_check_u32("mount.directory", 0, IoCreateSymbolicLink(&link, &target));
    HANDLE file = CreateFile("R:\\xtest_mount.tmp", GENERIC_WRITE, 0, NULL,
                             CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    xt_check_bool("mount.create", 1, file != INVALID_HANDLE_VALUE);
    if(file != INVALID_HANDLE_VALUE)
    {
        CloseHandle(file);
    }
    xt_check_bool("mount.shared", 1, GetFileAttributes("Q:\\xtest_mount\\xtest_mount.tmp") != INVALID_FILE_ATTRIBUTES);
    RtlInitAnsiString(&link, "\\??\\R:");
    xt_check_u32("mount.delete", 0, IoDeleteSymbolicLink(&link));
    xt_check_bool("mount.detached", 1, GetFileAttributes("R:\\xtest_mount.tmp") == INVALID_FILE_ATTRIBUTES);
    DeleteFile("Q:\\xtest_mount\\xtest_mount.tmp");
    RemoveDirectory("Q:\\xtest_mount");
    xt_check_u32("mount.unmount", 0, IoDeleteSymbolicLink(&volume));
}

int main(void)
{
    xt_begin("v1", "fileio_vfs");
    xt_note("VFS file size, directory and file attributes, rename and cleanup");

    const char* msg = "vfs-content-0123";
    DWORD len = (DWORD)strlen(msg);
    HANDLE wh = CreateFile("D:\\xtest_vfs.tmp", GENERIC_WRITE, 0, NULL,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD got_size = (DWORD)-1;
    if(wh != INVALID_HANDLE_VALUE)
    {
        DWORD w = 0;
        WriteFile(wh, msg, len, &w, NULL);
        CloseHandle(wh);

        HANDLE rh = CreateFile("D:\\xtest_vfs.tmp", GENERIC_READ, FILE_SHARE_READ,
                               NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if(rh != INVALID_HANDLE_VALUE)
        {
            got_size = GetFileSize(rh, NULL);
            CloseHandle(rh);
        }
    }
    xt_ev("GetFileSize = %lu (wrote %lu)", (unsigned long)got_size, (unsigned long)len);
    xt_check_u32("vfs.getfilesize_ok", len, got_size);

    // Clean up any empty probe directory left by an interrupted run.
    RemoveDirectory("D:\\xtest_vfs_dir");
    BOOL mk = CreateDirectory("D:\\xtest_vfs_dir", NULL);
    DWORD mk_err = GetLastError();
    DWORD mk_attr = GetFileAttributes("D:\\xtest_vfs_dir");
    xt_ev("CreateDirectory rc=%d gle=%lu attr=0x%08lX",
          (int)mk, (unsigned long)mk_err, (unsigned long)mk_attr);
    xt_check_bool("vfs.mkdir", 1, mk != 0 && mk_attr != INVALID_FILE_ATTRIBUTES &&
                                     (mk_attr & FILE_ATTRIBUTE_DIRECTORY) != 0);
    RemoveDirectory("D:\\xtest_vfs_dir");
    xt_check_bool("vfs.rmdir", 1, GetFileAttributes("D:\\xtest_vfs_dir") == INVALID_FILE_ATTRIBUTES);

    DWORD attr = GetFileAttributes("D:\\xtest_vfs.tmp");
    xt_ev("GetFileAttributes(existing file) = 0x%08lX", (unsigned long)attr);
    xt_check_bool("vfs.file_attributes", 1, attr != INVALID_FILE_ATTRIBUTES &&
                                              (attr & FILE_ATTRIBUTE_DIRECTORY) == 0);

    // --- MoveFile: rename within the same guest drive -----------------------
    BOOL mv = MoveFile("D:\\xtest_vfs.tmp", "D:\\xtest_vfs.mv");
    xt_ev("MoveFile rc=%d", (int)mv);
    xt_check_bool("vfs.move", 1, mv);
    xt_check_bool("vfs.move_target_exists",
                  1, GetFileAttributes("D:\\xtest_vfs.mv") != INVALID_FILE_ATTRIBUTES);

    // --- Cleanup: delete the probe's scratch file so re-runs are stable -----
    DeleteFile("D:\\xtest_vfs.tmp");
    DeleteFile("D:\\xtest_vfs.mv");
    xt_check_bool("vfs.cleanup_absent",
                  1, GetFileAttributes("D:\\xtest_vfs.tmp") == INVALID_FILE_ATTRIBUTES);

    check_mount();
    return xt_end();
}
