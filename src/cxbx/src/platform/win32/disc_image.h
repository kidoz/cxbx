#ifndef CXBX_DISC_IMAGE_H
#define CXBX_DISC_IMAGE_H

#include <memory>
#include <string>

namespace cxbx::platform
{
enum class disc_request
{
    open,
    attributes,
    list
};

// The launcher owns the private D: directory until the document closes.
// A guest borrows it for one process and caches files on demand.
class disc_image final
{
  public:
    explicit disc_image(const std::string& source, const std::string& directory = {});
    ~disc_image();
    disc_image(const disc_image&) = delete;
    disc_image& operator=(const disc_image&) = delete;

    std::string executable() const;
    void prepare(const std::wstring& relative, disc_request request);

  private:
    struct impl;
    std::unique_ptr<impl> state_;
};

// Guest-only bridge. Paths come from the normal guest path translator.
bool mount_disc(const char* source, const char* directory) noexcept;
bool prepare_disc_path(void* root, void* drive, const wchar_t* relative, disc_request request) noexcept;
} // namespace cxbx::platform

#endif
