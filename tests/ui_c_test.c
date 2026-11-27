#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { \
    if (!(expr)) { fprintf(stderr, "C API check failed at line %d: %s\n", __LINE__, #expr); exit(1); } \
} while (0)

typedef struct {
    xui_ui *ui;
    xui_widget_id tree;
    int clicks, selections, tree_rows;
    int textures;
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
    CHECK(xui_pointer_down(ui, top_row) && xui_pointer_up(ui, top_row) && probe.id == '1');

    CHECK(primary_pointer(ui, XUI_INPUT_POINTER_DOWN, track) & XUI_INPUT_CAPTURE);
    CHECK(primary_pointer(ui, XUI_INPUT_POINTER_UP, track) & XUI_INPUT_HANDLED);
    CHECK(probe.selections == 1);
    CHECK(xui_pointer_down(ui, top_row) && xui_pointer_up(ui, top_row) && probe.id == '3');

    CHECK(xui_set_tree_nodes(ui, tree, nodes, 6, false));
    CHECK(primary_pointer(ui, XUI_INPUT_POINTER_DOWN, thumb) & XUI_INPUT_CAPTURE);
    CHECK(primary_pointer(ui, XUI_INPUT_POINTER_MOVE, below) & XUI_INPUT_HANDLED);
    CHECK(primary_pointer(ui, XUI_INPUT_POINTER_UP, below) & XUI_INPUT_HANDLED);
    CHECK(probe.selections == 2);
    CHECK(xui_pointer_down(ui, bottom_row) && xui_pointer_up(ui, bottom_row) && probe.id == '6');
    xui_destroy(ui);
}

typedef struct { unsigned ranges; } text_probe;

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
static void selection_fill(void *context, xui_rect rect, xui_color color) { (void)context; (void)rect; (void)color; }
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
    const xui_renderer renderer = {NULL, selection_clip, selection_fill, selection_text, NULL, NULL, NULL};
    xui_draw(ui, &renderer);
    CHECK(probe.ranges == 3);

    rows[2].label = "next update";
    CHECK(xui_set_tree_nodes(ui, tree, rows, 4, true));
    CHECK(xui_tree_set_continued_rows(ui, tree, continued, 4));
    CHECK(xui_tree_copy_text(ui, tree, copied, sizeof(copied)) == sizeof(expected) && strcmp(copied, expected) == 0);
    rows[1].label = "替换";
    CHECK(xui_refresh_tree_nodes(ui, tree, rows, 4, NULL));
    CHECK(!xui_tree_copy_text(ui, tree, NULL, 0));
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
    CHECK(xui_pointer_down(ui, icon) && xui_pointer_up(ui, icon));
    xui_draw(ui, &renderer);
    CHECK(probe.child_visible);
    CHECK(xui_pointer_down(ui, gap) && xui_pointer_up(ui, gap));
    probe.child_visible = false;
    xui_draw(ui, &renderer);
    CHECK(!probe.child_visible);
    CHECK(xui_pointer_down(ui, title) && xui_pointer_up(ui, title));
    xui_draw(ui, &renderer);
    CHECK(probe.child_visible);
    CHECK(xui_pointer_down(ui, title) && xui_pointer_up(ui, title));
    const xui_input_event double_click = {.type = XUI_INPUT_POINTER_DOUBLE_CLICK, .data.pointer = {title, XUI_POINTER_PRIMARY}};
    CHECK(xui_dispatch_input(ui, &double_click) == (XUI_INPUT_HANDLED | XUI_INPUT_REDRAW));
    probe.child_visible = false;
    xui_draw(ui, &renderer);
    CHECK(probe.child_visible);
    xui_destroy(ui);
}

int main(void)
{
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

    CHECK(!xui_pointer_down(test.ui, (xui_point){125, 20}));
    CHECK(xui_pointer_down(test.ui, (xui_point){20, 20}));
    CHECK(xui_pointer_up(test.ui, (xui_point){20, 20}));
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
    CHECK(xui_set_image(test.ui, image, NULL, (xui_rect){0}));
    xui_draw(test.ui, &renderer);
    CHECK(test.textures == 1);
    CHECK(xui_set_theme(test.ui, NULL));
    CHECK(xui_get_theme(test.ui).button.normal.r == button.normal.r);
    CHECK(xui_pointer_down(test.ui, (xui_point){55, 44}));
    CHECK(xui_pointer_up(test.ui, (xui_point){55, 44}));
    CHECK(test.selections == 1);
    CHECK(xui_pointer_down(test.ui, (xui_point){8, 64}));
    CHECK(xui_pointer_up(test.ui, (xui_point){8, 64}));
    CHECK(test.clicks == 1);
    xui_destroy(test.ui);
    test_button_shortcut();
    test_input();
    test_pointer_capture();
    test_scrollbar();
    test_text_selection();
    test_folder_row();
    puts("PASS pure C xui API");
    return 0;
}
