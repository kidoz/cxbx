#pragma once

#include <memory>
#include <optional>
#include <string>
#include <cstdint>

namespace cxbx::frontend
{
// Owns only the child and files created for a single launch.
class guest_process final
{
  public:
    explicit guest_process(const std::string& xbe, std::string output);
    ~guest_process();
    guest_process(const guest_process&) = delete;
    guest_process& operator=(const guest_process&) = delete;

    const std::string& executable() const;
    void start(const char (&directory)[260], const char* disc = "", std::uint32_t title_id = 0);
    std::optional<std::uint32_t> exit_code(bool wait);

  private:
    struct impl;
    std::unique_ptr<impl> state_;
};
} // namespace cxbx::frontend
