#ifndef CXBX_FRONTEND_NODALKIT_LIBRARY_WIDGETS_H
#define CXBX_FRONTEND_NODALKIT_LIBRARY_WIDGETS_H

#include <nk/render/snapshot_context.h>
#include <nk/widgets/button.h>
#include <nk/widgets/label.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <iterator>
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

// Keep Button's activation, keyboard handling, accessible name and action state
// for both views. The disc is decorative and requires no game files or downloads.
class library_tile final : public nk::Button
{
  public:
    library_tile(std::string name, std::string path, std::string type, bool list)
        : Button(std::move(name)), path_(std::move(path)), type_(std::move(type)), list_(list)
    {
        set_tooltip(path_);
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
        if(!list_)
        {
            const nk::Rect cover{ a.x, a.y, a.width, 88 };
            ctx.push_rounded_clip(a, 14);
            ctx.push_rounded_clip(cover, 0);
            // Stable colors distinguish files even when their names are similar.
            static constexpr nk::Color hues[] = {
                nk::Color::from_rgb(83, 171, 235), nk::Color::from_rgb(253, 113, 141),
                nk::Color::from_rgb(145, 117, 244), nk::Color::from_rgb(34, 182, 149),
                nk::Color::from_rgb(246, 147, 68)
            };
            const auto hue = hues[std::hash<std::string>{}(path_) % std::size(hues)];
            ctx.add_linear_gradient(cover, surface, hue, nk::Orientation::Horizontal);
            const float cx = cover.right() - 55, cy = cover.y + 56;
            auto groove = surface;
            groove.a = 0.6F;
            ctx.add_rounded_rect({ cx - 52, cy - 52, 104, 104 }, groove, 52);
            for(float radius : { 12.F, 36.F, 39.F, 42.F, 45.F, 50.F })
            {
                ctx.add_border({ cx - radius, cy - radius, 2 * radius, 2 * radius }, hue, 1, radius);
            }
            ctx.add_rounded_rect({ cx - 7, cy - 7, 14, 14 }, hue, 7);
            ctx.pop_container();
            ctx.pop_container();
        }
        ctx.add_border(a, active ? accent : theme_color("border-color", {}), active ? 2 : 1, 14);
        const float x = a.x + (list_ ? measure_text("XBE", font_).width + 30 : 14);
        const float y = a.y + (list_ ? 9.F : 92.F);
        const float width = std::max(0.F, a.right() - x - 12);
        const nk::FontDescriptor small{ .size = 11, .weight = nk::FontWeight::Bold };
        const float type_y = list_ ? a.y + (a.height - measure_text(type_, small).height) / 2 : a.y + 12;
        ctx.add_text({ a.x + 14, type_y }, type_, is_sensitive() ? accent : ink, small);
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
