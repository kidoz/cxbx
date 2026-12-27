#include "launcher_ui.h"
#include "library_widgets.h"
#include "../launcher_session.h"
#include "../launcher_settings.h"

#include <nk/actions/action.h>
#include <nk/layout/box_layout.h>
#include <nk/platform/application.h>
#include <nk/platform/drag_drop.h>
#include <nk/platform/events.h>
#include <nk/platform/window.h>
#include <nk/platform/window_inspector.h>
#include <nk/platform/windows_interop.h>
#include <nk/render/snapshot_context.h>
#include <nk/style/theme.h>
#include <nk/widgets/about_dialog.h>
#include <nk/widgets/badge.h>
#include <nk/widgets/busy_overlay.h>
#include <nk/widgets/button.h>
#include <nk/widgets/check_box.h>
#include <nk/widgets/segmented_control.h>
#include <nk/widgets/dialog.h>
#include <nk/widgets/image_view.h>
#include <nk/widgets/info_bar.h>
#include <nk/widgets/label.h>
#include <nk/widgets/link_button.h>
#include <nk/widgets/log_view.h>
#include <nk/widgets/menu_bar.h>
#include <nk/widgets/preferences.h>
#include <nk/widgets/scroll_area.h>
#include <nk/widgets/search_field.h>
#include <nk/widgets/separator.h>
#include <nk/widgets/spinner.h>
#include <nk/widgets/status_bar.h>
#include <nk_version.h>
#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <future>
#include <iterator>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace cxbx::frontend
{
namespace
{
using namespace std::chrono_literals;
using response = nk::DialogResponse;
using item = nk::NativeMenuItem;

// UI text is UTF-8. Escapes keep it independent of the build machine's code
// page, and macros let them join adjacent string literals.
#define CXBX_ELLIPSIS "\xE2\x80\xA6"
#define CXBX_EMDASH   "\xE2\x80\x94"
constexpr float kMinimumWidth = 600.0F, kMinimumHeight = 520.0F;
constexpr int kEmblemSource = 256;

constexpr size_t kRecentEntries = 10;

// Keyboard bindings shared by the menu labels and the window's shortcut
// registry, so a shortcut is never displayed without working.
constexpr struct keyboard_binding
{
    const char* action;
    nk::KeyCode key;
    nk::Modifiers modifiers;
} kBindings[] = {
    { "open", nk::KeyCode::O, nk::Modifiers::Ctrl },
    { "close", nk::KeyCode::W, nk::Modifiers::Ctrl },
    { "save", nk::KeyCode::S, nk::Modifiers::Ctrl },
    { "save-as", nk::KeyCode::S, nk::Modifiers::Ctrl | nk::Modifiers::Shift },
    { "start", nk::KeyCode::F5, nk::Modifiers::None },
    { "toggle-log", nk::KeyCode::L, nk::Modifiers::Ctrl },
    { "find", nk::KeyCode::F, nk::Modifiers::Ctrl },
};

std::optional<nk::NativeMenuShortcut> shortcut_for(std::string_view action)
{
    for(const auto& binding : kBindings)
    {
        if(action != binding.action)
        {
            continue;
        }
        auto modifiers = nk::NativeMenuModifier::None;
        if((binding.modifiers & nk::Modifiers::Ctrl) != nk::Modifiers::None)
        {
            modifiers = modifiers | nk::NativeMenuModifier::Ctrl;
        }
        if((binding.modifiers & nk::Modifiers::Shift) != nk::Modifiers::None)
        {
            modifiers = modifiers | nk::NativeMenuModifier::Shift;
        }
        return nk::NativeMenuShortcut{ binding.key, modifiers };
    }
    return std::nullopt;
}

// NodalKit uses UTF-8. The existing XBE/converter contract uses Win32 ANSI paths.
std::wstring wide_text(const std::string& text, UINT from = CP_UTF8)
{
    if(text.empty())
    {
        return {};
    }
    const int size = static_cast<int>(text.size());
    const int count = MultiByteToWideChar(from, 0, text.c_str(), size, nullptr, 0);
    if(!count)
    {
        throw std::runtime_error("Invalid text encoding.");
    }
    std::wstring wide(count, L'\0');
    MultiByteToWideChar(from, 0, text.c_str(), size, wide.data(), count);
    return wide;
}

// Reject lossy paths instead of silently opening or overwriting a different file.
std::string transcode(const std::string& text, UINT from, UINT to)
{
    const auto wide = wide_text(text, from);
    BOOL substituted = FALSE;
    BOOL* check = to == CP_UTF8 ? nullptr : &substituted;
    const int count = WideCharToMultiByte(to, 0, wide.c_str(), -1, nullptr, 0, nullptr, check);
    if(!count || substituted)
    {
        throw std::runtime_error("This path cannot be represented by the emulator's Windows code page.");
    }
    std::string result(count, '\0');
    WideCharToMultiByte(to, 0, wide.c_str(), -1, result.data(), count, nullptr, check);
    result.pop_back();
    return result;
}
std::string utf8(const std::string& text)
{
    return transcode(text, CP_ACP, CP_UTF8);
}
std::string ansi(const std::string& text)
{
    return transcode(text, CP_UTF8, CP_ACP);
}

std::string narrow(const std::wstring& text)
{
    if(text.empty())
    {
        return {};
    }
    const int size = static_cast<int>(text.size());
    const int count = WideCharToMultiByte(CP_UTF8, 0, text.data(), size, nullptr, 0, nullptr, nullptr);
    if(!count)
    {
        throw std::runtime_error("Invalid text encoding.");
    }
    std::string result(count, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), size, result.data(), count, nullptr, nullptr);
    return result;
}

// Opens a UTF-8 URL or path with the shell association; NodalKit hands over
// UTF-8 text while ShellExecuteW expects UTF-16.
void open_external(const std::string& target)
{
    const int count = MultiByteToWideChar(CP_UTF8, 0, target.c_str(), -1, nullptr, 0);
    if(!count)
    {
        return;
    }
    std::wstring wide(count, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, target.c_str(), -1, wide.data(), count);
    ShellExecuteW(nullptr, L"open", wide.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

// Trims UTF-8 text to at most max columns and marks a cut with an ellipsis;
// a character encoded in three bytes or more counts double, because it is
// wide in most fonts. Surfaces that cannot wrap (info bars, button labels)
// stay inside the window when a title or path is long.
std::string elide(std::string_view text, size_t max)
{
    size_t count = 0, end = 0;
    while(end < text.size())
    {
        const auto lead = static_cast<unsigned char>(text[end]);
        size_t width = lead < 0x80 ? 1 : lead < 0xE0 ? 2
                                     : lead < 0xF0   ? 3
                                                     : 4;
        width = std::min(width, text.size() - end);
        if(count + (width >= 3 ? 2 : 1) > max)
        {
            return std::string(text.substr(0, end)) + CXBX_ELLIPSIS;
        }
        end += width;
        count += width >= 3 ? 2 : 1;
    }
    return std::string(text);
}

std::string file_name(const std::string& path)
{
    const auto slash = path.find_last_of("\\/");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

// Most titles ship as default.xbe, so the folder is what identifies them.
std::string recent_label(const std::string& path)
{
    const std::string name = file_name(path);
    if(_stricmp(name.c_str(), "default.xbe") != 0)
    {
        return name;
    }
    const auto end = path.find_last_of('\\');
    if(end == std::string::npos || end == 0)
    {
        return name;
    }
    const auto begin = path.find_last_of('\\', end - 1);
    return path.substr(begin == std::string::npos ? 0 : begin + 1, end - (begin == std::string::npos ? 0 : begin + 1));
}

bool is_document(const std::filesystem::path& path)
{
    const auto extension = path.extension().native();
    return _wcsicmp(extension.c_str(), L".xbe") == 0 || _wcsicmp(extension.c_str(), L".exe") == 0 ||
           _wcsicmp(extension.c_str(), L".iso") == 0 || _wcsicmp(extension.c_str(), L".xiso") == 0;
}

float metric(std::string_view name, float fallback)
{
    const auto* value = nk::Theme::active()->token(name);
    const auto* number = value ? std::get_if<float>(value) : nullptr;
    return number ? *number : fallback;
}

nk::Color token_color(std::string_view name, nk::Color fallback)
{
    const auto* value = nk::Theme::active()->token(name);
    const auto* color = value ? std::get_if<nk::Color>(value) : nullptr;
    return color ? *color : fallback;
}

// Lays a translucent tint over an opaque base and keeps the result opaque.
constexpr nk::Color over(nk::Color base, nk::Color tint, float opacity)
{
    return { base.r + (tint.r - base.r) * opacity, base.g + (tint.g - base.g) * opacity,
             base.b + (tint.b - base.b) * opacity, 1.0F };
}

std::string environment(const char* name)
{
    const DWORD size = GetEnvironmentVariableA(name, nullptr, 0);
    std::string value(size > 0 ? size : 0, '\0');
    const DWORD written = size > 0 ? GetEnvironmentVariableA(name, value.data(), size) : 0;
    if(written == 0 || written >= size)
    {
        return {};
    }
    value.pop_back();
    return value;
}

// RAII for the one function that rasterizes the launcher icon.
struct screen_dc
{
    HDC value = GetDC(nullptr);

    ~screen_dc()
    {
        if(value)
        {
            ReleaseDC(nullptr, value);
        }
    }
    screen_dc() = default;
    screen_dc(const screen_dc&) = delete;
    screen_dc& operator=(const screen_dc&) = delete;
};

struct icon_resource
{
    HICON value = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101), IMAGE_ICON,
                                                kEmblemSource, kEmblemSource, 0));

    ~icon_resource()
    {
        if(value)
        {
            DestroyIcon(value);
        }
    }
    icon_resource() = default;
    icon_resource(const icon_resource&) = delete;
    icon_resource& operator=(const icon_resource&) = delete;
};

// Rasterizes the launcher icon (resource 101) into ARGB pixels for the welcome
// page and the About dialog. An empty result hides the emblem.
std::vector<std::uint32_t> load_emblem()
{
    std::vector<std::uint32_t> pixels;
    screen_dc screen;
    icon_resource icon;
    if(!screen.value || !icon.value)
    {
        return pixels;
    }
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = kEmblemSource;
    info.bmiHeader.biHeight = -kEmblemSource; // top-down rows
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    const HBITMAP bitmap = CreateDIBSection(screen.value, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    const HDC memory = CreateCompatibleDC(screen.value);
    const HGDIOBJ previous = memory && bitmap ? SelectObject(memory, bitmap) : nullptr;
    const BOOL drawn = previous ? DrawIconEx(memory, 0, 0, icon.value, kEmblemSource, kEmblemSource, 0, nullptr, DI_NORMAL) : FALSE;
    if(previous && bitmap && drawn && bits)
    {
        pixels.resize(static_cast<size_t>(kEmblemSource) * kEmblemSource);
        memcpy(pixels.data(), bits, pixels.size() * sizeof(std::uint32_t));
    }
    if(previous)
    {
        SelectObject(memory, previous);
    }
    if(memory)
    {
        DeleteDC(memory);
    }
    if(bitmap)
    {
        DeleteObject(bitmap);
    }
    return pixels;
}

class container : public nk::Widget
{
  public:
    using nk::Widget::append_child;
    using nk::Widget::clear_children;

    // Paints the theme's window background behind the children. The toolkit
    // leaves a surface blank, so the root must do this for the gaps around the
    // bars and the page to follow dark mode and high contrast.
    void set_paints_window_background(bool paints)
    {
        paints_window_background_ = paints;
        queue_redraw();
    }

  protected:
    void snapshot(nk::SnapshotContext& ctx) const override
    {
        if(paints_window_background_)
        {
            ctx.add_color_rect(allocation(), theme_color("window-bg", nk::Color::from_rgb(248, 249, 252)));
        }
        nk::Widget::snapshot(ctx);
    }

  private:
    bool paints_window_background_ = false;
};

std::shared_ptr<container> box(nk::Orientation orientation = nk::Orientation::Vertical, float spacing = 8)
{
    auto widget = std::make_shared<container>();
    auto layout = std::make_unique<nk::BoxLayout>(orientation);
    layout->set_spacing(spacing);
    widget->set_layout_manager(std::move(layout));
    widget->set_horizontal_size_policy(nk::SizePolicy::Expanding);
    return widget;
}

// Takes the spare space of a row or column so its siblings keep their natural size.
std::shared_ptr<container> spacer()
{
    auto widget = std::make_shared<container>();
    widget->set_horizontal_size_policy(nk::SizePolicy::Expanding);
    widget->set_vertical_size_policy(nk::SizePolicy::Expanding);
    return widget;
}

// A single banner frames either the open document or the initial file actions.
class banner : public container
{
  public:
    void set_preview(preview_ptr value)
    {
        preview_ = std::move(value);
        queue_redraw();
    }

    explicit banner(const std::vector<std::uint32_t>& pixels) : emblem_(pixels)
    {
        auto layout = std::make_unique<nk::BoxLayout>(nk::Orientation::Vertical);
        layout->set_spacing(10);
        set_layout_manager(std::move(layout));
        set_horizontal_size_policy(nk::SizePolicy::Expanding);
        set_padding({ .top = 26, .right = 180, .bottom = 26, .left = 26 });
    }

    void snapshot(nk::SnapshotContext& ctx) const override
    {
        const auto a = allocation();
        ctx.push_rounded_clip(a, 22);
        const auto base = theme_color("surface-card", {});
        ctx.add_linear_gradient(a, base, theme_color("banner-end", base), nk::Orientation::Horizontal);
        const float side = std::min(140.F, a.width * 0.21F);
        const float x = a.right() - 96, y = a.y + a.height * 0.5F;
        if(const auto* icon = title_icon(preview_))
        {
            const nk::Rect frame{ x - side / 2, y - side / 2, side, side };
            ctx.add_rounded_rect({ frame.x - 4, frame.y - 4, side + 8, side + 8 }, base, 21);
            draw_art(ctx, preview_, *icon, frame, 18);
        }
        else
        {
            // Follow the six edges of the cube. Fade the contours before they
            // reach the banner text, even at the minimum window width.
            auto line = theme_color("banner-line", nk::Color{ 0, 0, 0, 0 });
            for(int i = 0; i < 6 && line.a > 0; ++i)
            {
                const float h = side * 0.56F + static_cast<float>(i * 13);
                const float w = h * 0.88F;
                ctx.add_path({ .points = { { x, y - h }, { x + w, y - h / 2 }, { x + w, y + h / 2 }, { x, y + h }, { x - w, y + h / 2 }, { x - w, y - h / 2 } },
                               .closed = true },
                             line, 1.25F);
                line.a *= 0.75F;
            }
            if(!emblem_.empty())
            {
                ctx.add_image({ x - side / 2, y - side / 2, side, side }, emblem_.data(), kEmblemSource, kEmblemSource, nk::ScaleMode::Bilinear);
            }
        }
        ctx.pop_container();
        container::snapshot(ctx);
    }

  private:
    const std::vector<std::uint32_t>& emblem_;
    preview_ptr preview_;
};

// A themed surface around one child that lays itself out. With the "card"
// class it paints the theme's card background and border; it also outlines the
// drop target, and can cap the height it reports so the surrounding box or
// dialog stays in charge of vertical space.
class surface : public nk::Widget
{
  public:
    static std::shared_ptr<surface> create(bool card = false)
    {
        auto widget = std::shared_ptr<surface>(new surface);
        if(card)
        {
            widget->add_style_class("card");
        }
        widget->set_horizontal_size_policy(nk::SizePolicy::Expanding);
        return widget;
    }

    void set_child(std::shared_ptr<nk::Widget> child)
    {
        replace_child(child_, std::move(child));
        queue_layout();
    }

    // The reported height stays inside these bounds; the child still fills
    // whatever allocation arrives.
    void set_height_limits(float minimum, float natural)
    {
        minimum_ = minimum;
        natural_ = natural;
        queue_layout();
    }

    // Reports this much more width than the child needs, and gives it all the
    // width it then receives.
    void set_width_slack(float slack)
    {
        width_slack_ = slack;
        queue_layout();
    }

    void set_highlighted(bool highlighted)
    {
        if(highlighted_ != highlighted)
        {
            highlighted_ = highlighted;
            queue_redraw();
        }
    }

    nk::SizeRequest measure(const nk::Constraints& constraints) const override
    {
        const auto request = child_ ? child_->measure_for_diagnostics(constraints) : nk::SizeRequest{};
        return { request.minimum_width, std::min(request.minimum_height, minimum_), request.natural_width + width_slack_,
                 std::min(request.natural_height, natural_) };
    }

    void allocate(const nk::Rect& allocation) override
    {
        nk::Widget::allocate(allocation);
        if(child_)
        {
            child_->allocate(allocation);
        }
    }

  protected:
    surface() = default;

    void snapshot(nk::SnapshotContext& ctx) const override
    {
        const auto bounds = allocation();
        const bool card = has_style_class("card");
        if(card || highlighted_)
        {
            const float radius = theme_number("corner-radius", 12.0F);
            ctx.add_rounded_rect(bounds,
                                 highlighted_ ? theme_color("selected-background", nk::Color::from_rgb(222, 236, 252))
                                              : theme_color("background", nk::Color::from_rgb(253, 253, 254)),
                                 radius);
            ctx.add_border(bounds,
                           highlighted_ ? theme_color("accent-color", nk::Color::from_rgb(53, 132, 228))
                                        : theme_color("border-color", nk::Color::from_rgb(224, 228, 234)),
                           highlighted_ ? 2.0F : 1.0F, radius);
        }
        nk::Widget::snapshot(ctx);
    }

  private:
    std::shared_ptr<nk::Widget> child_;
    bool highlighted_ = false;
    float minimum_ = std::numeric_limits<float>::infinity();
    float natural_ = std::numeric_limits<float>::infinity();
    float width_slack_ = 0.0F;
};

class emblem_view : public nk::ImageView
{
  public:
    emblem_view() = default;
    nk::SizeRequest measure(const nk::Constraints&) const override { return { 84, 84, 84, 84 }; }
};

// The toolkit has no minimum-size hook, so the launcher places a window
// procedure ahead of its own for WM_GETMINMAXINFO. launcher_ui owns this state
// from present() until its destructor restores the toolkit's procedure.
struct size_hook
{
    WNDPROC previous = nullptr;
    float text_scale = 1.0F;
} size_hook_state;

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    const auto result = size_hook_state.previous ? CallWindowProcW(size_hook_state.previous, window, message, wParam, lParam)
                                                 : DefWindowProcW(window, message, wParam, lParam);
    if(message == WM_GETMINMAXINFO && size_hook_state.previous)
    {
        RECT frame{}, client{};
        GetWindowRect(window, &frame);
        GetClientRect(window, &client);
        const float scale = static_cast<float>(GetDpiForWindow(window)) / 96.0F * size_hook_state.text_scale;
        auto limits = reinterpret_cast<MINMAXINFO*>(lParam);
        limits->ptMinTrackSize.x = frame.right - frame.left - client.right + static_cast<LONG>(kMinimumWidth * scale);
        limits->ptMinTrackSize.y = frame.bottom - frame.top - client.bottom + static_cast<LONG>(kMinimumHeight * scale);
    }
    return result;
}

class launcher_ui
{
  public:
    explicit launcher_ui(const char* log_file, bool smoke_test)
        : app_(nk::ApplicationConfig{ .app_id = "org.cxbx.launcher", .app_name = "CXBX" }),
          window_({ .title = "CXBX", .width = 880, .height = 660 }), smoke_test_(smoke_test)
    {
        // Keep smoke captures independent of the user's file history.
        if(smoke_test_)
        {
            session_.preferences.recent_xbe.clear();
            session_.preferences.recent_exe.clear();
        }
        actions_ = std::make_shared<nk::ActionGroup>();
        window_.set_action_group(actions_);
        root_ = build_window();
        window_.set_child(root_);
        install_theme_rules();
        build_commands();
        (void)app_.on_system_preferences_changed().connect([this](const nk::SystemPreferences& preferences)
                                                           {
            size_hook_state.text_scale = std::min(preferences.text_scale_factor, 2.0F);
            install_theme_rules(); });
        (void)app_.on_theme_selection_changed().connect([this](const auto&)
                                                        { install_theme_rules(); });
        if(smoke_test_ && !environment("CXBX_UI_SMOKE_DARK").empty())
        {
            // The whole run in the dark scheme, so every captured frame can be
            // reviewed against it as well as against the system scheme. The
            // switch must come after the handlers above, which carry the
            // launcher's theme rules over to the new theme.
            auto selection = app_.theme_selection();
            selection.color_scheme_override = nk::ColorScheme::Dark;
            app_.set_theme_selection(selection);
        }
        size_hook_state.text_scale = std::min(app_.system_preferences().text_scale_factor, 2.0F);
        window_.set_close_policy([this]
                                 {
            try { request_exit(); } catch(const std::exception& error) { report_error(error.what()); }
            return false; });
        (void)window_.on_close_requested().connect([this]
                                                   { app_.quit(); });
        window_.present();
        welcome_open_->grab_focus();
        const auto hwnd = nk::window_hwnd(window_);
        auto icon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101));
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon));
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));
        MONITORINFO monitor{ sizeof(monitor) };
        if(GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor))
        {
            const float scale = static_cast<float>(GetDpiForWindow(hwnd)) / 96.0f;
            window_.resize(std::min(880, static_cast<int>(static_cast<float>(monitor.rcWork.right - monitor.rcWork.left) / scale) - 40),
                           std::min(660, static_cast<int>(static_cast<float>(monitor.rcWork.bottom - monitor.rcWork.top) / scale) - 60));
        }
        size_hook_state.previous =
            reinterpret_cast<WNDPROC>(SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&window_proc)));
        timer_ = app_.event_loop().set_interval(50ms, [this]
                                                { tick(); }, "launcher-poll");
        refresh();
        if(log_file && *log_file)
        {
            session_.preferences.kernel_debug = 2;
            session_.preferences.kernel_log = log_file;
        }
        else if(!smoke_test_)
        {
            apply_logging();
        }
        // Output that goes to a file is meant to be read, so the log starts open.
        set_log_visible(session_.preferences.launcher_debug == 2 || session_.preferences.kernel_debug == 2);
    }

    ~launcher_ui()
    {
        app_.event_loop().cancel(timer_);
        // Restore the toolkit's window procedure before the window is torn down.
        if(size_hook_state.previous)
        {
            const auto hwnd = nk::window_hwnd(window_);
            if(IsWindow(hwnd))
            {
                (void)SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(size_hook_state.previous));
            }
            size_hook_state = {};
        }
        // The async future is destroyed before session_; its destructor joins.
    }

    int run(const char* initial_path)
    {
        if(initial_path)
        {
            smoke_document_ = initial_path;
            if(smoke_test_)
            {
                session_.preferences.recent_xbe = { R"(D:\Sample games\Sky Circuit\default.xbe)", R"(D:\Sample games\Aurora\default.xbe)" };
                session_.preferences.recent_exe = { R"(D:\Exports\Orbit.exe)" };
            }
            std::string path = initial_path;
            work(is_disc_image(path) ? "Opening Xbox ISO" : "Opening XBE", [this, path]
                 { session_.open(path); }, [this, path]
                 {
                message(std::string("Opened ") + utf8(file_name(path)));
                if(!smoke_test_) { start_emulation(true); }
                else if(!environment("CXBX_UI_SMOKE_LAUNCH").empty()) {
                    session_.preferences.generation = 2;
                    session_.preferences.trust_warning_seen = false;
                    press(nk::KeyCode::F5);
                    if(!dialog_ || !dialog_->is_presented() || busy_)
                    {
                        smoke_failed_ = true;
                        return;
                    }
                    dialog_->close(response::Accept);
                } });
        }
        if(smoke_test_)
        {
            (void)app_.event_loop().set_timeout(1500ms, [this]
                                                {
                // Exercise the real widget tree and asynchronous modal lifetime.
                if(busy_) { smoke_pending_ = true; return; }
                finish_smoke(); }, "launcher-smoke");
        }
        return app_.run();
    }

  private:
    nk::Application app_;
    nk::Window window_;
    launcher_session session_;
    std::shared_ptr<nk::ActionGroup> actions_;
    std::shared_ptr<container> root_;
    std::shared_ptr<nk::MenuBar> menu_;
    std::shared_ptr<nk::BusyOverlay> scrim_;
    std::optional<std::string> menu_recents_;
    std::vector<std::uint32_t> emblem_pixels_;
    std::shared_ptr<surface> page_, pane_;
    std::shared_ptr<nk::ScrollArea> viewport_;
    std::shared_ptr<nk::Button> welcome_open_, import_, settings_, open_, save_, start_;
    std::shared_ptr<banner> banner_;
    std::shared_ptr<title_banner> thumbnail_;
    std::shared_ptr<display_label> title_, path_;
    std::shared_ptr<nk::Label> meta_;
    std::shared_ptr<nk::Badge> modified_;
    std::shared_ptr<container> flags_;
    std::shared_ptr<nk::CheckBox> limit_, debug_;

    struct library_entry
    {
        std::string label, path, command;
        std::string type, id;
        preview_ptr preview;
    };
    using previews = std::vector<preview_ptr>;
    std::future<previews> preview_job_;
    bool previews_pending_ = false;
    std::vector<library_entry> library_;
    std::shared_ptr<nk::SearchField> filter_;
    std::shared_ptr<nk::SegmentedControl> format_, order_, view_;
    std::shared_ptr<library_grid> games_;
    std::shared_ptr<nk::Label> count_, empty_;
    // Feedback: the page's info bars, the log drawer, and the status bar.
    std::shared_ptr<container> feedback_;
    std::shared_ptr<nk::InfoBar> running_, error_;
    std::shared_ptr<nk::LinkButton> toggle_;
    std::shared_ptr<nk::Button> clear_, export_;
    std::shared_ptr<nk::Label> summary_, matches_, message_label_;
    std::shared_ptr<nk::SearchField> search_;
    std::shared_ptr<nk::LogView> log_;
    std::shared_ptr<nk::StatusBar> status_;
    std::shared_ptr<nk::Spinner> spinner_;
    std::size_t shown_lines_ = 0;
    bool log_visible_ = false, syncing_ = false;
    std::weak_ptr<nk::Theme> styled_theme_;
    std::shared_ptr<nk::Dialog> dialog_;
    // Dialogs created while another one is up, presented oldest-first when
    // the current one closes (bounded; see show_dialog).
    std::vector<std::pair<std::shared_ptr<nk::Dialog>, std::function<void(response)>>> pending_dialogs_;
    // Owner of the About window while it is presented; dialog_ tracks its
    // toolkit-owned dialog through a non-owning alias.
    std::shared_ptr<nk::AboutDialog> about_;
    std::shared_ptr<controller_settings> controller_;
    std::shared_ptr<nk::PreferencesRow> capture_row_;
    std::shared_ptr<nk::Button> capture_;
    std::chrono::steady_clock::time_point capture_deadline_{};
    nk::CallbackHandle timer_;
    std::future<std::string> job_;
    std::function<void()> completion_;
    std::string job_label_;
    std::chrono::steady_clock::time_point busy_since_{};
    bool busy_ = false, scrimmed_ = false, file_pending_ = false;
    bool smoke_test_ = false, smoke_pending_ = false, smoke_failed_ = false, smoke_drop_pending_ = false;
    size_t smoke_step_ = 0, smoke_capture_ = 0;
    nk::ThemeSelection before_dark_{};
    const char* smoke_document_ = nullptr;
    std::string tail_path_, pending_line_;
    std::uint64_t tail_offset_ = 0;

    // One action per command. Menus, buttons, and shortcuts all bind to the
    // same action, so enabled and checked state has a single owner.
    std::shared_ptr<nk::Action> action(const std::string& name)
    {
        auto result = std::make_shared<nk::Action>(name);
        const auto command = std::make_shared<const std::string>(name);
        (void)result->on_activated().connect([this, command]
                                             { dispatch(*command); });
        actions_->add(result);
        return result;
    }

    void build_commands()
    {
        for(const char* name : { "open", "close", "save", "save-as", "import", "export", "exit", "logo-import",
                                 "logo-export", "patch-memory", "patch-debug", "dump", "dump-console", "preferences",
                                 "video", "controller", "start", "toggle-log", "clear-log", "export-log", "home",
                                 "about", "find" })
        {
            (void)action(name);
        }
        for(size_t index = 0; index < kRecentEntries; ++index)
        {
            (void)action("recent-xbe-" + std::to_string(index));
            (void)action("recent-exe-" + std::to_string(index));
        }
        for(const auto& binding : kBindings)
        {
            window_.add_shortcut({ { static_cast<int>(binding.key), binding.modifiers }, binding.action });
        }
        action("patch-memory")->set_checkable(true);
        action("patch-debug")->set_checkable(true);
        action("toggle-log")->set_checkable(true);
        menu_->set_action_group(actions_);
        welcome_open_->set_action(actions_->find("open"));
        settings_->set_action(actions_->find("preferences"));
        import_->set_action(actions_->find("import"));
        open_->set_action(actions_->find("open"));
        save_->set_action(actions_->find("save"));
        start_->set_action(actions_->find("start"));
        clear_->set_action(actions_->find("clear-log"));
        export_->set_action(actions_->find("export-log"));
        // The link is a toggle, so it reaches the command through the same gate
        // as every other entry point.
        (void)toggle_->on_activated().connect([this](std::string_view)
                                              { dispatch("toggle-log"); });
        (void)limit_->on_toggled().connect([this](bool)
                                           {
            if(!syncing_)
            {
                dispatch("patch-memory");
                refresh();
            } });
        (void)debug_->on_toggled().connect([this](bool)
                                           {
            if(!syncing_)
            {
                dispatch("patch-debug");
                refresh();
            } });
    }

    std::shared_ptr<container> build_window()
    {
        auto root = box(nk::Orientation::Vertical, 0);
        root->set_vertical_size_policy(nk::SizePolicy::Expanding);
        root->set_paints_window_background(true);
        menu_ = nk::MenuBar::create();
        root->append_child(menu_);

        // In-window notices sit between the menu and the page, each hidden
        // until it has something to say. They span the page, so each reads as
        // a band under the menu rather than a floating tag.
        const float page = metric("padding-page", 28.0F);
        const nk::Insets inset{ .top = 12, .right = page, .bottom = 0, .left = page };
        feedback_ = box(nk::Orientation::Vertical, 8);
        running_ = nk::InfoBar::create("Emulation is running in its own window. Close that window to stop.", nk::InfoBarSeverity::Info);
        running_->add_style_class("cxbx-info");
        running_->set_closable(false);
        running_->set_margin(inset);
        running_->set_horizontal_size_policy(nk::SizePolicy::Expanding);
        running_->set_visible(false);
        feedback_->append_child(running_);
        error_ = nk::InfoBar::create({}, nk::InfoBarSeverity::Error);
        error_->add_style_class("cxbx-error");
        error_->set_margin(inset);
        error_->set_horizontal_size_policy(nk::SizePolicy::Expanding);
        error_->set_visible(false);
        (void)error_->on_dismissed().connect([this]
                                             { error_->set_visible(false); });
        feedback_->append_child(error_);
        root->append_child(feedback_);

        auto stage = box(nk::Orientation::Vertical, 18);
        stage->set_padding({ .top = 16, .right = page, .bottom = 12, .left = page });
        build_toolbar(*stage);
        build_banner(*stage);
        build_library(*stage);
        viewport_ = nk::ScrollArea::create();
        viewport_->set_h_scroll_policy(nk::ScrollPolicy::Never);
        viewport_->set_content(stage);
        page_ = surface::create();
        page_->set_height_limits(100, 320);
        page_->set_child(viewport_);
        scrim_ = nk::BusyOverlay::create();
        // The overlay, not the page, is the box's child: it must claim the
        // spare height for the page underneath it.
        scrim_->set_horizontal_size_policy(nk::SizePolicy::Expanding);
        scrim_->set_vertical_size_policy(nk::SizePolicy::Expanding);
        scrim_->set_vertical_stretch(3);
        scrim_->set_child(page_);
        root->append_child(scrim_);

        build_log_pane(page);
        root->append_child(pane_);

        // The status bar closes the window: the last message (with a spinner
        // while work is in flight), the link that opens the log drawer, and
        // the launcher's state at the trailing edge.
        status_ = nk::StatusBar::create();
        status_->set_segments({ "", "" });
        status_->set_margin(nk::Insets{ .top = 12, .right = page, .bottom = 12, .left = page });
        auto message = box(nk::Orientation::Horizontal, 6);
        message->set_horizontal_size_policy(nk::SizePolicy::Preferred);
        spinner_ = nk::Spinner::create();
        spinner_->set_diameter(14);
        spinner_->set_visible(false);
        message_label_ = nk::Label::create("Ready");
        message->append_child(spinner_);
        message->append_child(message_label_);
        status_->set_segment_widget(0, message);
        toggle_ = nk::LinkButton::create("Log");
        toggle_->set_tooltip("Show or hide the launcher and kernel log (Ctrl+L)");
        status_->set_segment_widget(1, toggle_);
        root->append_child(status_);

        // A document dropped anywhere on the window opens; the event bubbles
        // from the widget under the pointer up to here.
        const auto accepts = [this](const nk::DragDropEvent& event)
        {
            return event.payload && event.payload->has_files() && event.payload->files.size() == 1 &&
                   is_document(event.payload->files.front()) && !busy_ && !session_.running() && !file_pending_ && !dialog_;
        };
        const auto hover = [this, accepts](nk::DragDropEvent& event)
        {
            page_->set_highlighted(accepts(event));
            if(accepts(event))
            {
                event.accept();
            }
            else
            {
                event.reject();
            }
        };
        (void)root->on_drag_enter().connect(hover);
        (void)root->on_drag_motion().connect(hover);
        (void)root->on_drag_leave().connect([this](nk::DragDropEvent&)
                                            { page_->set_highlighted(false); });
        (void)root->on_drop().connect([this, accepts](nk::DragDropEvent& event)
                                      {
            page_->set_highlighted(false);
            if(!accepts(event))
            {
                event.reject();
                return;
            }
            event.accept();
            try
            {
                const auto& dropped = event.payload->files.front();
                // The session's contract is Windows ANSI paths: refuse one
                // that would change on the way instead of opening another file.
                open_document(ansi(narrow(dropped.native())), _wcsicmp(dropped.extension().native().c_str(), L".exe") == 0);
            }
            catch(const std::exception& error) { report_error(error.what()); } });
        return root;
    }

    std::shared_ptr<nk::SegmentedControl> selector(std::vector<std::string> labels, const char* name)
    {
        auto control = nk::SegmentedControl::create();
        control->set_segments(std::move(labels));
        control->set_vertical_size_policy(nk::SizePolicy::Expanding);
        control->ensure_accessible().set_name(name);
        control->set_tooltip(name);
        (void)control->on_selection_changed().connect([this](int)
                                                      { show_library(); });
        return control;
    }

    void build_toolbar(container& stage)
    {
        auto bar = box(nk::Orientation::Horizontal, 12);
        auto brand = std::make_shared<display_label>("CXBX", 22, nk::FontWeight::Black);
        brand->set_horizontal_size_policy(nk::SizePolicy::Fixed);
        brand->set_vertical_size_policy(nk::SizePolicy::Expanding);
        bar->append_child(brand);
        filter_ = nk::SearchField::create("Search library");
        filter_->set_tooltip("Search by title, ID or path (Ctrl+F)");
        filter_->add_style_class("library-search");
        filter_->set_horizontal_size_policy(nk::SizePolicy::Expanding);
        (void)filter_->on_text_changed().connect([this](std::string_view)
                                                 { show_library(); });
        (void)filter_->on_search().connect([this](std::string_view)
                                           {
            if(!games_->children().empty())
            {
                games_->children().front()->grab_focus();
            } });
        bar->append_child(filter_);
        format_ = selector({ "All", "XBE", "ISO", "EXE" }, "Filter by file type");
        bar->append_child(format_);
        settings_ = nk::Button::create("Preferences");
        settings_->add_style_class("toolbar-action");
        bar->append_child(settings_);
        stage.append_child(bar);
    }

    void build_banner(container& stage)
    {
        emblem_pixels_ = load_emblem();
        auto body = std::make_shared<banner>(emblem_pixels_);
        banner_ = body;
        auto heading = box(nk::Orientation::Horizontal, 10);
        auto platform = nk::Badge::create("XBOX");
        platform->add_style_class("platform");
        heading->append_child(platform);
        meta_ = nk::Label::create();
        meta_->add_style_class("muted");
        heading->append_child(meta_);
        modified_ = nk::Badge::create("Modified");
        modified_->set_conveys_status(true);
        modified_->set_tooltip("The XBE has unsaved changes.");
        heading->append_child(modified_);
        body->append_child(heading);

        title_ = std::make_shared<display_label>("", 30);
        body->append_child(title_);
        path_ = std::make_shared<display_label>("", 13.5F, nk::FontWeight::Regular);
        path_->add_style_class("muted");
        body->append_child(path_);

        thumbnail_ = std::make_shared<title_banner>();
        body->append_child(thumbnail_);

        flags_ = box(nk::Orientation::Horizontal, 18);
        limit_ = nk::CheckBox::create("Limit memory to 64 MB");
        limit_->set_tooltip("Store the flag that caps the title at 64 MB of Xbox RAM.");
        debug_ = nk::CheckBox::create("Debug build");
        debug_->set_tooltip("Store the debug entry-point signature instead of the retail one.");
        flags_->append_child(limit_);
        flags_->append_child(debug_);
        body->append_child(flags_);

        auto actions = box(nk::Orientation::Horizontal, 10);
        actions->set_margin(nk::Insets{ .top = 8 });
        welcome_open_ = nk::Button::create("Open game" CXBX_ELLIPSIS);
        welcome_open_->add_style_class("suggested");
        welcome_open_->set_tooltip("Open an XBE or Xbox ISO (Ctrl+O)");
        import_ = nk::Button::create("Import EXE" CXBX_ELLIPSIS);
        open_ = nk::Button::create("Open game" CXBX_ELLIPSIS);
        open_->set_tooltip("Open another XBE or Xbox ISO (Ctrl+O)");
        save_ = nk::Button::create("Save");
        save_->set_tooltip("Save changes to an XBE (Ctrl+S)");
        start_ = nk::Button::create("Play");
        start_->add_style_class("suggested");
        start_->set_tooltip("Start emulation (F5)");
        for(const auto& button : { welcome_open_, import_, start_, save_, open_ })
        {
            button->add_style_class("banner-action");
            actions->append_child(button);
        }
        body->append_child(actions);
        stage.append_child(body);
    }

    void build_library(container& stage)
    {
        auto header = box(nk::Orientation::Horizontal, 10);
        auto heading = std::make_shared<display_label>("Library", 21);
        heading->set_horizontal_size_policy(nk::SizePolicy::Fixed);
        heading->set_vertical_size_policy(nk::SizePolicy::Expanding);
        header->append_child(heading);
        count_ = nk::Label::create();
        count_->add_style_class("muted");
        count_->set_vertical_size_policy(nk::SizePolicy::Expanding);
        header->append_child(count_);
        header->append_child(spacer());
        order_ = selector({ "Recent", "A-Z" }, "Sort by recent files or name");
        view_ = selector({ "Grid", "List" }, "Library view");
        header->append_child(order_);
        header->append_child(view_);
        stage.append_child(header);
        games_ = std::make_shared<library_grid>();
        games_->set_horizontal_size_policy(nk::SizePolicy::Expanding);
        stage.append_child(games_);
        empty_ = nk::Label::create();
        empty_->add_style_class("muted");
        empty_->set_h_align(nk::HAlign::Center);
        empty_->set_horizontal_size_policy(nk::SizePolicy::Expanding);
        empty_->set_margin({ .top = 26 });
        stage.append_child(empty_);
    }

    void build_log_pane(float page)
    {
        // The pane reports a modest natural height so the page keeps its share
        // of spare space; it still grows with the window.
        pane_ = surface::create(true);
        pane_->set_height_limits(80.0F, 120.0F);
        pane_->set_vertical_size_policy(nk::SizePolicy::Expanding);
        pane_->set_vertical_stretch(2);
        pane_->set_margin(nk::Insets{ .top = 8, .right = page, .bottom = 0, .left = page });
        pane_->set_visible(false);
        auto body = box(nk::Orientation::Vertical, 8);
        body->set_padding(nk::Insets::uniform(8));
        auto tools = box(nk::Orientation::Horizontal, 8);
        summary_ = nk::Label::create();
        summary_->add_style_class("muted");
        matches_ = nk::Label::create();
        matches_->add_style_class("muted");
        search_ = nk::SearchField::create("Search log");
        search_->set_tooltip("Highlight matching lines; Enter steps through them");
        clear_ = nk::Button::create("Clear");
        clear_->add_style_class("flat");
        clear_->set_tooltip("Remove every line from the view");
        export_ = nk::Button::create("Export" CXBX_ELLIPSIS);
        export_->add_style_class("flat");
        export_->set_tooltip("Write the visible log to a text file");
        tools->append_child(summary_);
        tools->append_child(spacer());
        tools->append_child(matches_);
        tools->append_child(search_);
        tools->append_child(clear_);
        tools->append_child(export_);
        body->append_child(tools);
        log_ = nk::LogView::create();
        log_->add_style_class("cxbx-log");
        log_->set_max_lines(4000);
        log_->set_vertical_size_policy(nk::SizePolicy::Expanding);
        body->append_child(log_);
        pane_->set_child(body);

        (void)search_->on_text_changed().connect([this](std::string_view query)
                                                 { search_log(query); });
        (void)search_->on_search().connect([this](std::string_view)
                                           { log_->next_match(); });
    }

    void search_log(std::string_view query)
    {
        log_->search(query);
        const auto count = log_->matches().size();
        matches_->set_text(query.empty() ? "" : count == 0 ? "No matches"
                                                           : std::to_string(count) + (count == 1 ? " match" : " matches"));
    }

    static void install_palette(nk::Theme& theme, bool dark)
    {
        // The four colors of docs/branding/cxbx-icon.svg. Use dark ink on
        // bright fills, and deeper shades for small text on light surfaces.
        constexpr auto navy = nk::Color::from_rgb(16, 23, 50);
        constexpr auto lime = nk::Color::from_rgb(189, 255, 55);
        constexpr auto mint = nk::Color::from_rgb(50, 239, 182);
        constexpr auto blue = nk::Color::from_rgb(91, 155, 255);
        constexpr auto white = nk::Color::from_rgb(246, 249, 255);

        const auto window = dark ? nk::Color::from_rgb(10, 16, 35) : white;
        const auto card = dark ? nk::Color::from_rgb(22, 32, 60) : nk::Color::from_rgb(255, 255, 255);
        const auto ink = dark ? white : navy;
        const auto accent = dark ? mint : nk::Color::from_rgb(23, 80, 167);
        const auto selection = over(card, blue, dark ? 0.24F : 0.16F);
        theme.set_token("window-bg", window);
        theme.set_token("layer-command-bg", card);
        theme.set_token("layer-status-bg", window);
        theme.set_token("surface-card", card);
        theme.set_token("surface-panel", over(window, ink, 0.05F));
        theme.set_token("surface-raised", dark ? over(card, blue, 0.08F) : card);
        theme.set_token("surface-field", card);
        theme.set_token("surface-hover", over(card, blue, 0.14F));
        theme.set_token("surface-pressed", selection);
        theme.set_token("border-subtle", over(card, ink, 0.14F));
        theme.set_token("border-field", over(card, ink, 0.24F));
        theme.set_token("border-strong", over(card, ink, 0.38F));
        theme.set_token("text-primary", ink);
        theme.set_token("text-secondary", over(ink, card, 0.32F));
        theme.set_token("text-disabled", over(ink, card, 0.48F));
        theme.set_token("focus-ring", dark ? blue : accent);
        theme.set_token("accent", accent);
        theme.set_token("accent-bg", dark ? lime : navy);
        theme.set_token("accent-contrast", dark ? navy : white);
        theme.set_token("accent-hover", dark ? over(lime, mint, 0.32F) : over(navy, blue, 0.26F));
        theme.set_token("accent-pressed", dark ? mint : over(navy, blue, 0.42F));
        theme.set_token("accent-soft", selection);
        theme.set_token("banner-end", over(card, blue, dark ? 0.31F : 0.23F));
        theme.set_token("banner-line", nk::Color{ blue.r, blue.g, blue.b, dark ? 0.60F : 0.54F });
        theme.set_token("disc-xbe", over(card, mint, 0.62F));
        theme.set_token("disc-iso", over(card, blue, 0.72F));
        theme.set_token("disc-exe", over(card, lime, 0.60F));
        theme.add_rule({ { .classes = { "badge", "platform" } }, { { "background", mint }, { "text-color", navy } } });
        theme.add_rule({ { .classes = { "segmented-control" } },
                         { { "selected-background", selection }, { "selected-border-color", over(card, blue, 0.55F) } } });
        if(!dark)
        {
            theme.add_rule({ { .classes = { "button", "banner-action", "suggested" } }, { { "text-color", lime } } });
        }
        theme.add_rule({ { .classes = { "button", "banner-action", "suggested" }, .pseudo_state = nk::StateFlags::Disabled },
                         { { "text-color", std::string("text-disabled") }, { "background", std::string("surface-panel") }, { "border-color", std::string("border-subtle") } } });
    }

    void install_theme_rules()
    {
        // NodalKit 0.2.0's log view falls back to a dark background even under
        // the light Windows theme. Use the theme's matching view/text pair.
        auto theme = nk::Theme::active();
        if(styled_theme_.lock() == theme)
        {
            return;
        }
        styled_theme_ = theme;
        const auto scheme = nk::resolve_theme_selection(app_.theme_selection(), app_.system_preferences());
        if(!scheme.high_contrast)
        {
            install_palette(*theme, scheme.color_scheme == nk::ColorScheme::Dark);
        }
        theme->add_rule({ { .classes = { "button", "banner-action" } },
                          { { "corner-radius", 20.F }, { "min-height", 40.F }, { "min-width", 104.F } } });
        theme->add_rule({ { .classes = { "segmented-control" } },
                          { { "min-segment-width", 46.F }, { "padding-x", 9.F }, { "corner-radius", 16.F }, { "selection-radius", 13.F } } });
        theme->add_rule({ { .classes = { "search-field", "library-search" } }, { { "min-width", 145.F }, { "corner-radius", 18.F } } });
        theme->add_rule({ { .classes = { "button", "toolbar-action" } }, { { "corner-radius", 18.F }, { "min-height", 36.F } } });
        theme->add_rule({ { .classes = { "cxbx-log" } },
                          { { "view-background", std::string("view-bg") }, { "text-color", std::string("text-primary") } } });
        // The emblem carries its own artwork; the image view's frame would
        // only add a second border around it.
        const nk::Color transparent{ .r = 0, .g = 0, .b = 0, .a = 0 };
        theme->add_rule({ { .classes = { "image-view", "cxbx-emblem" } },
                          { { "background", transparent }, { "border-color", transparent } } });
        // NodalKit 0.7.1 fills an info bar with fixed pale colors, one per
        // severity, and its themes carry no severity token to replace them: the
        // fill stays pale under the dark scheme while the text follows the
        // theme. Tint the window background instead, as Windows tints a notice,
        // so each fill and its text come from the same theme. The toolkit has
        // no red to borrow for a failure, so that one hue is stated here.
        const auto window = token_color("window-bg", nk::Color::from_rgb(248, 249, 252));
        const auto notice = [&](const char* severity, nk::Color tint)
        {
            const auto fill = over(window, tint, 0.14F);
            theme->add_rule({ { .classes = { "info-bar", severity } },
                              { { "background", fill }, { "border-color", over(fill, tint, 0.40F) } } });
        };
        notice("cxbx-info", token_color("accent", nk::Color::from_rgb(53, 132, 228)));
        notice("cxbx-error", nk::Color::from_rgb(232, 72, 72));
        running_->queue_redraw();
        error_->queue_redraw();
        log_->queue_redraw();
        page_->queue_redraw();
    }

    // Snapshot the paths on the UI thread. Filtering and sorting never touch
    // session state, even if a file operation owns it on a worker thread.
    void rebuild_recents()
    {
        library_.clear();
        for(bool exe : { false, true })
        {
            const auto& paths = exe ? session_.preferences.recent_exe : session_.preferences.recent_xbe;
            for(size_t index = 0; index < paths.size(); ++index)
            {
                const auto type = exe ? "EXE" : is_disc_image(paths[index]) ? "ISO"
                                                                            : "XBE";
                const auto action = (exe ? "recent-exe-" : "recent-xbe-") + std::to_string(index);
                library_.push_back({ utf8(recent_label(paths[index])), utf8(paths[index]), action, type, {}, {} });
            }
        }
        previews_pending_ = true;
        poll_previews();
        show_library();
    }

    // Only the worker touches media or cache files. It owns a copy of the
    // paths. If history changes in flight, drop that batch before publishing.
    void poll_previews()
    {
        if(preview_job_.valid())
        {
            if(preview_job_.wait_for(0ms) != std::future_status::ready)
            {
                return;
            }
            auto results = preview_job_.get();
            if(!previews_pending_)
            {
                for(size_t i = 0; i < results.size(); ++i)
                {
                    if(!results[i])
                    {
                        continue;
                    }
                    auto& entry = library_[i];
                    entry.preview = std::move(results[i]);
                    if(!entry.preview->name.empty())
                    {
                        entry.label = narrow(entry.preview->name);
                    }
                    char id[9];
                    snprintf(id, sizeof(id), "%08X", static_cast<unsigned>(entry.preview->id));
                    entry.id = id;
                }
                show_library();
                show_artwork();
            }
        }
        if(previews_pending_)
        {
            previews_pending_ = false;
            auto paths = session_.preferences.recent_xbe;
            if(paths.empty())
            {
                return;
            }
            if(smoke_test_)
            {
                paths.resize(1); // The other smoke entries are fictitious.
            }
            preview_job_ = std::async(std::launch::async, scan_library, std::move(paths), smoke_test_);
        }
    }

    static previews scan_library(std::vector<std::string> paths, bool smoke)
    {
        std::filesystem::path cache;
        wchar_t local[MAX_PATH]{};
        const auto count = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
        if(!smoke && count && count < MAX_PATH)
        {
            cache = std::filesystem::path(local) / "CXBX" / "Artwork";
        }
        previews results;
        for(const auto& path : paths)
        {
            results.emplace_back(read_title_preview(path, cache));
        }
        return results;
    }

    void show_artwork()
    {
        preview_ptr preview;
        const auto path = utf8(session_.path());
        for(const auto& entry : library_)
        {
            if(entry.path == path)
            {
                preview = entry.preview;
                break;
            }
        }
        banner_->set_preview(preview);
        thumbnail_->set_preview(preview);
        if(preview && !preview->name.empty())
        {
            const auto title = narrow(preview->name);
            title_->set_text(title);
            title_->set_tooltip(title);
        }
        std::string details;
        if(preview)
        {
            char text[96];
            snprintf(text, sizeof(text), "Version %u    Disc %u    Region mask %08X",
                     static_cast<unsigned>(preview->version), static_cast<unsigned>(preview->disc), static_cast<unsigned>(preview->region));
            details = text;
        }
        meta_->set_tooltip(details);
    }

    void show_library()
    {
        std::vector<const library_entry*> matches;
        const auto query = wide_text(std::string(filter_->text()));
        const auto format = format_->selected_text();
        for(const auto& entry : library_)
        {
            if(format_->selected_index() != 0 && entry.type != format)
            {
                continue;
            }
            if(!query.empty())
            {
                const auto path = wide_text(entry.path + "\n" + entry.label + "\n" + entry.id);
                if(FindNLSStringEx(LOCALE_NAME_USER_DEFAULT, FIND_FROMSTART | NORM_IGNORECASE, path.c_str(), -1,
                                   query.c_str(), -1, nullptr, nullptr, nullptr, 0) < 0)
                {
                    continue;
                }
            }
            matches.push_back(&entry);
        }
        if(order_->selected_index() == 1)
        {
            std::stable_sort(matches.begin(), matches.end(), [](const auto* a, const auto* b)
                             { return CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE, wide_text(a->label).c_str(), -1,
                                                      wide_text(b->label).c_str(), -1, nullptr, nullptr, 0) == CSTR_LESS_THAN; });
        }
        const bool list = view_->selected_index() == 1;
        games_->clear_children();
        games_->set_list(list);
        for(const auto* entry : matches)
        {
            auto tile = std::make_shared<library_tile>(entry->label, entry->path, entry->type, list, entry->preview, entry->id);
            tile->set_action(actions_->find(entry->command));
            games_->append_child(tile);
        }
        games_->set_visible(!matches.empty());
        count_->set_text(std::to_string(matches.size()) + (matches.size() == 1 ? " file" : " files"));
        empty_->set_visible(matches.empty());
        empty_->set_text(library_.empty() ? "Your recently opened XBE, ISO and EXE files will appear here."
                                          : "No files match. Try another search or select All.");
        viewport_->scroll_to(0, 0);
    }

    void rebuild_menu()
    {
        const auto command = [](const char* label, const char* id)
        {
            return item::action(label, id, shortcut_for(id));
        };
        const auto recent = [](const char* prefix, const std::vector<std::string>& paths)
        {
            std::vector<item> items;
            if(paths.empty())
            {
                auto empty = item::action("No recent files", {});
                empty.enabled = false;
                items.push_back(std::move(empty));
            }
            for(size_t index = 0; index < paths.size(); ++index)
            {
                items.push_back(item::action(utf8(paths[index]), prefix + std::to_string(index)));
            }
            return items;
        };
        menu_->clear();
        menu_->add_menu({ "File",
                          { command("Open game" CXBX_ELLIPSIS, "open"),
                            item::submenu("Recent XBE and ISO files", recent("recent-xbe-", session_.preferences.recent_xbe)),
                            item::submenu("Recent EXE files", recent("recent-exe-", session_.preferences.recent_exe)),
                            item::make_separator(),
                            command("Close XBE", "close"),
                            command("Save XBE", "save"),
                            command("Save XBE as" CXBX_ELLIPSIS, "save-as"),
                            item::make_separator(),
                            command("Import EXE" CXBX_ELLIPSIS, "import"),
                            command("Export EXE" CXBX_ELLIPSIS, "export"),
                            item::make_separator(),
                            command("Exit", "exit") } });
        // Menu items are greyed by their action, so enabled state is set once
        // in sync_actions() rather than on each item here.
        menu_->add_menu({ "XBE",
                          { command("Import logo" CXBX_ELLIPSIS, "logo-import"),
                            command("Export logo" CXBX_ELLIPSIS, "logo-export"),
                            item::make_separator(),
                            command("Limit memory to 64 MB", "patch-memory"),
                            command("Debug build", "patch-debug"),
                            item::make_separator(),
                            command("Dump XBE information" CXBX_ELLIPSIS, "dump"),
                            command("Dump information to debug output", "dump-console") } });
        menu_->add_menu({ "Settings",
                          { command("General" CXBX_ELLIPSIS, "preferences"), command("Video" CXBX_ELLIPSIS, "video"),
                            command("Controller" CXBX_ELLIPSIS, "controller") } });
        menu_->add_menu({ "Emulation", { command("Play", "start") } });
        menu_->add_menu({ "View",
                          { command("Search library", "find"), command("Log", "toggle-log"), command("Clear log", "clear-log"),
                            command("Export log" CXBX_ELLIPSIS, "export-log") } });
        menu_->add_menu({ "Help", { command("Project home", "home"), command("About CXBX", "about") } });
    }

    void refresh()
    {
        const bool available = !busy_ && !session_.running();
        const bool document = available && session_.loaded();
        const bool loaded = session_.loaded();
        const auto info = session_.info();
        welcome_open_->set_visible(!loaded);
        import_->set_visible(!loaded);
        open_->set_visible(loaded);
        start_->set_visible(loaded);
        flags_->set_visible(loaded);
        modified_->set_visible(session_.dirty());
        if(!loaded)
        {
            title_->set_text(session_.preferences.recent_xbe.empty() && session_.preferences.recent_exe.empty() ? "Welcome to CXBX" : "Choose a game");
            title_->set_tooltip({});
            meta_->set_text("Original Xbox emulator");
            path_->set_text("Open an XBE or Xbox ISO, or drop it here.");
            path_->set_tooltip({});
        }
        running_->set_visible(session_.running());
        std::string name = "Untitled XBE";
        if(loaded)
        {
            const auto file = file_name(session_.path());
            if(!file.empty())
            {
                name = file;
            }
            if(!info.title.empty())
            {
                name = info.title;
            }
            title_->set_text(utf8(name));
            title_->set_tooltip(utf8(name));
            char identifier[32];
            snprintf(identifier, sizeof(identifier), "Title ID %08X", static_cast<unsigned>(info.title_id));
            meta_->set_text(session_.disc() ? std::string("ISO  /  ") + identifier : identifier);
            save_->set_label(session_.disc() ? "Save as" CXBX_ELLIPSIS : "Save");
            save_->set_tooltip(session_.disc() ? "Save a separate XBE and switch to its folder. The ISO stays unchanged."
                                               : "Save changes to the XBE (Ctrl+S)");
            syncing_ = true;
            limit_->set_checked(info.limited_memory);
            debug_->set_checked(info.debug);
            syncing_ = false;
            limit_->set_sensitive(document);
            debug_->set_sensitive(document);
            path_->set_text(utf8(session_.path().empty() ? "Imported from an EXE; not saved yet" : session_.path()));
            path_->set_tooltip(utf8(session_.path()));
        }
        save_->set_visible(session_.dirty());
        window_.set_title(loaded ? "CXBX " CXBX_EMDASH " " + utf8(name) + (session_.dirty() ? " *" : "") : "CXBX");

        // The menu and the library only change when the recent lists do,
        // so a refresh never dismisses a menu the user has open.
        std::string recents;
        for(const auto* list : { &session_.preferences.recent_xbe, &session_.preferences.recent_exe })
        {
            for(const auto& path : *list)
            {
                recents += path;
                recents += '\n';
            }
        }
        if(recents != menu_recents_)
        {
            menu_recents_ = recents;
            rebuild_menu();
            rebuild_recents();
        }
        show_artwork();
        sync_actions(available, document, info);
        sync_log();
        sync_status();
    }

    void sync_actions(bool available, bool document, const launcher_title_info& info)
    {
        const auto enable = [this](const std::string& name, bool enabled)
        {
            if(const auto found = actions_->find(name))
            {
                found->set_enabled(enabled);
            }
        };
        for(const char* name : { "open", "import", "video", "controller", "preferences" })
        {
            enable(name, available);
        }
        for(const char* name : { "close", "save", "save-as", "export", "logo-import", "logo-export", "patch-memory",
                                 "patch-debug", "dump", "dump-console", "start" })
        {
            enable(name, document);
        }
        for(size_t index = 0; index < kRecentEntries; ++index)
        {
            enable("recent-xbe-" + std::to_string(index), available && index < session_.preferences.recent_xbe.size());
            enable("recent-exe-" + std::to_string(index), available && index < session_.preferences.recent_exe.size());
        }
        const auto check = [this](const char* name, bool checked)
        {
            if(const auto found = actions_->find(name))
            {
                found->set_checked(checked);
            }
        };
        check("patch-memory", info.limited_memory);
        check("patch-debug", info.debug);
        check("toggle-log", log_visible_);
    }

    void sync_log()
    {
        if(shown_lines_ != log_->line_count())
        {
            shown_lines_ = log_->line_count();
            summary_->set_text(shown_lines_ == 0 ? "No output yet" : std::to_string(shown_lines_) + (shown_lines_ == 1 ? " line" : " lines"));
        }
        toggle_->set_label(log_visible_ ? "Hide log" : "Log");
    }

    void set_log_visible(bool visible)
    {
        if(log_visible_ == visible)
        {
            return;
        }
        log_visible_ = visible;
        pane_->set_visible(visible);
        // An error opens the drawer between two refreshes, so the drawer keeps
        // the menu's check mark current itself.
        if(const auto found = actions_->find("toggle-log"))
        {
            found->set_checked(visible);
        }
        sync_log();
    }

    void sync_status()
    {
        // Trailing status-bar text: the persistent launcher state behind the
        // transient messages.
        status_->set_trailing(session_.running() ? "Emulation running" : "");
        spinner_->set_visible(busy_);
        spinner_->set_spinning(busy_);
    }

    void message(std::string_view text, nk::LogSeverity severity = nk::LogSeverity::Normal)
    {
        log_->append_line(text, severity);
        message_label_->set_text(std::string(text));
    }

    void report_error(const std::string& text)
    {
        smoke_failed_ = true;
        const auto details = utf8(text);
        message(details, nk::LogSeverity::Error);
        // A failure is worth seeing in context: open the log beside the notice.
        set_log_visible(true);
        error_->set_message(elide(details, 72));
        error_->set_tooltip(details);
        error_->set_visible(true);
    }

    void show_dialog(std::shared_ptr<nk::Dialog> dialog, std::function<void(response)> callback = {})
    {
        if(dialog_)
        {
            // A dialog is already up: queue this one instead of dropping it,
            // so an error raised while a dialog is presented still surfaces
            // when the current one closes. Bounded to keep a pathological
            // error loop from growing without limit.
            if(pending_dialogs_.size() >= 4)
            {
                message("Too many pending dialogs; dropping the oldest.");
                pending_dialogs_.erase(pending_dialogs_.begin());
            }
            pending_dialogs_.emplace_back(std::move(dialog), std::move(callback));
            return;
        }
        dialog_ = std::move(dialog);
        (void)dialog_->on_response().connect([this, callback](response result)
                                             {
            // Keep the sender alive until its synchronous signal dispatch finishes.
            (void)app_.event_loop().post([this, callback, result] {
                dialog_.reset();
                if(callback) {
                    try { callback(result); } catch(const std::exception& error) { report_error(error.what()); }
                }
                present_pending_dialog();
            }, "launcher-dialog-response"); });
        dialog_->present(window_);
    }

    void present_pending_dialog()
    {
        if(dialog_ || pending_dialogs_.empty())
        {
            return;
        }
        auto [dialog, callback] = std::move(pending_dialogs_.front());
        pending_dialogs_.erase(pending_dialogs_.begin());
        show_dialog(std::move(dialog), std::move(callback));
    }

    void work(std::string label, std::function<void()> operation, std::function<void()> completion = {})
    {
        if(busy_)
        {
            return;
        }
        job_label_ = std::move(label);
        message(job_label_ + "...");
        busy_ = true;
        busy_since_ = std::chrono::steady_clock::now();
        completion_ = std::move(completion);
        refresh();
        try
        {
            job_ = std::async(std::launch::async, [operation = std::move(operation)]
                              {
            try { operation(); return std::string{}; }
            catch(const std::exception& error) { return std::string(error.what()); }
            catch(...) { return std::string("Unexpected launcher operation failure."); } });
        }
        catch(...)
        {
            busy_ = false;
            completion_ = {};
            refresh();
            throw;
        }
    }

    void choose(bool saving, const std::string& title, const std::string& extension,
                std::function<void(std::string)> callback, std::string suggestion = {})
    {
        if(file_pending_)
        {
            return;
        }
        file_pending_ = true;
        // NodalKit owns this callback until the async dialog completes; the
        // analyzer cannot follow the std::function capture into that API.
        // NOLINTNEXTLINE(clang-analyzer-cplusplus.NewDeleteLeaks)
        auto done = [this, callback](nk::FileDialogResult result)
        {
            file_pending_ = false;
            if(result)
            {
                try
                {
                    callback(ansi(*result));
                }
                catch(const std::exception& error)
                {
                    report_error(error.what());
                }
            }
            else if(result.error() != nk::FileDialogError::Cancelled)
            {
                report_error("The file dialog could not be opened.");
            }
        };
        // A synchronous throw (path transcoding, toolkit refusal) must not
        // leave file_pending_ latched: dispatch and window close would veto
        // everything from then on.
        try
        {
            if(saving)
            {
                app_.save_file_dialog_async({ .title = title, .suggested_filename = utf8(suggestion), .filters = { extension } }, std::move(done));
            }
            else
            {
                app_.open_file_dialog_async(title, { extension }, std::move(done));
            }
        }
        catch(const std::exception& error)
        {
            file_pending_ = false;
            report_error(error.what());
        }
    }

    void save(std::function<void()> after = {}, bool save_as = false)
    {
        auto save_path = [this, after](std::string path)
        {
            work("Saving XBE", [this, path]
                 { session_.save(path); }, [this, after, path]
                 {
                if(!preview_job_.valid())
                {
                    previews_pending_ = true;
                }
                message(std::string("Saved ") + utf8(file_name(path)));
                if(after)
                {
                    after();
                } });
        };
        if(save_as || session_.disc() || session_.path().empty())
        {
            choose(true, "Save XBE", "*.xbe", save_path, session_.disc() || session_.path().empty() ? "default.xbe" : session_.path());
        }
        else
        {
            save_path(session_.path());
        }
    }

    void replace_document(std::function<void()> after)
    {
        if(!session_.dirty())
        {
            after();
            return;
        }
        // Name the document, as Windows does, so there is no doubt which file
        // the choice is about.
        const auto name = session_.path().empty() ? std::string("the new XBE") : utf8(file_name(session_.path()));
        auto dialog = nk::Dialog::create("Save changes to " + name + "?", "Your changes will be lost if you don't save them.");
        dialog->add_button("Save", response::Accept);
        dialog->add_button("Don't save", response::Custom, nk::DialogButtonStyle::Destructive);
        dialog->add_button("Cancel", response::Cancel);
        dialog->set_default_response(response::Accept);
        show_dialog(dialog, [this, after](response result)
                    {
            if(result == response::Accept) { save(after); }
            else if(result == response::Custom) { after(); } });
    }

    // Opens a known path (a positional argument or a drop) after the
    // dirty-document prompt.
    void open_document(std::string path, bool importing)
    {
        replace_document([this, path, importing]
                         { open_worker(path, importing); });
    }

    void start_emulation(bool temporary = false)
    {
        if(!session_.loaded() || session_.running() || busy_)
        {
            return;
        }
        if(session_.path().empty())
        {
            save([this]
                 { start_emulation(); });
            return;
        }
        if(!session_.preferences.trust_warning_seen)
        {
            auto dialog = nk::Dialog::create("Run only trusted titles",
                                             "Xbox code runs with your Windows permissions and can access your files. "
                                             "CXBX does not sandbox it. Use a standard Windows account.");
            dialog->add_button("Run trusted title", response::Accept);
            dialog->add_button("Cancel", response::Cancel);
            dialog->set_default_response(response::Cancel);
            show_dialog(dialog, [this, temporary](response result)
                        {
                            if(result == response::Accept)
                            {
                                session_.preferences.trust_warning_seen = true;
                                start_emulation(temporary);
                            } });
            return;
        }
        auto launch = [this, temporary](std::string path)
        {
            tail_path_ = session_.preferences.kernel_debug == 2 ? session_.preferences.kernel_log : session_.preferences.launcher_log;
            tail_offset_ = 0;
            pending_line_.clear();
            work("Starting emulation", [this, path, temporary]
                 {
                const int generation = session_.preferences.generation;
                if(temporary) { session_.preferences.generation = 2; }
                try { session_.start(path); }
                catch(...) { session_.preferences.generation = generation; throw; }
                session_.preferences.generation = generation; }, [this]
                 {
                     message("Emulation started. Close the game window to stop.");
                     if(smoke_test_)
                     {
                         request_exit();
                         if(!dialog_ || !dialog_->is_presented() || !session_.preferences.trust_warning_seen)
                         {
                             smoke_failed_ = true;
                             return;
                         }
                         dialog_->close(response::Cancel);
                     } });
        };
        if(!temporary && session_.preferences.generation == 0)
        {
            choose(true, "Choose where to generate the executable", "*.exe", launch, "default.exe");
        }
        else
        {
            launch({});
        }
    }

    void request_exit()
    {
        if(busy_ || file_pending_ || dialog_)
        {
            return;
        }
        auto finish = [this]
        {
            if(!smoke_test_)
            {
                session_.persist_preferences();
            }
            window_.close();
        };
        if(session_.running())
        {
            auto dialog = nk::Dialog::create("Emulation is still running",
                                             "Exiting stops the game immediately. Unsaved game progress will be lost.");
            dialog->add_button("Stop emulation and exit", response::Accept, nk::DialogButtonStyle::Destructive);
            dialog->add_button("Cancel", response::Cancel);
            dialog->set_default_response(response::Cancel);
            show_dialog(dialog, [this, finish](response result)
                        { if(result == response::Accept) { replace_document(finish); } });
        }
        else
        {
            replace_document(finish);
        }
    }

    void dispatch(const std::string& action)
    {
        if(busy_ || file_pending_ || dialog_)
        {
            return;
        }
        try
        {
            if(action == "exit")
            {
                request_exit();
            }
            else if(action == "find")
            {
                viewport_->scroll_to(0, 0);
                filter_->grab_focus();
            }
            else if(action == "toggle-log")
            {
                set_log_visible(!log_visible_);
            }
            else if(action == "clear-log")
            {
                log_->clear();
                sync_log();
            }
            else if(action == "export-log")
            {
                auto text = log_->export_text();
                choose(true, "Export log", "*.txt", [this, text](std::string path)
                       { work("Exporting log", [text, path]
                              {
                    FILE* file = nullptr;
                    if(fopen_s(&file, path.c_str(), "wb") != 0) { throw std::runtime_error("Could not open log file."); }
                    bool failed = fwrite(text.data(), 1, text.size(), file) != text.size();
                    failed |= fclose(file) != 0;
                    if(failed) { throw std::runtime_error("Could not write log file."); } }); }, "cxbx-ui.log");
            }
            else if(action == "home")
            {
                open_external("https://github.com/kidoz/cxbx");
            }
            else if(action == "about")
            {
                about_dialog();
            }
            else if(session_.running())
            {
                message("Close the game window before changing its settings or XBE.");
            }
            else if(action == "open" || action == "import")
            {
                open_picker(action == "import");
            }
            else if(action.starts_with("recent-"))
            {
                open_recent(action);
            }
            else if(action == "close")
            {
                replace_document([this]
                                 {
                    if(session_.disc())
                    {
                        work("Closing disc", [this] { session_.close(); }, [this] { welcome_open_->grab_focus(); });
                        return;
                    }
                    session_.close();
                    refresh();
                    welcome_open_->grab_focus(); });
            }
            else if(action == "video")
            {
                video_dialog();
            }
            else if(action == "controller")
            {
                controller_dialog();
            }
            else if(action == "preferences")
            {
                preferences_dialog();
            }
            else if(session_.loaded())
            {
                if(action == "save" || action == "save-as")
                {
                    save({}, action == "save-as");
                }
                else if(action == "start")
                {
                    start_emulation();
                }
                else if(action == "patch-memory")
                {
                    session_.patch_memory();
                    refresh();
                }
                else if(action == "patch-debug")
                {
                    session_.patch_debug();
                    refresh();
                }
                else if(action == "dump-console")
                {
                    work("Dumping information", [this]
                         { session_.dump({}); });
                }
                else
                {
                    write_document(action);
                }
            }
        }
        catch(const std::exception& error)
        {
            report_error(error.what());
        }
    }

    void open_picker(bool importing)
    {
        replace_document([this, importing]
                         { choose(false, importing ? "Import EXE" : "Open XBE or Xbox ISO", importing ? "*.exe" : "*.xbe;*.iso;*.xiso", [this, importing](std::string path)
                                  { open_worker(path, importing); }); });
    }

    void open_recent(const std::string& action)
    {
        const bool importing = action.starts_with("recent-exe-");
        auto& recent = importing ? session_.preferences.recent_exe : session_.preferences.recent_xbe;
        const auto index = static_cast<size_t>(std::stoul(action.substr(11)));
        if(index < recent.size())
        {
            replace_document([this, path = recent[index], importing]
                             { open_worker(path, importing); });
        }
    }

    void open_worker(std::string path, bool importing)
    {
        work(importing ? "Importing EXE" : is_disc_image(path) ? "Opening Xbox ISO"
                                                               : "Opening XBE",
             [this, path, importing]
             { session_.open(path, importing); }, [this, path, importing]
             {
            // Reopening the newest entry leaves the history unchanged.
            if(!importing && !preview_job_.valid())
            {
                previews_pending_ = true;
            }
            message(std::string(importing ? "Imported " : "Opened ") + utf8(file_name(path)));
            start_->grab_focus(); });
    }

    void write_document(const std::string& action)
    {
        const bool logo = action.starts_with("logo-");
        const bool importing = action == "logo-import";
        const char* title = logo ? "XBE logo bitmap" : action == "dump" ? "Dump XBE information"
                                                                        : "Export EXE";
        const char* extension = logo ? "*.bmp" : action == "dump" ? "*.txt"
                                                                  : "*.exe";
        const char* suggestion = logo ? "logo.bmp" : action == "dump" ? "xbe-info.txt"
                                                                      : "default.exe";
        // Each closure outlives this call, so it shares the strings it needs
        // rather than copying them.
        const auto command = std::make_shared<const std::string>(action);
        choose(!importing, title, extension, [this, command, importing, logo](std::string path)
               {
            const auto file = std::make_shared<const std::string>(std::move(path));
            work("Writing document", [this, file, command, importing, logo]
                 {
                     if(logo) { session_.logo_file(*file, importing); }
                     else if(*command == "dump") { session_.dump(*file); }
                     else { session_.export_exe(*file); } }); }, suggestion);
    }

    void about_dialog()
    {
        nk::AboutInfo info;
        info.application_name = "CXBX";
        info.version = CXBX_VERSION " (NodalKit " NK_VERSION ")";
        info.comments = "Original Xbox emulator";
        info.website = "https://github.com/kidoz/cxbx";
        info.license = "GPL-2.0-or-later (CXBX), MIT (NodalKit)";
        if(!emblem_pixels_.empty())
        {
            auto logo = std::make_shared<emblem_view>();
            logo->add_style_class("cxbx-emblem");
            logo->set_scale_mode(nk::ScaleMode::Bilinear);
            logo->update_pixel_buffer(emblem_pixels_.data(), kEmblemSource, kEmblemSource);
            info.logo = logo;
        }
        auto about = nk::AboutDialog::create(info);
        (void)about->on_link_activated().connect([](std::string_view url)
                                                 { open_external(std::string(url)); });
        (void)about->dialog().on_response().connect([this](response)
                                                    { (void)app_.event_loop().post([this]
                                                                                   {
                dialog_.reset();
                about_.reset();
                present_pending_dialog(); }, "launcher-about-close"); });
        about_ = std::move(about);
        // The shared dialog gate (dispatch, request_exit, smoke) must
        // track the toolkit-owned dialog; the alias never deletes.
        dialog_ = std::shared_ptr<nk::Dialog>(&about_->dialog(), [](nk::Dialog*) {});
        about_->present(window_);
    }

    // Settings dialogs share one shape: titled groups of rows, OK commits the
    // working copy, Cancel drops it, and the body scrolls instead of clipping
    // in a small window.
    std::shared_ptr<nk::Dialog> settings_dialog(const char* title, std::vector<std::shared_ptr<nk::PreferencesGroup>> groups)
    {
        auto column = box(nk::Orientation::Vertical, 16);
        for(const auto& group : groups)
        {
            // At its natural width a group would leave the slack beside it.
            group->set_horizontal_size_policy(nk::SizePolicy::Expanding);
            column->append_child(group);
        }
        auto scroll = nk::ScrollArea::create();
        scroll->set_h_scroll_policy(nk::ScrollPolicy::Never);
        scroll->set_content(column);
        auto body = surface::create();
        body->set_height_limits(200.0F, 440.0F);
        // NodalKit 0.7.1's preference row reserves one padding between its text
        // and its control when it measures, but leaves room for two when it
        // paints, so a row at its natural width loses its last word to an
        // ellipsis. Two paddings of slack keep every explanation whole.
        body->set_width_slack(2.0F * metric("padding-x", 16.0F));
        body->set_child(scroll);
        auto dialog = nk::Dialog::create(title);
        dialog->set_content(body);
        dialog->set_minimum_panel_width(560);
        dialog->add_button("OK", response::Accept);
        dialog->add_button("Cancel", response::Cancel);
        dialog->set_default_response(response::Accept);
        return dialog;
    }

    void video_dialog()
    {
        auto settings = read_video_settings();
        auto adapters = video_adapters();
        if(adapters.empty())
        {
            throw std::runtime_error("No display adapter found.");
        }
        for(auto& name : adapters)
        {
            name = utf8(name);
        }
        settings.adapter = std::clamp(settings.adapter, 0, static_cast<int>(adapters.size()) - 1);
        auto display = nk::PreferencesGroup::create("Display");
        auto adapter = nk::ComboRow::create("Display adapter", "The adapter that renders the emulated console.");
        adapter->set_items(std::move(adapters));
        adapter->set_selected_index(settings.adapter);
        auto resolution = nk::ComboRow::create("Resolution", "The size of the back buffer every game renders to.");
        auto values = video_resolutions(settings.adapter);
        int selected = 0;
        for(size_t index = 0; index < values.size(); ++index)
        {
            if(values[index] == settings.resolution)
            {
                selected = static_cast<int>(index);
            }
        }
        resolution->set_items(std::move(values));
        resolution->set_selected_index(selected);
        (void)adapter->on_selection_changed().connect([resolution](int index)
                                                      {
            resolution->set_items(video_resolutions(index));
            resolution->set_selected_index(0); });
        auto fullscreen = nk::SwitchRow::create("Fullscreen", "Present in an exclusive fullscreen display mode. Not available yet: the Vulkan backend presents in a window.");
        fullscreen->set_active(settings.fullscreen);
        auto vsync = nk::SwitchRow::create("Vertical sync", "Wait for the display's vertical retrace before presenting a frame.");
        vsync->set_active(settings.vsync);
        display->add(adapter);
        display->add(resolution);
        display->add(fullscreen);
        display->add(vsync);
        show_dialog(settings_dialog("Video settings", { display }), [this, adapter, resolution, fullscreen, vsync](response result)
                    {
            if(result != response::Accept) { return; }
            auto values = video_resolutions(adapter->selected_index());
            int index = resolution->selected_index();
            if(index < 0 || static_cast<size_t>(index) >= values.size()) { throw std::runtime_error("Choose a video resolution."); }
            write_video_settings({adapter->selected_index(), values[index], fullscreen->is_active(), vsync->is_active()});
            message("Video settings saved."); });
    }

    void controller_dialog()
    {
        controller_ = std::make_shared<controller_settings>();
        auto mapping = nk::PreferencesGroup::create("Mapping");
        auto input = nk::ComboRow::create("Xbox input", "The emulated control to assign.");
        input->set_items(controller_settings::objects());
        input->set_selected_index(0);
        capture_row_ = nk::PreferencesRow::create("Nothing captured yet", "Capture, then press a key or move a control.");
        capture_ = nk::Button::create("Capture input");
        capture_->set_tooltip("Listen for five seconds and assign whatever moves first");
        capture_row_->set_suffix(capture_);
        (void)capture_->on_clicked().connect([this, input]
                                             { toggle_capture(input->selected_index()); });
        mapping->add(input);
        mapping->add(capture_row_);
        show_dialog(settings_dialog("Controller settings", { mapping }), [this](response result)
                    {
            // Publish the working copy only on OK; Cancel ends capture without it.
            end_capture();
            if(result == response::Accept)
            {
                controller_->accept();
                message("Controller settings saved.");
            }
            controller_.reset();
            capture_row_.reset();
            capture_.reset(); });
    }

    void toggle_capture(int object)
    {
        if(capture_deadline_ != std::chrono::steady_clock::time_point{})
        {
            end_capture();
            capture_row_->set_title("Capture cancelled");
            return;
        }
        try
        {
            controller_->begin(nk::window_hwnd(window_), object);
            capture_deadline_ = std::chrono::steady_clock::now() + 5s;
            capture_->set_label("Stop listening");
            capture_row_->set_title("Listening for input (5 seconds)...");
        }
        catch(const std::exception& error)
        {
            capture_row_->set_title(utf8(error.what()));
        }
    }

    void end_capture()
    {
        if(controller_)
        {
            controller_->cancel();
        }
        capture_deadline_ = {};
        if(capture_)
        {
            capture_->set_label("Capture input");
        }
    }

    void preferences_dialog()
    {
        const auto& preferences = session_.preferences;
        auto launch = nk::PreferencesGroup::create("Launch");
        auto generation = nk::ComboRow::create("Generated executable location", "Where the launcher writes the executable it runs.");
        generation->set_items({ "Choose every time", "XBE directory", "Windows temporary directory" });
        generation->set_selected_index(preferences.generation);
        launch->add(generation);

        // A log file only matters when its output goes to a file, so each path
        // row is present only then; the rows keep this order.
        auto diagnostics = nk::PreferencesGroup::create("Diagnostics");
        auto launcher = nk::ComboRow::create("Launcher output", "Where the launcher's own diagnostics go.");
        launcher->set_items({ "None", "Console", "File" });
        launcher->set_selected_index(preferences.launcher_debug);
        auto launcher_file = nk::EntryRow::create("Launcher log file", "A path the Windows code page can represent.");
        launcher_file->set_placeholder("Log file path");
        launcher_file->set_text(utf8(preferences.launcher_log));
        auto kernel = nk::ComboRow::create("Kernel output", "Where the emulated kernel's diagnostics go.");
        kernel->set_items({ "None", "Console", "File" });
        kernel->set_selected_index(preferences.kernel_debug);
        auto kernel_file = nk::EntryRow::create("Kernel log file");
        kernel_file->set_placeholder("Log file path");
        kernel_file->set_text(utf8(preferences.kernel_log));
        const auto sync_rows = [diagnostics, launcher, launcher_file, kernel, kernel_file]
        {
            diagnostics->remove(*launcher);
            diagnostics->remove(*launcher_file);
            diagnostics->remove(*kernel);
            diagnostics->remove(*kernel_file);
            diagnostics->add(launcher);
            if(launcher->selected_index() == 2)
            {
                diagnostics->add(launcher_file);
            }
            diagnostics->add(kernel);
            if(kernel->selected_index() == 2)
            {
                diagnostics->add(kernel_file);
            }
        };
        (void)launcher->on_selection_changed().connect([sync_rows](int)
                                                       { sync_rows(); });
        (void)kernel->on_selection_changed().connect([sync_rows](int)
                                                     { sync_rows(); });
        sync_rows();
        show_dialog(settings_dialog("General settings", { launch, diagnostics }), [this, generation, launcher, launcher_file, kernel, kernel_file](response result)
                    {
            if(result != response::Accept) { return; }
            auto candidate = session_.preferences;
            candidate.generation = generation->selected_index(); candidate.launcher_debug = launcher->selected_index(); candidate.kernel_debug = kernel->selected_index();
            candidate.launcher_log = ansi(std::string(launcher_file->text())); candidate.kernel_log = ansi(std::string(kernel_file->text()));
            if((candidate.launcher_debug == 2 && candidate.launcher_log.empty()) || (candidate.kernel_debug == 2 && candidate.kernel_log.empty())) {
                throw std::runtime_error("File output needs a log file path.");
            }
            session_.preferences = std::move(candidate);
            session_.persist_preferences();
            if(session_.preferences.launcher_debug == 0) {
                FILE* redirected = nullptr;
                freopen_s(&redirected, "NUL", "w", stdout);
                freopen_s(&redirected, "NUL", "w", stderr);
                SetEnvironmentVariableA("CXBX_LOG_FILE", nullptr);
            }
            apply_logging(); message("Settings saved."); });
    }

    void apply_logging()
    {
        const auto& settings = session_.preferences;
        if(settings.launcher_debug == 2 && !settings.launcher_log.empty())
        {
            configure_log_file(settings.launcher_log.c_str());
        }
        else if(settings.launcher_debug == 1)
        {
            if(!GetConsoleWindow())
            {
                AllocConsole();
            }
            FILE* redirected = nullptr;
            freopen_s(&redirected, "CONOUT$", "w", stdout);
            freopen_s(&redirected, "CONOUT$", "w", stderr);
            SetEnvironmentVariableA("CXBX_LOG_FILE", nullptr);
        }
        // An explicit --log setting remains active until the user changes debug preferences.
    }

    void tail_log()
    {
        if(tail_path_.empty())
        {
            return;
        }
        HANDLE file = CreateFileA(tail_path_.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        if(file == INVALID_HANDLE_VALUE)
        {
            return;
        }
        LARGE_INTEGER size{};
        GetFileSizeEx(file, &size);
        if(static_cast<std::uint64_t>(size.QuadPart) < tail_offset_)
        {
            tail_offset_ = 0;
            pending_line_.clear();
        }
        LARGE_INTEGER position{};
        position.QuadPart = static_cast<LONGLONG>(tail_offset_);
        SetFilePointerEx(file, position, nullptr, FILE_BEGIN);
        char buffer[16384];
        DWORD bytes = 0;
        if(ReadFile(file, buffer, sizeof(buffer), &bytes, nullptr))
        {
            tail_offset_ += bytes;
            pending_line_.append(buffer, bytes);
        }
        CloseHandle(file);
        size_t start = 0, end;
        while((end = pending_line_.find('\n', start)) != std::string::npos)
        {
            log_->append_line(utf8(pending_line_.substr(start, end - start)));
            start = end + 1;
        }
        pending_line_.erase(0, start);
        if(pending_line_.size() > 16384)
        {
            log_->append_line(utf8(pending_line_));
            pending_line_.clear();
        }
    }

    void tick()
    {
        try
        {
            if(busy_ && job_.wait_for(0ms) == std::future_status::ready)
            {
                auto error = job_.get();
                busy_ = false;
                scrimmed_ = false;
                scrim_->set_busy(false);
                auto completed = std::move(completion_);
                completion_ = {};
                refresh();
                if(error.empty())
                {
                    if(completed)
                    {
                        completed();
                    }
                    else
                    {
                        message(job_label_ + " finished.");
                    }
                }
                else
                {
                    report_error(error);
                }
            }
            // An operation that finishes between two polls never shows the scrim.
            if(busy_ && !scrimmed_ && std::chrono::steady_clock::now() - busy_since_ >= 300ms)
            {
                scrimmed_ = true;
                scrim_->set_message(job_label_ + CXBX_ELLIPSIS);
                scrim_->set_busy(true);
            }
            if(!busy_)
            {
                if(auto exit = session_.poll_exit())
                {
                    if(smoke_test_ && *exit != 0)
                    {
                        smoke_failed_ = true;
                    }
                    message("Emulation ended (exit code " + std::to_string(*exit) + ").");
                    refresh();
                }
            }
            if(controller_ && capture_deadline_ != std::chrono::steady_clock::time_point{})
            {
                if(auto input = controller_->poll())
                {
                    end_capture();
                    capture_row_->set_title(utf8(*input));
                }
                else if(std::chrono::steady_clock::now() >= capture_deadline_)
                {
                    end_capture();
                    capture_row_->set_title("No input detected. Try again.");
                }
            }
            tail_log();
            sync_log();
            if(!busy_)
            {
                poll_previews();
            }
            if(smoke_drop_pending_ && !busy_)
            {
                smoke_drop_pending_ = false;
                if(!session_.loaded())
                {
                    smoke_failed_ = true;
                }
                ++smoke_step_;
                finish_smoke();
            }
            if(smoke_pending_ && !busy_)
            {
                smoke_pending_ = false;
                finish_smoke();
            }
        }
        catch(const std::exception& error)
        {
            end_capture();
            report_error(error.what());
        }
    }

    void press(nk::KeyCode key, nk::Modifiers modifiers = nk::Modifiers::None)
    {
        window_.dispatch_key_event({ .type = nk::KeyEvent::Type::Press, .key = key, .modifiers = modifiers });
        window_.dispatch_key_event({ .type = nk::KeyEvent::Type::Release, .key = key, .modifiers = modifiers });
    }

    void capture(const char* name)
    {
        const auto directory = environment("CXBX_UI_SMOKE_CAPTURE_DIR");
        if(directory.empty())
        {
            return;
        }
        char file[1024];
        snprintf(file, sizeof(file), "%s\\%02zu-%s.ppm", directory.c_str(), smoke_capture_++, name);
        if(!window_.inspector().save_debug_screenshot_ppm_file(file))
        {
            smoke_failed_ = true;
        }
    }

    // States that need a deliberate setup to reach. Each is switched on,
    // captured, and switched back off, which also proves each transition runs.
    static constexpr const char* kPreviews[] = { "busy", "error", "log", "running", "compact", "dark", "drop-target", "library-list", "no-matches" };

    void preview(size_t index, bool on)
    {
        switch(index)
        {
            case 0:
                if(on)
                {
                    scrim_->set_message("Opening XBE" CXBX_ELLIPSIS);
                }
                scrim_->set_busy(on);
                break;
            case 1:
                if(on)
                {
                    error_->set_message("Could not open the XBE: the file is not a valid Xbox executable.");
                }
                error_->set_visible(on);
                break;
            case 2: set_log_visible(on); break;
            case 3:
                if(on)
                {
                    running_->set_visible(true);
                    sync_actions(false, false, session_.info());
                    limit_->set_sensitive(false);
                    debug_->set_sensitive(false);
                }
                else
                {
                    refresh();
                }
                break;
            case 4: window_.resize(on ? static_cast<int>(kMinimumWidth) : 880, on ? static_cast<int>(kMinimumHeight) : 660); break;
            case 5:
                // Returns to the scheme the run started with, which may itself
                // have been forced to dark.
                if(on)
                {
                    before_dark_ = app_.theme_selection();
                    auto dark = before_dark_;
                    dark.color_scheme_override = nk::ColorScheme::Dark;
                    app_.set_theme_selection(dark);
                }
                else
                {
                    app_.set_theme_selection(before_dark_);
                }
                break;
            case 6: page_->set_highlighted(on); break;
            case 7:
                if(on)
                {
                    press(nk::KeyCode::F, nk::Modifiers::Ctrl);
                    if(!has_flag(filter_->state_flags(), nk::StateFlags::Focused))
                    {
                        smoke_failed_ = true;
                    }
                    if(smoke_document_)
                    {
                        char id[9];
                        snprintf(id, sizeof(id), "%08X", static_cast<unsigned>(session_.info().title_id));
                        filter_->set_text(id);
                        if(library_.empty() || library_.front().id != id || games_->children().empty())
                        {
                            smoke_failed_ = true;
                        }
                        filter_->set_text({});
                    }
                    format_->set_selected_index(2);
                    if(games_->children().size() != (session_.disc() ? 1u : 0u))
                    {
                        smoke_failed_ = true;
                    }
                    format_->set_selected_index(3);
                    if(games_->children().size() != session_.preferences.recent_exe.size())
                    {
                        smoke_failed_ = true;
                    }
                    format_->set_selected_index(1);
                    filter_->set_text("Sample gAmEs");
                    order_->set_selected_index(1);
                    view_->set_selected_index(1);
                    const auto rows = games_->children();
                    const auto* first = rows.empty() ? nullptr : dynamic_cast<const library_tile*>(rows.front().get());
                    if(smoke_document_ && (rows.size() != 2 || !first || first->action() != actions_->find("recent-xbe-2").get()))
                    {
                        smoke_failed_ = true;
                    }
                    // Capture the real title icon and path in list mode too.
                    filter_->set_text({});
                    format_->set_selected_index(0);
                    order_->set_selected_index(0);
                }
                else
                {
                    filter_->set_text({});
                    format_->set_selected_index(0);
                    order_->set_selected_index(0);
                    view_->set_selected_index(0);
                }
                break;
            case 8:
                filter_->set_text(on ? "?" : "");
                if(on && (!games_->children().empty() || !empty_->is_visible()))
                {
                    smoke_failed_ = true;
                }
                break;
            default: break;
        }
    }

    void run_previews(size_t index)
    {
        if(index == std::size(kPreviews))
        {
            ++smoke_step_;
            finish_smoke();
            return;
        }
        preview(index, true);
        (void)app_.event_loop().set_timeout(250ms, [this, index]
                                            {
            capture(kPreviews[index]);
            preview(index, false);
            (void)app_.event_loop().set_timeout(150ms, [this, index] { run_previews(index + 1); }, "launcher-smoke-restore"); }, "launcher-smoke-preview");
    }

    // Walks the real widget tree: each settings dialog opens and closes through
    // Escape, the unsaved-changes prompt cancels, the log shortcut and a file
    // drop reach their handlers, and optional frames are captured for review.
    void finish_smoke()
    {
        if(smoke_failed_)
        {
            app_.quit(1);
            return;
        }
        if(session_.running() || busy_ || preview_job_.valid())
        {
            smoke_pending_ = true;
            return;
        }
        printf("cxbx: UI smoke step %zu\n", smoke_step_);
        fflush(stdout);
        static constexpr const char* dialogs[] = { "about", "preferences", "video", "controller" };
        static constexpr const char* frames[] = { "about", "general", "video", "controller" };
        switch(smoke_step_)
        {
            case 0:
                if(const auto screenshot = environment("CXBX_UI_SMOKE_SCREENSHOT"); !screenshot.empty())
                {
                    if(!window_.inspector().save_debug_screenshot_ppm_file(screenshot.c_str()))
                    {
                        smoke_failed_ = true;
                    }
                }
                capture(session_.loaded() ? "title" : "welcome");
                run_previews(0);
                return;
            case 1:
            case 2:
            case 3:
            case 4:
                // Exercise the real asynchronous modal lifetime.
                dispatch(dialogs[smoke_step_ - 1]);
                (void)app_.event_loop().set_timeout(150ms, [this]
                                                    {
                    if(!dialog_ || !dialog_->is_presented())
                    {
                        app_.quit(1);
                        return;
                    }
                        capture(frames[smoke_step_ - 1]);
                        press(nk::KeyCode::Escape);
                    (void)app_.event_loop().set_timeout(150ms, [this]
                    {
                        if(dialog_ || controller_)
                        {
                            app_.quit(1);
                            return;
                        }
                        ++smoke_step_;
                        finish_smoke();
                    }, "launcher-smoke-close"); }, "launcher-smoke-dialog");
                return;
            case 5:
                // Replacing a patched XBE must ask first, and Escape must
                // keep both the document and the change.
                if(!session_.loaded())
                {
                    break;
                }
                dispatch("patch-memory");
                (void)app_.event_loop().set_timeout(150ms, [this]
                                                    {
                    if(!session_.dirty())
                    {
                        app_.quit(1);
                        return;
                    }
                    capture("modified");
                    // Search hands focus to the first result. Activating that
                    // result must go through the same dirty-document gate.
                    press(nk::KeyCode::F, nk::Modifiers::Ctrl);
                    press(nk::KeyCode::Return);
                    press(nk::KeyCode::Return);
                    (void)app_.event_loop().set_timeout(150ms, [this]
                    {
                        if(!dialog_ || !dialog_->is_presented())
                        {
                            app_.quit(1);
                            return;
                        }
                        capture("unsaved-prompt");
                        press(nk::KeyCode::Escape);
                        (void)app_.event_loop().set_timeout(150ms, [this]
                        {
                            if(dialog_ || !session_.loaded() || !session_.dirty())
                            {
                                app_.quit(1);
                                return;
                            }
                            ++smoke_step_;
                            finish_smoke();
                        }, "launcher-smoke-cancel");
                    }, "launcher-smoke-prompt"); }, "launcher-smoke-modified");
                return;
            case 6:
            {
                const bool before = log_visible_;
                press(nk::KeyCode::L, nk::Modifiers::Ctrl);
                if(log_visible_ == before)
                {
                    smoke_failed_ = true;
                }
                press(nk::KeyCode::L, nk::Modifiers::Ctrl);
                if(log_visible_ != before)
                {
                    smoke_failed_ = true;
                }
                break;
            }
            case 7:
                if(session_.loaded())
                {
                    // Answer the modified document's prompt with "Don't save"
                    // through the real response path before dropping onto it.
                    dispatch("close");
                    if(!dialog_)
                    {
                        smoke_failed_ = true;
                        break;
                    }
                    dialog_->close(response::Custom);
                    (void)app_.event_loop().set_timeout(150ms, [this]
                                                        { drop_smoke(); }, "launcher-smoke-discard");
                    return;
                }
                drop_smoke();
                return;
            case 8:
                if(session_.loaded())
                {
                    session_.preferences.trust_warning_seen = false;
                    dispatch("start");
                    if(!dialog_ || !dialog_->is_presented() || busy_)
                    {
                        app_.quit(1);
                        return;
                    }
                    press(nk::KeyCode::Escape);
                    (void)app_.event_loop().set_timeout(150ms, [this]
                                                        {
                                                            if(dialog_ || busy_ || !session_.loaded() || session_.running() || session_.preferences.trust_warning_seen)
                                                            {
                                                                app_.quit(1);
                                                                return;
                                                            }
                                                            window_.close(); }, "launcher-smoke-trust-cancel");
                    return;
                }
                [[fallthrough]];
            default:
                window_.close();
                return;
        }
        ++smoke_step_;
        finish_smoke();
    }

    // A document run reopens its XBE through a synthesized drop. A run without
    // one drops a non-document, which must be refused without opening anything.
    void drop_smoke()
    {
        // Closing an ISO removes its cache on a worker thread.
        if(busy_)
        {
            (void)app_.event_loop().set_timeout(50ms, [this]
                                                { drop_smoke(); }, "launcher-smoke-close-disc");
            return;
        }
        const bool reopening = smoke_document_ != nullptr;
        nk::DragDropEvent event{ .type = nk::DragDropEventType::Drop,
                                 .position = { 440, 330 },
                                 .payload = std::make_shared<const nk::DragPayload>(nk::DragPayload::from_files(
                                     { std::filesystem::path(reopening ? smoke_document_ : "not-a-title.txt") })) };
        const bool accepted = window_.dispatch_drag_drop_event(std::move(event)) == nk::DragOperation::Copy;
        if(accepted != reopening)
        {
            smoke_failed_ = true;
        }
        capture("drop");
        if(reopening)
        {
            // The worker owns the session until the open finishes.
            smoke_drop_pending_ = true;
            return;
        }
        ++smoke_step_;
        finish_smoke();
    }
};
} // namespace

int run_nodalkit(const char* initial_path, const char* log_file, bool smoke_test)
{
    try
    {
        launcher_ui ui(log_file, smoke_test);
        return ui.run(initial_path);
    }
    catch(const std::exception& error)
    {
        if(smoke_test)
        {
            fprintf(stderr, "CXBX launcher: %s\n", error.what());
        }
        else
        {
            MessageBoxA(nullptr, error.what(), "CXBX launcher", MB_OK | MB_ICONERROR);
        }
        return 1;
    }
}
} // namespace cxbx::frontend

#undef CXBX_ELLIPSIS
#undef CXBX_EMDASH
