// Document/converter regression tests. No guest boot or user configuration writes.
#include "../../src/cxbx/src/frontend/launcher_session.h"
#include "../../src/cxbx/src/platform/win32/disc_image.h"
#include "../../src/cxbx/src/frontend/win32/guest_process.h"
#include "core/exe.h"
#include "core/xbe.h"
#include "shared_runtime_state.h"
#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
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
    for(const auto& item : fs::directory_iterator(blocked))
    {
        require(item.path().filename() == "Cxbx.dll", "staging file left behind");
    }
}

// Independent XDVDFS fixture. The root has a right child (Assets), whose
// directory table contains one data file. No external xiso executable is needed.
static void disc_fixture(const std::string& path, const std::string& boot, unsigned data_sector = 40)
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
    record("Assets", 34, sector, true, 0);
    out.seekp(34 * sector);
    record("World.dat", data_sector, 5, false, 0);
    out.seekp(36 * sector);
    const auto image = fixture_image();
    out.write(image.data(), image.size());
    out.write("hello", 5);
    require(out.good(), "write disc fixture");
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

int main(int argc, char** argv)
{
    try
    {
        cxbx::platform::DisableSharedRuntimePersist();
        require(argc == 2, "temporary test directory required");
        std::string root = std::string(argv[1]) + "\\";
        check_guest_ownership(root);
        check_disc(root);
        fixture(root + "source.xbe");
        launcher_session session;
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
