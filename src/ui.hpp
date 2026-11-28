#pragma once

#include "ui.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <functional>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace xui {

using Point = xui_point;
using Rect = xui_rect;

struct Color {
    std::uint8_t r;
    std::uint8_t g;
    std::uint8_t b;
    std::uint8_t a = 255;
};

using WidgetId = std::size_t;

struct ButtonStyle {
    Color normal = {33, 89, 162};
    Color hover = {39, 109, 195};
    Color pressed = {25, 68, 124};
    Color text = {255, 255, 255};
    float text_size = 16.0f;
};

struct TreeNode {
    std::string id;
    std::string label;
    std::vector<TreeNode> children;
    bool expanded = false;
};

struct TreeStyle {
    Color background = {26, 35, 49};
    Color hover = {40, 54, 73};
    Color selected = {43, 77, 120};
    Color text = {225, 235, 248};
    Color indicator = {142, 165, 193};
    float row_height = 24.0f;
    float indent = 16.0f;
    float text_size = 15.0f;
};

class Ui {
public:
    explicit Ui(Color background) : instance_(xui_create(native(background)))
    {
        if (!instance_) throw std::bad_alloc{};
    }
    ~Ui() { xui_destroy(instance_); }
    Ui(const Ui&) = delete;
    Ui& operator=(const Ui&) = delete;
    xui_ui* native_handle() { return instance_; }
    const xui_ui* native_handle() const { return instance_; }

    static constexpr WidgetId root = XUI_ROOT;

    // Child coordinates are relative to their parent's top-left corner.
    WidgetId add_panel(WidgetId parent, Rect bounds, Color color)
    {
        return checked_id(xui_add_panel(instance_, parent, bounds, native(color)));
    }
    WidgetId add_label(WidgetId parent, Rect bounds, const std::string& text, float size, Color color)
    {
        return checked_id(xui_add_label(instance_, parent, bounds, text.c_str(), size, native(color)));
    }
    WidgetId add_button(WidgetId parent, Rect bounds, std::string text, std::function<void()> on_click,
                        std::optional<ButtonStyle> style = std::nullopt)
    {
        xui_button_style adapted{};
        if (style) {
            adapted = {native(style->normal), native(style->hover), native(style->pressed),
                native(style->text), style->text_size};
        }
        return add_with_callback(buttons_, std::move(on_click), [&](auto* callback) {
            return xui_add_button(instance_, parent, bounds, text.c_str(),
                callback ? &click : nullptr, callback, style ? &adapted : nullptr);
        });
    }
    // Node IDs must be unique within the tree. Views passed to on_select live for the call.
    WidgetId add_tree(WidgetId parent, Rect bounds, std::vector<TreeNode> nodes,
                      std::function<void(std::string_view id, std::string_view label)> on_select,
                      std::optional<TreeStyle> style = std::nullopt)
    {
        std::vector<xui_tree_node> flat;
        flatten(nodes, 0, flat);
        xui_tree_style adapted{};
        if (style) {
            adapted = {native(style->background), native(style->hover), native(style->selected),
                native(style->text), native(style->indicator), style->row_height, style->indent, style->text_size};
        }
        return add_with_callback(selections_, std::move(on_select), [&](auto* callback) {
            return xui_add_tree(instance_, parent, bounds, flat.data(), flat.size(),
                callback ? &select : nullptr, callback, style ? &adapted : nullptr);
        });
    }
    void set_text(WidgetId id, const std::string& text)
    {
        check(xui_set_text(instance_, id, text.c_str()));
    }
    void set_bounds(WidgetId id, Rect bounds) { check(xui_set_bounds(instance_, id, bounds)); }
    void set_tree_nodes(WidgetId id, const std::vector<TreeNode>& nodes, bool scroll_to_end = false)
    {
        std::vector<xui_tree_node> flat;
        flatten(nodes, 0, flat);
        check(xui_set_tree_nodes(instance_, id, flat.data(), flat.size(), scroll_to_end));
    }
    void refresh_tree_nodes(WidgetId id, const std::vector<TreeNode>& nodes, std::string_view selection)
    {
        std::vector<xui_tree_node> flat;
        flatten(nodes, 0, flat);
        const std::string selected(selection);
        check(xui_refresh_tree_nodes(instance_, id, flat.data(), flat.size(), selected.c_str()));
    }
    void resize(float width, float height) { xui_resize(instance_, width, height); }

    bool pointer_move(Point position) { return xui_pointer_move(instance_, position); }
    bool pointer_leave() { return xui_pointer_leave(instance_); }
    bool pointer_down(Point position) { return xui_pointer_down(instance_, position); }
    bool pointer_up(Point position)
    {
        const bool changed = xui_pointer_up(instance_, position);
        if (auto error = std::exchange(callback_error_, {})) std::rethrow_exception(error);
        return changed;
    }
    bool pointer_scroll(Point position, float rows) { return xui_pointer_scroll(instance_, position, rows); }
    bool cancel_pointer() { return xui_cancel_pointer(instance_); }
    unsigned dispatch_input(const xui_input_event& event)
    {
        const auto changed = xui_dispatch_input(instance_, &event);
        if (auto error = std::exchange(callback_error_, {})) std::rethrow_exception(error);
        return changed;
    }

private:
    template<typename Fn> struct Callback {
        Ui* owner;
        Fn fn;
    };
    using ButtonCallback = Callback<std::function<void()>>;
    using TreeCallback = Callback<std::function<void(std::string_view, std::string_view)>>;

    static xui_color native(Color value) { return {value.r, value.g, value.b, value.a}; }
    static void check(bool ok)
    {
        if (!ok) throw std::runtime_error("xui widget operation failed");
    }
    static WidgetId checked_id(WidgetId id)
    {
        check(id != XUI_INVALID_WIDGET);
        return id;
    }
    static void flatten(const std::vector<TreeNode>& nodes, std::size_t depth, std::vector<xui_tree_node>& out)
    {
        for (const auto& node : nodes) {
            out.push_back({node.id.c_str(), node.label.c_str(), depth, node.expanded});
            flatten(node.children, depth + 1, out);
        }
    }
    template<typename Fn, typename Add>
    WidgetId add_with_callback(std::deque<Callback<Fn>>& callbacks, Fn fn, Add add)
    {
        if (!fn) return checked_id(add(static_cast<Callback<Fn>*>(nullptr)));
        callbacks.push_back({this, std::move(fn)});
        const WidgetId id = add(&callbacks.back());
        if (id == XUI_INVALID_WIDGET) callbacks.pop_back();
        return checked_id(id);
    }
    static void click(void* context) noexcept
    {
        auto& callback = *static_cast<ButtonCallback*>(context);
        try { callback.fn(); } catch (...) { callback.owner->callback_error_ = std::current_exception(); }
    }
    static void select(void* context, const char* id, const char* label) noexcept
    {
        auto& callback = *static_cast<TreeCallback*>(context);
        try { callback.fn(id, label); } catch (...) { callback.owner->callback_error_ = std::current_exception(); }
    }
    std::deque<ButtonCallback> buttons_;
    std::deque<TreeCallback> selections_;
    std::exception_ptr callback_error_;
    xui_ui* instance_;
};

} // namespace xui
