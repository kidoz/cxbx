// Document/converter regression tests. No guest boot or user configuration writes.
#include "../../src/cxbx/src/frontend/launcher_session.h"
#include "../../src/cxbx/src/frontend/launcher_settings.h"
#include "../../src/cxbx/src/platform/win32/disc_image.h"
#include "../../src/cxbx/src/frontend/win32/guest_process.h"
#include "../../src/cxbx/src/frontend/win32/guest_job.h"
#include "../../src/cxbx/src/frontend/title_preview.h"
#include "core/exe.h"
#include <chrono>
#include "core/xbe.h"
#include "shared_runtime_state.h"
#include "shared_controller_config.h"
#include "xbox_controller.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <process.h>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

using cxbx::frontend::launcher_session;
static void require(bool condition, const char* message)
{
    if(!condition)
    {
        throw std::runtime_error(message);
    }
}
static std::vector<char> read(const std::string& path)
{
    std::ifstream stream(path, std::ios::binary);
    return { std::istreambuf_iterator<char>(stream), {} };
}
static std::array<char, 8192> fixture_image()
{
    std::array<char, 8192> image{};
    Xbe::Header header{};
    header.dwMagic = 0x48454258;
    header.dwBaseAddr = 0x10000;
    header.dwSizeofHeaders = 4096;
    header.dwSizeofImage = 8192;
    header.dwSizeofImageHeader = sizeof(header);
    header.dwCertificateAddr = 0x10200;
    header.dwSections = 1;
    header.dwSectionHeadersAddr = 0x10400;
    header.dwEntryAddr = 0x11000u ^ XOR_EP_RETAIL;
    header.dwKernelImageThunkAddr = 0x11010u ^ XOR_KT_RETAIL;
    header.dwPeStackCommit = 4096;
    header.dwPeHeapReserve = 0x100000;
    header.dwPeHeapCommit = 4096;
    header.dwLogoBitmapAddr = 0x10800;
    header.dwSizeofLogoBitmap = 512;
    Xbe::Certificate certificate{};
    certificate.dwSize = sizeof(certificate);
    certificate.dwTitleId = 0x12345678;
    const wchar_t title[] = L"Launcher regression";
    memcpy(certificate.wszTitleName, title, sizeof(title));
    Xbe::SectionHeader section{};
    section.dwFlags.bExecutable = 1;
    section.dwVirtualAddr = 0x11000;
    section.dwVirtualSize = 4096;
    section.dwRawAddr = 4096;
    section.dwSizeofRaw = 4096;
    section.dwSectionNameAddr = 0x10500;
    memcpy(image.data(), &header, sizeof(header));
    memcpy(image.data() + 0x200, &certificate, sizeof(certificate));
    memcpy(image.data() + 0x400, &section, sizeof(section));
    memcpy(image.data() + 0x500, ".text", 6);
    image[0x800] = 0x11; // short logo run
    image[0x1000] = static_cast<char>(0xc3);
    return image;
}
static void write_image(const std::string& path, const std::array<char, 8192>& image)
{
    std::ofstream file(path, std::ios::binary);
    file.write(image.data(), image.size());
    require(file.good(), "fixture write failed");
}
static void fixture(const std::string& path)
{
    write_image(path, fixture_image());
}
static Xbe::Header& image_header(std::array<char, 8192>& image)
{
    return *reinterpret_cast<Xbe::Header*>(image.data());
}
static Xbe::SectionHeader& image_section(std::array<char, 8192>& image)
{
    return *reinterpret_cast<Xbe::SectionHeader*>(image.data() + 0x400);
}

static void check_pe_relocations(const std::string& path)
{
    Exe input(path.c_str());
    require(!input.GetError() && input.m_SectionHeader[0].m_sizeof_raw >= 128, "PE fixture unavailable");
    const auto rva = input.m_SectionHeader[0].m_virtual_addr;
    auto& relocations = input.m_OptionalHeader.m_image_data_directory[5];
    relocations.m_virtual_addr = rva + 64;
    relocations.m_size = 12;
    const uint32 address = input.m_OptionalHeader.m_image_base + rva;
    const uint32 block[] = { rva, 12, 0x3020 }; // one HIGHLOW at offset 32 and a padding entry
    memcpy(input.m_bzSection[0] + 32, &address, sizeof(address));
    memcpy(input.m_bzSection[0] + 64, block, sizeof(block));
    Xbe converted(&input, "Relocation", true);
    require(!converted.GetError(), "valid PE relocation rejected");
    uint32 adjusted = 0;
    memcpy(&adjusted, converted.m_bzSection[0] + 32, sizeof(adjusted));
    require(adjusted == converted.m_SectionHeader[0].dwVirtualAddr, "incorrect PE relocation");

    --relocations.m_size;
    Xbe incomplete(&input, "Truncated relocation", true);
    require(incomplete.GetError() != nullptr, "truncated PE relocation accepted");
}

static void check_guest_ownership(const std::string& root)
{
    using cxbx::frontend::guest_process;
    namespace fs = std::filesystem;
    fs::path first, second;
    {
        guest_process left("same.xbe", {});
        guest_process right("same.xbe", {});
        first = fs::path(left.executable()).parent_path();
        second = fs::path(right.executable()).parent_path();
        require(first != second && fs::is_directory(first) && fs::is_directory(second),
                "temporary guests share a directory");
        fixture(left.executable());
    }
    require(!fs::exists(first) && !fs::exists(second), "temporary launch files left behind");

    const auto blocked = fs::path(root) / "blocked";
    fs::create_directories(blocked / "Cxbx.dll");
    // A blocked target must be diagnosed before attempting to copy the DLL.
    const auto staging = blocked / ("Cxbx.dll." + std::to_string(_getpid()) + ".tmp");
    std::ofstream(staging) << "keep";
    guest_process guest("same.xbe", (blocked / "absent.exe").string());
    char directory[260]{};
    bool rejected = false;
    try
    {
        guest.start(directory);
    }
    catch(const std::runtime_error& error)
    {
        rejected = std::string(error.what()).find("install the guest runtime") != std::string::npos;
    }
    require(rejected && fs::is_directory(blocked / "Cxbx.dll"), "runtime staging did not fail safely");
    require(read(staging.string()) == std::vector<char>({ 'k', 'e', 'e', 'p' }), "existing staging file changed");
    fs::remove(staging);
    for(const auto& item : fs::directory_iterator(blocked))
    {
        require(item.path().filename() == "Cxbx.dll", "staging file left behind");
    }
}

// Independent XDVDFS fixture. The root has a right child (Assets), whose
// directory table contains one data file. No external xiso executable is needed.
static void disc_fixture(const std::string& path, const std::string& boot, unsigned data_sector = 40,
                         const std::array<char, 8192>& image = fixture_image(), std::span<const unsigned char> thumbnail = {})
{
    std::ofstream out(path, std::ios::binary);
    constexpr std::streamoff sector = 2048;
    constexpr char magic[] = "MICROSOFT*XBOX*MEDIA";
    auto word = [&](std::uint32_t value)
    {
        out.write(reinterpret_cast<const char*>(&value), 4);
    };
    auto record = [&](const std::string& name, unsigned start, unsigned size, bool directory, unsigned right)
    {
        word(right << 16u);
        word(start);
        word(size);
        out.put(directory ? 0x10 : 0x20);
        out.put(static_cast<char>(name.size()));
        out.write(name.data(), name.size());
    };
    out.seekp(32 * sector);
    out.write(magic, 20);
    word(33);
    word(sector);
    out.seekp(33 * sector - 20);
    out.write(magic, 20);
    record(boot, 36, 8192, false, 8);
    out.seekp(33 * sector + 32);
    record("Assets", 34, sector, true, thumbnail.empty() ? 0 : 16);
    if(!thumbnail.empty())
    {
        out.seekp(33 * sector + 64);
        record("Default.TBN", 35, static_cast<unsigned>(thumbnail.size()), false, 0);
        out.seekp(35 * sector);
        out.write(reinterpret_cast<const char*>(thumbnail.data()), thumbnail.size());
    }
    out.seekp(34 * sector);
    record("World.dat", data_sector, 5, false, 0);
    out.seekp(36 * sector);
    out.write(image.data(), image.size());
    out.write("hello", 5);
    require(out.good(), "write disc fixture");
}

// Miniature XPR0 sections with a single 4x4 level. Exercise both layouts
// without linking a renderer or relying on installed games.
static void check_previews(const std::string& root)
{
    using cxbx::frontend::read_title_preview;
    namespace fs = std::filesystem;
    const auto cache = fs::path(root) / "previews";
    const auto loose = root + "one.xbe";
    const auto other = root + "two.xbe";
    const auto disc = root + "test.xiso";
    auto image = fixture_image();
    write_image(loose, image);
    const auto plain = read_title_preview(loose, {});
    require(plain && plain->name == L"Launcher regression" && plain->id == 0x12345678 && plain->icon.pixels.empty(), "missing image metadata");
    require(!read_title_preview(disc, cache), "missing disc produced a preview");

    auto& cert = *reinterpret_cast<Xbe::Certificate*>(image.data() + 0x200);
    cert.dwVersion = 7;
    cert.dwDiskNumber = 2;
    cert.dwGameRegion = 4;
    memcpy(image.data() + 0x500, "$$XTIMAGE", 10);
    const std::uint32_t xpr[] = { 0x30525058, 40, 32, 0x40001, 0, 0, 0x02210C20, 0, 0x0000F800, 0 };
    memcpy(image.data() + 4096, xpr, sizeof(xpr));
    write_image(loose, image);
    const auto red = read_title_preview(loose, cache);
    require(red && red->disc == 2 && red->region == 4 && red->version == 7 && red->icon.width == 4 &&
                red->icon.pixels == std::vector<std::uint32_t>(16, 0xffff0000),
            "DXT1 icon or metadata");
    const auto slot = fs::directory_iterator(cache)->path();
    const auto before = fs::last_write_time(slot);
    const auto cached = read_title_preview(loose, cache);
    require(cached && cached->icon.pixels == red->icon.pixels && fs::last_write_time(slot) == before, "cache not reused");
    fs::resize_file(slot, 8);
    const auto repaired = read_title_preview(loose, cache);
    require(repaired && repaired->icon.pixels == red->icon.pixels && fs::file_size(slot) > 8, "truncated cache not rebuilt");

    disc_fixture(disc, "Default.XBE", 40, image);
    const auto from_disc = read_title_preview(disc, cache);
    require(from_disc && from_disc->id == red->id && from_disc->icon.pixels == red->icon.pixels, "disc preview differs");

    // Same ID and version, different installation. The fifth swizzled
    // texel is at x=2,y=0, not x=0,y=1.
    const std::uint32_t argb[] = { 0x30525058, 96, 32, 0x40001, 0, 0, 0x02210620, 0, 0, 0, 0, 0, 0x8000ff00 };
    memcpy(image.data() + 4096, argb, sizeof(argb));
    write_image(other, image);
    const auto green = read_title_preview(other, cache);
    require(green && green->id == red->id && green->icon.pixels.size() == 16 && green->icon.pixels[2] == 0x80008000 &&
                green->icon.pixels[4] == 0,
            "swizzled icon or installation identity");
    const auto old = fs::last_write_time(loose);
    write_image(loose, image);
    fs::last_write_time(loose, old + std::chrono::seconds(3));
    const auto changed = read_title_preview(loose, cache);
    require(changed && changed->icon.pixels == green->icon.pixels, "stale preview");

    // A PNG thumbnail can appear after the XBE has already been cached.
    const unsigned char png[] = { 0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01, 0x08, 0x02, 0x00, 0x00, 0x00, 0x7b, 0x40, 0xe8, 0xdd, 0x00, 0x00, 0x00, 0x0f, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0xf8, 0xcf, 0xc0, 0xc0, 0xf0, 0x9f, 0x01, 0x00, 0x07, 0xff, 0x01, 0xff, 0x01, 0x7f, 0x89, 0xa7, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82 };
    const auto thumbnail = root + "default.tbn";
    std::ofstream(thumbnail, std::ios::binary).write(reinterpret_cast<const char*>(png), sizeof(png));
    const auto banner = read_title_preview(loose, cache);
    require(banner && banner->banner.width == 2 && banner->banner.height == 1 && banner->banner.pixels[0] == 0xffff0000, "PNG banner");
    disc_fixture(disc, "Default.XBE", 40, image, png);
    const auto disc_banner = read_title_preview(disc, {});
    require(disc_banner && disc_banner->banner.pixels == banner->banner.pixels, "disc thumbnail");
    std::ofstream(thumbnail, std::ios::binary) << "broken";
    const auto broken = read_title_preview(loose, cache);
    require(broken && broken->banner.pixels.empty() && broken->icon.pixels == green->icon.pixels, "bad thumbnail affected icon");
    fs::remove(thumbnail);

    memcpy(image.data() + 0x500, "$$XSIMAGE", 10);
    write_image(other, image);
    const auto save = read_title_preview(other, {});
    require(save && save->icon.pixels == green->icon.pixels, "save artwork fallback");
    image_section(image).dwSizeofRaw = 39;
    write_image(other, image);
    const auto short_resource = read_title_preview(other, {});
    require(short_resource && short_resource->icon.pixels.empty(), "truncated XPR accepted");
    image_section(image).dwRawAddr = 0xfffffff0;
    write_image(other, image);
    const auto overflow = read_title_preview(other, {});
    require(overflow && overflow->icon.pixels.empty(), "invalid section extent");
    image_header(image).dwCertificateAddr = 0;
    write_image(other, image);
    require(!read_title_preview(other, {}), "invalid certificate address");
}

static void check_disc(const std::string& root)
{
    namespace fs = std::filesystem;
    const auto iso = root + "Game title.ISO";
    disc_fixture(iso, "Default.XBE");
    const auto original = read(iso);
    fs::path cache;
    {
        cxbx::platform::disc_image disc(iso);
        cache = fs::path(disc.executable()).parent_path();
        const auto asset = cache / "Assets" / "World.dat";
        require(fs::file_size(disc.executable()) == 8192 && !fs::exists(asset), "disc staged more than its boot file");
        using cxbx::platform::disc_request;
        disc.prepare(L"assets", disc_request::list);
        disc.prepare(L"assets\\World.dat", disc_request::attributes);
        require(fs::file_size(asset) == 5, "disc directory metadata");
        disc.prepare(L"ASSETS\\world.dat", disc_request::open);
        require(read(asset.string()) == std::vector<char>({ 'h', 'e', 'l', 'l', 'o' }), "disc file content");
    }
    require(!fs::exists(cache), "disc cache was not cleaned up");

    launcher_session session;
    session.open(iso);
    require(session.disc() && session.info().title == "Launcher regression" && session.path() == iso &&
                session.preferences.recent_xbe.front() == iso,
            "disc metadata or history");
    session.patch_debug();
    for(const char* name : { "missing.xiso", "truncated.iso", "badpath.iso", "invalid.iso" })
    {
        const auto bad = root + name;
        if(!strcmp(name, "invalid.iso"))
        {
            fixture(bad);
        }
        else
        {
            disc_fixture(bad, !strcmp(name, "missing.xiso") ? "other.xbe" : !strcmp(name, "badpath.iso") ? "..\\unsafe"
                                                                                                         : "default.xbe",
                         !strcmp(name, "truncated.iso") ? 0xffffffffu : 40u);
        }
        bool rejected = false;
        try
        {
            session.open(bad);
        }
        catch(const std::runtime_error&)
        {
            rejected = true;
        }
        require(rejected && session.path() == iso && session.dirty() && session.disc(), "bad disc replaced document");
    }
    bool blocked = false;
    try
    {
        session.save(iso);
    }
    catch(const std::runtime_error&)
    {
        blocked = true;
    }
    require(blocked && session.dirty() && read(iso) == original, "save modified the ISO");
    session.save(root + "copy.xbe");
    require(!session.disc() && !session.dirty() && session.path() == root + "copy.xbe", "disc Save As");
    session.close();
}

static void check_guest_job()
{
    using cxbx::frontend::ConfigureGuestJob;
    require(!ConfigureGuestJob(nullptr, true), "invalid job rejected");
    for(bool restricted : { false, true })
    {
        HANDLE job = CreateJobObjectW(nullptr, nullptr);
        require(job != nullptr, "create guest job");
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        JOBOBJECT_BASIC_UI_RESTRICTIONS ui{};
        const bool ok = ConfigureGuestJob(job, restricted) &&
                        QueryInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits), nullptr) &&
                        QueryInformationJobObject(job, JobObjectBasicUIRestrictions, &ui, sizeof(ui), nullptr);
        CloseHandle(job);
        require(ok, "query guest limits");
        const auto& basic = limits.BasicLimitInformation;
        require((basic.LimitFlags & JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE) != 0, "job lifetime");
        require(((basic.LimitFlags & JOB_OBJECT_LIMIT_ACTIVE_PROCESS) != 0) == restricted &&
                    (!restricted || basic.ActiveProcessLimit == 1),
                "job process limit");
        const DWORD expected = JOB_OBJECT_UILIMIT_HANDLES | JOB_OBJECT_UILIMIT_GLOBALATOMS |
                               JOB_OBJECT_UILIMIT_READCLIPBOARD | JOB_OBJECT_UILIMIT_WRITECLIPBOARD |
                               JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS | JOB_OBJECT_UILIMIT_DISPLAYSETTINGS |
                               JOB_OBJECT_UILIMIT_EXITWINDOWS | JOB_OBJECT_UILIMIT_DESKTOP;
        require(ui.UIRestrictionsClass == (restricted ? expected : 0), "job UI limits");
    }
}

int main(int argc, char** argv)
{
    try
    {
        if(argc == 3)
        {
            require(cxbx::frontend::PreferencesFile() == std::filesystem::path(argv[1]) / "config/launcher.conf",
                    "isolated device configuration");
            if(std::string_view(argv[2]) == "--save-devices")
            {
                cxbx::frontend::write_video_settings({ 2, "640 x 480", true, true });
                cxbx::platform::ShutdownSharedRuntime();
                return 0;
            }
            require(std::string_view(argv[2]) == "--check-devices", "device test mode");
            const auto saved = cxbx::frontend::read_video_settings();
            require(saved.adapter == 2 && saved.resolution == "640 x 480" && saved.fullscreen && saved.vsync,
                    "reopen device configuration");
            return 0;
        }
        cxbx::platform::DisableSharedRuntimePersist();
        require(argc == 2, "temporary test directory required");
        std::string root = std::string(argv[1]) + "\\";
        struct TestController : XBController
        {
            using Error::SetError;
        };
        {
            TestController original;
            original.SetError(std::string(500, 'x').c_str(), false);
            require(strlen(original.GetError()) == 255, "terminated controller error");
            cxbx::platform::SetSharedControllerConfig(original);
            XBController copy;
            cxbx::platform::GetSharedControllerConfig(copy);
            require(!copy.GetError(), "controller diagnostics leaked into settings");
        }
        // Keep another writer open, as happens while the launcher and
        // runtime append to the same batch log.
        const auto log = root + "session.log";
        {
            std::ofstream peer(log, std::ios::app);
            require(peer.good(), "open shared log");
            cxbx::frontend::configure_log_file(log.c_str());
            std::fputs("launcher output\n", stdout);
            peer << "peer output" << std::endl;
            std::fputs("launcher diagnostic\n", stderr);
            const auto bytes = read(log);
            const std::string text(bytes.begin(), bytes.end());
            const auto first = text.find("launcher output");
            const auto second = text.find("peer output");
            const auto third = text.find("launcher diagnostic");
            require(first < second && second < third && third != std::string::npos, "shared log append order");
        }
        check_guest_job();
        check_guest_ownership(root);
        check_disc(root);
        check_previews(root);
        fixture(root + "source.xbe");
        launcher_session session;
        require(cxbx::frontend::PreferencesFile() == std::filesystem::path(root) / "config/launcher.conf",
                "isolated launcher configuration");
        session.preferences.launcher_log = root + "saved launcher.log";
        session.persist_preferences();
        require(cxbx::frontend::launcher_session{}.preferences.launcher_log == session.preferences.launcher_log,
                "launcher preference roundtrip");
        session.preferences.kernel_debug = 0;
        session.preferences.kernel_log.clear();
        session.open(root + "source.xbe");
        require(session.loaded() && !session.dirty(), "open state");
        require(session.description().find("12345678") != std::string::npos, "title metadata");
        const auto opened = session.info();
        require(opened.title == "Launcher regression" && opened.title_id == 0x12345678u &&
                    !opened.debug && !opened.limited_memory,
                "opened title info");
        const auto original = session.description();
        bool rejected = false;
        try
        {
            session.open(root + "missing.xbe");
        }
        catch(const std::runtime_error&)
        {
            rejected = true;
        }
        require(rejected && session.description() == original, "failed open replaced document");
        session.export_exe(root + "before.exe");
        check_pe_relocations(root + "before.exe");
        {
            const auto incomplete = root + "incomplete.exe";
            std::filesystem::copy_file(root + "before.exe", incomplete);
            std::filesystem::resize_file(incomplete, std::filesystem::file_size(incomplete) / 2);
            bool failed = false;
            try
            {
                session.open(incomplete, true);
            }
            catch(const std::runtime_error&)
            {
                failed = true;
            }
            require(failed && session.description() == original, "truncated PE replaced document");
        }
        session.patch_debug();
        require(session.info().debug, "debug signature patch");
        session.patch_debug();
        session.patch_memory();
        require(session.info().limited_memory, "memory limit patch");
        session.patch_memory();
        require(!session.info().debug && !session.info().limited_memory, "patch roundtrip title info");
        require(session.dirty(), "patch dirty state");
        session.export_exe(root + "after.exe");
        require(read(root + "before.exe") == read(root + "after.exe"), "patch roundtrip changed generated PE");
        session.save(root + "saved.xbe");
        require(!session.dirty(), "save dirty state");
        require(read(root + "saved.xbe") == read(root + "source.xbe"), "save changed XBE bytes");
        {
            Xbe invalid((root + "source.xbe").c_str());
            ++invalid.m_Header.dwSizeofHeaders;
            invalid.Export((root + "saved.xbe").c_str());
            require(invalid.GetError() != nullptr && read(root + "saved.xbe") == read(root + "source.xbe"),
                    "invalid header replaced existing document");
        }
        session.close();
        session.open(root + "saved.xbe");
        session.export_exe(root + "reopened.exe");
        require(read(root + "before.exe") == read(root + "reopened.exe"), "save/reopen changed generated PE");
        session.logo_file(root + "logo.bmp", false);
        auto bitmap = read(root + "logo.bmp");
        require(bitmap.size() == 5154 && bitmap[0] == 'B' && bitmap[1] == 'M', "BMP export layout");
        session.logo_file(root + "logo.bmp", true);
        require(session.dirty(), "logo import dirty state");
        const auto saved_path = session.path();
        rejected = false;
        try
        {
            session.save(root + "missing-directory\\failed.xbe");
        }
        catch(const std::runtime_error&)
        {
            rejected = true;
        }
        require(rejected && session.dirty() && session.path() == saved_path, "failed save lost changes");
        session.dump(root + "info.txt");
        require(read(root + "info.txt").size() > 100, "information dump empty");
        require(session.preferences.recent_xbe.size() <= 10, "recent list cap");
        session.open(root + "before.exe", true);
        require(session.loaded() && session.dirty() && session.path().empty(), "EXE import state");
        // An imported EXE gets a synthesized certificate rather than the original title's.
        const auto imported = session.info();
        require(imported.title == "Untitled" && imported.title_id == 0xFFFF0002u, "imported title info");
        session.save(root + "imported.xbe");
        session.open(root + "imported.xbe");
        require(session.loaded() && !session.dirty(), "imported XBE save/reopen");
        for(int i = 0; i < 12; ++i)
        {
            auto path = root + "recent" + std::to_string(i) + ".xbe";
            fixture(path);
            session.open(path);
        }
        require(session.preferences.recent_xbe.size() == 10, "recent history did not evict old entries");
        session.open(root + "recent11.xbe");
        require(session.preferences.recent_xbe.size() == 10 &&
                    session.preferences.recent_xbe.front().find("recent11.xbe") != std::string::npos,
                "recent duplicate handling");
        session.close();
        require(!session.loaded() && !session.dirty() && !session.poll_exit(), "closed state");
        const auto closed = session.info();
        require(closed.title.empty() && closed.title_id == 0 && !closed.debug && !closed.limited_memory,
                "closed title info");

        // Malformed XBE metadata must fail closed without out-of-bounds reads or
        // allocations in either the parser or the PE converter.
        auto expect_open_rejected = [&](const char* name, std::array<char, 8192> image)
        {
            const std::string path = root + name;
            write_image(path, image);
            session.close();
            bool open_rejected = false;
            try
            {
                session.open(path);
            }
            catch(const std::runtime_error&)
            {
                open_rejected = true;
            }
            require(open_rejected && !session.loaded(), name);
        };
        auto expect_convert_rejected = [&](const char* name, std::array<char, 8192> image)
        {
            const std::string path = root + name;
            write_image(path, image);
            session.close();
            session.open(path);
            bool convert_rejected = false;
            try
            {
                session.export_exe(root + std::string(name) + ".exe");
            }
            catch(const std::runtime_error&)
            {
                convert_rejected = true;
            }
            session.close();
            require(convert_rejected, name);
        };

        {
            auto image = fixture_image();
            image_header(image).dwSections = 0xFFFFFFFFu;
            expect_open_rejected("bad_sections.xbe", image);
        }
        {
            auto image = fixture_image();
            image_header(image).dwSizeofHeaders = 0xFFFFF000u;
            expect_open_rejected("bad_headers.xbe", image);
        }
        {
            auto image = fixture_image();
            image_section(image).dwSizeofRaw = 0x00100000u;
            expect_open_rejected("bad_raw_size.xbe", image);
        }
        {
            // Section name lives past the 16 raw bytes but inside the claimed
            // 4096-byte virtual size: the old lookup read past the allocation.
            auto image = fixture_image();
            image_section(image).dwSizeofRaw = 16;
            image_section(image).dwSectionNameAddr = 0x11000u + 32;
            const std::string path = root + "bad_name_range.xbe";
            write_image(path, image);
            session.close();
            session.open(path);
            require(session.loaded() && session.info().title == "Launcher regression",
                    "section-name bounds");
            session.close();
        }
        {
            auto image = fixture_image();
            image_section(image).dwVirtualSize = 0x20000000u;
            expect_convert_rejected("huge_section.xbe", image);
        }
        {
            auto image = fixture_image();
            auto& header = image_header(image);
            header.dwTLSAddr = header.dwBaseAddr + 0x600;
            Xbe::TLS tls{};
            tls.dwDataStartAddr = header.dwBaseAddr + 0x100;
            tls.dwDataEndAddr = tls.dwDataStartAddr + 0x200;
            memcpy(image.data() + 0x600, &tls, sizeof(tls));
            std::fill(image.begin() + sizeof(header), image.begin() + 0x200, char{ 0x5a });
            write_image(root + "split.xbe", image);
            session.close();
            session.open(root + "split.xbe");
            session.export_exe(root + "split.exe");
            session.close();
            const auto pe = read(root + "split.exe");
            // The prolog stores a copy of the complete header, then the
            // debug filename and the TLS directory followed by the template.
            const auto start = std::search(pe.begin(), pe.end(), image.begin(), image.begin() + sizeof(header));
            const auto offset = header.dwSizeofHeaders + 260 + sizeof(tls);
            require(static_cast<size_t>(pe.end() - start) >= offset + 0x200 &&
                        std::equal(image.begin() + 0x100, image.begin() + 0x300, start + offset),
                    "exported TLS bytes differ across the header boundary");
        }
        {
            auto image = fixture_image();
            image_header(image).dwKernelImageThunkAddr = 0x12000u ^ XOR_KT_RETAIL;
            expect_convert_rejected("missing_thunk.xbe", image);
        }
        {
            // A kernel thunk word naming an ordinal past the thunk table must
            // be rejected instead of indexing past KernelThunkTable.
            auto image = fixture_image();
            const uint32 bogus_index = 0x7FFFFFFFu;
            memcpy(image.data() + 0x1010, &bogus_index, sizeof(bogus_index));
            expect_convert_rejected("bad_thunk.xbe", image);
        }

        printf("Launcher document, PE roundtrip, logo and error preservation checks passed.\n");
        return 0;
    }
    catch(const std::exception& error)
    {
        fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
