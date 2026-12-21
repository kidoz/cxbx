#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace cxbx::frontend
{
struct preview_image
{
    unsigned width = 0, height = 0;
    std::vector<std::uint32_t> pixels; // top-down premultiplied BGRA
};

struct title_preview
{
    std::wstring name;
    std::uint32_t id = 0, version = 0, disc = 0, region = 0;
    preview_image icon, banner;
};

// Independent of the live session. Pass an empty directory for memory-only previews.
// Missing or invalid games return null. Artwork is optional even for a valid title.
std::shared_ptr<const title_preview> read_title_preview(const std::string& path, const std::filesystem::path& cache) noexcept;
} // namespace cxbx::frontend
