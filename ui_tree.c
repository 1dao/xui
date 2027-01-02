#include "ui.inl"
#include "utils.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char *id, *label, *cells;
    xui_text_style style;
    size_t depth, subtree_end;
    float text_height, bubble_width, row_end;
    bool expanded, continued, folder;
} tree_node;

typedef struct { size_t row, offset; } text_mark;
typedef struct { text_mark anchor, caret; } text_selection;

struct tree_data {
    tree_node *nodes;
    tree_node **by_id;
    size_t *visible;
    size_t count, visible_count, selected, keyboard, references, line_capacity;
    float scroll;
    float layout_width, row_height, text_size, indent;
    bool layout_ready;
    text_selection selection;
};

void xui_paint_folder_icon(const xui_renderer *renderer, float x, float y)
{
    const xui_color edge = {180, 117, 29, 255};
    const xui_color fill = {244, 184, 72, 255};
    const xui_rect tab = {x, y, 7, 4};
    const xui_rect body = {x, y + 3, XUI_FOLDER_ICON_WIDTH, 11};
    const xui_rect face = {x + 1, y + 4, XUI_FOLDER_ICON_WIDTH - 2, 9};
    renderer->fill_rectangle(renderer->context, tab, edge);
    renderer->fill_rectangle(renderer->context, body, edge);
    renderer->fill_rectangle(renderer->context, face, fill);
}

/* Tree */

static const float tree_padding = 8.0f;
static const float disclosure_width = 16.0f;
static const float bubble_padding_x = 16.0f;
static const float bubble_padding_y = 9.0f;
static const float bubble_gap = 6.0f;

static size_t visible_row(const tree_data *tree, size_t node);

xui_tree_style xui_default_tree_style(void)
{
    return (xui_tree_style){{26, 35, 49, 255}, {40, 54, 73, 255}, {43, 77, 120, 255},
        {225, 235, 248, 255}, {142, 165, 193, 255}, 24.0f, 16.0f, 15.0f, {0}};
}

bool _xui_valid_tree_style(xui_tree_style style)
{
    return isfinite(style.row_height) && style.row_height >= 1 &&
        isfinite(style.indent) && style.indent >= 0 && _xui_valid_font_size(style.text_size);
}

static const xui_tree_style *tree_style(const xui_ui *ui, const widget *value)
{
    return value->use_theme && !value->font_size && !value->row_height ?
        &ui->theme.tree : &value->tree_style;
}

void _xui_update_tree_style(xui_ui *ui, widget *item)
{
    if (item->use_theme) item->tree_style = ui->theme.tree;
    if (item->font_size) item->tree_style.text_size = item->font_size;
    if (item->row_height) item->tree_style.row_height = item->row_height;
}

void _xui_release_tree(tree_data *tree)
{
    if (!tree || --tree->references) return;
    for (size_t index = 0; index < tree->count; ++index) {
        free(tree->nodes[index].id);
        free(tree->nodes[index].label);
        free(tree->nodes[index].cells);
        free((void *)tree->nodes[index].style.table_widths);
        free((void *)tree->nodes[index].style.language);
        free((void *)tree->nodes[index].style.bold);
        free((void *)tree->nodes[index].style.colors);
    }
    free(tree->nodes);
    free(tree->by_id);
    free(tree->visible);
    free(tree);
}

static void update_visible(tree_data *tree)
{
    tree->layout_ready = false;
    tree->visible_count = 0;
    for (size_t index = 0; index < tree->count;) {
        const tree_node *node = &tree->nodes[index];
        tree->visible[tree->visible_count++] = index;
        index = node->expanded ? index + 1 : node->subtree_end;
    }
}

bool xui_tree_expand_all(xui_ui *ui, xui_widget_id id, bool expanded)
{
    if (!ui || id >= ui->count || !ui->widgets[id].tree) return false;
    tree_data *tree = ui->widgets[id].tree;
    for (size_t i = 0; i < tree->count; ++i) {
        if (tree->nodes[i].subtree_end > i + 1) tree->nodes[i].expanded = expanded;
    }
    update_visible(tree);
    tree->scroll = 0;
    return true;
}

bool xui_tree_show_folders(xui_ui *ui, xui_widget_id id, bool show)
{
    if (!ui || id >= ui->count || !ui->widgets[id].tree) return false;
    ui->widgets[id].show_folders = show;
    return true;
}

static int compare_nodes(const void *left, const void *right)
{
    const tree_node *a = *(tree_node *const *)left;
    const tree_node *b = *(tree_node *const *)right;
    return strcmp(a->id, b->id);
}

static const tree_node *find_node(const tree_data *tree, const char *id)
{
    if (!tree->count || !id) return NULL;
    if (tree->line_capacity) {
        if (!*id || (*id == '0' && id[1])) return NULL;
        size_t index = 0;
        for (; *id; ++id) {
            if (*id < '0' || *id > '9') return NULL;
            index = index * 10 + (size_t)(*id - '0');
            if (index >= tree->count) return NULL;
        }
        return &tree->nodes[index];
    }
    size_t low = 0, high = tree->count;
    while (low < high) {
        const size_t middle = low + (high - low) / 2;
        const tree_node *node = tree->by_id[middle];
        const int order = strcmp(id, node->id);
        if (order == 0) return node;
        if (order < 0) high = middle;
        else low = middle + 1;
    }
    return NULL;
}

bool xui_tree_set_folder_icons(xui_ui *ui, xui_widget_id id, const char *const *ids, size_t count)
{
    tree_data *tree = ui && id < ui->count ? ui->widgets[id].tree : NULL;
    if (!tree || (count && !ids)) return false;
    for (size_t i = 0; i < count; ++i) if (!find_node(tree, ids[i])) return false;
    for (size_t i = 0; i < tree->count; ++i) tree->nodes[i].folder = false;
    for (size_t i = 0; i < count; ++i) tree->nodes[find_node(tree, ids[i]) - tree->nodes].folder = true;
    return true;
}

static bool copy_text_style(xui_text_style *target, const xui_text_style *style, const char *label)
{
    if (style->kind < XUI_TEXT_PARAGRAPH || style->kind > XUI_TEXT_COPY_ACTION || style->heading > 6 ||
        (style->kind == XUI_TEXT_COPY_ACTION && (*label || style->table_columns || style->image)) ||
        ((style->kind == XUI_TEXT_HEADING) != (style->heading != 0)) ||
        (style->bubble && style->kind != XUI_TEXT_PARAGRAPH)) return false;
    target->kind = style->kind;
    target->action_group = style->action_group;
    target->heading = style->heading;
    target->bubble = style->bubble;
    target->foreground = style->foreground;
    target->background = style->background;
    target->caption = style->caption;
    target->table_border = style->table_border;
    target->table_columns = style->table_columns;
    if (style->table_widths) {
        if (style->table_columns < 2 || style->table_columns > 128) return false;
        const unsigned count = style->table_columns - 1;
        float *widths = malloc(count * sizeof(*widths));
        if (!widths) return false;
        target->table_widths = widths;
        for (unsigned i = 0; i < count; ++i) {
            const float width = style->table_widths[i];
            if (!(width > 0 && width <= 65535)) return false;
            widths[i] = width;
        }
    }
    if (style->image && (style->kind != XUI_TEXT_PARAGRAPH || style->table_columns ||
        !isfinite(style->image_source.width) || !isfinite(style->image_source.height) ||
        style->image_source.width <= 0 || style->image_source.height <= 0)) return false;
    target->image = style->image;
    target->image_source = style->image_source;
    if (style->language && !(target->language = xui_copy_string(style->language))) return false;
    if (style->bold_count) {
        if (!style->bold || style->bold_count > SIZE_MAX / sizeof(*style->bold)) return false;
        const size_t length = strlen(label);
        size_t previous_end = 0;
        for (size_t i = 0; i < style->bold_count; ++i) {
            const xui_text_span span = style->bold[i];
            if (span.start < previous_end || span.start >= span.end || span.end > length ||
                !xui_utf8_is_boundary(label, length, span.start) ||
                !xui_utf8_is_boundary(label, length, span.end)) return false;
            previous_end = span.end;
        }
        const size_t bytes = style->bold_count * sizeof(*style->bold);
        xui_text_span *spans = malloc(bytes);
        if (!spans) return false;
        memcpy(spans, style->bold, bytes);
        target->bold = spans;
        target->bold_count = style->bold_count;
    }
    if (style->color_count) {
        if (!style->colors || style->color_count > SIZE_MAX / sizeof(*style->colors)) return false;
        const size_t length = strlen(label);
        size_t previous_end = 0;
        for (size_t i = 0; i < style->color_count; ++i) {
            const xui_text_span range = style->colors[i].range;
            if (range.start < previous_end || range.start >= range.end || range.end > length ||
                !xui_utf8_is_boundary(label, length, range.start) ||
                !xui_utf8_is_boundary(label, length, range.end)) return false;
            previous_end = range.end;
        }
        const size_t bytes = style->color_count * sizeof(*style->colors);
        xui_text_color_span *colors = malloc(bytes);
        if (!colors) return false;
        memcpy(colors, style->colors, bytes);
        target->colors = colors;
        target->color_count = style->color_count;
    }
    return true;
}

static tree_data *create_tree(const xui_tree_node *source, size_t count, const xui_text_style *styles)
{
    if (count && !source) return NULL;
    tree_data *tree = calloc(1, sizeof(*tree));
    if (!tree) return NULL;
    tree->references = 1;
    tree->selected = NONE;
    tree->keyboard = NONE;
    tree->selection.anchor.row = tree->selection.caret.row = NONE;
    if (!count) return tree;

    tree->nodes = calloc(count, sizeof(*tree->nodes));
    tree->by_id = calloc(count, sizeof(*tree->by_id));
    tree->visible = calloc(count, sizeof(*tree->visible));
    if (!tree->nodes || !tree->by_id || !tree->visible) goto failed;

    // Reuse the visible row buffer as the ancestor stack during construction.
    size_t open_count = 0;
    for (size_t index = 0; index < count; ++index) {
        const xui_tree_node *input = &source[index];
        if (input->depth > open_count || !input->id || !input->label) goto failed;
        while (open_count > input->depth) {
            tree->nodes[tree->visible[--open_count]].subtree_end = index;
        }
        tree_node *node = &tree->nodes[index];
        ++tree->count;
        node->id = xui_copy_string(input->id);
        node->label = xui_copy_string(input->label);
        if (!node->id || !node->label) goto failed;
        if (styles && !copy_text_style(&node->style, &styles[index], node->label)) goto failed;
        if (node->style.table_columns) {
            if (node->style.kind != XUI_TEXT_PARAGRAPH || node->style.bubble || node->style.table_columns > 128)
                goto failed;
            node->cells = xui_copy_string(node->label);
            if (!node->cells) goto failed;
            unsigned columns = 1;
            for (char *cursor = node->cells; *cursor; ++cursor) {
                if (*cursor == '\t') {
                    *cursor = '\0';
                    ++columns;
                }
            }
            if (columns != node->style.table_columns) goto failed;
        }
        node->depth = input->depth;
        node->expanded = input->expanded;
        tree->by_id[index] = node;
        tree->visible[open_count++] = index;
    }
    while (open_count) tree->nodes[tree->visible[--open_count]].subtree_end = count;

    qsort(tree->by_id, count, sizeof(*tree->by_id), compare_nodes);
    for (size_t index = 1; index < count; ++index) {
        if (compare_nodes(&tree->by_id[index - 1], &tree->by_id[index]) == 0) goto failed;
    }
    update_visible(tree);
    return tree;

failed:
    _xui_release_tree(tree);
    return NULL;
}

xui_widget_id xui_add_tree(xui_ui *ui, xui_widget_id parent, xui_rect bounds,
                           const xui_tree_node *nodes, size_t count, xui_select_fn select, void *context,
                           const xui_tree_style *style)
{
    const xui_tree_style resolved = style ? *style : xui_default_tree_style();
    if (parent == NONE || !_xui_valid_tree_style(resolved)) return NONE;
    tree_data *tree = create_tree(nodes, count, NULL);
    if (!tree) return NONE;
    const xui_widget_id id = _xui_append_widget(ui, parent, (widget){.kind = TREE, .bounds = bounds,
        .tree_style = resolved, .use_theme = !style, .select = select, .context = context, .tree = tree});
    if (id == NONE) _xui_release_tree(tree);
    return id;
}

bool xui_set_tree_callback(xui_ui *ui, xui_widget_id id, xui_select_fn select, void *context)
{
    if (!ui || id >= ui->count || ui->widgets[id].kind != TREE) return false;
    ui->widgets[id].select = select;
    ui->widgets[id].context = context;
    return true;
}

static bool ordered_selection(const tree_data *tree, text_mark *first, text_mark *last)
{
    *first = tree->selection.anchor;
    *last = tree->selection.caret;
    if (first->row >= tree->count || last->row >= tree->count) return false;
    if (first->row > last->row || (first->row == last->row && first->offset > last->offset)) {
        const text_mark swap = *first;
        *first = *last;
        *last = swap;
    }
    return true;
}

static void preserve_selection(const tree_data *old, tree_data *replacement)
{
    text_mark first, last;
    if (!ordered_selection(old, &first, &last)) return;
    const tree_node *start = find_node(replacement, old->nodes[first.row].id);
    if (!start) return;
    const size_t index = (size_t)(start - replacement->nodes);
    const size_t span = last.row - first.row;
    if (span >= replacement->count - index) return;
    for (size_t step = 0; step <= span; ++step) {
        const tree_node *before = &old->nodes[first.row + step];
        const tree_node *after = &replacement->nodes[index + step];
        const size_t length = strlen(after->label);
        const size_t end = step == span ? last.offset : strlen(before->label);
        if (strcmp(before->id, after->id) != 0 || length < end || (step != span && length != end) ||
            memcmp(before->label, after->label, end) != 0) return;
    }
    replacement->selection = old->selection;
    replacement->selection.anchor.row = index + (old->selection.anchor.row - first.row);
    replacement->selection.caret.row = index + (old->selection.caret.row - first.row);
}

static bool same_text_style(const xui_text_style *a, const xui_text_style *b)
{
    if (memcmp(&a->foreground, &b->foreground, sizeof(a->foreground)) ||
        memcmp(&a->background, &b->background, sizeof(a->background)) ||
        memcmp(&a->caption, &b->caption, sizeof(a->caption)) ||
        memcmp(&a->table_border, &b->table_border, sizeof(a->table_border)) ||
        a->table_columns != b->table_columns || a->color_count != b->color_count ||
        a->image != b->image || memcmp(&a->image_source, &b->image_source, sizeof(a->image_source))) return false;
    if (!!a->table_widths != !!b->table_widths ||
        (a->table_widths && memcmp(a->table_widths, b->table_widths,
            (a->table_columns - 1) * sizeof(float)))) return false;
    for (size_t i = 0; i < a->color_count; ++i) {
        if (a->colors[i].range.start != b->colors[i].range.start ||
            a->colors[i].range.end != b->colors[i].range.end ||
            memcmp(&a->colors[i].color, &b->colors[i].color, sizeof(xui_color))) return false;
    }
    if (a->kind != b->kind || a->heading != b->heading || a->bold_count != b->bold_count ||
        a->bubble != b->bubble) return false;
    if (strcmp(a->language ? a->language : "", b->language ? b->language : "") != 0) return false;
    return !a->bold_count || memcmp(a->bold, b->bold, a->bold_count * sizeof(*a->bold)) == 0;
}

static void replace_tree(xui_ui *ui, xui_widget_id id, tree_data *replacement)
{
    tree_data *previous = ui->widgets[id].tree;
    preserve_selection(previous, replacement);
    if (previous->layout_ready) {
        replacement->layout_width = previous->layout_width;
        replacement->row_height = previous->row_height;
        replacement->text_size = previous->text_size;
        replacement->indent = previous->indent;
        // Streaming updates usually retain all but the final paragraphs.
        const size_t shared = previous->count < replacement->count ? previous->count : replacement->count;
        for (size_t i = 0; i < shared; ++i) {
            const tree_node *before = &previous->nodes[i];
            tree_node *after = &replacement->nodes[i];
            if (before->depth == after->depth && strcmp(before->id, after->id) == 0 &&
                strcmp(before->label, after->label) == 0 &&
                same_text_style(&before->style, &after->style)) {
                after->text_height = before->text_height;
                after->bubble_width = before->bubble_width;
            }
        }
    }
    ui->widgets[id].tree = replacement;
    if (ui->hovered.widget == id) ui->hovered = _xui_no_hit;
    if (ui->pressed.widget == id && !ui->pressed.scrollbar &&
        (!ui->pressed.text || replacement->selection.anchor.row == NONE)) ui->pressed = _xui_no_hit;
    _xui_release_tree(previous);
}

static bool set_tree_nodes(xui_ui *ui, xui_widget_id id, const xui_tree_node *nodes, size_t count,
                           const xui_text_style *styles, bool scroll_to_end)
{
    if (!ui || id >= ui->count || !ui->widgets[id].tree) return false;
    tree_data *replacement = create_tree(nodes, count, styles);
    if (!replacement) return false;
    if (ui->pressed.widget == id && (ui->pressed.scrollbar || ui->pressed.text)) {
        replacement->scroll = ui->widgets[id].tree->scroll;
    } else if (scroll_to_end) {
        replacement->scroll = FLT_MAX;
    }
    replace_tree(ui, id, replacement);
    return true;
}

static bool refresh_tree_nodes(xui_ui *ui, xui_widget_id id, const xui_tree_node *nodes, size_t count,
                               const xui_text_style *styles, const char *selection)
{
    if (!ui || id >= ui->count || !ui->widgets[id].tree) return false;
    const tree_data *previous = ui->widgets[id].tree;
    tree_data *replacement = create_tree(nodes, count, styles);
    if (!replacement) return false;
    for (size_t index = 0; index < previous->count; ++index) {
        const tree_node *old = &previous->nodes[index];
        if (old->subtree_end <= index + 1) continue;
        const tree_node *match = find_node(replacement, old->id);
        if (match) replacement->nodes[match - replacement->nodes].expanded = old->expanded;
    }
    const tree_node *selected = find_node(replacement, selection);
    if (selected) replacement->selected = (size_t)(selected - replacement->nodes);
    if (previous->keyboard != NONE) {
        const tree_node *keyboard = find_node(replacement, previous->nodes[previous->keyboard].id);
        if (keyboard) replacement->keyboard = (size_t)(keyboard - replacement->nodes);
    }
    replacement->scroll = previous->scroll;
    update_visible(replacement);
    replace_tree(ui, id, replacement);
    return true;
}

bool xui_set_tree_nodes(xui_ui *ui, xui_widget_id id, const xui_tree_node *nodes, size_t count,
                        bool scroll_to_end)
{
    return set_tree_nodes(ui, id, nodes, count, NULL, scroll_to_end);
}

bool xui_refresh_tree_nodes(xui_ui *ui, xui_widget_id id, const xui_tree_node *nodes, size_t count,
                            const char *selection)
{
    return refresh_tree_nodes(ui, id, nodes, count, NULL, selection);
}

/* Flat line IDs describe positions. Keep IDs and row geometry when the oldest labels roll off. */
static bool append_rows(tree_data *tree, const char *const *lines, size_t count, size_t drop)
{
    const size_t kept = tree->count - drop, total = kept + count;
    if (total > SIZE_MAX / sizeof(tree_node)) return false;
    if (total > tree->line_capacity) {
        size_t capacity = total > SIZE_MAX / sizeof(tree_node) / 2 ? total : total * 2;
        tree_node *nodes = calloc(capacity, sizeof(*nodes));
        size_t *visible = calloc(capacity, sizeof(*visible));
        if (!nodes || !visible) { free(nodes); free(visible); return false; }
        if (tree->count) memcpy(nodes, tree->nodes, tree->count * sizeof(*nodes));
        for (size_t i = 0; i < capacity; ++i) visible[i] = i;
        free(tree->nodes);
        free(tree->visible);
        tree->nodes = nodes;
        tree->visible = visible;
        tree->line_capacity = capacity;
    }
    char **added = count ? calloc(count, sizeof(*added)) : NULL;
    if (count && !added) return false;
    for (size_t i = 0; i < count; ++i) {
        if (!lines[i] || strpbrk(lines[i], "\r\n") || !(added[i] = xui_copy_string(lines[i]))) goto fail;
    }
    for (size_t i = tree->count; i < total; ++i) {
        char key[3 * sizeof(size_t) + 1];
        snprintf(key, sizeof(key), "%zu", i);
        tree->nodes[i] = (tree_node){.id = xui_copy_string(key), .subtree_end = i + 1};
        if (!tree->nodes[i].id) {
            for (size_t j = tree->count; j < i; ++j) free(tree->nodes[j].id);
            goto fail;
        }
    }
    for (size_t i = 0; i < drop; ++i) free(tree->nodes[i].label);
    if (drop) for (size_t i = 0; i < kept; ++i) tree->nodes[i].label = tree->nodes[i + drop].label;
    for (size_t i = total; i < tree->count; ++i) free(tree->nodes[i].id);
    for (size_t i = 0; i < count; ++i) tree->nodes[kept + i].label = added[i];
    tree->count = tree->visible_count = total;
    if (tree->selected != NONE) tree->selected = tree->selected < drop ? NONE : tree->selected - drop;
    if (tree->keyboard != NONE) tree->keyboard = tree->keyboard < drop ? NONE : tree->keyboard - drop;
    free(added);
    return true;
fail:
    for (size_t i = 0; i < count; ++i) free(added[i]);
    free(added);
    return false;
}

bool _xui_tree_lines(xui_ui *ui, xui_widget_id id, const char *const *lines, size_t count,
                     bool append, size_t limit, bool end, bool preserve)
{
    if (id >= ui->count || !ui->widgets[id].tree || (count && !lines)) return false;
    widget *item = &ui->widgets[id];
    tree_data *old = item->tree;
    size_t before = append ? old->count : 0;
    if (count > SIZE_MAX - before) return false;
    size_t total = before + count;
    size_t drop = limit && total > limit ? total - limit : 0;
    if (before && !old->line_capacity) return false;
    if (drop > before) { lines += drop - before; count -= drop - before; drop = before; }
    float position = 0, maximum;
    if (preserve && !xui_tree_get_scroll(ui, id, &position, &maximum)) position = old->scroll;
    if (append && old->references == 1) {
        if (!append_rows(old, lines, count, drop)) return false;
        if (ui->hovered.widget == id) ui->hovered = _xui_no_hit;
        if (ui->pressed.widget == id && !ui->pressed.scrollbar) ui->pressed = _xui_no_hit;
    } else {
        tree_data *replacement = create_tree(NULL, 0, NULL);
        if (!replacement) return false;
        for (size_t i = drop; i < before; ++i) {
            const char *line = old->nodes[i].label;
            if (!append_rows(replacement, &line, 1, 0)) { _xui_release_tree(replacement); return false; }
        }
        if (!append_rows(replacement, lines, count, 0)) { _xui_release_tree(replacement); return false; }
        replace_tree(ui, id, replacement);
    }
    xui_tree_set_text_layout(ui, id, NULL);
    item->tree->scroll = preserve ? fmaxf(0, position - drop * tree_style(ui, item)->row_height) : end ? FLT_MAX : 0;
    return true;
}

bool xui_tree_get_selection(const xui_ui *ui, xui_widget_id id, const char **node_id, const char **label)
{
    if (!ui || id >= ui->count || !ui->widgets[id].tree || !node_id || !label) return false;
    const tree_data *tree = ui->widgets[id].tree;
    const tree_node *selected = tree->selected == NONE ? NULL : &tree->nodes[tree->selected];
    *node_id = selected ? selected->id : NULL;
    *label = selected ? selected->label : NULL;
    return true;
}

bool xui_tree_set_selection(xui_ui *ui, xui_widget_id id, const char *node_id)
{
    if (!ui || id >= ui->count || !ui->widgets[id].tree) return false;
    tree_data *tree = ui->widgets[id].tree;
    const tree_node *node = find_node(tree, node_id);
    if (node_id && !node) return false;
    tree->selected = tree->keyboard = node ? (size_t)(node - tree->nodes) : NONE;
    return true;
}

bool _xui_tree_patch_code(xui_ui *ui, xui_widget_id id, const xui_tree_node *nodes, size_t count, const xui_text_style *styles)
{
    if (!ui || id >= ui->count || !nodes || !styles || !count) return false;
    tree_data *tree = ui->widgets[id].tree;
    if (!tree || tree->references != 1 || tree->line_capacity) return false;
    // Validate and allocate all replacements before touching the live tree.
    tree_data *patch = create_tree(nodes, count, styles);
    if (!patch) return false;
    for (size_t i = 0; i < count; ++i) {
        const tree_node *old = find_node(tree, nodes[i].id);
        if (!old || old->depth || old->subtree_end != (size_t)(old - tree->nodes) + 1 ||
            old->style.kind != XUI_TEXT_CODE || styles[i].kind != XUI_TEXT_CODE || nodes[i].depth) {
            _xui_release_tree(patch);
            return false;
        }
    }
    for (size_t i = 0; i < count; ++i) {
        const size_t row = (size_t)(find_node(tree, nodes[i].id) - tree->nodes);
        tree_node *old = &tree->nodes[row];
        tree_node saved = *old;
        *old = patch->nodes[i];
        old->subtree_end = row + 1;
        old->expanded = saved.expanded;
        old->folder = saved.folder;
        patch->nodes[i] = saved;
        const text_selection sel = tree->selection;
        if ((sel.anchor.row <= row && row <= sel.caret.row) || (sel.caret.row <= row && row <= sel.anchor.row))
            xui_tree_clear_text_selection(ui, id);
    }
    _xui_release_tree(patch);
    tree->layout_ready = false;
    if (ui->hovered.widget == id) ui->hovered = _xui_no_hit;
    if (ui->pressed.widget == id && !ui->pressed.scrollbar) ui->pressed = _xui_no_hit;
    return true;
}

bool xui_set_tree_styled_nodes(xui_ui *ui, xui_widget_id id, const xui_tree_node *nodes, size_t count,
                               const xui_text_style *styles, bool preserve_scroll, bool scroll_to_end)
{
    return preserve_scroll ? refresh_tree_nodes(ui, id, nodes, count, styles, NULL)
                           : set_tree_nodes(ui, id, nodes, count, styles, scroll_to_end);
}

void xui_tree_clear_text_selection(xui_ui *ui, xui_widget_id id)
{
    if (!ui || id >= ui->count || !ui->widgets[id].tree) return;
    tree_data *tree = ui->widgets[id].tree;
    tree->selection.anchor.row = tree->selection.caret.row = NONE;
    if (ui->pressed.widget == id && ui->pressed.text) ui->pressed = _xui_no_hit;
}

bool xui_tree_set_text_geometry(xui_ui *ui, xui_widget_id id, const xui_text_geometry *geometry)
{
    if (geometry && (!geometry->hit || !geometry->range)) return false;
    const xui_text_layout layout = {.geometry = geometry ? *geometry : (xui_text_geometry){0}};
    return xui_tree_set_text_layout(ui, id, &layout);
}

bool xui_tree_set_text_layout(xui_ui *ui, xui_widget_id id, const xui_text_layout *layout)
{
    if (!ui || id >= ui->count || !ui->widgets[id].tree) return false;
    if (layout && ((!!layout->geometry.hit != !!layout->geometry.range) ||
        (!!layout->height != !!layout->draw) ||
        (!!layout->styled.height != !!layout->styled.draw) ||
        (!!layout->styled.hit != !!layout->styled.range) ||
        (layout->styled.height && (!layout->height || (!!layout->geometry.hit != !!layout->styled.hit))) ||
        (layout->styled.hit && !layout->styled.height))) return false;
    ui->widgets[id].text_layout = layout ? *layout : (xui_text_layout){0};
    ui->widgets[id].tree->layout_ready = false;
    ui->widgets[id].tree->layout_width = 0;
    xui_tree_clear_text_selection(ui, id);
    return true;
}

bool xui_tree_set_continued_rows(xui_ui *ui, xui_widget_id id, const bool *continued, size_t count)
{
    if (!ui || id >= ui->count || !ui->widgets[id].tree) return false;
    tree_data *tree = ui->widgets[id].tree;
    if (count != tree->count) return false;
    for (size_t row = 0; row < count; ++row) tree->nodes[row].continued = continued && continued[row];
    return true;
}

bool xui_tree_set_bubble_style(xui_ui *ui, xui_widget_id id, const xui_tree_bubble_style *style)
{
    if (!ui || id >= ui->count || !ui->widgets[id].tree) return false;
    widget *value = &ui->widgets[id];
    const xui_tree_bubble_style resolved = style ? *style : (xui_tree_bubble_style){0};
    if (value->bubbles.matches != resolved.matches) value->tree->layout_width = -1;
    value->bubbles = resolved;
    return true;
}

bool xui_tree_set_code_background(xui_ui *ui, xui_widget_id id, xui_color color)
{
    if (!ui || id >= ui->count || !ui->widgets[id].tree) return false;
    ui->widgets[id].code_background = color;
    return true;
}

size_t xui_tree_copy_text(const xui_ui *ui, xui_widget_id id, char *buffer, size_t capacity)
{
    if (!ui || id >= ui->count || !ui->widgets[id].tree) return 0;
    const tree_data *tree = ui->widgets[id].tree;
    text_mark first, last;
    if (!ordered_selection(tree, &first, &last) || (first.row == last.row && first.offset == last.offset)) return 0;
    size_t required = 1;
    for (size_t row = first.row; row <= last.row; ++row) {
        const size_t start = row == first.row ? first.offset : 0;
        const size_t end = row == last.row ? last.offset : strlen(tree->nodes[row].label);
        const size_t newline = row != first.row && !tree->nodes[row].continued;
        if (newline > SIZE_MAX - required || end - start > SIZE_MAX - required - newline) return 0;
        required += end - start + newline;
    }
    if (required == 1) return 0;
    if (!buffer || capacity < required) return required;
    for (size_t row = first.row; row <= last.row; ++row) {
        const size_t start = row == first.row ? first.offset : 0;
        const size_t end = row == last.row ? last.offset : strlen(tree->nodes[row].label);
        if (row != first.row && !tree->nodes[row].continued) *buffer++ = '\n';
        memcpy(buffer, tree->nodes[row].label + start, end - start);
        buffer += end - start;
    }
    *buffer = '\0';
    return required;
}

bool xui_tree_read_selection(const xui_ui *ui, xui_widget_id id, char **text)
{
    if (!text) return false;
    *text = NULL;
    const size_t length = xui_tree_copy_text(ui, id, NULL, 0);
    if (!length) return true;
    char *selected = malloc(length);
    if (!selected) return false;
    if (xui_tree_copy_text(ui, id, selected, length) != length) {
        free(selected);
        return false;
    }
    *text = selected;
    return true;
}

/* Tree layout and drawing */

static float tree_row_top(const tree_data *tree, float row_height, size_t row)
{
    return tree->layout_ready && row ? tree->nodes[tree->visible[row - 1]].row_end : (float)row * row_height;
}

static size_t tree_row_at(const tree_data *tree, float row_height, float y)
{
    if (y <= 0) return 0;
    if (!tree->layout_ready) {
        const float row = y / row_height;
        return row < (float)tree->visible_count ? (size_t)row : tree->visible_count;
    }
    size_t first = 0, last = tree->visible_count;
    while (first < last) {
        const size_t middle = first + (last - first) / 2;
        if (y < tree->nodes[tree->visible[middle]].row_end) last = middle;
        else first = middle + 1;
    }
    return first;
}

static float tree_text_width(float width, const xui_tree_style *style, size_t depth)
{
    return width - XUI_SCROLLBAR_GUTTER - tree_padding - disclosure_width - (float)depth * style->indent;
}

static bool is_bubble(const widget *value, const tree_node *node)
{
    return value->text_layout.height &&
        (node->style.bubble || (value->bubbles.matches && value->bubbles.matches(node->id)));
}

static float bubble_text_width(float tree_width)
{
    const float available = tree_width - XUI_SCROLLBAR_GUTTER - 2 * tree_padding;
    return fmaxf(0, fminf(640, available * 0.74f) - 2 * bubble_padding_x);
}

static float block_inset(const tree_node *node)
{
    return node->style.kind == XUI_TEXT_CODE || node->style.kind == XUI_TEXT_QUOTE ? 10.0f : 0.0f;
}

static float block_header(const tree_node *node, const xui_tree_style *style)
{
    return node->style.kind == XUI_TEXT_CODE ? style->row_height : 0;
}

static float block_font_size(const tree_node *node, const xui_tree_style *style)
{
    return style->text_size + (node->style.heading ? (float)(7 - node->style.heading) : 0);
}

static const float cell_padding_x = 7.0f, cell_padding_y = 3.0f;

static float image_scale(xui_rect source, float width)
{
    return fmaxf(0, fminf(1, fminf(width / source.width, 320.0f / source.height)));
}

static xui_rect row_image_bounds(xui_rect source, xui_rect text)
{
    const float scale = image_scale(source, text.width);
    return (xui_rect){text.x, text.y, source.width * scale, source.height * scale};
}

static void table_edges(const xui_text_style *style, float width, float *edges)
{
    const unsigned n = style->table_columns;
    edges[0] = 0;
    edges[n] = width;
    if (!style->table_widths) {
        for (unsigned i = 1; i < n; ++i) edges[i] = width * i / n;
        return;
    }
    for (unsigned i = 1; i < n; ++i) edges[i] = edges[i-1] + style->table_widths[i-1];
    /* On narrow views keep at least one equal share for the flexible column. */
    const float scale = fminf(1, (width - width / n) / edges[n-1]);
    for (unsigned i = 1; i < n; ++i) edges[i] *= scale;
}

static xui_rect cell_bounds(xui_rect row, const float *edges, unsigned column)
{
    const float width = edges[column+1] - edges[column];
    const float padding = fminf(cell_padding_x, width * 0.2f);
    return (xui_rect){row.x + edges[column] + padding, row.y + cell_padding_y,
        width - 2 * padding, fmaxf(0, row.height - 2 * cell_padding_y)};
}

static xui_text_style cell_style(const tree_node *node)
{
    return node->style.bold_count ? (xui_text_style){.kind = XUI_TEXT_HEADING, .heading = 6} :
        (xui_text_style){0};
}

static void update_tree_layout(const widget *value, const xui_tree_style *style, float width)
{
    const xui_text_layout *layout = &value->text_layout;
    if (!layout->height) return;
    tree_data *tree = value->tree;
    const bool same_dimensions = tree->layout_width == width && tree->row_height == style->row_height &&
        tree->text_size == style->text_size && tree->indent == style->indent;
    if (tree->layout_ready && same_dimensions) return;

    const size_t top = tree->layout_ready ? tree_row_at(tree, tree->row_height, tree->scroll) : tree->visible_count;
    const float offset = top < tree->visible_count ? tree->scroll - tree_row_top(tree, tree->row_height, top) : 0;
    if (!same_dimensions) {
        for (size_t i = 0; i < tree->count; ++i) {
            tree->nodes[i].text_height = 0;
            tree->nodes[i].bubble_width = 0;
        }
    }
    float bottom = 0;
    for (size_t row = 0; row < tree->visible_count; ++row) {
        tree_node *node = &tree->nodes[tree->visible[row]];
        const bool bubble = is_bubble(value, node);
        float text_width = tree_text_width(width, style, node->depth) - 2 * block_inset(node);
        if (bubble) {
            if (!node->bubble_width) {
                const float cap = bubble_text_width(width);
                const float natural = node->style.image ?
                    node->style.image_source.width * image_scale(node->style.image_source, cap) :
                    layout->width ? layout->width(layout->geometry.context, node->label, style->text_size) : cap;
                node->bubble_width = fminf(cap, fmaxf(12, natural));
            }
            text_width = node->bubble_width;
        }
        if (node->style.image) {
            node->text_height = node->style.image_source.height * image_scale(node->style.image_source, text_width);
        } else if (!node->text_height && text_width > 0 && node->cells) {
            const unsigned columns = node->style.table_columns;
            float edges[129];
            table_edges(&node->style, text_width, edges);
            const xui_text_style cell = cell_style(node);
            const char *label = node->cells;
            for (unsigned column = 0; column < columns; ++column) {
                const float cell_width = cell_bounds((xui_rect){0}, edges, column).width;
                const float measured = layout->styled.height
                    ? layout->styled.height(layout->geometry.context, label, style->text_size, cell_width, &cell)
                    : layout->height(layout->geometry.context, label, style->text_size, cell_width);
                if (isfinite(measured)) node->text_height = fmaxf(node->text_height, measured);
                label += strlen(label) + 1;
            }
            node->text_height += 2 * cell_padding_y;
        } else if (!node->text_height && text_width > 0 && *node->label) {
            const float size = block_font_size(node, style);
            const float measured = layout->styled.height
                ? layout->styled.height(layout->geometry.context, node->label, size, text_width, &node->style)
                : layout->height(layout->geometry.context, node->label, size, text_width);
            if (isfinite(measured) && measured > 0) node->text_height = measured;
        }
        bottom += fmaxf(style->row_height, node->text_height +
            (bubble ? 2 * bubble_padding_y + bubble_gap : block_header(node, style) + block_inset(node)));
        node->row_end = bottom;
    }
    tree->layout_width = width;
    tree->row_height = style->row_height;
    tree->text_size = style->text_size;
    tree->indent = style->indent;
    tree->layout_ready = true;
    if (top < tree->visible_count) {
        const float start = tree_row_top(tree, style->row_height, top);
        const float end = tree_row_top(tree, style->row_height, top + 1);
        tree->scroll = start + fminf(offset, end - start - 1);
    }
}

static float max_scroll(const tree_data *tree, float row_height, float height)
{
    return fmaxf(0, tree_row_top(tree, row_height, tree->visible_count) - height);
}

bool xui_tree_at_end(const xui_ui *ui, xui_widget_id id)
{
    if (!ui || id >= ui->count || !ui->widgets[id].tree) return false;
    const widget *value = &ui->widgets[id];
    if (!value->tree->visible_count || value->tree->scroll == FLT_MAX) return true;
    float position, limit;
    return xui_tree_get_scroll(ui, id, &position, &limit) && limit - position <= 0.5f;
}

bool xui_tree_get_scroll(const xui_ui *ui, xui_widget_id id, float *position, float *limit)
{
    if (!ui || id >= ui->count || !ui->widgets[id].tree || !position || !limit) return false;
    const widget *value = &ui->widgets[id];
    xui_rect bounds, clip;
    if (!_xui_widget_rect(ui, id, &bounds, &clip)) return false;
    const xui_tree_style *style = tree_style(ui, value);
    update_tree_layout(value, style, bounds.width);
    const float viewport = clip.y + clip.height - bounds.y;
    *limit = max_scroll(value->tree, style->row_height, viewport);
    *position = fmaxf(0, fminf(value->tree->scroll, *limit));
    return true;
}

bool xui_tree_node_bounds(const xui_ui *ui, xui_widget_id id, const char *node, xui_rect *out)
{
    if (!out || !ui || id >= ui->count || !ui->widgets[id].tree) return false;
    const widget *item = &ui->widgets[id];
    const tree_data *tree = item->tree;
    const tree_node *match = node ? find_node(tree, node) : NULL;
    if (node && !match) return false;
    const size_t index = match ? (size_t)(match - tree->nodes) : tree->selected;
    if (index == NONE) return false;
    const size_t row = visible_row(tree, index);
    xui_rect bounds, clip;
    float scroll, limit;
    if (row == NONE || !_xui_widget_rect(ui, id, &bounds, &clip) ||
        !xui_tree_get_scroll(ui, id, &scroll, &limit)) return false;
    const float h = tree_style(ui, item)->row_height;
    const float y = tree_row_top(tree, h, row);
    xui_rect rect = {bounds.x, bounds.y + y - scroll, bounds.width - XUI_SCROLLBAR_GUTTER,
                     tree_row_top(tree, h, row + 1) - y};
    *out = _xui_intersect(rect, clip);
    return out->width > 0 && out->height > 0;
}

bool xui_attach_tree_action(xui_ui *ui, xui_widget_id id, xui_widget_id button, float right)
{
    return xui_attach_node_action(ui, id, NULL, button, right, false);
}

bool xui_attach_node_action(xui_ui *ui, xui_widget_id id, const char *node, xui_widget_id button,
                            float right, bool hover_only)
{
    if (!ui || button >= ui->count || ui->widgets[button].kind != BUTTON || !isfinite(right) || right < 0)
        return false;
    widget *item = &ui->widgets[button];
    if (id != NONE && (id >= button || !ui->widgets[id].tree || ui->widgets[id].parent != item->parent))
        return false;
    char *copy = id != NONE && node ? xui_copy_string(node) : NULL;
    if (id != NONE && node && !copy) return false;
    free(item->action_node);
    item->action_node = copy;
    item->action_hover = hover_only;
    item->action_tree = id == NONE ? 0 : id;
    item->action_inset = right;
    return true;
}

bool _xui_tree_action_target(const xui_ui *ui, const widget *button, const char **node, const char **label)
{
    const tree_data *tree = ui->widgets[button->action_tree].tree;
    const tree_node *match = button->action_node ? find_node(tree, button->action_node) :
        tree->selected == NONE ? NULL : &tree->nodes[tree->selected];
    if (!match) return false;
    *node = match->id;
    *label = match->label;
    return true;
}

bool _xui_tree_action_bounds(const xui_ui *ui, const widget *button, xui_rect *bounds)
{
    xui_rect row;
    if (button->action_hover && ui->focused != (size_t)(button - ui->widgets)) {
        const char *node, *label;
        if (!_xui_tree_action_target(ui, button, &node, &label)) return false;
        if (ui->hovered.widget == button->action_tree) {
            const tree_data *tree = ui->widgets[button->action_tree].tree;
            if (ui->hovered.node >= tree->count || tree->nodes[ui->hovered.node].id != node) return false;
        } else {
            if (ui->hovered.widget == NONE) return false;
            const widget *other = &ui->widgets[ui->hovered.widget];
            const char *target;
            if (other->action_tree != button->action_tree ||
                !_xui_tree_action_target(ui, other, &target, &label) || target != node) return false;
        }
    }
    if (!xui_tree_node_bounds(ui, button->action_tree, button->action_node, &row) ||
        row.height < button->bounds.height || row.width < button->bounds.width + button->action_inset) return false;
    *bounds = button->bounds;
    bounds->x = row.x + row.width - bounds->width - button->action_inset;
    bounds->y = row.y + (row.height - bounds->height) / 2;
    return true;
}

bool xui_tree_set_scroll(xui_ui *ui, xui_widget_id id, float position)
{
    float current, limit;
    if (!isfinite(position) || !xui_tree_get_scroll(ui, id, &current, &limit)) return false;
    ui->widgets[id].tree->scroll = fmaxf(0, fminf(position, limit));
    if (ui->hovered.widget == id) ui->hovered = _xui_no_hit;
    return true;
}

typedef struct { float limit, scroll, travel; xui_rect thumb; } scroll_metrics;

static scroll_metrics tree_scroll_metrics(const widget *value, const xui_tree_style *style, xui_rect bounds, xui_rect clip)
{
    const tree_data *tree = value->tree;
    update_tree_layout(value, style, bounds.width);
    const float viewport = clip.y + clip.height - bounds.y;
    const float limit = max_scroll(tree, style->row_height, viewport);
    if (limit == 0) return (scroll_metrics){0};
    const float scroll = fminf(tree->scroll, limit);
    const xui_rect gutter = {bounds.x + bounds.width - XUI_SCROLLBAR_GUTTER, clip.y, XUI_SCROLLBAR_GUTTER, clip.height};
    const xui_rect thumb = _xui_vertical_scrollbar_thumb(gutter, viewport + limit, viewport, scroll);
    return (scroll_metrics){limit, scroll, clip.height - thumb.height, thumb};
}

static xui_rect tree_text_bounds(xui_rect bounds, const xui_tree_style *style, const tree_node *node,
                                  float top, float height, bool bubble)
{
    const size_t depth = node->depth;
    if (bubble) {
        const float width = node->bubble_width > 0 ? node->bubble_width : bubble_text_width(bounds.width);
        return (xui_rect){bounds.x + bounds.width - XUI_SCROLLBAR_GUTTER - tree_padding - bubble_padding_x - width,
            top + bubble_gap / 2 + bubble_padding_y, width, fmaxf(0, height - bubble_gap - 2 * bubble_padding_y)};
    }
    const float left = bounds.x + tree_padding + (float)depth * style->indent + disclosure_width;
    const float inset = block_inset(node);
    const float header = block_header(node, style);
    return (xui_rect){left + inset, top + header + inset / 2,
        tree_text_width(bounds.width, style, depth) - 2 * inset, fmaxf(0, height - header - inset)};
}

typedef struct { const xui_renderer *renderer; xui_rect clip; xui_color color; } text_highlight;

static xui_color text_selection_color(const xui_tree_style *style)
{
    if (style->text_selection.a) return style->text_selection;
    const xui_color ink = style->text;
    return 299 * ink.r + 587 * ink.g + 114 * ink.b < 128000
        ? (xui_color){168, 208, 252, 255} : (xui_color){73, 72, 62, 255};
}

static xui_rect copy_button_bounds(xui_rect text)
{
    return (xui_rect){text.x, text.y, fminf(text.width, 28), text.height};
}

static void draw_copy_button(const xui_renderer *renderer, xui_rect bounds, xui_color ink,
                             xui_color hover, bool hovered)
{
    if (bounds.width < 18) return;
    if (hovered) _xui_fill_widget(renderer, bounds, 5, hover);
    const float x = bounds.x + (bounds.width - 14) / 2;
    const float y = bounds.y + (bounds.height - 14) / 2;
    void *context = renderer->context;
    renderer->fill_rectangle(context, (xui_rect){x + 4, y, 9, 1}, ink);
    renderer->fill_rectangle(context, (xui_rect){x + 4, y, 1, 3}, ink);
    renderer->fill_rectangle(context, (xui_rect){x + 12, y, 1, 11}, ink);
    renderer->fill_rectangle(context, (xui_rect){x + 9, y + 10, 4, 1}, ink);
    _xui_draw_focus(renderer, (xui_rect){x, y + 3, 10, 11}, ink);
}

static void highlight_text(void *context, xui_rect bounds)
{
    const text_highlight *highlight = context;
    const xui_rect clipped = _xui_intersect(bounds, highlight->clip);
    if (clipped.width > 0 && clipped.height > 0) {
        highlight->renderer->fill_rectangle(highlight->renderer->context, clipped, highlight->color);
    }
}

static void draw_table_row(const widget *value, const xui_renderer *renderer, const xui_tree_style *style,
    const tree_node *node, xui_rect row, size_t start, size_t end)
{
    void *context = renderer->context;
    if (node->style.background.a) renderer->fill_rectangle(context, row, node->style.background);
    const xui_color border = node->style.table_border.a ? node->style.table_border : style->indicator;
    const xui_color ink = node->style.foreground.a ? node->style.foreground : style->text;
    const unsigned columns = node->style.table_columns;
    const xui_text_layout *layout = &value->text_layout;
    const xui_text_style cell = cell_style(node);
    const char *label = node->cells;
    float edges[129];
    table_edges(&node->style, row.width, edges);
    for (unsigned column = 0; column < columns; ++column) {
        const xui_rect bounds = cell_bounds(row, edges, column);
        const size_t offset = (size_t)(label - node->cells), length = strlen(label);
        if (start < offset + length && end > offset) {
            const size_t first = start > offset ? start - offset : 0;
            const size_t last = end - offset < length ? end - offset : length;
            text_highlight highlight = {renderer, bounds, text_selection_color(style)};
            if (layout->styled.range) {
                layout->styled.range(layout->geometry.context, label, style->text_size, bounds,
                    first, last, highlight_text, &highlight, &cell);
            } else if (layout->geometry.range) {
                layout->geometry.range(layout->geometry.context, label, style->text_size, bounds,
                    first, last, highlight_text, &highlight);
            }
        }
        if (layout->styled.draw) {
            layout->styled.draw(layout->geometry.context, label, style->text_size, bounds, ink, &cell);
        } else if (layout->draw) {
            layout->draw(layout->geometry.context, label, style->text_size, bounds, ink);
        } else {
            renderer->draw_text(context, bounds, label, style->text_size, ink, XUI_TEXT_LEADING);
        }
        const float x = row.x + edges[column];
        renderer->fill_rectangle(context, (xui_rect){x, row.y, 1, row.height}, border);
        label += length + 1;
    }
    renderer->fill_rectangle(context, (xui_rect){row.x + row.width - 1, row.y, 1, row.height}, border);
    renderer->fill_rectangle(context, (xui_rect){row.x, row.y - 0.5f, row.width, 1}, border);
    renderer->fill_rectangle(context, (xui_rect){row.x, row.y + row.height - 0.5f, row.width, 1}, border);
}

/* Only visible single-line rows are measured. The source label stays intact. */
static void draw_line(const xui_renderer *renderer, xui_rect bounds, const char *text, float size, xui_color ink)
{
    void *context = renderer->context;
    xui_point extent;
    if (!renderer->measure_text || !renderer->measure_text(context, text, size, &extent) || extent.x <= bounds.width) {
        renderer->draw_text(context, bounds, text, size, ink, XUI_TEXT_LEADING);
        return;
    }
    size_t low = 0, high = strlen(text);
    if (high > SIZE_MAX - 4) return;
    char *shortened = malloc(high + 4);
    if (!shortened) return;
    while (low < high) {
        size_t mid = low + (high - low + 1) / 2;
        while (mid < high && ((unsigned char)text[mid] & 0xc0) == 0x80) ++mid;
        memcpy(shortened, text, mid);
        memcpy(shortened + mid, "...", 4);
        if (renderer->measure_text(context, shortened, size, &extent) && extent.x <= bounds.width) low = mid;
        else {
            high = mid - 1;
            while (high > low && ((unsigned char)text[high] & 0xc0) == 0x80) --high;
        }
    }
    memcpy(shortened, text, low);
    memcpy(shortened + low, "...", 4);
    renderer->draw_text(context, bounds, shortened, size, ink, XUI_TEXT_LEADING);
    free(shortened);
}

void _xui_draw_tree(const xui_ui *ui, xui_widget_id id, const xui_renderer *renderer,
                      xui_rect bounds, xui_rect clip)
{
    const widget *value = &ui->widgets[id];
    const xui_tree_style *style = tree_style(ui, value);
    const tree_data *tree = value->tree;
    const xui_text_geometry *geometry = &value->text_layout.geometry;
    void *context = renderer->context;
    renderer->fill_rectangle(context, bounds, value->color.a ? value->color : style->background);
    const scroll_metrics metrics = tree_scroll_metrics(value, style, bounds, clip);
    const float origin_y = bounds.y - metrics.scroll;
    const float right = bounds.x + bounds.width - XUI_SCROLLBAR_GUTTER;
    const size_t first = tree_row_at(tree, style->row_height, clip.y - origin_y);
    const bool rounded_rows = value->corner_radius > 0 && renderer->fill_rounded_rectangle;
    const bool show_row_highlight = value->tree_rows_only || !value->focus_disabled || !geometry->hit;
    const bool viewport_focus = !value->tree_rows_only && geometry->hit && tree->keyboard == NONE;
    size_t focus_row = tree->keyboard;
    if (rounded_rows && !viewport_focus && focus_row == NONE && tree->visible_count) {
        focus_row = tree->selected != NONE ? tree->selected : tree->visible[0];
    }
    const unsigned hovered_group = id == ui->hovered.widget ? ui->hovered.action_group : 0;
    const size_t focused_row = tree->keyboard != NONE ? tree->keyboard : tree->selection.caret.row;
    const unsigned focused_group = id == ui->focused && visible_row(tree, focused_row) != NONE
        ? tree->nodes[focused_row].style.action_group : 0;
    text_mark selected_start, selected_end;
    const bool has_text = geometry->range && ordered_selection(tree, &selected_start, &selected_end);

    for (size_t row = first; row < tree->visible_count; ++row) {
        const float offset = tree_row_top(tree, style->row_height, row);
        const float top = origin_y + offset;
        const float height = tree_row_top(tree, style->row_height, row + 1) - offset;
        if (top >= clip.y + clip.height) break;
        const size_t index = tree->visible[row];
        const tree_node *node = &tree->nodes[index];
        const bool bubble = is_bubble(value, node);
        if (node->style.kind == XUI_TEXT_COPY_ACTION) {
            const unsigned group = node->style.action_group;
            if (group && group != hovered_group && group != focused_group) continue;
            const xui_rect text = tree_text_bounds(bounds, style, node, top, height, false);
            draw_copy_button(renderer, copy_button_bounds(text), style->text, style->hover,
                id == ui->hovered.widget && index == ui->hovered.node);
            continue;
        }
        const xui_rect row_bounds = rounded_rows
            ? (xui_rect){bounds.x, top + 1, bounds.width - XUI_SCROLLBAR_GUTTER, fmaxf(0, height - 2)}
            : (xui_rect){bounds.x, top, bounds.width - XUI_SCROLLBAR_GUTTER, height};
        if (bubble) {
            const float width = (node->bubble_width > 0 ? node->bubble_width : bubble_text_width(bounds.width)) +
                2 * bubble_padding_x;
            const xui_color fill = node->style.bubble ? style->selected : value->bubbles.background;
            _xui_fill_widget(renderer, (xui_rect){right - tree_padding - width, top + bubble_gap / 2,
                width, fmaxf(0, height - bubble_gap)}, 15, fill);
        } else if (show_row_highlight && index == tree->selected) {
            _xui_fill_widget(renderer, row_bounds, value->corner_radius, style->selected);
        } else if (show_row_highlight && id == ui->hovered.widget && index == ui->hovered.node) {
            _xui_fill_widget(renderer, row_bounds, value->corner_radius, style->hover);
        }

        xui_rect text_bounds = tree_text_bounds(bounds, style, node, top, height, bubble);
        const float disclosure_x = text_bounds.x - disclosure_width;
        const bool branch = index + 1 < node->subtree_end;
        if (value->ellipsis && !branch && !node->depth && !node->folder && !value->text_layout.height) {
            text_bounds.x -= disclosure_width;
            text_bounds.width += disclosure_width;
        }
        const float middle = top + style->row_height * 0.5f;
        if ((node->folder || (branch && value->show_folders)) && text_bounds.x <= right)
            xui_paint_folder_icon(renderer, disclosure_x + 1, middle - XUI_FOLDER_ICON_HEIGHT * 0.5f);
        if (branch && text_bounds.x <= right) {
            if (value->show_folders) {
                size_t children = 0;
                for (size_t child = index + 1; child < node->subtree_end; child = tree->nodes[child].subtree_end) ++children;
                char count[3 * sizeof(size_t) + 1];
                const int length = snprintf(count, sizeof(count), "%zu", children);
                const float count_width = (float)length * 7 + 4;
                if (length > 0 && text_bounds.width > count_width + 6) {
                    text_bounds.width -= count_width + 6;
                    renderer->draw_text(context, (xui_rect){right - count_width, top, count_width, height},
                        count, 12, style->indicator, XUI_TEXT_LEADING);
                }
            } else if (!node->folder) {
                for (int step = 0; step < 3; ++step) {
                    const float span = 6 - 2 * step;
                    const xui_rect arrow = node->expanded
                        ? (xui_rect){disclosure_x + 8 - span * 0.5f, middle - 1.5f + step, span, 1}
                        : (xui_rect){disclosure_x + 6.5f + step, middle - span * 0.5f, 1, span};
                    renderer->fill_rectangle(context, arrow, style->indicator);
                }
            }
        }
        if (text_bounds.width > 0 && node->style.image && renderer->draw_texture) {
            const xui_rect source = node->style.image_source;
            renderer->draw_texture(context, node->style.image, source, row_image_bounds(source, text_bounds));
        } else if (text_bounds.width > 0 && node->cells) {
            const bool selected = has_text && index >= selected_start.row && index <= selected_end.row;
            const size_t start = selected && index == selected_start.row ? selected_start.offset : 0;
            const size_t end = !selected ? 0 : index == selected_end.row ? selected_end.offset : strlen(node->label);
            draw_table_row(value, renderer, style, node, text_bounds, start, end);
        } else if (text_bounds.width > 0) {
            const float size = block_font_size(node, style);
            const xui_styled_text_layout *styled = &value->text_layout.styled;
            xui_color accent = style->text;
            if (node->style.kind == XUI_TEXT_CODE) {
                accent.a = 36;
                const xui_color background = node->style.background.a ? node->style.background :
                    value->code_background.a ? value->code_background : accent;
                const float inset = block_inset(node);
                _xui_fill_widget(renderer, (xui_rect){text_bounds.x - inset, top,
                    text_bounds.width + 2 * inset, height}, 8, background);
                renderer->draw_text(context, (xui_rect){text_bounds.x, top, text_bounds.width,
                    block_header(node, style)}, node->style.language ? node->style.language : "",
                    fmaxf(1, style->text_size - 2), node->style.caption.a ? node->style.caption : style->text,
                    XUI_TEXT_LEADING);
            } else if (node->style.kind == XUI_TEXT_QUOTE || node->style.kind == XUI_TEXT_RULE) {
                accent.a = 100;
                const xui_rect mark = node->style.kind == XUI_TEXT_QUOTE
                    ? (xui_rect){text_bounds.x - block_inset(node), top + 2, 2, fmaxf(0, height - 4)}
                    : (xui_rect){text_bounds.x, top + height / 2, text_bounds.width, 1};
                renderer->fill_rectangle(context, mark, accent);
            } else if (node->style.background.a) {
                renderer->fill_rectangle(context, (xui_rect){text_bounds.x, top, text_bounds.width, height},
                    node->style.background);
            }
            if (has_text && index >= selected_start.row && index <= selected_end.row) {
                const size_t start = index == selected_start.row ? selected_start.offset : 0;
                const size_t end = index == selected_end.row ? selected_end.offset : strlen(node->label);
                text_highlight highlight = {renderer, text_bounds, text_selection_color(style)};
                if (end > start) {
                    if (styled->range) {
                        styled->range(geometry->context, node->label, size, text_bounds, start, end,
                            highlight_text, &highlight, &node->style);
                    } else {
                        geometry->range(geometry->context, node->label, size, text_bounds, start, end,
                            highlight_text, &highlight);
                    }
                } else if (!*node->label && index < selected_end.row) {
                    highlight_text(&highlight, (xui_rect){text_bounds.x, top, 4, style->row_height});
                }
            }
            const xui_color text = node->style.foreground.a ? node->style.foreground :
                bubble && !node->style.bubble ? value->bubbles.text : style->text;
            if (styled->draw) {
                styled->draw(geometry->context, node->label, size, text_bounds, text, &node->style);
            } else if (value->text_layout.draw) {
                value->text_layout.draw(geometry->context, node->label, size, text_bounds, text);
            } else {
                if (value->ellipsis) draw_line(renderer, text_bounds, node->label, size, text);
                else renderer->draw_text(context, text_bounds, node->label, size, text, XUI_TEXT_LEADING);
            }
        }
        if (id == ui->focused && index == focus_row) {
            if (rounded_rows) {
                _xui_fill_widget(renderer, (xui_rect){row_bounds.x + 2, top + height / 4, 2, height / 2},
                    1, style->indicator);
            } else {
                _xui_draw_focus(renderer, row_bounds, style->indicator);
            }
        }
    }
    if (metrics.limit > 0) {
        renderer->fill_rectangle(context, metrics.thumb, style->indicator);
    }
    if (id == ui->focused && (viewport_focus || (tree->keyboard == NONE && !rounded_rows))) {
        if (viewport_focus && value->corner_radius > 0)
            _xui_draw_rounded_focus(renderer, clip, value->corner_radius, _xui_control_outline(&ui->theme));
        else
            _xui_draw_focus(renderer, clip, style->indicator);
    }
}

/* Tree hit testing and interaction */

const char *_xui_tree_hit_id(const xui_ui *ui, hit target)
{
    if (target.widget >= ui->count || target.scrollbar) return NULL;
    const tree_data *tree = ui->widgets[target.widget].tree;
    return tree && target.node < tree->count ? tree->nodes[target.node].id : NULL;
}

hit _xui_hit_test_tree(const xui_ui *ui, xui_widget_id id, const widget *value,
                         xui_point position, xui_rect bounds, xui_rect clip)
{
    const tree_data *tree = value->tree;
    const xui_tree_style *style = tree_style(ui, value);
    const float height = clip.y + clip.height - bounds.y;
    update_tree_layout(value, style, bounds.width);
    const float limit = max_scroll(tree, style->row_height, height);
    const float scroll = fminf(tree->scroll, limit);
    const size_t row = tree_row_at(tree, style->row_height, position.y - bounds.y + scroll);
    const float right = bounds.x + bounds.width - XUI_SCROLLBAR_GUTTER;
    hit result = {.widget = id, .node = NONE, .viewport_height = height};
    result.scrollbar = limit > 0 && position.x >= right;
    result.text = !value->tree_rows_only && value->text_layout.geometry.hit && tree->count &&
        tree->visible_count == tree->count && position.x < right;
    if (row < tree->visible_count && position.x < right) {
        result.node = tree->visible[row];
        const tree_node *node = &tree->nodes[result.node];
        result.action_group = node->style.action_group;
        if (node->style.kind == XUI_TEXT_COPY_ACTION) {
            const float top = tree_row_top(tree, style->row_height, row);
            const float height = tree_row_top(tree, style->row_height, row + 1) - top;
            const xui_rect text = tree_text_bounds(bounds, style, node, bounds.y + top - scroll, height, false);
            const xui_rect button = copy_button_bounds(text);
            if (value->select && button.width >= 18 && position.x >= button.x &&
                position.x < button.x + button.width && position.y >= button.y &&
                position.y < button.y + button.height) result.text = false;
            else result.node = NONE;
            return result;
        }
        if (node->style.image && value->select) {
            const float top = tree_row_top(tree, style->row_height, row);
            const float height = tree_row_top(tree, style->row_height, row + 1) - top;
            const xui_rect text = tree_text_bounds(bounds, style, node, bounds.y + top - scroll,
                height, is_bubble(value, node));
            const xui_rect image = row_image_bounds(node->style.image_source, text);
            if (position.x >= image.x && position.x < image.x + image.width &&
                position.y >= image.y && position.y < image.y + image.height) result.text = false;
        }
        const float left = bounds.x + tree_padding + (float)node->depth * style->indent;
        result.disclosure = result.node + 1 < node->subtree_end &&
            (value->show_folders || (position.x >= left && position.x < left + disclosure_width &&
                left + disclosure_width <= right));
        if (result.disclosure) result.text = false;
    }
    return result;
}

static bool text_position(xui_ui *ui, xui_widget_id id, xui_point point, bool dragging, text_mark *mark)
{
    if (!isfinite(point.x) || !isfinite(point.y)) return false;
    const widget *value = &ui->widgets[id];
    tree_data *tree = value->tree;
    xui_rect bounds, clip;
    if (!tree->count || tree->visible_count != tree->count || !_xui_widget_rect(ui, id, &bounds, &clip)) return false;
    const xui_tree_style *style = tree_style(ui, value);
    const xui_text_geometry *geometry = &value->text_layout.geometry;
    const scroll_metrics metrics = tree_scroll_metrics(value, style, bounds, clip);
    const float bottom = clip.y + clip.height;
    float scroll = metrics.scroll;
    if (dragging && point.y < clip.y) scroll = fmaxf(0, scroll - style->row_height);
    if (dragging && point.y >= bottom) scroll = fminf(metrics.limit, scroll + style->row_height);
    const float y = fminf(nextafterf(bottom, clip.y), fmaxf(clip.y, point.y));
    const size_t row = tree_row_at(tree, style->row_height, y - bounds.y + scroll);
    text_mark hit;
    if (row >= tree->count) {
        hit = (text_mark){tree->count - 1, strlen(tree->nodes[tree->count - 1].label)};
    } else {
        hit = (text_mark){row, 0};
        const tree_node *node = &tree->nodes[row];
        const float offset = tree_row_top(tree, style->row_height, row);
        const float height = tree_row_top(tree, style->row_height, row + 1) - offset;
        xui_rect text_bounds = tree_text_bounds(bounds, style, node, bounds.y + offset - scroll,
            height, is_bubble(value, node));
        if (text_bounds.width <= 0) return false;
        const float size = block_font_size(node, style);
        const xui_point position = {point.x, y};
        const xui_styled_text_layout *styled = &value->text_layout.styled;
        const char *label = node->label;
        xui_text_style text_style = node->style;
        size_t cell_offset = 0;
        if (node->cells) {
            const unsigned columns = node->style.table_columns;
            float edges[129];
            table_edges(&node->style, text_bounds.width, edges);
            unsigned column = 0;
            while (column + 1 < columns && point.x >= text_bounds.x + edges[column+1]) ++column;
            text_bounds = cell_bounds(text_bounds, edges, column);
            label = node->cells;
            for (unsigned i = 0; i < column; ++i) label += strlen(label) + 1;
            cell_offset = (size_t)(label - node->cells);
            text_style = cell_style(node);
        }
        const bool found = !*label || (styled->hit
            ? styled->hit(geometry->context, label, size, text_bounds, position, &hit.offset, &text_style)
            : geometry->hit(geometry->context, label, size, text_bounds, position, &hit.offset));
        if (!found) return false;
        if (node->cells && hit.offset > strlen(label)) hit.offset = strlen(label);
        hit.offset += cell_offset;
        const size_t length = strlen(node->label);
        if (hit.offset > length) hit.offset = length;
        while (hit.offset && ((unsigned char)node->label[hit.offset] & 0xc0) == 0x80) --hit.offset;
    }
    *mark = hit;
    tree->scroll = scroll;
    return true;
}

bool _xui_drag_text(xui_ui *ui, xui_point position)
{
    if (!ui->pressed.text) return false;
    tree_data *tree = ui->widgets[ui->pressed.widget].tree;
    const text_mark before = tree->selection.caret;
    const float old_scroll = tree->scroll;
    return text_position(ui, ui->pressed.widget, position, true, &tree->selection.caret) &&
        (before.row != tree->selection.caret.row || before.offset != tree->selection.caret.offset ||
            old_scroll != tree->scroll);
}

bool _xui_drag_scrollbar(xui_ui *ui, float y)
{
    if (!ui->pressed.scrollbar || !isfinite(y)) return false;
    xui_rect bounds, clip;
    if (!_xui_widget_rect(ui, ui->pressed.widget, &bounds, &clip)) return false;
    const widget *value = &ui->widgets[ui->pressed.widget];
    const scroll_metrics metrics = tree_scroll_metrics(value, tree_style(ui, value), bounds, clip);
    if (metrics.travel <= 0) return false;
    const float fraction = (y - clip.y - fminf(ui->scroll_grab, metrics.thumb.height)) / metrics.travel;
    const float scroll = fminf(1, fmaxf(0, fraction)) * metrics.limit;
    value->tree->scroll = scroll;
    return scroll != metrics.scroll;
}

void _xui_tree_press_row(xui_ui *ui, xui_point position)
{
    if (ui->pressed.text) {
        text_mark hit;
        if (!text_position(ui, ui->pressed.widget, position, false, &hit)) {
            ui->pressed = _xui_no_hit;
        } else {
            tree_data *tree = ui->widgets[ui->pressed.widget].tree;
            tree->selection = (text_selection){hit, hit};
            tree->keyboard = NONE;
        }
    } else if (ui->pressed.node != NONE) {
        ui->widgets[ui->pressed.widget].tree->keyboard = ui->pressed.node;
    }
}

void _xui_tree_press_scrollbar(xui_ui *ui, xui_point position)
{
    if (ui->pressed.scrollbar) {
        xui_rect bounds, clip;
        if (_xui_widget_rect(ui, ui->pressed.widget, &bounds, &clip)) {
            const widget *value = &ui->widgets[ui->pressed.widget];
            const scroll_metrics metrics = tree_scroll_metrics(value, tree_style(ui, value), bounds, clip);
            if (position.y >= metrics.thumb.y && position.y < metrics.thumb.y + metrics.thumb.height) {
                value->tree->scroll = metrics.scroll;
                ui->scroll_grab = position.y - metrics.thumb.y;
            } else {
                const float page = position.y < metrics.thumb.y ? -clip.height : clip.height;
                value->tree->scroll = fminf(metrics.limit, fmaxf(0, metrics.scroll + page));
                ui->pressed = _xui_no_hit;
            }
        }
    }
}

static void select_row(widget *value, size_t index)
{
    tree_data *tree = value->tree;
    tree_node *node = &tree->nodes[index];
    tree->selected = tree->keyboard = index;
    if (value->select) {
        // Callbacks can replace the nodes. Keep the active strings alive through the call.
        ++tree->references;
        value->select(value->context, node->id, node->label);
        _xui_release_tree(tree);
    }
}

static void expand_node(xui_ui *ui, hit target, xui_point position, bool expanded)
{
    widget *value = &ui->widgets[target.widget];
    tree_data *tree = value->tree;
    tree_node *node = &tree->nodes[target.node];
    if (node->expanded == expanded) return;
    node->expanded = expanded;
    update_visible(tree);
    const xui_tree_style *style = tree_style(ui, value);
    update_tree_layout(value, style, value->bounds.width);
    tree->scroll = fminf(tree->scroll, max_scroll(tree, style->row_height, target.viewport_height));
    _xui_pointer_move(ui, position);
}

void _xui_activate_tree(xui_ui *ui, widget *value, hit target, xui_point position)
{
    if (target.disclosure) {
        expand_node(ui, target, position, !value->tree->nodes[target.node].expanded);
    } else {
        select_row(value, target.node);
    }
}

bool _xui_tree_double_click(xui_ui *ui, hit target, xui_point position)
{
    if (target.widget == NONE || target.node == NONE) return false;
    const tree_data *tree = ui->widgets[target.widget].tree;
    if (target.node + 1 >= tree->nodes[target.node].subtree_end) return false;
    expand_node(ui, target, position, true);
    return true;
}

bool _xui_tree_scroll(xui_ui *ui, hit target, float rows)
{
    const widget *value = &ui->widgets[target.widget];
    if (!value->tree) return false;
    const float row_height = tree_style(ui, value)->row_height;
    const float limit = max_scroll(value->tree, row_height, target.viewport_height);
    const float previous = fminf(value->tree->scroll, limit);
    value->tree->scroll = fminf(limit, fmaxf(0, previous + rows * row_height));
    return value->tree->scroll != previous;
}

/* Visible nodes retain their preorder indices, so they can be searched by index. */
static size_t visible_row(const tree_data *tree, size_t node)
{
    size_t low = 0, high = tree->visible_count;
    while (low < high) {
        const size_t middle = low + (high - low) / 2;
        if (tree->visible[middle] == node) return middle;
        if (tree->visible[middle] < node) low = middle + 1;
        else high = middle;
    }
    return NONE;
}

static void reveal_row(tree_data *tree, float row_height, size_t row, xui_rect bounds, xui_rect clip)
{
    const float top = tree_row_top(tree, row_height, row);
    const float end = tree_row_top(tree, row_height, row + 1);
    const float offset = clip.y - bounds.y;
    const float bottom = offset + clip.height;
    const float limit = max_scroll(tree, row_height, bottom);
    float scroll = fminf(tree->scroll, limit);
    if (top - scroll < offset) scroll = top - offset;
    else if (end - scroll > bottom) scroll = fmaxf(top - offset, end - bottom);
    tree->scroll = fmaxf(0, fminf(limit, scroll));
}

unsigned _xui_tree_key(xui_ui *ui, xui_widget_id id, xui_key key, bool repeat)
{
    widget *value = &ui->widgets[id];
    tree_data *tree = value->tree;
    if (!tree->visible_count) return 0;
    xui_rect bounds, clip;
    if (!_xui_widget_rect(ui, id, &bounds, &clip)) return 0;
    const xui_tree_style *style = tree_style(ui, value);
    const float row_height = style->row_height;
    update_tree_layout(value, style, bounds.width);
    size_t row = visible_row(tree, tree->keyboard);
    if (row == NONE) row = visible_row(tree, tree->selected);
    const bool has_row = row != NONE;
    if (!has_row) row = 0;
    const size_t last = tree->visible_count - 1;
    const size_t index = tree->visible[row];
    tree_node *node = &tree->nodes[index];

    switch (key) {
    case XUI_KEY_ENTER:
    case XUI_KEY_SPACE:
        if (!repeat) {
            reveal_row(tree, row_height, row, bounds, clip);
            if (!has_row && node->style.kind == XUI_TEXT_COPY_ACTION && node->style.action_group) {
                tree->keyboard = index;
            } else {
                select_row(value, index);
            }
        }
        return XUI_INPUT_HANDLED | XUI_INPUT_REDRAW;
    case XUI_KEY_UP:
        if (row > 0) --row;
        break;
    case XUI_KEY_DOWN:
        if (has_row && row < last) ++row;
        break;
    case XUI_KEY_HOME:
        row = 0;
        break;
    case XUI_KEY_END:
        row = last;
        break;
    case XUI_KEY_PAGE_UP:
    case XUI_KEY_PAGE_DOWN: {
        const float top = tree_row_top(tree, row_height, row);
        if (key == XUI_KEY_PAGE_UP) {
            const float target = fminf(top - 1, top - clip.height);
            const size_t previous = tree_row_at(tree, row_height, target);
            row = previous + (previous + 1 < row && tree_row_top(tree, row_height, previous) < target);
        } else {
            const size_t next = tree_row_at(tree, row_height, fmaxf(tree_row_top(tree, row_height, row + 1), top + clip.height));
            row = next < last ? next : last;
        }
        break;
    }
    case XUI_KEY_RIGHT:
        if (index + 1 < node->subtree_end) {
            if (node->expanded) ++row;
            else {
                node->expanded = true;
                update_visible(tree);
            }
        }
        break;
    case XUI_KEY_LEFT:
        if (node->expanded && index + 1 < node->subtree_end) {
            node->expanded = false;
            update_visible(tree);
        } else if (node->depth) {
            while (row > 0 && tree->nodes[tree->visible[row]].depth >= node->depth) --row;
        }
        break;
    default:
        return 0;
    }
    update_tree_layout(value, style, bounds.width);
    tree->keyboard = tree->visible[row];
    reveal_row(tree, row_height, row, bounds, clip);
    return XUI_INPUT_HANDLED | XUI_INPUT_REDRAW;
}
