#ifndef CXBX_FRONTEND_NODALKIT_LIBRARY_WIDGETS_H
#define CXBX_FRONTEND_NODALKIT_LIBRARY_WIDGETS_H

#include "../title_preview.h"

#include <nk/render/snapshot_context.h>
#include <nk/widgets/button.h>
#include <nk/widgets/label.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

namespace cxbx::frontend
{
// Elide against the actual shaped text width, including the Windows text scale.
class display_label final : public nk::Label
{
  public:
    display_label(std::string text, float size, nk::FontWeight weight = nk::FontWeight::Bold)
        : Label(std::move(text)), font_{ .size = size, .weight = weight }
    {
        set_horizontal_size_policy(nk::SizePolicy::Expanding);
    }

    nk::SizeRequest measure(const nk::Constraints&) const override
    {
        const auto size = measure_text(text(), font_);
        return { 0, size.height, size.width, size.height };
    }

    void snapshot(nk::SnapshotContext& ctx) const override
    {
        const auto a = allocation();
        const auto size = measure_text(text(), font_);
        add_text_elided(ctx, { a.x, a.y + (a.height - size.height) / 2 }, text(), size, a.width, theme_color("text-color"), font_);
    }

  private:
    nk::FontDescriptor font_;
};

using preview_ptr = std::shared_ptr<const title_preview>;

inline bool wide_banner(const title_preview& preview)
{
    return preview.banner.height && preview.banner.width >= 2 * preview.banner.height;
}

inline const preview_image* title_icon(const preview_ptr& preview)
{
    if(!preview)
    {
        return nullptr;
    }
    if(!preview->icon.pixels.empty())
    {
        return &preview->icon;
    }
    return !preview->banner.pixels.empty() && !wide_banner(*preview) ? &preview->banner : nullptr;
}

// An aliasing shared_ptr lets the snapshot retain the immutable pixels even
// when a new library scan replaces the preview during a later frame.
inline void draw_art(nk::SnapshotContext& ctx, const preview_ptr& owner, const preview_image& image, nk::Rect area, float radius)
{
    const auto width = static_cast<float>(image.width);
    const auto height = static_cast<float>(image.height);
    const auto scale = std::min(area.width / width, area.height / height);
    const auto w = width * scale, h = height * scale;
    const nk::Rect dest{ area.x + (area.width - w) / 2, area.y + (area.height - h) / 2, w, h };
    ctx.push_rounded_clip(dest, radius);
    ctx.add_image(dest, std::shared_ptr<const std::vector<std::uint32_t>>(owner, &image.pixels),
                  static_cast<int>(image.width), static_cast<int>(image.height), nk::ScaleMode::Bilinear);
    ctx.pop_container();
}

class title_banner final : public nk::Widget
{
  public:
    title_banner()
    {
        set_horizontal_size_policy(nk::SizePolicy::Expanding);
        set_visible(false);
    }

    void set_preview(preview_ptr value)
    {
        preview_ = std::move(value);
        set_visible(preview_ && wide_banner(*preview_));
        queue_redraw();
    }

    nk::SizeRequest measure(const nk::Constraints&) const override { return { 0, 40, 260, 40 }; }

    void snapshot(nk::SnapshotContext& ctx) const override
    {
        if(preview_ && wide_banner(*preview_))
        {
            auto a = allocation();
            a.width = std::min(a.width, a.height * static_cast<float>(preview_->banner.width) / static_cast<float>(preview_->banner.height));
            draw_art(ctx, preview_, preview_->banner, a, 8);
        }
    }

  private:
    preview_ptr preview_;
};

// Keep Button's activation, keyboard handling, accessible name and action state
// for both views. The disc is decorative and requires no game files or downloads.
class library_tile final : public nk::Button
{
  public:
    library_tile(std::string name, std::string path, std::string type, bool list, preview_ptr preview, std::string id)
        : Button(std::move(name)), path_(std::move(path)), type_(std::move(type)), list_(list), preview_(std::move(preview)), id_(std::move(id))
    {
        set_tooltip(id_.empty() ? path_ : "Title ID " + id_ + "\n" + path_);
        ensure_accessible().set_description(path_);
    }

    nk::SizeRequest measure(const nk::Constraints&) const override
    {
        const float h = measure_text("Ag", font_).height + (list_ ? measure_text("Ag", {}).height + 24 : 106);
        return { 0, h, 170, h };
    }

    void snapshot(nk::SnapshotContext& ctx) const override
    {
        const auto a = allocation();
        const bool active = has_flag(state_flags(), nk::StateFlags::Focused) || has_flag(state_flags(), nk::StateFlags::Hovered);
        const auto ink = theme_color("text-color");
        const auto accent = theme_color("accent", {});
        const auto surface = theme_color("background", {});
        ctx.add_rounded_rect(a, surface, 14);
        const auto* icon = title_icon(preview_);
        // Match the three cube faces. The label also identifies the
        // format when high contrast replaces the decorative colors.
        const auto hue = theme_color(type_ == "XBE" ? "disc-xbe" : type_ == "ISO" ? "disc-iso"
                                                                                  : "disc-exe",
                                     surface);
        if(!list_)
        {
            const nk::Rect cover{ a.x, a.y, a.width, 88 };
            ctx.push_rounded_clip(a, 14);
            ctx.push_rounded_clip(cover, 0);
            ctx.add_linear_gradient(cover, surface, hue, nk::Orientation::Horizontal);
            if(icon)
            {
                draw_art(ctx, preview_, *icon, { cover.right() - 86, 6 + cover.y, 76, 76 }, 10);
            }
            else
            {
                const float cx = cover.right() - 55, cy = cover.y + 56;
                auto groove = surface;
                groove.a = 0.72F;
                ctx.add_rounded_rect({ cx - 52, cy - 52, 104, 104 }, groove, 52);
                for(float radius : { 12.F, 36.F, 39.F, 42.F, 45.F, 50.F })
                {
                    ctx.add_border({ cx - radius, cy - radius, 2 * radius, 2 * radius }, hue, 1, radius);
                }
                ctx.add_rounded_rect({ cx - 7, cy - 7, 14, 14 }, hue, 7);
            }
            ctx.pop_container();
            ctx.pop_container();
        }
        ctx.add_border(a, active ? accent : theme_color("border-color", {}), active ? 2 : 1, 14);
        const float icon_space = list_ ? 52.F : 0.F;
        if(list_)
        {
            const nk::Rect thumb{ a.x + 10, a.y + (a.height - 42) / 2, 42, 42 };
            if(icon)
            {
                draw_art(ctx, preview_, *icon, thumb, 7);
            }
            else
            {
                ctx.add_rounded_rect(thumb, hue, 21);
                ctx.add_border({ thumb.x + 4, thumb.y + 4, 34, 34 }, surface, 1, 17);
                ctx.add_rounded_rect({ thumb.x + 15, thumb.y + 15, 12, 12 }, surface, 6);
            }
        }
        const float x = a.x + icon_space + (list_ ? measure_text("XBE", font_).width + 30 : 14);
        const float y = a.y + (list_ ? 9.F : 92.F);
        const float width = std::max(0.F, a.right() - x - 12);
        const nk::FontDescriptor small{ .size = 11, .weight = nk::FontWeight::Bold };
        const float type_y = list_ ? a.y + (a.height - measure_text(type_, small).height) / 2 : a.y + 12;
        ctx.add_text({ a.x + 14 + icon_space, type_y }, type_, ink, small);
        if(!list_ && !id_.empty() && measure_text(id_, small).width + 106 <= a.width)
        {
            ctx.add_text({ a.x + 14, type_y + measure_text(type_, small).height + 4 }, id_, ink, small);
        }
        add_text_elided(ctx, { x, y }, label(), width, ink, font_);
        if(list_)
        {
            add_text_elided(ctx, { x, y + measure_text(label(), font_).height + 3 }, path_, width, theme_color("text-secondary", {}), {});
        }
    }

  private:
    const nk::FontDescriptor font_{ .size = 15, .weight = nk::FontWeight::SemiBold };
    std::string path_, type_;
    bool list_;
    preview_ptr preview_;
    std::string id_;
};

// The viewport constrains width and scrolls vertically. Reflow the existing
// children on resize so a focused title keeps its identity.
class library_grid final : public nk::Widget
{
  public:
    using nk::Widget::append_child;
    using nk::Widget::clear_children;

    void set_list(bool list)
    {
        list_ = list;
        queue_layout();
    }

    nk::SizeRequest measure(const nk::Constraints& constraints) const override
    {
        if(children().empty())
        {
            return {};
        }
        const auto columns = column_count(constraints.max_width);
        const auto rows = (children().size() + columns - 1) / columns;
        const float h = static_cast<float>(rows) * (row_height() + gap) - gap;
        return { 0, h, 170, h };
    }

    void allocate(const nk::Rect& a) override
    {
        nk::Widget::allocate(a);
        if(children().empty())
        {
            return;
        }
        const auto columns = column_count(a.width);
        const float w = (a.width + gap) / static_cast<float>(columns) - gap;
        const float h = row_height();
        size_t index = 0;
        for(const auto& child : children())
        {
            const auto row = index / columns;
            child->allocate({ a.x + static_cast<float>(index % columns) * (w + gap),
                              a.y + static_cast<float>(row) * (h + gap), w, h });
            ++index;
        }
    }

  private:
    static constexpr float gap = 12;
    bool list_ = false;

    size_t column_count(float width) const
    {
        return list_ || !std::isfinite(width) ? 1 : static_cast<size_t>(std::max(1.F, (width + gap) / (170 + gap)));
    }

    float row_height() const
    {
        return children().front()->measure_for_diagnostics({}).natural_height;
    }
};
} // namespace cxbx::frontend

#endif
