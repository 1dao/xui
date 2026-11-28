#ifndef XUI_FOLDER_ICON_H
#define XUI_FOLDER_ICON_H

#include "ui.h"

enum { XUI_FOLDER_ICON_WIDTH = 12, XUI_FOLDER_ICON_HEIGHT = 14 };

static inline void xui_paint_folder_icon(const xui_renderer *renderer, float x, float y)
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

#endif
