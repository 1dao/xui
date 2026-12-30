#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE
#elif !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "json.h"
#include "layout.h"
#include "utils.h"
#include "../examples/workspace_directory.h"

#include <locale.h>
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <wchar.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#define CHECK(expr) do { \
    if (!(expr)) { fprintf(stderr, "C API check failed at line %d: %s\n", __LINE__, #expr); exit(1); } \
} while (0)

typedef struct {
    xui_ui *ui;
    xui_widget_id tree;
    int clicks, selections, tree_rows;
    int textures;
    unsigned rounded_focus_paints;
    unsigned bold_labels;
    xui_color button, override;
    xui_rect clip;
} fixture;

static void set_clip(void *context, xui_rect clip)
{
    ((fixture *)context)->clip = clip;
}

static void fill(void *context, xui_rect bounds, xui_color color)
{
    fixture *test = context;
    if (bounds.y == 60 && bounds.width == 64) {
        if (bounds.x == 0) test->button = color;
        if (bounds.x == 74) test->override = color;
    }
}

static bool measure(void *context, const char *text, float size, xui_point *extent)
{
    CHECK(context && strcmp(text, "Click") == 0);
    *extent = (xui_point){size * 5, size};
    return true;
}

static void draw_texture(void *context, xui_texture texture, xui_rect source, xui_rect bounds)
{
    fixture *test = context;
    CHECK(texture == &test->textures && source.x == 2 && source.width == 8);
    CHECK(bounds.x == 12 && bounds.y == 98 && bounds.width == 24 && bounds.height == 16);
    CHECK(test->clip.x == 12 && test->clip.height == 16);
    ++test->textures;
}

static void draw_text(void *context, xui_rect bounds, const char *text, float size,
                      xui_color color, xui_text_alignment alignment)
{
    fixture *test = context;
    (void)bounds;
    (void)size;
    (void)color;
    if (alignment == XUI_TEXT_LEADING) {
        ++test->tree_rows;
        CHECK(test->clip.x == 8 && test->clip.width == 112 && test->clip.height == 48);
    } else {
        CHECK(strcmp(text, "Click") == 0);
    }
}

static void click(void *context)
{
    ++((fixture *)context)->clicks;
}

static void count_bold_label(void *context, xui_rect bounds, const char *text, float size,
    xui_color color, xui_text_alignment alignment)
{
    (void)bounds;
    (void)color;
    CHECK(strcmp(text, "会话标题") == 0 && size == 16 && alignment == XUI_TEXT_LEADING);
    ++((fixture *)context)->bold_labels;
}

static void ignore_label(void *context, xui_rect bounds, const char *text, float size,
    xui_color color, xui_text_alignment alignment)
{
    (void)context;
    (void)bounds;
    (void)text;
    (void)size;
    (void)color;
    (void)alignment;
}

static void test_bold_label(void)
{
    const char json[] = "{\"type\":\"panel\",\"id\":\"root\",\"width\":128,\"height\":64,\"children\":["
        "{\"type\":\"label\",\"id\":\"heading\",\"width\":100,\"height\":32,"
        "\"text\":\"会话标题\",\"size\":16,\"bold\":true},"
        "{\"type\":\"label\",\"id\":\"other\",\"width\":100,\"height\":32,\"text\":\"regular\"}]}";
    xui_ui *ui = xui_create((xui_color){0});
    CHECK(ui);
    xui_resize(ui, 128, 64);
    xui_layout_error error;
    xui_layout *layout = xui_layout_load(ui, XUI_ROOT, json, sizeof(json) - 1, &error);
    CHECK(layout);
    fixture test = {0};
    const xui_renderer renderer = {.context = &test, .set_clip = set_clip,
        .fill_rectangle = fill, .draw_text = ignore_label, .draw_bold_text = count_bold_label};
    xui_draw(ui, &renderer);
    CHECK(test.bold_labels == 1);
    xui_layout_free(layout);
    xui_destroy(ui);
}

static void test_button_shortcut(void)
{
    fixture test = {0};
    const xui_button_action action = {XUI_KEY_ENTER, XUI_MOD_CONTROL, click, &test};
    xui_input_event event = {.type = XUI_INPUT_KEY_DOWN, .data.key = {XUI_KEY_ENTER, false}};

    CHECK(!xui_dispatch_button_shortcut(&action, &event, true));
    event.modifiers = XUI_MOD_CONTROL | XUI_MOD_SHIFT;
    CHECK(!xui_dispatch_button_shortcut(&action, &event, true));
    event.modifiers = XUI_MOD_CONTROL;
    event.type = XUI_INPUT_KEY_UP;
    CHECK(!xui_dispatch_button_shortcut(&action, &event, true));
    event.type = XUI_INPUT_KEY_DOWN;
    event.data.key.code = XUI_KEY_SPACE;
    CHECK(!xui_dispatch_button_shortcut(&action, &event, true));
    event.data.key.code = XUI_KEY_ENTER;
    CHECK(xui_dispatch_button_shortcut(&action, &event, false) && test.clicks == 0);
    event.data.key.repeat = true;
    CHECK(xui_dispatch_button_shortcut(&action, &event, true) && test.clicks == 0);
    event.data.key.repeat = false;
    CHECK(xui_dispatch_button_shortcut(&action, &event, true) && test.clicks == 1);
    xui_invoke_button_action(&action);
    CHECK(test.clicks == 2);
}

static void rounded_focus_fill(void *context, xui_rect bounds, float radius, xui_color color)
{
    fixture *test = context;
    const xui_theme theme = xui_get_theme(test->ui);
    CHECK(test->rounded_focus_paints++ == 0);
    CHECK(bounds.x == 4 && bounds.y == 8 && bounds.width == 60 && bounds.height == 28 && radius == 6);
    CHECK(memcmp(&theme.button.normal, &color, sizeof(color)) == 0);
}

static void rounded_focus_stroke(void *context, xui_rect bounds, float radius, float width, xui_color color)
{
    fixture *test = context;
    const xui_theme theme = xui_get_theme(test->ui);
    CHECK(test->rounded_focus_paints++ == 1);
    CHECK(bounds.x == 4 && bounds.y == 8 && bounds.width == 60 && bounds.height == 28 && radius == 6 && width == 1);
    const xui_color expected = theme.control.outline.a ? theme.control.outline : theme.tree.indicator;
    CHECK(memcmp(&expected, &color, sizeof(color)) == 0);
}

static void test_rounded_button_focus(void)
{
    fixture test = {0};
    test.ui = xui_create((xui_color){0, 0, 0, 255});
    CHECK(test.ui);
    xui_resize(test.ui, 128, 64);
    const xui_widget_id button = xui_add_button(test.ui, XUI_ROOT, (xui_rect){4, 8, 60, 28}, "Click", NULL, NULL, NULL);
    CHECK(xui_set_corner_radius(test.ui, button, 6) && xui_focus(test.ui, button));
    const xui_renderer renderer = {.context = &test, .set_clip = set_clip, .fill_rectangle = fill,
        .draw_text = draw_text, .fill_rounded_rectangle = rounded_focus_fill,
        .stroke_rounded_rectangle = rounded_focus_stroke};
    xui_draw(test.ui, &renderer);
    CHECK(test.rounded_focus_paints == 2);
    xui_theme theme = xui_get_theme(test.ui);
    theme.control.outline = (xui_color){208, 216, 215, 255};
    CHECK(xui_set_theme(test.ui, &theme));
    test.rounded_focus_paints = 0;
    xui_draw(test.ui, &renderer);
    CHECK(test.rounded_focus_paints == 2);
    xui_destroy(test.ui);
}

static void select_node(void *context, const char *id, const char *label)
{
    fixture *test = context;
    ++test->selections;
    CHECK(strcmp(id, "child") == 0);
    CHECK(xui_set_tree_nodes(test->ui, test->tree, NULL, 0, false));
    CHECK(strcmp(label, "子节点") == 0);
}

static unsigned key(xui_ui *ui, xui_input_type type, xui_key code, unsigned modifiers, bool repeat)
{
    const xui_input_event event = {.type = type, .modifiers = modifiers, .data.key = {code, repeat}};
    return xui_dispatch_input(ui, &event);
}

static bool input_handler(void *context, const xui_input_event *event)
{
    unsigned *received = context;
    if (event->type == XUI_INPUT_KEY_UP && event->data.key.code == XUI_KEY_C &&
        event->modifiers == XUI_MOD_CONTROL) *received |= 1;
    else if (event->type == XUI_INPUT_TEXT && strcmp(event->data.text, "你好") == 0) *received |= 2;
    else if (event->type == XUI_INPUT_POINTER_DOWN && event->data.pointer.button == XUI_POINTER_SECONDARY) *received |= 4;
    else if (event->type == XUI_INPUT_SCROLL && event->data.scroll.x == 3 && event->data.scroll.y == 0) *received |= 8;
    else return false;
    return true;
}

static void test_input(void)
{
    fixture test = {.ui = xui_create((xui_color){0, 0, 0, 255})};
    CHECK(test.ui);
    xui_resize(test.ui, 240, 120);
    const xui_widget_id button = xui_add_button(test.ui, XUI_ROOT, (xui_rect){0, 0, 90, 30},
        "Click", click, &test, NULL);
    const xui_tree_node nodes[] = {{"parent", "父节点", 0, false}, {"child", "子节点", 1, false}};
    test.tree = xui_add_tree(test.ui, XUI_ROOT, (xui_rect){0, 40, 180, 24}, nodes, 2, select_node, &test, NULL);
    CHECK(test.tree != XUI_INVALID_WIDGET && button != XUI_INVALID_WIDGET);
    const unsigned handled = XUI_INPUT_HANDLED | XUI_INPUT_REDRAW;
    CHECK(key(test.ui, XUI_INPUT_KEY_DOWN, XUI_KEY_TAB, 0, false) == handled);
    CHECK(xui_focused_widget(test.ui) == button);
    CHECK(key(test.ui, XUI_INPUT_KEY_DOWN, XUI_KEY_ENTER, 0, false) == handled);
    CHECK(key(test.ui, XUI_INPUT_KEY_DOWN, XUI_KEY_ENTER, 0, true) == handled && test.clicks == 1);
    CHECK(key(test.ui, XUI_INPUT_KEY_DOWN, XUI_KEY_TAB, XUI_MOD_SHIFT, false) == handled);
    CHECK(xui_focused_widget(test.ui) == test.tree);
    CHECK(key(test.ui, XUI_INPUT_KEY_DOWN, XUI_KEY_HOME, 0, false) == handled);
    CHECK(key(test.ui, XUI_INPUT_KEY_DOWN, XUI_KEY_RIGHT, 0, false) == handled);
    CHECK(key(test.ui, XUI_INPUT_KEY_DOWN, XUI_KEY_DOWN, 0, false) == handled);
    CHECK(test.selections == 0);
    CHECK(key(test.ui, XUI_INPUT_KEY_DOWN, XUI_KEY_ENTER, 0, false) == handled && test.selections == 1);

    CHECK(xui_focus(test.ui, button));
    unsigned received = 0;
    CHECK(xui_set_input_handler(test.ui, button, input_handler, &received));
    CHECK(key(test.ui, XUI_INPUT_KEY_UP, XUI_KEY_C, XUI_MOD_CONTROL, false) == handled);
    xui_input_event event = {.type = XUI_INPUT_TEXT, .data.text = "你好"};
    CHECK(xui_dispatch_input(test.ui, &event) == handled);
    event = (xui_input_event){.type = XUI_INPUT_POINTER_DOWN, .data.pointer = {{8, 8}, XUI_POINTER_SECONDARY}};
    CHECK(xui_dispatch_input(test.ui, &event) == handled && test.clicks == 1);
    event = (xui_input_event){.type = XUI_INPUT_SCROLL, .data.scroll = {{8, 8}, 3, 0}};
    CHECK(xui_dispatch_input(test.ui, &event) == handled && received == 15);
    event = (xui_input_event){.type = XUI_INPUT_POINTER_DOWN, .data.pointer = {{8, 8}, XUI_POINTER_PRIMARY}};
    CHECK(xui_dispatch_input(test.ui, &event) == (handled | XUI_INPUT_CAPTURE));
    event.type = XUI_INPUT_FOCUS_LOST;
    CHECK(xui_dispatch_input(test.ui, &event) == XUI_INPUT_REDRAW);
    CHECK(xui_focused_widget(test.ui) == XUI_INVALID_WIDGET);
    event = (xui_input_event){.type = XUI_INPUT_POINTER_UP, .data.pointer = {{8, 8}, XUI_POINTER_PRIMARY}};
    CHECK(!(xui_dispatch_input(test.ui, &event) & XUI_INPUT_HANDLED) && test.clicks == 1);
    xui_destroy(test.ui);
}

typedef struct {
    unsigned moves, releases, cancels;
    xui_point release;
    bool custom_press;
} pointer_probe;

static bool record_pointer(void *context, const xui_input_event *event)
{
    pointer_probe *probe = context;
    switch (event->type) {
    case XUI_INPUT_POINTER_DOWN:
        return probe->custom_press;
    case XUI_INPUT_POINTER_MOVE:
        ++probe->moves;
        return probe->custom_press;
    case XUI_INPUT_POINTER_UP:
        ++probe->releases;
        probe->release = event->data.pointer.position;
        return probe->custom_press;
    case XUI_INPUT_POINTER_CANCEL:
        ++probe->cancels;
        return true;
    default:
        return false;
    }
}

static unsigned primary_pointer(xui_ui *ui, xui_input_type type, xui_point position)
{
    const xui_input_event event = {.type = type, .data.pointer = {position, XUI_POINTER_PRIMARY}};
    return xui_dispatch_input(ui, &event);
}

static bool click_primary(xui_ui *ui, xui_point position)
{
    return (primary_pointer(ui, XUI_INPUT_POINTER_DOWN, position) & XUI_INPUT_CAPTURE) &&
           (primary_pointer(ui, XUI_INPUT_POINTER_UP, position) & XUI_INPUT_HANDLED);
}

static bool measure_line(void *context, const char *text, float size, xui_point *extent)
{
    (void)context;
    *extent = (xui_point){(float)strlen(text) * 4, size};
    return true;
}

static void check_line(void *context, xui_rect bounds, const char *text, float size,
                       xui_color color, xui_text_alignment alignment)
{
    (void)bounds; (void)color;
    if (alignment != XUI_TEXT_LEADING) return;
    CHECK(size == 12 && strstr(text, "...") && (strlen(text) - 3) % 3 == 0);
    ++((fixture *)context)->tree_rows;
}

static void test_row_actions(void)
{
    const char json[] = "{\"type\":\"tree\",\"id\":\"log\",\"width\":120,\"height\":40,"
        "\"size\":12,\"row_height\":20,\"overflow\":\"ellipsis\"}";
    fixture test = {.ui = xui_create((xui_color){0})};
    xui_resize(test.ui, 150, 90);
    xui_layout *layout = xui_layout_load(test.ui, XUI_ROOT, json, sizeof(json)-1, NULL);
    CHECK(layout);
    test.tree = xui_layout_find(layout, "log");
    const char *label = "日志测试日志测试日志测试日志测试";
    const xui_tree_node nodes[] = {{"a",label,0,false},{"b",label,0,false},{"c",label,0,false}};
    CHECK(xui_set_tree_nodes(test.ui, test.tree, nodes, 3, false));
    xui_widget_id button = xui_add_button(test.ui, XUI_ROOT, (xui_rect){0,0,16,16}, "x", click, &test, NULL);
    CHECK(xui_attach_node_action(test.ui, test.tree, "b", button, 3, true));
    xui_rect bounds;
    CHECK(!xui_get_visible_bounds(test.ui, button, &bounds));
    primary_pointer(test.ui, XUI_INPUT_POINTER_MOVE, (xui_point){35,25});
    CHECK(xui_get_visible_bounds(test.ui, button, &bounds) && bounds.y == 22);
    CHECK(click_primary(test.ui, (xui_point){bounds.x+5, bounds.y+5}) && test.clicks == 1);
    CHECK(xui_attach_node_action(test.ui, test.tree, "b", button, 3, false));
    CHECK(xui_tree_set_scroll(test.ui, test.tree, 20));
    CHECK(xui_get_visible_bounds(test.ui, button, &bounds) && bounds.y == 2);
    CHECK(!xui_tree_node_bounds(test.ui, test.tree, "a", &bounds));
    xui_renderer renderer = {.context=&test, .set_clip=set_clip, .fill_rectangle=fill,
        .draw_text=check_line, .measure_text=measure_line};
    xui_draw(test.ui, &renderer);
    CHECK(test.tree_rows == 2);
    const char *key, *full;
    CHECK(xui_tree_set_selection(test.ui, test.tree, "b") &&
        xui_tree_get_selection(test.ui, test.tree, &key, &full) && !strcmp(full, label));
    xui_layout_free(layout);
    xui_destroy(test.ui);
}

static void test_pointer_capture(void)
{
    fixture first = {.ui = xui_create((xui_color){0, 0, 0, 255})};
    CHECK(first.ui);
    xui_resize(first.ui, 200, 100);
    fixture second = {0};
    const xui_widget_id a = xui_add_button(first.ui, XUI_ROOT, (xui_rect){10, 10, 60, 30}, "A", click, &first, NULL);
    const xui_widget_id b = xui_add_button(first.ui, XUI_ROOT, (xui_rect){85, 10, 60, 30}, "B", click, &second, NULL);
    pointer_probe origin = {0}, destination = {0};
    CHECK(xui_set_input_handler(first.ui, a, record_pointer, &origin));
    CHECK(xui_set_input_handler(first.ui, b, record_pointer, &destination));
    const xui_point inside = {30, 24}, over_other = {100, 24}, outside = {-10, -10};

    CHECK(primary_pointer(first.ui, XUI_INPUT_POINTER_DOWN, inside) & XUI_INPUT_CAPTURE);
    CHECK(primary_pointer(first.ui, XUI_INPUT_POINTER_MOVE, over_other) & XUI_INPUT_HANDLED);
    CHECK(primary_pointer(first.ui, XUI_INPUT_POINTER_UP, over_other) & XUI_INPUT_HANDLED);
    CHECK(origin.moves == 1 && origin.releases == 1 && origin.release.x == over_other.x);
    CHECK(destination.moves == 0 && destination.releases == 0);
    CHECK(first.clicks == 0 && second.clicks == 0);

    CHECK(primary_pointer(first.ui, XUI_INPUT_POINTER_DOWN, inside) & XUI_INPUT_CAPTURE);
    primary_pointer(first.ui, XUI_INPUT_POINTER_MOVE, outside);
    primary_pointer(first.ui, XUI_INPUT_POINTER_MOVE, inside);
    primary_pointer(first.ui, XUI_INPUT_POINTER_UP, inside);
    CHECK(first.clicks == 1);

    origin.custom_press = true;
    CHECK(primary_pointer(first.ui, XUI_INPUT_POINTER_DOWN, inside) & XUI_INPUT_CAPTURE);
    CHECK(primary_pointer(first.ui, XUI_INPUT_POINTER_MOVE, outside) & XUI_INPUT_HANDLED);
    CHECK(primary_pointer(first.ui, XUI_INPUT_POINTER_UP, outside) & XUI_INPUT_HANDLED);
    CHECK(origin.release.x == outside.x && origin.release.y == outside.y);

    CHECK(primary_pointer(first.ui, XUI_INPUT_POINTER_DOWN, inside) & XUI_INPUT_CAPTURE);
    const xui_input_event lost = {.type = XUI_INPUT_FOCUS_LOST};
    CHECK(xui_dispatch_input(first.ui, &lost) & XUI_INPUT_HANDLED);
    CHECK(origin.cancels == 1 && xui_focused_widget(first.ui) == XUI_INVALID_WIDGET);
    CHECK(!(primary_pointer(first.ui, XUI_INPUT_POINTER_UP, outside) & XUI_INPUT_HANDLED));
    CHECK(first.clicks == 1 && second.clicks == 0);
    xui_destroy(first.ui);
}

typedef struct {
    char id;
    unsigned selections;
} scroll_probe;

static void select_scroll_row(void *context, const char *id, const char *label)
{
    (void)label;
    scroll_probe *probe = context;
    probe->id = *id;
    ++probe->selections;
}

static void test_splitter(void)
{
    xui_splitter splitter = {.axis = XUI_SPLIT_X, .hit_size = 10, .first_min = 40, .second_min = 50};
    CHECK(xui_splitter_clamp(&splitter, 25, 200) == 40);
    CHECK(xui_splitter_clamp(&splitter, 180, 200) == 150);
    CHECK(xui_splitter_clamp(&splitter, 80, 75) == 40);
    CHECK(xui_splitter_clamp(&splitter, 80, 30) == 30);
    CHECK(xui_splitter_clamp(&splitter, 80, 0) == 0);

    const xui_rect first = {10, 20, 60, 100};
    const xui_rect vertical = xui_splitter_bounds(&splitter, first);
    CHECK(vertical.x == 65 && vertical.y == 20 && vertical.width == 10 && vertical.height == 100);
    CHECK(!xui_splitter_begin(&splitter, vertical, (xui_point){75, 30}));
    CHECK(xui_splitter_begin(&splitter, vertical, (xui_point){67, 30}));
    CHECK(!xui_splitter_begin(&splitter, vertical, (xui_point){72, 30}));
    float position = 0;
    CHECK(xui_splitter_move(&splitter, (xui_point){67, 30}, &position) && position == 70);
    CHECK(xui_splitter_move(&splitter, (xui_point){107, 5}, &position) && position == 110);
    xui_splitter_cancel(&splitter);
    CHECK(!xui_splitter_move(&splitter, (xui_point){107, 5}, &position));

    splitter.axis = XUI_SPLIT_Y;
    const xui_rect horizontal = xui_splitter_bounds(&splitter, first);
    CHECK(horizontal.x == 10 && horizontal.y == 115 && horizontal.width == 60 && horizontal.height == 10);
    CHECK(xui_splitter_begin(&splitter, horizontal, (xui_point){30, 123}));
    CHECK(xui_splitter_move(&splitter, (xui_point){8, 103}, &position) && position == 100);
    const xui_rect empty = xui_splitter_bounds(&splitter, (xui_rect){0});
    CHECK(!xui_splitter_hit(empty, (xui_point){0, 0}));
}

static void test_scrollbar(void)
{
    xui_ui *ui = xui_create((xui_color){0, 0, 0, 255});
    CHECK(ui);
    xui_resize(ui, 200, 100);
    scroll_probe probe = {0};
    const xui_tree_node nodes[] = {
        {"1", "First", 0, false}, {"2", "Second", 0, false}, {"3", "Third", 0, false},
        {"4", "Fourth", 0, false}, {"5", "Fifth", 0, false}, {"6", "Sixth", 0, false},
    };
    const xui_widget_id tree = xui_add_tree(ui, XUI_ROOT, (xui_rect){4, 4, 120, 48}, nodes, 5,
        select_scroll_row, &probe, NULL);
    CHECK(tree != XUI_INVALID_WIDGET);
    const xui_point thumb = {118, 12}, top_row = {48, 12}, bottom_row = {48, 40};
    const xui_point above = {150, -10}, below = {150, 130}, track = {118, 44};
    CHECK(primary_pointer(ui, XUI_INPUT_POINTER_DOWN, thumb) & XUI_INPUT_CAPTURE);
    CHECK(xui_set_tree_nodes(ui, tree, nodes, 6, true));
    CHECK(primary_pointer(ui, XUI_INPUT_POINTER_MOVE, above) & XUI_INPUT_HANDLED);
    CHECK(primary_pointer(ui, XUI_INPUT_POINTER_UP, above) & XUI_INPUT_HANDLED);
    CHECK(probe.selections == 0);
    CHECK(click_primary(ui, top_row) && probe.id == '1');

    CHECK(primary_pointer(ui, XUI_INPUT_POINTER_DOWN, track) & XUI_INPUT_CAPTURE);
    CHECK(primary_pointer(ui, XUI_INPUT_POINTER_UP, track) & XUI_INPUT_HANDLED);
    CHECK(probe.selections == 1);
    CHECK(click_primary(ui, top_row) && probe.id == '3');

    CHECK(xui_set_tree_nodes(ui, tree, nodes, 6, false));
    CHECK(primary_pointer(ui, XUI_INPUT_POINTER_DOWN, thumb) & XUI_INPUT_CAPTURE);
    CHECK(primary_pointer(ui, XUI_INPUT_POINTER_MOVE, below) & XUI_INPUT_HANDLED);
    CHECK(primary_pointer(ui, XUI_INPUT_POINTER_UP, below) & XUI_INPUT_HANDLED);
    CHECK(probe.selections == 2);
    CHECK(click_primary(ui, bottom_row) && probe.id == '6');
    xui_destroy(ui);
}

typedef struct {
    unsigned ranges;
    bool focus_top, focus_corner, focus_interior, selection_fill, custom_selection_fill;
} text_probe;

static bool hit_utf8(void *context, const char *text, float size, xui_rect bounds, xui_point point, size_t *offset)
{
    (void)context;
    (void)size;
    size_t column = point.x > bounds.x ? (size_t)((point.x - bounds.x) / 10) : 0;
    *offset = 0;
    while (text[*offset] && column) {
        ++*offset;
        while (((unsigned char)text[*offset] & 0xc0) == 0x80) ++*offset;
        --column;
    }
    return true;
}

static bool range_utf8(void *context, const char *text, float size, xui_rect bounds, size_t start, size_t end,
    xui_text_rect_fn emit, void *output)
{
    (void)size;
    CHECK(start < end && end <= strlen(text));
    CHECK(((unsigned char)text[start] & 0xc0) != 0x80 && ((unsigned char)text[end] & 0xc0) != 0x80);
    text_probe *probe = context;
    ++probe->ranges;
    emit(output, (xui_rect){bounds.x, bounds.y, 10, bounds.height});
    return true;
}

static void selection_clip(void *context, xui_rect rect) { (void)context; (void)rect; }
static bool covers(xui_rect rect, float x, float y)
{
    return x >= rect.x && x < rect.x + rect.width && y >= rect.y && y < rect.y + rect.height;
}

static void selection_fill(void *context, xui_rect rect, xui_color color)
{
    text_probe *probe = context;
    if (color.r == 73 && color.g == 72 && color.b == 62 && color.a == 255) probe->selection_fill = true;
    if (color.r == 105 && color.g == 191 && color.b == 161 && color.a == 192) probe->custom_selection_fill = true;
    if (color.r != 233 || color.g != 13 || color.b != 111) return;
    probe->focus_top |= covers(rect, 25, 4.5f);
    probe->focus_corner |= covers(rect, 4.5f, 4.5f);
    probe->focus_interior |= covers(rect, 25, 20);
}
static void selection_text(void *context, xui_rect rect, const char *text, float size, xui_color color,
    xui_text_alignment alignment)
{
    (void)context; (void)rect; (void)text; (void)size; (void)color; (void)alignment;
}

static void test_text_selection(void)
{
    xui_ui *ui = xui_create((xui_color){0, 0, 0, 255});
    CHECK(ui);
    xui_resize(ui, 200, 120);
    xui_tree_node rows[] = {
        {"0", "中文AB", 0, false}, {"1", "😀尾", 0, false},
        {"2", "next", 0, false}, {"3", "appended", 0, false},
    };
    const bool continued[] = {false, true, false, false};
    const xui_widget_id tree = xui_add_tree(ui, XUI_ROOT, (xui_rect){4, 4, 150, 96}, rows, 3, NULL, NULL, NULL);
    text_probe probe = {0};
    const xui_text_geometry geometry = {&probe, hit_utf8, range_utf8};
    CHECK(tree != XUI_INVALID_WIDGET && xui_tree_set_text_geometry(ui, tree, &geometry));
    CHECK(xui_set_corner_radius(ui, tree, 16));
    xui_theme theme = xui_get_theme(ui);
    theme.control.outline = (xui_color){233, 13, 111, 255};
    CHECK(xui_set_theme(ui, &theme));
    CHECK(xui_tree_set_continued_rows(ui, tree, continued, 3));
    const xui_point first = {38, 12}, last = {48, 60};
    CHECK(primary_pointer(ui, XUI_INPUT_POINTER_DOWN, last) & XUI_INPUT_CAPTURE);
    CHECK(primary_pointer(ui, XUI_INPUT_POINTER_MOVE, first) & XUI_INPUT_HANDLED);
    CHECK(primary_pointer(ui, XUI_INPUT_POINTER_UP, first) & XUI_INPUT_HANDLED);
    char copied[48] = {0};
    const char expected[] = "文AB😀尾\nne";
    CHECK(xui_tree_copy_text(ui, tree, NULL, 0) == sizeof(expected));
    CHECK(xui_tree_copy_text(ui, tree, copied, sizeof(expected) - 1) == sizeof(expected) && !*copied);
    CHECK(xui_tree_copy_text(ui, tree, copied, sizeof(copied)) == sizeof(expected));
    CHECK(strcmp(copied, expected) == 0);
    char *selection = NULL;
    CHECK(xui_tree_read_selection(ui, tree, &selection));
    CHECK(selection && strcmp(selection, expected) == 0);
    const xui_renderer renderer = {&probe, selection_clip, selection_fill, selection_text, NULL, NULL, NULL};
    xui_draw(ui, &renderer);
    CHECK(probe.ranges == 3 && probe.selection_fill && probe.focus_top && !probe.focus_corner && !probe.focus_interior);
    theme.tree.text_selection = (xui_color){105, 191, 161, 192};
    CHECK(xui_set_theme(ui, &theme));
    probe.selection_fill = false;
    xui_draw(ui, &renderer);
    CHECK(probe.custom_selection_fill && !probe.selection_fill);

    rows[2].label = "next update";
    CHECK(xui_set_tree_nodes(ui, tree, rows, 4, true));
    CHECK(xui_tree_set_continued_rows(ui, tree, continued, 4));
    CHECK(xui_tree_copy_text(ui, tree, copied, sizeof(copied)) == sizeof(expected) && strcmp(copied, expected) == 0);
    rows[1].label = "替换";
    CHECK(xui_refresh_tree_nodes(ui, tree, rows, 4, NULL));
    CHECK(!xui_tree_copy_text(ui, tree, NULL, 0));
    CHECK(strcmp(selection, expected) == 0);
    free(selection);
    CHECK(xui_tree_read_selection(ui, tree, &selection) && !selection);
    xui_destroy(ui);
}

static void copy_action_clip(void *context, xui_rect rect)
{
    (void)context;
    (void)rect;
}

static void copy_action_fill(void *context, xui_rect rect, xui_color color)
{
    unsigned *icons = context;
    if (rect.width == 9 && rect.height == 1 && color.r == 225)
        *icons |= 1u << (unsigned)(rect.y / 24);
}

static void check_copy_icons(xui_ui *ui, unsigned expected)
{
    unsigned icons = 0;
    const xui_renderer renderer = {
        .context = &icons, .set_clip = copy_action_clip,
        .fill_rectangle = copy_action_fill, .draw_text = selection_text,
    };
    xui_draw(ui, &renderer);
    CHECK(icons == expected);
}

static void test_text_disclosure(void)
{
    xui_ui *ui = xui_create((xui_color){0, 0, 0, 255});
    CHECK(ui);
    xui_resize(ui, 180, 90);
    const xui_tree_node rows[] = {{"a", "Title", 0, true}, {"b", "Body", 1, false}};
    const xui_widget_id tree = xui_add_tree(ui, XUI_ROOT, (xui_rect){0, 0, 180, 32}, rows, 2, NULL, NULL, NULL);
    text_probe probe = {0};
    const xui_text_geometry geometry = {&probe, hit_utf8, range_utf8};
    CHECK(tree != XUI_INVALID_WIDGET && xui_tree_set_text_geometry(ui, tree, &geometry));
    float position, limit;
    CHECK(xui_tree_get_scroll(ui, tree, &position, &limit) && limit > 0);
    CHECK(click_primary(ui, (xui_point){12, 12}));
    CHECK(xui_tree_get_scroll(ui, tree, &position, &limit) && limit == 0);
    CHECK(click_primary(ui, (xui_point){12, 12}));
    CHECK(xui_tree_get_scroll(ui, tree, &position, &limit) && limit > 0);
    xui_destroy(ui);
}

static void test_copy_action(void)
{
    xui_ui *ui = xui_create((xui_color){0, 0, 0, 255});
    CHECK(ui);
    xui_resize(ui, 180, 90);
    const xui_tree_node rows[] = {{"answer", "Text", 0, false}, {"copy", "", 0, false}};
    const xui_text_style styles[] = {{0}, {.kind = XUI_TEXT_COPY_ACTION}};
    scroll_probe clicks = {0};
    const xui_widget_id tree = xui_add_tree(ui, XUI_ROOT, (xui_rect){0, 0, 180, 90}, rows, 2,
        select_scroll_row, &clicks, NULL);
    text_probe probe = {0};
    const xui_text_geometry geometry = {&probe, hit_utf8, range_utf8};
    CHECK(tree != XUI_INVALID_WIDGET && xui_tree_set_text_geometry(ui, tree, &geometry));
    CHECK(xui_set_tree_styled_nodes(ui, tree, rows, 2, styles, false, false));
    check_copy_icons(ui, 1u << 1);
    CHECK(click_primary(ui, (xui_point){75, 40}) && clicks.selections == 0);
    CHECK(click_primary(ui, (xui_point){35, 40}) && clicks.selections == 1 && clicks.id == 'c');
    CHECK(click_primary(ui, (xui_point){35, 40}) && clicks.selections == 2);
    xui_destroy(ui);
}

static void test_grouped_copy_actions(void)
{
    xui_ui *ui = xui_create((xui_color){0, 0, 0, 255});
    CHECK(ui);
    xui_resize(ui, 180, 144);
    const xui_tree_node rows[] = {
        {"a", "Text A", 0, false}, {"b", "Text B", 0, false},
        {"copy-a", "", 0, false}, {"copy-b", "", 0, false}, {"other", "Unrelated", 0, false},
    };
    const xui_text_style styles[] = {
        {.action_group = 1}, {.action_group = 2},
        {.kind = XUI_TEXT_COPY_ACTION, .action_group = 1},
        {.kind = XUI_TEXT_COPY_ACTION, .action_group = 2}, {0},
    };
    scroll_probe clicks = {0};
    const xui_widget_id tree = xui_add_tree(ui, XUI_ROOT, (xui_rect){0, 0, 180, 144}, rows, 5,
        select_scroll_row, &clicks, NULL);
    text_probe probe = {0};
    const xui_text_geometry geometry = {&probe, hit_utf8, range_utf8};
    CHECK(tree != XUI_INVALID_WIDGET && xui_tree_set_text_geometry(ui, tree, &geometry));
    CHECK(xui_set_tree_styled_nodes(ui, tree, rows, 5, styles, false, false));
    check_copy_icons(ui, 0);
    CHECK(primary_pointer(ui, XUI_INPUT_POINTER_MOVE, (xui_point){35, 36}) & XUI_INPUT_REDRAW);
    check_copy_icons(ui, 1u << 3);
    CHECK(click_primary(ui, (xui_point){35, 12}) && clicks.selections == 0);
    const xui_input_event leave = {.type = XUI_INPUT_POINTER_LEAVE};
    CHECK(xui_dispatch_input(ui, &leave) & XUI_INPUT_REDRAW);
    check_copy_icons(ui, 1u << 2);
    CHECK(primary_pointer(ui, XUI_INPUT_POINTER_MOVE, (xui_point){75, 84}) & XUI_INPUT_REDRAW);
    check_copy_icons(ui, (1u << 2) | (1u << 3));
    CHECK(click_primary(ui, (xui_point){75, 84}) && clicks.selections == 0);
    CHECK(click_primary(ui, (xui_point){35, 84}) && clicks.selections == 1);
    const xui_input_event lost = {.type = XUI_INPUT_FOCUS_LOST};
    xui_dispatch_input(ui, &lost);
    check_copy_icons(ui, 0);

    CHECK(xui_focus(ui, tree));
    const xui_input_event end = {.type = XUI_INPUT_KEY_DOWN, .data.key = {.code = XUI_KEY_END}};
    const xui_input_event up = {.type = XUI_INPUT_KEY_DOWN, .data.key = {.code = XUI_KEY_UP}};
    const xui_input_event enter = {.type = XUI_INPUT_KEY_DOWN, .data.key = {.code = XUI_KEY_ENTER}};
    CHECK(xui_dispatch_input(ui, &end) & XUI_INPUT_HANDLED);
    check_copy_icons(ui, 0);
    CHECK(xui_dispatch_input(ui, &up) & XUI_INPUT_HANDLED);
    check_copy_icons(ui, 1u << 3);
    CHECK((xui_dispatch_input(ui, &enter) & XUI_INPUT_HANDLED) && clicks.selections == 2);
    xui_destroy(ui);
}

typedef struct {
    float folder_right, label_left;
    int folder_parts;
    bool child_visible;
} folder_probe;

static void record_folder(void *context, xui_rect bounds, xui_color color)
{
    folder_probe *probe = context;
    if (color.r != 180 && color.r != 244) return;
    const float right = bounds.x + bounds.width;
    if (right > probe->folder_right) probe->folder_right = right;
    ++probe->folder_parts;
}

static void record_folder_label(void *context, xui_rect bounds, const char *text, float size,
                                xui_color color, xui_text_alignment alignment)
{
    (void)size;
    (void)color;
    (void)alignment;
    folder_probe *probe = context;
    if (strcmp(text, "Workspace") == 0) probe->label_left = bounds.x;
    if (strcmp(text, "Conversation") == 0) probe->child_visible = true;
}

static void test_folder_row(void)
{
    xui_ui *ui = xui_create((xui_color){0, 0, 0, 255});
    CHECK(ui);
    xui_resize(ui, 180, 60);
    const xui_tree_node nodes[] = {{"group", "Workspace", 0, false}, {"chat", "Conversation", 1, false}};
    const xui_widget_id tree = xui_add_tree(ui, XUI_ROOT, (xui_rect){12, 0, 168, 60}, nodes, 2, NULL, NULL, NULL);
    CHECK(xui_tree_show_folders(ui, tree, true));
    folder_probe probe = {0};
    const xui_renderer renderer = {&probe, selection_clip, record_folder, record_folder_label, NULL, NULL, NULL};
    xui_draw(ui, &renderer);
    CHECK(probe.folder_parts == 3 && probe.label_left - probe.folder_right >= 3 && !probe.child_visible);

    const xui_point icon = {25, 12}, gap = {34, 12}, title = {65, 12};
    CHECK(click_primary(ui, icon));
    xui_draw(ui, &renderer);
    CHECK(probe.child_visible);
    CHECK(click_primary(ui, gap));
    probe.child_visible = false;
    xui_draw(ui, &renderer);
    CHECK(!probe.child_visible);
    CHECK(click_primary(ui, title));
    xui_draw(ui, &renderer);
    CHECK(probe.child_visible);
    CHECK(click_primary(ui, title));
    const xui_input_event double_click = {.type = XUI_INPUT_POINTER_DOUBLE_CLICK, .data.pointer = {title, XUI_POINTER_PRIMARY}};
    CHECK(xui_dispatch_input(ui, &double_click) == (XUI_INPUT_HANDLED | XUI_INPUT_REDRAW));
    probe.child_visible = false;
    xui_draw(ui, &renderer);
    CHECK(probe.child_visible);
    const char *const folder_ids[] = {"chat"};
    CHECK(xui_tree_set_folder_icons(ui, tree, folder_ids, 1));
    probe.folder_parts = 0;
    xui_draw(ui, &renderer);
    CHECK(probe.folder_parts == 6);
    CHECK(xui_tree_set_folder_icons(ui, tree, NULL, 0));
    probe.folder_parts = 0;
    xui_draw(ui, &renderer);
    CHECK(probe.folder_parts == 3);
    xui_destroy(ui);
}

typedef struct {
    xui_widget_id default_button, native_button, tree;
    int default_clicks, native_clicks, selections;
} event_fixture;

static bool accept_layout_event(void *context, xui_action_source source, xui_action_event type, const char *name)
{
    (void)context;
    if (type == XUI_ACTION_CLICK)
        return source != XUI_ACTION_LUA && strcmp(name, "shared.open") == 0;
    return source == XUI_ACTION_LUA && strcmp(name, "shared.open") == 0;
}

static void record_layout_event(void *context, const xui_layout_event *event)
{
    event_fixture *test = context;
    CHECK(strcmp(event->name, "shared.open") == 0);
    if (event->type == XUI_ACTION_SELECT) {
        CHECK(event->id && strcmp(event->id, "tree") == 0);
        CHECK(event->source == XUI_ACTION_LUA && event->widget == test->tree);
        CHECK(strcmp(event->node_id, "first") == 0 && strcmp(event->node_label, "第一行") == 0);
        ++test->selections;
    } else {
        CHECK(event->node_id == NULL && event->node_label == NULL);
        if (event->source == XUI_ACTION_C) {
            CHECK(event->id && strcmp(event->id, "native") == 0);
            CHECK(event->widget == test->native_button);
            ++test->native_clicks;
        } else {
            CHECK(event->id && strcmp(event->id, "default") == 0);
            CHECK(event->source == XUI_ACTION_DEFAULT && event->widget == test->default_button);
            ++test->default_clicks;
        }
    }
}

static void test_json_write(void)
{
    const char source[] = "{\"values\":[null,true,false,18446744073709551615,1.0,-0.0,"
        "1.75,1.7976931348623157e308,4.9406564584124654e-324,[],{}],"
        "\"k\\u0000\":\"\\\"\\\\\\b\\f\\n\\r\\t\\u0000\\u001f\\uD83D\\uDE00\"}";
    json_doc *doc = json_read(source, sizeof(source) - 1, NULL);
    CHECK(doc);
    size_t len;
    char *text = json_write(json_doc_get_root(doc), &len);
    CHECK(text && len == strlen(text));
    CHECK(strstr(text, "\"k\\u0000\"") && strstr(text, "\\u001f"));
    json_doc *copy = json_read(text, len, NULL);
    CHECK(copy);
    size_t copy_len;
    char *copy_text = json_write(json_doc_get_root(copy), &copy_len);
    CHECK(copy_text && copy_len == len && !memcmp(text, copy_text, len));
    json_arr_iter iter = json_arr_iter_with(json_obj_get(json_doc_get_root(copy), "values"));
    CHECK(json_arr_iter_next(&iter)->type == JSON_NULL);
    CHECK(json_get_bool(json_arr_iter_next(&iter)));
    CHECK(json_arr_iter_next(&iter)->type == JSON_FALSE);
    CHECK(json_get_uint(json_arr_iter_next(&iter)) == UINT64_MAX);
    CHECK(!json_is_uint(json_arr_iter_next(&iter)));
    CHECK(signbit(json_get_num(json_arr_iter_next(&iter))));
    CHECK(json_get_num(json_arr_iter_next(&iter)) == 1.75);
    CHECK(json_get_num(json_arr_iter_next(&iter)) == DBL_MAX);
    CHECK(json_get_num(json_arr_iter_next(&iter)) == DBL_TRUE_MIN);
    free(copy_text);
    json_doc_free(copy);
    free(text);
    json_doc_free(doc);

    const char color[] = "#46A0FF";
    const char name[] = "background";
    json_val key = {.type = JSON_STRING, .as.string = {name, sizeof(name) - 1}};
    json_val value = {.type = JSON_STRING, .as.string = {color, sizeof(color) - 1}};
    json_member field = {&key, &value};
    const json_val settings = {.type = JSON_OBJECT, .as.object = {&field, 1}};
    text = json_write(&settings, NULL);
    CHECK(text && !strcmp(text, "{\"background\":\"#46A0FF\"}"));
    free(text);
    text = json_write_pretty(&settings, &len);
    CHECK(text && len == strlen(text) && !strcmp(text, "{\n  \"background\": \"#46A0FF\"\n}\n"));
    free(text);

    char large[300];
    memset(large, 'x', sizeof(large));
    const json_val long_string = {.type = JSON_STRING, .as.string = {large, sizeof(large)}};
    text = json_write(&long_string, &len);
    CHECK(text && len == sizeof(large) + 2 && !memcmp(text + 1, large, sizeof(large)));
    free(text);

    const json_val invalid = {.type = JSON_STRING, .as.string = {"\xC0\xAF", 2}};
    const json_val infinity = {.type = JSON_NUMBER, .as.number = INFINITY};
    json_val cycle = {.type = JSON_ARRAY, .as.array = {&cycle, 1}};
    CHECK(!json_write(&invalid, &len) && len == 0);
    CHECK(!json_write(&infinity, NULL));
    CHECK(!json_write(&cycle, NULL));
}

static void test_layout_number_locale(void)
{
    const char *locales[] = {"C", "ps_AF.UTF-8", "de_DE.UTF-8", "German_Germany.1252"};
    const char json[] = "{\"type\":\"panel\",\"id\":\"page\",\"height\":2.5e1,"
        "\"width\":1.750000000000000000000000000000000000000000000000000000000000000000}";
    for (size_t i = 0; i < sizeof(locales) / sizeof(*locales); ++i) {
        if (!setlocale(LC_NUMERIC, locales[i])) continue;
        xui_ui *ui = xui_create((xui_color){0});
        CHECK(ui);
        xui_layout *layout = xui_layout_load(ui, XUI_ROOT, json, sizeof(json) - 1, NULL);
        CHECK(layout);
        xui_rect bounds;
        CHECK(xui_get_bounds(ui, xui_layout_find(layout, "page"), &bounds));
        CHECK(bounds.width == 1.75f && bounds.height == 25.0f);
        xui_layout_free(layout);
        xui_destroy(ui);

        const json_val number = {.type = JSON_NUMBER, .as.number = 1.75};
        char *text = json_write(&number, NULL);
        CHECK(text && !strcmp(text, "1.75"));
        free(text);
    }
    CHECK(setlocale(LC_NUMERIC, "C"));
}

static void test_layout_metadata(void)
{
    const char good[] = "{\"type\":\"panel\",\"id\":\"page\",\"metadata\":{\"codua_palettes\":{}}}";
    const char *invalid[] = {
        "{\"type\":\"panel\",\"id\":\"page\",\"metadata\":false}",
        "{\"type\":\"panel\",\"id\":\"page\",\"metadata\":{},\"metadata\":{}}",
        "{\"type\":\"panel\",\"id\":\"page\",\"children\":[{\"type\":\"panel\",\"id\":\"child\",\"metadata\":{}}]}",
    };
    xui_ui *ui = xui_create((xui_color){0});
    CHECK(ui);
    xui_layout *layout = xui_layout_load(ui, XUI_ROOT, good, sizeof(good) - 1, NULL);
    CHECK(layout && xui_layout_find(layout, "page"));
    xui_layout_free(layout);
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i) {
        CHECK(!xui_layout_load(ui, XUI_ROOT, invalid[i], strlen(invalid[i]), NULL));
    }
    xui_destroy(ui);
}

static void test_layout_events(void)
{
    char json[] = "{\"type\":\"panel\",\"id\":\"page\",\"width\":180,\"height\":100,\"children\":["
        "{\"type\":\"button\",\"id\":\"default\",\"width\":50,\"height\":25,\"on_click\":\"shared.open\"},"
        "{\"type\":\"button\",\"id\":\"native\",\"left\":60,\"width\":50,\"height\":25,"
        "\"on_click\":{\"source\":\"c\",\"name\":\"shared.open\"}},"
        "{\"type\":\"tree\",\"id\":\"tree\",\"top\":30,\"width\":160,\"height\":60,"
        "\"text_selectable\":false,\"on_select\":{\"source\":\"lua\",\"name\":\"shared.open\"}}]}";
    xui_ui *ui = xui_create((xui_color){0});
    CHECK(ui);
    xui_resize(ui, 200, 120);
    event_fixture test = {0};
    xui_layout_events events = {accept_layout_event, record_layout_event, &test};
    xui_layout_error error;
    CHECK(!xui_layout_load(ui, XUI_ROOT, json, strlen(json), &error));
    CHECK(strstr(error.message, "default: on_click: unresolved") != NULL);
    const char invalid[] = "{\"type\":\"panel\",\"id\":\"page\",\"children\":["
        "{\"type\":\"button\",\"id\":\"ok\",\"on_click\":\"shared.open\"},"
        "{\"type\":\"button\",\"id\":\"bad\",\"on_click\":{\"source\":\"lua\",\"name\":\"shared.open\"}}]}";
    CHECK(!xui_layout_load_events(ui, XUI_ROOT, invalid, strlen(invalid), &events, &error));
    CHECK(strstr(error.message, "bad: on_click: unresolved Lua action") != NULL);
    const char *malformed[] = {
        "{\"type\":\"label\",\"id\":\"bad\",\"on_click\":\"shared.open\"}",
        "{\"type\":\"button\",\"id\":\"bad\",\"on_click\":{\"source\":\"c\",\"source\":\"lua\"}}",
        "{\"type\":\"button\",\"id\":\"bad\",\"on_click\":\"\"}",
    };
    for (size_t i = 0; i < sizeof(malformed) / sizeof(*malformed); ++i) {
        CHECK(!xui_layout_load_events(ui, XUI_ROOT, malformed[i], strlen(malformed[i]), &events, &error));
        CHECK(strstr(error.message, "bad: on_click") != NULL);
    }
    xui_layout *layout = xui_layout_load_events(ui, XUI_ROOT, json, strlen(json), &events, &error);
    CHECK(layout && xui_layout_find(layout, "page") == XUI_ROOT + 1);
    test.default_button = xui_layout_find(layout, "default");
    test.native_button = xui_layout_find(layout, "native");
    test.tree = xui_layout_find(layout, "tree");
    xui_layout_free(layout);
    memset(json, 0, sizeof(json));
    events = (xui_layout_events){0};

    const xui_tree_node node = {"first", "第一行", 0, false};
    CHECK(xui_set_tree_nodes(ui, test.tree, &node, 1, false));
    text_probe probe = {0};
    const xui_text_geometry geometry = {&probe, hit_utf8, range_utf8};
    CHECK(xui_tree_set_text_geometry(ui, test.tree, &geometry));
    CHECK(xui_set_focus_enabled(ui, test.tree, false));
    CHECK(test.default_clicks == 0 && test.native_clicks == 0 && test.selections == 0);
    CHECK(click_primary(ui, (xui_point){10, 10}));
    CHECK(click_primary(ui, (xui_point){65, 10}));
    CHECK(click_primary(ui, (xui_point){40, 44}));
    CHECK(test.default_clicks == 1 && test.native_clicks == 1 && test.selections == 1);
    const char *selected_id, *selected_label;
    CHECK(xui_tree_get_selection(ui, test.tree, &selected_id, &selected_label));
    CHECK(strcmp(selected_id, "first") == 0 && strcmp(selected_label, "第一行") == 0);
    CHECK(xui_tree_set_selection(ui, test.tree, NULL));
    CHECK(xui_tree_get_selection(ui, test.tree, &selected_id, &selected_label));
    CHECK(!selected_id && !selected_label);
    CHECK(xui_tree_set_selection(ui, test.tree, "first") && test.selections == 1);
    CHECK(!xui_tree_set_selection(ui, test.tree, "missing"));
    CHECK(xui_tree_get_selection(ui, test.tree, &selected_id, &selected_label));
    CHECK(strcmp(selected_id, "first") == 0);
    xui_destroy(ui);
}

static void test_native_control_layout(void)
{
    const char json[] = "{\"type\":\"panel\",\"id\":\"form\",\"children\":["
        "{\"type\":\"edit\",\"id\":\"edit\",\"mode\":\"multiline\",\"text\":\"第一行\\n第二行\"},"
        "{\"type\":\"checkbox\",\"id\":\"check\",\"checked\":true},"
        "{\"type\":\"select\",\"id\":\"choice\",\"items\":[\"同名\",\"同名\"],\"selected\":2}]}";
    xui_ui *ui = xui_create((xui_color){0});
    CHECK(ui);
    const char invalid[] = "{\"type\":\"panel\",\"id\":\"form\",\"children\":["
        "{\"type\":\"checkbox\",\"id\":\"check\"},"
        "{\"type\":\"select\",\"id\":\"choice\",\"items\":[\"valid\",false]}]}";
    xui_layout_error error;
    CHECK(!xui_layout_load(ui, XUI_ROOT, invalid, strlen(invalid), &error));
    CHECK(strstr(error.message, "choice:") != NULL);
    xui_layout *layout = xui_layout_load(ui, XUI_ROOT, json, strlen(json), &error);
    CHECK(layout && xui_layout_find(layout, "form") == XUI_ROOT + 1);
    const xui_layout_control *edit = xui_layout_find_control(layout, "edit");
    const xui_layout_control *check = xui_layout_find_control(layout, "check");
    const xui_layout_control *choice = xui_layout_find_control(layout, "choice");
    CHECK(edit && edit->type == XUI_LAYOUT_CONTROL_EDIT && edit->mode == XUI_EDIT_MULTILINE);
    CHECK(strcmp(edit->text, "第一行\n第二行") == 0);
    CHECK(edit->widget == xui_layout_find_slot(layout, "edit"));
    CHECK(check && check->type == XUI_LAYOUT_CONTROL_CHECKBOX && check->value == 1);
    CHECK(choice && choice->type == XUI_LAYOUT_CONTROL_SELECT && choice->value == 2 && choice->item_count == 2);
    CHECK(strcmp(choice->items[0], "同名") == 0 && strcmp(choice->items[1], "同名") == 0);
    CHECK(!xui_layout_find_control(layout, "form") && xui_layout_widget_count(layout) == 4);
    xui_layout_free(layout);
    xui_destroy(ui);
}

static void test_flow_layout(void)
{
    const char json[] = "{\"type\":\"panel\",\"id\":\"row\",\"left\":0,\"right\":0,\"height\":60,"
        "\"flow\":\"row\",\"gap\":4,\"padding\":5,\"children\":["
        "{\"type\":\"button\",\"id\":\"fixed\",\"width\":30,\"height\":20},"
        "{\"type\":\"panel\",\"id\":\"column\",\"grow\":1,\"flow\":\"column\",\"gap\":3,\"padding\":2,"
            "\"children\":[{\"type\":\"label\",\"id\":\"heading\",\"height\":12},"
                           "{\"type\":\"edit\",\"id\":\"edit\",\"grow\":1}]},"
        "{\"type\":\"panel\",\"id\":\"flex\",\"grow\":2}]}";
    xui_ui *ui = xui_create((xui_color){0});
    CHECK(ui);
    xui_resize(ui, 180, 100);
    xui_layout_error error;
    xui_layout *layout = xui_layout_load(ui, XUI_ROOT, json, sizeof(json) - 1, &error);
    CHECK(layout);
    const xui_widget_id fixed = xui_layout_find(layout, "fixed");
    const xui_widget_id edit = xui_layout_find_slot(layout, "edit");
    const xui_widget_id flex = xui_layout_find(layout, "flex");
    xui_layout_free(layout);

    xui_rect bounds;
    CHECK(xui_get_visible_bounds(ui, fixed, &bounds) && bounds.x == 5 && bounds.y == 20);
    CHECK(xui_get_visible_bounds(ui, edit, &bounds) && bounds.x == 41 && bounds.y == 22 &&
        bounds.width == 40 && bounds.height == 31);
    CHECK(xui_get_visible_bounds(ui, flex, &bounds) && bounds.x == 87 && bounds.width == 88);
    CHECK(!xui_set_bounds(ui, flex, (xui_rect){0}));
    CHECK(xui_set_visible(ui, flex, false));
    CHECK(xui_get_visible_bounds(ui, edit, &bounds) && bounds.width == 132);
    CHECK(xui_set_visible(ui, flex, true));
    xui_resize(ui, 150, 100);
    CHECK(xui_get_visible_bounds(ui, edit, &bounds) && bounds.width == 30);
    CHECK(xui_get_visible_bounds(ui, flex, &bounds) && bounds.x == 77 && bounds.width == 68);
    xui_resize(ui, 30, 100);
    CHECK(xui_get_bounds(ui, flex, &bounds) && bounds.width == 0);
    CHECK(!xui_get_visible_bounds(ui, flex, &bounds));
    xui_resize(ui, 180, 100);

    const char invalid[] = "{\"type\":\"panel\",\"id\":\"bad\",\"flow\":\"column\",\"children\":["
        "{\"type\":\"button\",\"id\":\"valid\",\"height\":12},"
        "{\"type\":\"slot\",\"id\":\"conflict\",\"top\":1,\"grow\":1}]}";
    CHECK(!xui_layout_load(ui, XUI_ROOT, invalid, sizeof(invalid) - 1, &error));
    CHECK(strstr(error.message, "conflict"));
    CHECK(xui_get_visible_bounds(ui, flex, &bounds) && bounds.x == 87 && bounds.width == 88);
    fixture target = {0};
    CHECK(xui_set_button_callback(ui, fixed, click, &target));
    CHECK(click_primary(ui, (xui_point){10, 25}) && target.clicks == 1);
    xui_destroy(ui);
}

static void test_scroll_panels(void)
{
    const char json[] = "{\"type\":\"panel\",\"id\":\"outer\",\"left\":10,\"top\":10,\"width\":120,\"height\":90,"
        "\"scroll\":\"vertical\",\"children\":["
        "{\"type\":\"panel\",\"id\":\"inner\",\"left\":8,\"top\":0,\"width\":96,\"height\":60,"
          "\"scroll\":\"vertical\",\"children\":["
          "{\"type\":\"button\",\"id\":\"inside\",\"left\":0,\"top\":80,\"width\":60,\"height\":20}]},"
        "{\"type\":\"edit\",\"id\":\"tail\",\"left\":0,\"right\":0,\"top\":140,\"height\":20}]}";
    xui_ui *ui = xui_create((xui_color){0});
    CHECK(ui);
    xui_resize(ui, 160, 120);
    xui_layout_error error;
    xui_layout *layout = xui_layout_load(ui, XUI_ROOT, json, sizeof(json) - 1, &error);
    CHECK(layout);
    const xui_widget_id outer = xui_layout_find(layout, "outer");
    const xui_widget_id inner = xui_layout_find(layout, "inner");
    const xui_widget_id inside = xui_layout_find(layout, "inside");
    const xui_widget_id tail = xui_layout_find_slot(layout, "tail");
    xui_layout_free(layout);

    xui_rect bounds;
    float position, limit;
    CHECK(!xui_get_visible_bounds(ui, inside, &bounds));
    xui_input_event wheel = {.type = XUI_INPUT_SCROLL, .data.scroll = {{25, 35}, 0, 6}};
    CHECK(xui_dispatch_input(ui, &wheel) & XUI_INPUT_LAYOUT);
    CHECK(xui_panel_get_scroll(ui, inner, &position, &limit) && position == 40 && limit == 40);
    CHECK(xui_get_visible_bounds(ui, inside, &bounds) && bounds.y == 50);
    fixture button = {0};
    CHECK(xui_set_button_callback(ui, inside, click, &button));
    CHECK(click_primary(ui, (xui_point){25, 55}) && button.clicks == 1);

    wheel.data.scroll.y = 1;
    CHECK(xui_dispatch_input(ui, &wheel) & XUI_INPUT_LAYOUT);
    CHECK(xui_panel_get_scroll(ui, outer, &position, &limit) && position == 24 && limit == 70);
    wheel.data.scroll.y = -1;
    CHECK(xui_dispatch_input(ui, &wheel) & XUI_INPUT_LAYOUT);
    CHECK(xui_panel_get_scroll(ui, outer, &position, &limit) && position == 24);
    CHECK(xui_panel_get_scroll(ui, inner, &position, &limit) && position == 16);

    CHECK(xui_panel_set_scroll(ui, outer, 69));
    CHECK(xui_get_visible_bounds(ui, tail, &bounds) && bounds.y == 81 && bounds.height == 19 &&
        bounds.width == 108);
    CHECK(xui_set_visible(ui, tail, false));
    CHECK(xui_panel_get_scroll(ui, outer, &position, &limit) && position == 0 && limit == 0);
    CHECK(xui_set_visible(ui, tail, true));

    xui_input_event pointer = {.type = XUI_INPUT_POINTER_DOWN, .data.pointer = {{126, 20}, XUI_POINTER_PRIMARY}};
    CHECK(xui_dispatch_input(ui, &pointer) & XUI_INPUT_CAPTURE);
    pointer.type = XUI_INPUT_POINTER_MOVE;
    pointer.data.pointer.position.y = 100;
    CHECK(xui_dispatch_input(ui, &pointer) & XUI_INPUT_LAYOUT);
    CHECK(xui_panel_get_scroll(ui, outer, &position, &limit) && position == 70 && limit == 70);
    pointer.type = XUI_INPUT_POINTER_UP;
    CHECK(xui_dispatch_input(ui, &pointer) & XUI_INPUT_HANDLED);
    xui_destroy(ui);
}

static void test_resource_layout(void)
{
    const char json[] = "{\"type\":\"panel\",\"id\":\"card\",\"left\":4,\"right\":4,\"top\":5,\"bottom\":5,"
        "\"children\":[{\"type\":\"button\",\"id\":\"open\",\"right\":3,\"top\":2,\"width\":20,\"height\":12,"
        "\"text\":\"\\u6253\\u5f00\"},{\"type\":\"tree\",\"id\":\"items\",\"left\":2,\"right\":2,\"top\":18,\"bottom\":2}]}";
    xui_ui *ui = xui_create((xui_color){0});
    CHECK(ui);
    xui_resize(ui, 300, 200);
    const xui_widget_id first = xui_add_panel(ui, XUI_ROOT, (xui_rect){10, 10, 100, 80}, (xui_color){0});
    const xui_widget_id second = xui_add_panel(ui, XUI_ROOT, (xui_rect){160, 10, 100, 80}, (xui_color){0});
    xui_layout_error error;
    xui_layout *a = xui_layout_load(ui, first, json, sizeof(json) - 1, &error);
    xui_layout *b = xui_layout_load(ui, second, json, sizeof(json) - 1, &error);
    CHECK(a && b);
    const xui_widget_id button_a = xui_layout_find(a, "open");
    const xui_widget_id button_b = xui_layout_find(b, "open");
    const xui_widget_id tree_a = xui_layout_find(a, "items");
    CHECK(button_a != button_b && xui_layout_find(b, "missing") == XUI_INVALID_WIDGET);
    fixture left = {0}, right = {0};
    CHECK(xui_set_button_callback(ui, button_a, click, &left));
    CHECK(xui_set_button_callback(ui, button_b, click, &right));
    CHECK(!xui_set_button_callback(ui, tree_a, click, &left));
    xui_layout_free(a);
    xui_layout_free(b);

    xui_rect bounds;
    CHECK(xui_get_visible_bounds(ui, button_a, &bounds) && bounds.x == 83 && bounds.y == 17);
    CHECK(xui_get_visible_bounds(ui, tree_a, &bounds) && bounds.width == 88 && bounds.height == 50);
    CHECK(!xui_set_layout_insets(ui, button_a, (xui_insets){.left = 5}));
    CHECK(xui_set_layout_insets(ui, tree_a, (xui_insets){.right = 12, .top = 5}));
    CHECK(xui_get_visible_bounds(ui, tree_a, &bounds) && bounds.width == 76 && bounds.height == 45);
    CHECK(xui_set_bounds(ui, first, (xui_rect){10, 10, 130, 90}));
    CHECK(xui_get_visible_bounds(ui, button_a, &bounds) && bounds.x == 113);
    CHECK(xui_get_visible_bounds(ui, tree_a, &bounds) && bounds.width == 106 && bounds.height == 55);
    CHECK(xui_set_layout_insets(ui, tree_a, (xui_insets){0}));
    CHECK(xui_get_visible_bounds(ui, tree_a, &bounds) && bounds.width == 118 && bounds.height == 60);
    CHECK(click_primary(ui, (xui_point){115, 20}));
    CHECK(click_primary(ui, (xui_point){240, 20}));
    CHECK(left.clicks == 1 && right.clicks == 1);

    const char *invalid[] = {
        "{\"type\":\"panel\",\"id\":\"same\",\"children\":[{\"type\":\"button\",\"id\":\"same\"}]}",
        "{\"type\":\"panel\",\"id\":\"outer\",\"children\":[{\"type\":\"bad\",\"id\":\"bad\"}]}",
        "{\"type\":\"panel\",\"id\":\"x\",\"width\":22,\"left\":0,\"right\":0}",
        "{\"type\":\"panel\",\"id\":\"x\",\"width\":22,\"width\":32}",
        "{\"type\":\"panel\",\"id\":\"x\\u0000y\"}",
        "{\"type\":\"panel\",\"id\":\"x\",}"
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i) {
        CHECK(!xui_layout_load(ui, first, invalid[i], strlen(invalid[i]), &error) && error.message[0]);
    }
    CHECK(!xui_layout_load(ui, button_a, json, sizeof(json) - 1, &error));
    const xui_widget_id after_failure = xui_add_panel(ui, first, (xui_rect){0}, (xui_color){0});
    CHECK(after_failure == button_b + 2);
    CHECK(click_primary(ui, (xui_point){115, 20}));
    CHECK(left.clicks == 2 && right.clicks == 1);
    CHECK(xui_focus(ui, button_a) && xui_set_visible(ui, first, false));
    CHECK(xui_focused_widget(ui) == XUI_INVALID_WIDGET && !xui_focus(ui, button_a));
    CHECK(!xui_get_visible_bounds(ui, button_a, &bounds));
    CHECK(xui_get_bounds(ui, button_a, &bounds) && bounds.x == 113);
    CHECK(xui_set_bounds(ui, first, (xui_rect){10, 10, 100, 80}));
    CHECK(!(primary_pointer(ui, XUI_INPUT_POINTER_DOWN, (xui_point){85, 20}) & XUI_INPUT_CAPTURE));
    CHECK(xui_set_visible(ui, first, true));
    CHECK(xui_get_visible_bounds(ui, button_a, &bounds) && bounds.x == 83);
    CHECK(xui_is_enabled(ui, button_a));
    CHECK(primary_pointer(ui, XUI_INPUT_POINTER_DOWN, (xui_point){85, 20}) & XUI_INPUT_CAPTURE);
    CHECK(xui_focused_widget(ui) == button_a);
    CHECK(xui_set_enabled(ui, first, false));
    CHECK(!xui_is_enabled(ui, button_a) && xui_is_enabled(ui, button_b));
    CHECK(!xui_focus(ui, button_a) && xui_focused_widget(ui) == XUI_INVALID_WIDGET);
    CHECK(xui_get_visible_bounds(ui, button_a, &bounds));
    primary_pointer(ui, XUI_INPUT_POINTER_UP, (xui_point){85, 20});
    CHECK(!click_primary(ui, (xui_point){85, 20}) && left.clicks == 2);
    CHECK(xui_set_enabled(ui, button_a, false));
    CHECK(xui_set_enabled(ui, first, true) && !xui_is_enabled(ui, button_a));
    CHECK(xui_set_enabled(ui, button_a, true));
    CHECK(click_primary(ui, (xui_point){85, 20}) && left.clicks == 3);
    xui_destroy(ui);
}

static void test_directory_listing(void)
{
#ifdef _WIN32
    const xui_path_char *root = L".";
    const xui_path_char *source = L"tests/ui_c_test.c";
    const xui_path_char *expected = L"tests";
#else
    const xui_path_char *root = ".";
    const xui_path_char *source = "tests/ui_c_test.c";
    const xui_path_char *expected = "tests";
#endif
    workspace_directory listing = {0};
    CHECK(workspace_list_directory(root, &listing) == 0);
    bool found_tests = false;
    for (size_t i = 0; i < listing.count; ++i) {
        const workspace_directory_entry *entry = &listing.entries[i];
        const xui_path_char *name = entry->name;
        CHECK(!(name[0] == '.' && (!name[1] || (name[1] == '.' && !name[2]))));
#ifdef _WIN32
        const bool is_tests = wcscmp(name, expected) == 0;
#else
        const bool is_tests = strcmp(name, expected) == 0;
#endif
        if (is_tests) {
            CHECK(entry->directory && !entry->link);
            found_tests = true;
        }
    }
    CHECK(found_tests);
    workspace_free_directory(&listing);
    CHECK(!listing.count && !listing.entries);
    CHECK(workspace_list_directory(source, &listing) != 0);
    CHECK(!listing.count && !listing.entries);
}

static void test_shared_utils(void)
{
#ifdef _WIN32
    const xui_path_char *path = L"examples/chat.layout.json";
    const xui_path_char *invalid = L"";
#else
    const xui_path_char *path = "examples/chat.layout.json";
    const xui_path_char *invalid = "";
#endif
    char *bytes;
    size_t size;
    CHECK(xui_read_file(path, XUI_LAYOUT_MAX_BYTES, &bytes, &size) == XUI_FILE_OK);
    CHECK(size > 0 && bytes[0] == '{');
    free(bytes);
    const size_t limit = size;
    CHECK(xui_read_file(path, limit, &bytes, &size) == XUI_FILE_OK && size == limit);
    free(bytes);
    CHECK(xui_read_file(path, limit - 1, &bytes, &size) == XUI_FILE_TOO_LARGE && !bytes && !size);
    CHECK(xui_read_file(invalid, limit, &bytes, &size) == XUI_FILE_IO_ERROR && !bytes && !size);

    uint32_t color;
    CHECK(xui_parse_hex("a1Bc009F", 8, &color) && color == UINT32_C(0xa1bc009f));
    CHECK(!xui_parse_hex("12x", 3, &color) && color == UINT32_C(0xa1bc009f));
    CHECK(!xui_parse_hex("123456789", 9, &color));
#ifdef _WIN32
    const char text[] = "\xe4\xb8\xad\xf0\x9f\x98\x80";
    wchar_t wide[3];
    char round_trip[sizeof(text) - 1];
    size_t length;
    CHECK(xui_utf8_to_utf16(text, sizeof(text) - 1, NULL, 0, &length) == 0 && length == 3);
    CHECK(xui_utf8_to_utf16(text, sizeof(text) - 1, wide, 2, &length) != 0 && !length);
    CHECK(xui_utf8_to_utf16(text, sizeof(text) - 1, wide, 3, &length) == 0 && length == 3);
    CHECK(xui_utf16_to_utf8(wide, length, round_trip, sizeof(round_trip), &length) == 0);
    CHECK(length == sizeof(round_trip) && memcmp(text, round_trip, length) == 0);
    CHECK(xui_utf8_to_utf16("\xc0\x80", 2, NULL, 0, &length) != 0 && !length);
    CHECK(xui_utf16_to_utf8(wide + 1, 1, NULL, 0, &length) != 0 && !length);

    wchar_t *owned_wide = xui_utf8_to_utf16_alloc(text, sizeof(text) - 1);
    CHECK(owned_wide && memcmp(owned_wide, wide, 3 * sizeof(*wide)) == 0 && owned_wide[3] == L'\0');
    char *owned_utf8 = xui_utf16_to_utf8_alloc(owned_wide, 3);
    CHECK(owned_utf8 && memcmp(owned_utf8, text, sizeof(text)) == 0);
    free(owned_utf8);
    free(owned_wide);

    owned_wide = xui_utf8_to_utf16_alloc(NULL, 0);
    owned_utf8 = xui_utf16_to_utf8_alloc(NULL, 0);
    CHECK(owned_wide && !*owned_wide && owned_utf8 && !*owned_utf8);
    free(owned_utf8);
    free(owned_wide);
    CHECK(!xui_utf8_to_utf16_alloc("\xc0\x80", 2));
    CHECK(!xui_utf16_to_utf8_alloc(wide + 1, 1));
#endif
}

static void test_render_utils(void)
{
    const char text[] = "A\xe4\xb8\xad\xf0\x9f\x98\x80" "Z";
    const size_t length = sizeof(text) - 1;
    size_t count;
    CHECK(xui_utf8_is_boundary(text, length, 4));
    CHECK(!xui_utf8_is_boundary(text, length, 5));
    CHECK(xui_utf8_is_boundary(text, length, length));
    CHECK(!xui_utf8_is_boundary(text, length, length + 1));
    CHECK(xui_utf8_utf16_length(text, length, &count) && count == 5);
    CHECK(xui_utf8_utf16_length(text, 4, &count) && count == 2);
    CHECK(!xui_utf8_utf16_length(text, 5, &count));
    CHECK(!xui_utf8_utf16_length("\xc0\x80", 2, &count));
    CHECK(!xui_utf8_utf16_length("\xed\xa0\x80", 3, &count));
    CHECK(!xui_utf8_utf16_length("\xf4\x90\x80\x80", 4, &count));
    CHECK(xui_utf8_offset_from_utf16(text, length, 2, false, &count) && count == 4);
    CHECK(!xui_utf8_offset_from_utf16(text, length, 3, false, &count));
    CHECK(xui_utf8_offset_from_utf16(text, length, 3, true, &count) && count == 4);
    CHECK(xui_utf8_offset_from_utf16(text, length, 4, false, &count) && count == 8);
    CHECK(xui_utf8_offset_from_utf16(text, length, 5, false, &count) && count == length);
    CHECK(!xui_utf8_offset_from_utf16(text, length, 6, false, &count));

    const char pixels[24] = {0};
    CHECK(xui_valid_rgba8(pixels, sizeof(pixels), 2, 2, 12));
    CHECK(!xui_valid_rgba8(pixels, sizeof(pixels), 2, 3, 12));
    CHECK(!xui_valid_rgba8(pixels, sizeof(pixels), 2, 2, 7));
    CHECK(!xui_valid_rgba8(pixels, sizeof(pixels), 2, 2, 0));
    CHECK(!xui_valid_rgba8(pixels, sizeof(pixels), 0, 2, 12));
    CHECK(!xui_valid_rgba8(NULL, sizeof(pixels), 2, 2, 12));
    CHECK(!xui_valid_rgba8(pixels, SIZE_MAX, 2, UINT32_MAX, SIZE_MAX));
}

static void test_atomic_write(void)
{
#ifdef _WIN32
    wchar_t directory[80], path[120], blocked[120];
    CHECK(swprintf(directory, sizeof(directory) / sizeof(*directory), L"tests/.xui-atomic-%lu-%llu",
        (unsigned long)GetCurrentProcessId(), (unsigned long long)GetTickCount64()) > 0);
    CHECK(CreateDirectoryW(directory, NULL));
    CHECK(swprintf(blocked, sizeof(blocked) / sizeof(*blocked), L"%ls/blocked", directory) > 0);
    CHECK(CreateDirectoryW(blocked, NULL));
    CHECK(swprintf(path, sizeof(path) / sizeof(*path), L"%ls/\x6d4b\x8bd5.bin", directory) > 0);
#else
    char directory[] = "tests/.xui-atomic-XXXXXX";
    char path[120], blocked[120];
    CHECK(mkdtemp(directory));
    CHECK(snprintf(blocked, sizeof(blocked), "%s/blocked", directory) > 0);
    CHECK(mkdir(blocked, 0700) == 0);
    CHECK(snprintf(path, sizeof(path), "%s/\xe6\xb5\x8b\xe8\xaf\x95.bin", directory) > 0);
#endif

    CHECK(xui_write_file_atomic(path, "old", 3));
#ifdef _WIN32
    HANDLE reader = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    CHECK(reader != INVALID_HANDLE_VALUE);
    CHECK(!xui_write_file_atomic(path, "blocked", 7));
    CHECK(CloseHandle(reader));
#endif
    CHECK(!xui_write_file_atomic(blocked, "blocked", 7));
    char *data;
    size_t size;
    CHECK(xui_read_file(path, 3, &data, &size) == XUI_FILE_OK && size == 3 && !memcmp(data, "old", 3));
    free(data);

    char payload[131079];
    for (size_t i = 0; i < sizeof(payload); ++i) payload[i] = (char)(i % 127);
    CHECK(xui_write_file_atomic(path, payload, sizeof(payload)));
    CHECK(xui_read_file(path, sizeof(payload), &data, &size) == XUI_FILE_OK &&
        size == sizeof(payload) && !memcmp(data, payload, size));
    free(data);
    CHECK(xui_write_file_atomic(path, NULL, 0));
    CHECK(xui_read_file(path, 0, &data, &size) == XUI_FILE_OK && !size && !data);

    workspace_directory listing = {0};
    CHECK(workspace_list_directory(directory, &listing) == 0 && listing.count == 2);
    workspace_free_directory(&listing);
#ifdef _WIN32
    CHECK(DeleteFileW(path) && RemoveDirectoryW(blocked) && RemoveDirectoryW(directory));
#else
    CHECK(unlink(path) == 0 && rmdir(blocked) == 0 && rmdir(directory) == 0);
#endif
}

int main(void)
{
    test_rounded_button_focus();
    const xui_color black = {0, 0, 0, 255};
    fixture test = {.ui = xui_create(black)};
    CHECK(test.ui);
    xui_resize(test.ui, 160, 120);
    const xui_widget_id panel = xui_add_panel(test.ui, XUI_ROOT, (xui_rect){8, 8, 112, 48}, black);
    CHECK(panel != XUI_INVALID_WIDGET);
    const xui_tree_node invalid[] = {{"first", "第一行", 1, false}};
    const xui_tree_node duplicates[] = {{"p", "父节点", 0, true}, {"p", "重复", 1, false}};
    const xui_tree_node nodes[] = {
        {"p", "父节点", 0, false}, {"child", "子节点", 1, false},
        {"last", "末尾", 0, false}, {"overflow", "超出裁剪区", 0, false},
    };
    CHECK(xui_add_tree(test.ui, panel, (xui_rect){0, 0, 150, 96}, invalid, 1, NULL, NULL, NULL)
        == XUI_INVALID_WIDGET);
    test.tree = xui_add_tree(test.ui, panel, (xui_rect){0, 0, 150, 96}, nodes, 4, select_node, &test, NULL);
    CHECK(test.tree != XUI_INVALID_WIDGET);
    CHECK(!xui_set_tree_nodes(test.ui, test.tree, duplicates, 2, false));
    CHECK(xui_add_button(test.ui, XUI_ROOT, (xui_rect){0, 60, 64, 32}, "Click", click, &test, NULL)
        != XUI_INVALID_WIDGET);
    const xui_button_style button = xui_default_button_style();
    CHECK(xui_add_button(test.ui, XUI_ROOT, (xui_rect){74, 60, 64, 32}, "Click", NULL, NULL, &button)
        != XUI_INVALID_WIDGET);
    const xui_widget_id image = xui_add_image(test.ui, XUI_ROOT, (xui_rect){12, 98, 24, 16},
        &test.textures, (xui_rect){2, 0, 8, 8});
    CHECK(image != XUI_INVALID_WIDGET);
    xui_ui *other = xui_create(black);
    CHECK(other);
    xui_theme theme = xui_get_theme(test.ui);
    theme.button.normal.r = 210;
    CHECK(xui_set_theme(test.ui, &theme));
    theme.tree.row_height = 0;
    CHECK(!xui_set_theme(test.ui, &theme));
    CHECK(xui_get_theme(test.ui).button.normal.r == 210);
    CHECK(xui_get_theme(other).button.normal.r == button.normal.r);
    xui_destroy(other);

    CHECK(!(primary_pointer(test.ui, XUI_INPUT_POINTER_DOWN, (xui_point){125, 20}) & XUI_INPUT_CAPTURE));
    CHECK(primary_pointer(test.ui, XUI_INPUT_POINTER_DOWN, (xui_point){20, 20}) & XUI_INPUT_CAPTURE);
    CHECK(primary_pointer(test.ui, XUI_INPUT_POINTER_UP, (xui_point){20, 20}) & XUI_INPUT_HANDLED);
    CHECK(xui_refresh_tree_nodes(test.ui, test.tree, nodes, 4, NULL));
    const xui_renderer renderer = {&test, set_clip, fill, draw_text, measure, draw_texture, NULL};
    const xui_renderer minimal = {&test, set_clip, fill, draw_text, NULL, NULL, NULL};
    xui_point extent;
    CHECK(!xui_measure_text(&minimal, "Click", 12, &extent));
    CHECK(xui_measure_text(&renderer, "Click", 12, &extent) && extent.x == 60 && extent.y == 12);
    xui_draw(test.ui, &renderer);
    CHECK(test.tree_rows == 2);
    CHECK(test.button.r == 210 && test.override.r == button.normal.r);
    CHECK(test.textures == 1);
    xui_rect picture;
    CHECK(xui_set_image_fit(test.ui, image, XUI_IMAGE_CONTAIN, false));
    CHECK(xui_image_bounds(test.ui, image, &picture) && picture.x == 16 && picture.width == 16);
    CHECK(xui_set_image_fit(test.ui, image, XUI_IMAGE_COVER, true));
    CHECK(xui_image_bounds(test.ui, image, &picture) && picture.y == 94 && picture.height == 24);
    xui_input_event zoom = {.type = XUI_INPUT_SCROLL, .data.scroll = {{24, 106}, 0, -3}};
    CHECK(xui_dispatch_input(test.ui, &zoom) & XUI_INPUT_HANDLED);
    CHECK(xui_image_bounds(test.ui, image, &picture) && picture.width > 24);
    CHECK(primary_pointer(test.ui, XUI_INPUT_POINTER_DOWN, (xui_point){24, 106}) & XUI_INPUT_CAPTURE);
    CHECK(primary_pointer(test.ui, XUI_INPUT_POINTER_MOVE, (xui_point){150, 106}) & XUI_INPUT_HANDLED);
    CHECK(xui_image_bounds(test.ui, image, &picture) && fabsf(picture.x - 12) < 0.001f);
    primary_pointer(test.ui, XUI_INPUT_POINTER_UP, (xui_point){150, 106});
    CHECK(xui_set_image(test.ui, image, NULL, (xui_rect){0}));
    xui_draw(test.ui, &renderer);
    CHECK(test.textures == 1);
    CHECK(xui_set_theme(test.ui, NULL));
    CHECK(xui_get_theme(test.ui).button.normal.r == button.normal.r);
    CHECK(primary_pointer(test.ui, XUI_INPUT_POINTER_DOWN, (xui_point){55, 44}) & XUI_INPUT_CAPTURE);
    CHECK(primary_pointer(test.ui, XUI_INPUT_POINTER_UP, (xui_point){55, 44}) & XUI_INPUT_HANDLED);
    CHECK(test.selections == 1);
    CHECK(primary_pointer(test.ui, XUI_INPUT_POINTER_DOWN, (xui_point){8, 64}) & XUI_INPUT_CAPTURE);
    CHECK(primary_pointer(test.ui, XUI_INPUT_POINTER_UP, (xui_point){8, 64}) & XUI_INPUT_HANDLED);
    CHECK(test.clicks == 1);
    xui_destroy(test.ui);
    test_button_shortcut();
    test_input();
    test_pointer_capture();
    test_row_actions();
    test_splitter();
    test_scrollbar();
    test_text_selection();
    test_text_disclosure();
    test_copy_action();
    test_grouped_copy_actions();
    test_folder_row();
    test_resource_layout();
    test_flow_layout();
    test_scroll_panels();
    test_json_write();
    test_layout_number_locale();
    test_layout_metadata();
    test_layout_events();
    test_bold_label();
    test_native_control_layout();
    test_directory_listing();
    test_shared_utils();
    test_render_utils();
    test_atomic_write();
    puts("PASS pure C xui API");
    return 0;
}
