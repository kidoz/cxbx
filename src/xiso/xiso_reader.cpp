// Shared, read-only XDVDFS volume and directory reader.
#include "xiso.h"

#include <cstring>
#include <iostream>
#include <set>
#include <utility>
#include <vector>

static constexpr std::size_t MAX_DIRTABLE = 16 * 1024 * 1024;

// ******************************************************************
// * XisoImage: seek to an absolute byte offset within the partition.
// ******************************************************************
void XisoImage::seek(std::uint64_t offset) const
{
    ifs.clear();
    // On Windows, streampos is 64-bit via _fseeki64 backing; this works
    // for offsets beyond 2 GiB.
    ifs.seekg(static_cast<std::streamoff>(base_offset + offset), std::ios::beg);
}

// ******************************************************************
// * Helpers
// ******************************************************************

// Read exactly n bytes from ifs into buf. Returns false on short read.
bool xiso_read_exact(std::ifstream& ifs, void* buf, std::size_t n)
{
    ifs.read(static_cast<char*>(buf), static_cast<std::streamsize>(n));
    return static_cast<std::size_t>(ifs.gcount()) == n;
}

// Read a full directory table into a vector. Returns an empty vector
// on failure (an empty table is returned as a zeroed single sector).
static std::vector<std::uint8_t> read_dirtable(const XisoImage& img,
                                               std::uint32_t sector,
                                               std::uint32_t size)
{
    if(size > MAX_DIRTABLE)
        return {};

    std::size_t alloc = ((size + XISO_SECTOR_SIZE - 1) / XISO_SECTOR_SIZE) * XISO_SECTOR_SIZE;
    if(alloc == 0)
        alloc = XISO_SECTOR_SIZE;

    std::vector<std::uint8_t> buf(alloc, XISO_PAD_BYTE);
    img.seek(sector * XISO_SECTOR_SIZE);
    if(!xiso_read_exact(img.ifs, buf.data(), alloc))
        return {};
    return buf;
}

// Parse a directory record at byte offset `off` within a directory
// table buffer. Returns false if `off` is out of bounds.
static bool parse_record(const std::vector<std::uint8_t>& buf,
                         std::uint32_t off, xiso_entry& out)
{
    if(off + XISO_FILENAME_OFFSET > buf.size())
        return false;

    out.start_sector = rd_le32(buf.data() + off + 4);
    out.file_size = rd_le32(buf.data() + off + 8);
    out.attributes = buf[off + 12];

    std::uint8_t name_len = buf[off + 13];
    if(off + XISO_FILENAME_OFFSET + name_len > buf.size())
        return false;

    out.name.assign(reinterpret_cast<const char*>(buf.data() + off + XISO_FILENAME_OFFSET),
                    name_len);
    return true;
}

// Read l_table/r_table at a given offset.
static std::pair<std::uint16_t, std::uint16_t> read_lr(const std::vector<std::uint8_t>& buf,
                                                       std::uint32_t off)
{
    if(off + 4 > buf.size())
        return { XISO_NULL_CHILD, XISO_NULL_CHILD };
    return { rd_le16(buf.data() + off + 0), rd_le16(buf.data() + off + 2) };
}

// ******************************************************************
// * xiso_open
// ******************************************************************
XisoResult xiso_open(const std::string& path, XisoImage& out, bool verbose)
{
    out.ifs.open(path, std::ios::binary);
    if(!out.ifs)
        return { false, "cannot open " + path };
    out.path = path;

    // Probe each XGD offset for the XDFS magic.
    std::array<char, XISO_HEADER_DATA_LEN> magic{};
    out.base_offset = 0;
    bool found = false;
    for(std::uint64_t off : XGD_OFFSETS)
    {
        out.ifs.clear();
        out.ifs.seekg(static_cast<std::streamoff>(off + XISO_HEADER_OFFSET), std::ios::beg);
        if(!xiso_read_exact(out.ifs, magic.data(), magic.size()))
            continue;
        if(std::memcmp(magic.data(), XISO_HEADER_DATA, XISO_HEADER_DATA_LEN) == 0)
        {
            out.base_offset = off;
            found = true;
            break;
        }
    }
    if(!found)
        return { false, "not an Xbox XISO image (no XDFS magic)" };

    // Read root_dir_sector, root_dir_size.
    std::uint8_t hdr[8];
    if(!xiso_read_exact(out.ifs, hdr, 8))
        return { false, "short read on header" };
    out.root_dir_sector = rd_le32(hdr);
    out.root_dir_size = rd_le32(hdr + 4);

    // Read FILETIME.
    if(!xiso_read_exact(out.ifs, out.file_time, XISO_FILETIME_SIZE))
        return { false, "short read on filetime" };

    // Corruption check: skip unused gap, read tail magic.
    out.ifs.seekg(XISO_UNUSED_SIZE, std::ios::cur);
    std::array<char, XISO_HEADER_DATA_LEN> tail{};
    if(!xiso_read_exact(out.ifs, tail.data(), tail.size()) || tail != magic)
    {
        return { false, "missing or invalid XDFS trailer" };
    }

    if(verbose)
        std::cerr << "xiso: opened " << path << " (XGD 0x" << std::hex << out.base_offset
                  << ", root sector " << std::dec << out.root_dir_sector
                  << ", root size " << out.root_dir_size << ")\n";

    return { true, "" };
}

// ******************************************************************
// * Walker: visit every entry in the directory tree. The callback
// * receives (entry, display_path, depth). For directory entries,
// * the walker recurses automatically.
// ******************************************************************

namespace
{
constexpr int kMaxDirectoryDepth = 64;

bool IsSafeEntryName(const std::string& name)
{
    if(name.empty() || name == "." || name == "..")
    {
        return false;
    }

    for(const unsigned char character : name)
    {
        if(character < 0x20 || character == 0x7F)
        {
            return false;
        }
        switch(character)
        {
            case '\\':
            case '/':
            case ':':
            case '*':
            case '?':
            case '"':
            case '<':
            case '>':
            case '|':
                return false;
            default:
                break;
        }
    }

    return name.back() != '.' && name.back() != ' ';
}
} // namespace

using VisitedDirectories = std::set<std::pair<std::uint32_t, std::uint32_t>>;

static bool walk(const XisoImage& img, std::uint32_t dir_sector,
                 std::uint32_t dir_size, const std::string& base_path,
                 int depth, const XisoVisitor& visit,
                 VisitedDirectories& visited_directories, bool recursive = true)
{
    if(depth > kMaxDirectoryDepth)
    {
        std::cerr << "xiso: directory nesting limit reached at sector " << dir_sector << "\n";
        return false;
    }

    const auto directory_key = std::make_pair(dir_sector, dir_size);
    if(!visited_directories.insert(directory_key).second)
    {
        std::cerr << "xiso: skipping cyclic directory at sector " << dir_sector << "\n";
        return false;
    }

    auto buf = read_dirtable(img, dir_sector, dir_size);
    if(buf.empty())
    {
        std::cerr << "xiso: failed to read directory table at sector " << dir_sector << "\n";
        return false;
    }

    // Empty directory: the entire directory table is 0xFF padding. A real
    // entry's l_table may legitimately be 0xFFFF (no left child), so we
    // check the attributes byte instead: if it's 0xFF (pad), the slot is
    // unused and the directory is empty.
    if(dir_size == 0 || buf[12] == XISO_PAD_BYTE)
    {
        return true;
    }
    buf.resize(dir_size);

    // Iterative in-order tree walk via an explicit stack.
    struct Frame
    {
        std::uint32_t off;
    };
    std::vector<Frame> stack;
    stack.push_back({ 0 });
    std::vector<std::uint8_t> visited_offsets(buf.size(), 0);

    while(!stack.empty())
    {
        std::uint32_t off = stack.back().off;
        stack.pop_back();
        if(off + XISO_FILENAME_OFFSET > buf.size() || visited_offsets[off] != 0)
        {
            return false;
        }
        visited_offsets[off] = 1;

        auto [l, r] = read_lr(buf, off);

        xiso_entry e;
        if(!parse_record(buf, off, e))
        {
            return false;
        }

        // Push children (right first → left processed first).
        if(r != XISO_NULL_CHILD && r != XISO_PAD_SHORT)
        {
            std::uint32_t child = static_cast<std::uint32_t>(r) * XISO_DWORD_SIZE;
            stack.push_back({ child });
        }
        if(l != XISO_NULL_CHILD && l != XISO_PAD_SHORT)
        {
            std::uint32_t child = static_cast<std::uint32_t>(l) * XISO_DWORD_SIZE;
            stack.push_back({ child });
        }

        if(!IsSafeEntryName(e.name))
        {
            std::cerr << "xiso: skipping unsafe entry name\n";
            return false;
        }

        std::string child_path = base_path.empty()
                                     ? "\\" + e.name
                                     : base_path + "\\" + e.name;

        // Visit this entry.
        visit(e, child_path, depth);

        // Recurse into subdirectory.
        if(recursive && e.is_dir() && e.file_size > 0 &&
           !walk(img, e.start_sector, e.file_size, child_path, depth + 1, visit, visited_directories))
        {
            return false;
        }
    }
    return true;
}

bool xiso_walk(const XisoImage& image, const XisoVisitor& visit)
{
    VisitedDirectories visited;
    return walk(image, image.root_dir_sector, image.root_dir_size, "", 0, visit, visited);
}

bool xiso_walk_root(const XisoImage& image, const XisoVisitor& visit)
{
    VisitedDirectories visited;
    return walk(image, image.root_dir_sector, image.root_dir_size, "", 0, visit, visited, false);
}
