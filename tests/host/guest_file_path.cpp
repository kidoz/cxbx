#include "guest_file_path.h"
#include "guest_object_name.h"

#include <cstddef>
#include <cstring>
#include <string>

namespace
{
using namespace cxbx::kernel;
static_assert(IsValidObjectName("\\") && !IsValidObjectName("\\Device\\"));
static_assert(!IsValidObjectName("\\A\\\\B") && !IsValidObjectName("Device"));
static_assert(IsValidSymbolicLinkName("\\??\\D:") && !IsValidSymbolicLinkName("\\??\\1:"));
static_assert(IsKnownDirectoryObject(ObjectParentPath("\\Device\\CdRom0")));
static_assert(ObjectParentPath("\\Device") == "\\" && ObjectParentPath("name").empty());
static_assert(IsKnownDeviceObject("\\Device\\Harddisk0\\Partition7"));
static_assert(!ObjectNameIsBelowKnownDevice("\\Device\\Harddisk0\\Partition10\\file"));
static_assert(ObjectNameIsBelowKnownDevice("\\Device\\Harddisk0\\Partition1\\file"));

using cxbx::kernel::GuestFilePathCapacity;
using cxbx::kernel::GuestFileRoot;
using cxbx::kernel::GuestFilePathTranslation;
using cxbx::kernel::TranslateGuestFilePath;

bool Translate(const char* input, GuestFilePathTranslation& result, std::string& path,
               GuestFileRoot root, const char* expected, bool trailing = false,
               bool partitionRoot = false, bool wildcard = false)
{
    char output[GuestFilePathCapacity] = {};
    result = TranslateGuestFilePath(input, output, sizeof(output));
    path = output;
    return result.valid && result.root == root && path == expected &&
           result.trailing_separator == trailing &&
           result.is_partition_root == partitionRoot &&
           result.wildcard_truncated == wildcard;
}
} // namespace

int main()
{
    char copied[5]{};
    const char counted[]{ 'n', 'a', 'm', 'e', 'X' };
    if(!cxbx::kernel::CopyFileName(counted, 4, 5, copied, sizeof(copied)) ||
       std::strcmp(copied, "name") != 0 ||
       cxbx::kernel::CopyFileName(counted, 4, 3, copied, sizeof(copied)) ||
       cxbx::kernel::CopyFileName(counted, 5, 5, copied, sizeof(copied)) ||
       cxbx::kernel::CopyFileName("a\0b", 3, 3, copied, sizeof(copied)))
    {
        return 20;
    }

    GuestFilePathTranslation result;
    std::string path;

    // Drive letters map to the emulator's already-created title directories.
    if(!Translate("D:\\foo\\bar.bin", result, path, GuestFileRoot::XbeDirectory, "foo\\bar.bin") ||
       !Translate("d:/FOO/bar", result, path, GuestFileRoot::XbeDirectory, "FOO\\bar") ||
       !Translate("E:\\a", result, path, GuestFileRoot::XbeDirectory, "a") ||
       !Translate("C:\\a", result, path, GuestFileRoot::XbeDirectory, "a") ||
       !Translate("T:\\save.dat", result, path, GuestFileRoot::TData, "save.dat") ||
       !Translate("U:\\save.dat", result, path, GuestFileRoot::UData, "save.dat") ||
       !Translate("Z:\\CACHE\\data", result, path, GuestFileRoot::ZCache, "CACHE\\data") ||
       !Translate("X:\\x", result, path, GuestFileRoot::XCache, "x") ||
       !Translate("y:\\y", result, path, GuestFileRoot::YCache, "y") ||
       !Translate("\\??\\D:\\x", result, path, GuestFileRoot::XbeDirectory, "x"))
    {
        return 1;
    }

    // A drive root is a valid empty relative path for its root handle.
    if(!Translate("D:\\", result, path, GuestFileRoot::XbeDirectory, "") ||
       !Translate("", result, path, GuestFileRoot::None, ""))
    {
        return 2;
    }

    // User data, system files and cache volumes have independent roots.
    if(!Translate("\\Device\\Harddisk0\\Partition1", result, path, GuestFileRoot::UserPartition,
                  "", false, true) ||
       !Translate("\\Device\\Harddisk0\\Partition2\\data\\x", result, path,
                  GuestFileRoot::SystemPartition, "data\\x") ||
       !Translate("\\Device\\Harddisk0\\Partition3\\data", result, path, GuestFileRoot::XCache, "data") ||
       !Translate("\\Device\\Harddisk0\\Partition4\\data", result, path, GuestFileRoot::YCache, "data") ||
       !Translate("\\Device\\Harddisk0\\Partition5\\data", result, path, GuestFileRoot::Partition5, "data") ||
       !Translate("\\device\\harddisk0\\partition1\\CACHE\\save", result, path,
                  GuestFileRoot::Partition5, "CACHE\\save") ||
       !Translate("\\Device\\Harddisk0\\Partition9\\a", result, path,
                  GuestFileRoot::XbeDirectory, "a"))
    {
        return 3;
    }

    using cxbx::kernel::ApplyDriveTarget;
    using cxbx::kernel::GuestDriveLetter;
    char mounted[GuestFilePathCapacity]{};
    result = TranslateGuestFilePath("\\??\\x:\\a\\..\\menu.xip", mounted, sizeof(mounted));
    if(!result.valid || GuestDriveLetter("\\??\\x:") != 'X' || GuestDriveLetter("x:\\menu.xip") != 'X' ||
       GuestDriveLetter("T:file") || !ApplyDriveTarget("\\Device\\harddisk0\\partition2\\data", result,
                                                     mounted, sizeof(mounted)) ||
       result.root != GuestFileRoot::SystemPartition || std::strcmp(mounted, "data\\menu.xip") ||
       ApplyDriveTarget("\\Device\\Harddisk0\\Partition1\\td", result, mounted, 12) ||
       ApplyDriveTarget("\\Device\\Harddisk0\\Partition10", result, mounted, sizeof(mounted)) ||
       ApplyDriveTarget("\\Device\\Harddisk0\\Partition2\\..\\a", result, mounted, sizeof(mounted)) ||
       ApplyDriveTarget("\\Device\\Harddisk0\\Partition2\\*", result, mounted, sizeof(mounted)))
    {
        return 10;
    }
    result = TranslateGuestFilePath("T:", mounted, sizeof(mounted));
    if(!result.valid || !ApplyDriveTarget("\\Device\\Harddisk0\\partition1\\TDATA\\abcd", result,
                                          mounted, sizeof(mounted)) ||
       result.root != GuestFileRoot::UserPartition || std::strcmp(mounted, "TDATA\\abcd"))
    {
        return 11;
    }

    // Trailing separators assert directory-ness and are reported separately.
    if(!Translate("Z:\\ARXTEMPDATA\\", result, path, GuestFileRoot::ZCache, "ARXTEMPDATA", true) ||
       !Translate("D:\\dir\\", result, path, GuestFileRoot::XbeDirectory, "dir", true))
    {
        return 4;
    }

    // A wildcard search pattern names the directory before its first wildcard
    // component, or the root handle when the wildcard is the first component.
    if(!Translate("D:\\bios\\*.*", result, path, GuestFileRoot::XbeDirectory, "bios", false,
                  false, true) ||
       !Translate("D:\\*.*", result, path, GuestFileRoot::XbeDirectory, "", false, false,
                  true) ||
       !Translate("D:\\bios\\*.xbe", result, path, GuestFileRoot::XbeDirectory, "bios",
                  false, false, true))
    {
        return 5;
    }

    // Lexical normalization stays inside the mapped root.
    if(!Translate("D:\\a\\.\\b\\..\\c", result, path, GuestFileRoot::XbeDirectory, "a\\c") ||
       !Translate("D:\\a/b/../c", result, path, GuestFileRoot::XbeDirectory, "a\\c") ||
       !Translate("dir\\sub\\..\\file", result, path, GuestFileRoot::None, "dir\\file"))
    {
        return 6;
    }

    // Escapes, rooted paths without a mapping, colon components and malformed
    // drive-relative names are rejected.
    char rejected[GuestFilePathCapacity] = {};
    const char* unsafe[] = {
        "D:\\..\\outside",
        "\\??\\x:\\..\\outside",
        "\\Device\\Harddisk0\\partition10\\a",
        "D:\\a\\..\\..\\outside",
        "..\\outside",
        "\\outside",
        "/outside",
        "C:relative",
        "D:relative",
        "D:\\\\rooted",
        "D:\\a:b",
        "\\\\server\\share"
    };
    for(const char* candidate : unsafe)
    {
        if(TranslateGuestFilePath(candidate, rejected, sizeof(rejected)).valid)
        {
            return 7;
        }
    }

    // A path at the capacity edge succeeds; one byte longer is rejected.
    char edge[GuestFilePathCapacity] = {};
    edge[0] = 'D';
    edge[1] = ':';
    edge[2] = '\\';
    for(std::size_t i = 3; i < GuestFilePathCapacity - 1; ++i)
    {
        edge[i] = 'a';
    }
    edge[GuestFilePathCapacity - 1] = '\0';
    if(!TranslateGuestFilePath(edge, rejected, sizeof(rejected)).valid)
    {
        return 8;
    }
    char tooLong[GuestFilePathCapacity + 1] = {};
    memcpy(tooLong, edge, GuestFilePathCapacity - 1);
    tooLong[GuestFilePathCapacity - 1] = 'a';
    tooLong[GuestFilePathCapacity] = '\0';
    if(TranslateGuestFilePath(tooLong, rejected, sizeof(rejected)).valid)
    {
        return 8;
    }

    char output[GuestFilePathCapacity] = {};
    if(!TranslateGuestFilePath("D:\\a\\b\\c", output, 6).valid ||
       TranslateGuestFilePath("D:\\a\\b\\c", output, 5).valid ||
       !TranslateGuestFilePath("D:\\abc", output, 4).valid ||
       TranslateGuestFilePath("D:\\abc", output, 3).valid)
    {
        return 9;
    }

    return 0;
}
