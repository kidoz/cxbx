#include "title_preview.h"
#include "launcher_session.h"
#include "atomic_output.h"
#include "core/d3d_texture.h"
#include "core/xbe.h"
#include "xiso.h"

#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>

namespace cxbx::frontend
{
namespace
{
namespace fs = std::filesystem;
using bytes = std::vector<std::uint8_t>;
using Microsoft::WRL::ComPtr;
constexpr unsigned max_icon = 256;
constexpr unsigned max_banner = 1024;
constexpr unsigned max_banner_pixels = 512 * 1024;
constexpr unsigned max_encoded = 4 * 1024 * 1024;

// All offsets below are relative to one file, including when it lives inside
// an ISO. A bad section cannot borrow bytes from the next file on the disc.
struct extent
{
    std::uint64_t offset = 0, size = 0;

    bool read(std::ifstream& file, std::uint64_t pos, void* dest, size_t count) const
    {
        if(pos > size || count > size - pos)
        {
            return false;
        }
        file.clear();
        file.seekg(static_cast<std::streamoff>(offset + pos));
        return xiso_read_exact(file, dest, count);
    }

    bytes contents(std::ifstream& file, unsigned limit) const
    {
        if(!size || size > limit)
        {
            return {};
        }
        bytes result(static_cast<size_t>(size));
        return read(file, 0, result.data(), result.size()) ? std::move(result) : bytes{};
    }
};

std::uint32_t premultiply(std::uint32_t color)
{
    const auto alpha = color >> 24u;
    const auto channel = [&](unsigned shift)
    {
        return ((((color >> shift) & 255u) * alpha + 127) / 255) << shift;
    };
    return alpha << 24u | channel(16) | channel(8) | channel(0);
}

// XPR0 holds a D3D texture header followed by aligned image data. Dashboard
// icons are square powers of two. Decode the first mip only.
preview_image decode_icon(const bytes& resource)
{
    std::array<std::uint32_t, 8> header{};
    if(resource.size() < sizeof(header) || std::memcmp(resource.data(), "XPR0", 4) != 0)
    {
        return {};
    }
    std::memcpy(header.data(), resource.data(), sizeof(header));
    const auto total = header[1], start = header[2], format = header[6];
    const unsigned side = 1u << ((format >> 20u) & 15u);
    const auto kind = (format >> 8u) & 255u;
    if(total > resource.size() || start < sizeof(header) || start > total || header[4] != 0 ||
       side < 4 || side > max_icon || side != (1u << ((format >> 24u) & 15u)) ||
       (kind != 0x0C && kind != 0x06) || total - start < (kind == 0x0C ? side * side / 2 : side * side * 4))
    {
        return {};
    }
    preview_image result{ side, side, std::vector<std::uint32_t>(side * side) };
    const auto* data = resource.data() + start;
    if(kind == 0x0C) // DXT1 blocks are already in row order.
    {
        for(unsigned y = 0; y < side; y += 4)
        {
            for(unsigned x = 0; x < side; x += 4)
            {
                std::uint32_t block[16];
                d3d::DecodeDxtBlock(data, 0x31545844u, block);
                data += 8;
                for(unsigned row = 0; row < 4; ++row)
                {
                    std::copy_n(block + row * 4, 4, result.pixels.data() + (y + row) * side + x);
                }
            }
        }
    }
    else // Swizzled A8R8G8B8 interleaves x and y bits.
    {
        for(unsigned y = 0; y < side; ++y)
        {
            for(unsigned x = 0; x < side; ++x)
            {
                unsigned index = 0;
                for(unsigned bit = 1; bit < side; bit <<= 1u)
                {
                    index |= ((x & bit) | ((y & bit) << 1u)) * bit;
                }
                std::uint32_t pixel;
                std::memcpy(&pixel, data + index * 4, 4);
                result.pixels[y * side + x] = premultiply(pixel);
            }
        }
    }
    return result;
}

struct com_scope
{
    HRESULT status = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~com_scope()
    {
        if(SUCCEEDED(status))
        {
            CoUninitialize();
        }
    }
};

preview_image decode_thumbnail(bytes encoded)
{
    if(encoded.size() < 8)
    {
        return {};
    }
    const bool png = std::memcmp(encoded.data(), "\x89PNG\r\n\x1a\n", 8) == 0;
    if(!png && (encoded[0] != 0xff || encoded[1] != 0xd8))
    {
        return {};
    }
    com_scope apartment;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    UINT w = 0, h = 0;
    if((FAILED(apartment.status) && apartment.status != RPC_E_CHANGED_MODE) ||
       FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
       FAILED(factory->CreateStream(&stream)) ||
       FAILED(stream->InitializeFromMemory(encoded.data(), static_cast<DWORD>(encoded.size()))) ||
       FAILED(factory->CreateDecoder(png ? GUID_ContainerFormatPng : GUID_ContainerFormatJpeg, &GUID_VendorMicrosoft, &decoder)) ||
       FAILED(decoder->Initialize(stream.Get(), WICDecodeMetadataCacheOnDemand)) ||
       FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&w, &h)) ||
       !w || !h || w > max_banner || h > max_banner || w * h > max_banner_pixels ||
       FAILED(factory->CreateFormatConverter(&converter)) ||
       FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)))
    {
        return {};
    }
    preview_image result{ w, h, std::vector<std::uint32_t>(w * h) };
    if(FAILED(converter->CopyPixels(nullptr, w * 4, w * h * 4, reinterpret_cast<BYTE*>(result.pixels.data()))))
    {
        return {};
    }
    return result;
}

bool read_xbe(std::ifstream& file, extent boot, title_preview& result)
{
    Xbe::Header header{};
    Xbe::Certificate cert{};
    constexpr size_t cert_size = offsetof(Xbe::Certificate, bzLanKey);
    if(!boot.read(file, 0, &header, sizeof(header)) || std::memcmp(&header.dwMagic, "XBEH", 4) != 0 ||
       header.dwSizeofHeaders > boot.size || header.dwCertificateAddr < header.dwBaseAddr)
    {
        return false;
    }
    const extent headers{ boot.offset, header.dwSizeofHeaders };
    if(!headers.read(file, header.dwCertificateAddr - header.dwBaseAddr, &cert, cert_size) || cert.dwSize < cert_size)
    {
        return false;
    }
    result.name.assign(cert.wszTitleName, std::find(std::begin(cert.wszTitleName), std::end(cert.wszTitleName), L'\0'));
    result.id = cert.dwTitleId;
    result.disc = cert.dwDiskNumber;
    result.region = cert.dwGameRegion;
    result.version = cert.dwVersion;
    if(header.dwSections > 1024 || header.dwSectionHeadersAddr < header.dwBaseAddr)
    {
        return true;
    }
    std::vector<Xbe::SectionHeader> sections(header.dwSections);
    if(!sections.empty() && !headers.read(file, header.dwSectionHeadersAddr - header.dwBaseAddr, sections.data(), sections.size() * sizeof(sections[0])))
    {
        return true;
    }
    extent title, save;
    for(const auto& section : sections)
    {
        // The core's display names are clipped to eight bytes. Both image
        // section names are nine bytes plus their terminator.
        char name[10]{};
        if(section.dwSectionNameAddr < header.dwBaseAddr ||
           !headers.read(file, section.dwSectionNameAddr - header.dwBaseAddr, name, sizeof(name)) ||
           section.dwRawAddr > boot.size || section.dwSizeofRaw > boot.size - section.dwRawAddr)
        {
            continue;
        }
        const extent resource{ boot.offset + section.dwRawAddr, section.dwSizeofRaw };
        if(std::memcmp(name, "$$XTIMAGE", sizeof(name)) == 0)
        {
            title = resource;
        }
        else if(std::memcmp(name, "$$XSIMAGE", sizeof(name)) == 0)
        {
            save = resource;
        }
    }
    for(auto section : { title, save })
    {
        result.icon = decode_icon(section.contents(file, 512 * 1024));
        if(!result.icon.pixels.empty())
        {
            break;
        }
    }
    return true;
}

// Disposable local cache. Compare the full path and stamps even when two
// installations use the same title ID or map to the same cache slot.
struct cache_header
{
    std::uint32_t id, version, disc, region;
    wchar_t name[40];
    unsigned icon, width, height;
};

std::uint32_t preview_checksum(const cache_header& h, const title_preview& preview)
{
    const auto& icon = preview.icon.pixels;
    const auto& banner = preview.banner.pixels;
    return d3d::ResourceContentHash(&h, sizeof(h)) ^ d3d::ResourceContentHash(icon.data(), icon.size() * 4) ^
           d3d::ResourceContentHash(banner.data(), banner.size() * 4);
}

bool load_cache(const fs::path& path, const std::string& key, title_preview& result)
{
    std::ifstream in(path, std::ios::binary);
    std::string stored(key.size(), '\0');
    cache_header h{};
    if(!in || !xiso_read_exact(in, stored.data(), stored.size()) || stored != key ||
       !xiso_read_exact(in, &h, sizeof(h)) || h.icon > max_icon || h.width > max_banner || h.height > max_banner ||
       h.width * h.height > max_banner_pixels)
    {
        return false;
    }
    title_preview cached;
    cached.id = h.id;
    cached.version = h.version;
    cached.disc = h.disc;
    cached.region = h.region;
    cached.name.assign(h.name, std::find(std::begin(h.name), std::end(h.name), L'\0'));
    cached.icon = { h.icon, h.icon, std::vector<std::uint32_t>(h.icon * h.icon) };
    cached.banner = { h.width, h.height, std::vector<std::uint32_t>(h.width * h.height) };
    for(auto* image : { &cached.icon, &cached.banner })
    {
        if(!image->pixels.empty() && !xiso_read_exact(in, image->pixels.data(), image->pixels.size() * 4))
        {
            return false;
        }
    }
    std::uint32_t checksum = 0;
    if(!xiso_read_exact(in, &checksum, sizeof(checksum)) || checksum != preview_checksum(h, cached) || in.peek() != EOF)
    {
        return false;
    }
    result = std::move(cached);
    return true;
}

void store_cache(const fs::path& path, const std::string& key, const title_preview& result)
{
    cache_header h{ result.id, result.version, result.disc, result.region, {}, result.icon.width, result.banner.width, result.banner.height };
    std::copy(result.name.begin(), result.name.end(), h.name);
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if(ec)
    {
        return;
    }
    core::AtomicOutput out(path);
    auto* file = out.Stream();
    if(!file || fwrite(key.data(), 1, key.size(), file) != key.size() || fwrite(&h, sizeof(h), 1, file) != 1)
    {
        return;
    }
    for(const auto* image : { &result.icon, &result.banner })
    {
        if(!image->pixels.empty() && fwrite(image->pixels.data(), 4, image->pixels.size(), file) != image->pixels.size())
        {
            return;
        }
    }
    const auto checksum = preview_checksum(h, result);
    if(fwrite(&checksum, sizeof(checksum), 1, file) == 1)
    {
        (void)out.Commit();
    }
}

std::string stamp(const fs::path& path)
{
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    if(ec)
    {
        return {};
    }
    const auto modified = fs::last_write_time(path, ec);
    return ec ? std::string{} : std::to_string(size) + ":" + std::to_string(modified.time_since_epoch().count());
}
} // namespace

std::shared_ptr<const title_preview> read_title_preview(const std::string& path, const fs::path& cache) noexcept
{
    try
    {
        const auto source = fs::absolute(path);
        if(!fs::is_regular_file(source))
        {
            return {};
        }
        const bool iso = is_disc_image(path);
        const auto tbn = source.parent_path() / "default.tbn";
        std::error_code ec;
        const bool sidecar = !iso && fs::is_regular_file(tbn, ec);
        auto result = std::make_shared<title_preview>();
        fs::path slot;
        std::string key;
        if(!cache.empty())
        {
            const auto full = source.string();
            const auto index = d3d::ResourceContentHash(full.data(), full.size()) % 256;
            slot = cache / (std::to_string(index) + ".bin");
            const auto file_stamp = stamp(source);
            const auto side_stamp = sidecar ? stamp(tbn) : "";
            key = "CXBX1|" + full + "|" + file_stamp + "|" + side_stamp + "|";
            if(file_stamp.empty() || (sidecar && side_stamp.empty()))
            {
                slot.clear();
            }
            else if(load_cache(slot, key, *result))
            {
                return result;
            }
        }
        if(iso)
        {
            XisoImage image;
            extent boot, thumbnail;
            const auto identify = [&](const xiso_entry& item, const std::string&, int)
            {
                if(item.is_dir())
                {
                    return;
                }
                const extent data{ image.base_offset + item.start_sector * XISO_SECTOR_SIZE, item.file_size };
                if(_stricmp(item.name.c_str(), "default.xbe") == 0)
                {
                    boot = data;
                }
                else if(_stricmp(item.name.c_str(), "default.tbn") == 0)
                {
                    thumbnail = data;
                }
            };
            if(!xiso_open(path, image).ok || !xiso_walk_root(image, identify) || !read_xbe(image.ifs, boot, *result))
            {
                return {};
            }
            result->banner = decode_thumbnail(thumbnail.contents(image.ifs, max_encoded));
        }
        else
        {
            std::ifstream file(source, std::ios::binary);
            if(!read_xbe(file, { 0, fs::file_size(source) }, *result))
            {
                return {};
            }
            if(sidecar)
            {
                std::ifstream banner(tbn, std::ios::binary);
                result->banner = decode_thumbnail(extent{ 0, fs::file_size(tbn, ec) }.contents(banner, max_encoded));
            }
        }
        if(!slot.empty())
        {
            store_cache(slot, key, *result);
        }
        return result;
    }
    catch(...)
    {
        // Missing media or an unreadable thumbnail must never block opening a title.
        return {};
    }
}
} // namespace cxbx::frontend
