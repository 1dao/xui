#ifndef XUI_UI_INTERNAL_H
#define XUI_UI_INTERNAL_H

#include "ui.h"

enum {
    XUI_LAYOUT_LEFT = 1, XUI_LAYOUT_TOP = 2, XUI_LAYOUT_RIGHT = 4, XUI_LAYOUT_BOTTOM = 8
};

typedef struct {
    unsigned edges;
    float left, top, right, bottom, width, height;
} xui_layout_rules;

/* The loader appends widgets without invoking application callbacks. Only it may
 * roll back the unexposed tail of an in-progress load. */
size_t _xui_widget_checkpoint(const xui_ui *ui);
void _xui_rollback_widgets(xui_ui *ui, size_t checkpoint);
void _xui_apply_layout_rules(xui_ui *ui, xui_widget_id id, xui_layout_rules rules);
/* Takes ownership of one malloc allocation for a newly loaded widget. */
void _xui_own_layout_event(xui_ui *ui, xui_widget_id id, void *binding);

bool _xui_set_label_alignment(xui_ui *ui, xui_widget_id id, xui_text_alignment alignment);

/* The gutter is in logical coordinates. The thumb is empty without overflow. */
xui_rect _xui_vertical_scrollbar_thumb(xui_rect gutter, float content, float viewport, float offset);

#endif
