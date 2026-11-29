#include "chat_history.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { \
    if (!(condition)) { fprintf(stderr, "line %d: %s\n", __LINE__, #condition); exit(1); } \
} while (0)

static char chat_json[XUI_LAYOUT_MAX_BYTES + 1u];
static size_t chat_size;

static void ignore_layout_event(void *context, const xui_layout_event *event)
{
    (void)context;
    (void)event;
}

static bool build_chat(codua_chat_view *view, xui_ui *ui)
{
    xui_layout_error error;
    const xui_layout_events events = {.emit = ignore_layout_event};
    const bool built = codua_chat_build(view, ui, &events, chat_json, chat_size, &error);
    if (!built) fprintf(stderr, "Could not build the chat layout: %s\n", error.message);
    return built;
}

static void test_protocol(void)
{
    const char catalog[] = "xui-history-2\nM\t离线模型\nG\t6461\t工作区\n"
        "S\t7361\tap\t中文会话\nS\t7362\t\t另一条会话\n";
    codua_chat_packet *packet = NULL;
    CHECK(codua_chat_decode_catalog(catalog, sizeof(catalog) - 1, &packet) == CODUA_CHAT_PACKET_OK);
    const codua_chat_catalog *history = codua_chat_packet_catalog(packet);
    CHECK(history && history->profile_count == 1 && history->row_count == 3);
    CHECK(!codua_chat_packet_reply(packet) && !codua_chat_packet_workspace(packet));
    CHECK(strcmp(history->profiles[0], "离线模型") == 0);
    CHECK(history->rows[0].flags == NULL && strcmp(history->rows[0].label, "工作区") == 0);
    CHECK(strcmp(history->rows[1].id, "7361") == 0 && strcmp(history->rows[1].flags, "ap") == 0);
    CHECK(strcmp(history->rows[2].flags, "") == 0 && strcmp(history->rows[2].label, "另一条会话") == 0);
    codua_chat_packet_dispose(&packet);
    CHECK(codua_chat_decode_catalog(catalog, sizeof(catalog) - 2, &packet) == CODUA_CHAT_PACKET_OK);
    history = codua_chat_packet_catalog(packet);
    CHECK(history && strcmp(history->rows[2].label, "另一条会话") == 0);
    codua_chat_packet_dispose(&packet);
    const char unmatched_session[] = "xui-history-2\nS\t7361\t\t会话\n";
    CHECK(codua_chat_decode_catalog(unmatched_session, sizeof(unmatched_session) - 1, &packet) ==
        CODUA_CHAT_PACKET_INVALID);

    const char stream[] = "xui-preview-2\n7361\nstream\n7361\nT\t标题\nI\t生成中\n"
        "L\txui-packet-end\nC\t 回覆\nC\t 😀\nL\t\nxui-preview-end\nxui-packet-end\n";
    for (size_t size = 0; size < sizeof(stream) - 1; ++size) {
        CHECK(codua_chat_decode_preview(stream, size, "7361", &packet) == CODUA_CHAT_PACKET_INCOMPLETE);
        CHECK(!packet);
    }
    CHECK(codua_chat_decode_preview(stream, sizeof(stream) - 1, "7362", &packet) == CODUA_CHAT_PACKET_STALE);
    CHECK(codua_chat_decode_preview(stream, sizeof(stream) - 1, "7361", &packet) == CODUA_CHAT_PACKET_OK);
    const codua_chat_reply *reply = codua_chat_packet_reply(packet);
    CHECK(!codua_chat_packet_catalog(packet) && reply && reply->kind == CODUA_CHAT_STREAM && reply->row_count == 2);
    codua_chat_packet *original = packet;
    CHECK(codua_chat_decode_preview(stream, sizeof(stream) - 1, "7361", &packet) == CODUA_CHAT_PACKET_INVALID);
    CHECK(packet == original);
    CHECK(strcmp(reply->title, "标题") == 0 && strcmp(reply->status, "生成中") == 0);
    CHECK(strcmp(reply->rows[0].label, "xui-packet-end 回覆 😀") == 0);
    CHECK(strcmp(reply->rows[1].id, "1") == 0 && strcmp(reply->rows[1].label, "") == 0);
    codua_chat_packet_dispose(&packet);

    const char bubbles[] = "xui-preview-2\n7361\nidle\n7361\nT\t标题\nI\t\n"
        "U\t第一行 C:\\\\work\\n第二行\nL\t你\nxui-preview-end\nxui-packet-end\n";
    CHECK(codua_chat_decode_preview(bubbles, sizeof(bubbles) - 1, "7361", &packet) == CODUA_CHAT_PACKET_OK);
    reply = codua_chat_packet_reply(packet);
    CHECK(reply && reply->row_count == 2 && strcmp(reply->rows[0].id, "u:0") == 0);
    CHECK(strcmp(reply->rows[0].label, "第一行 C:\\work\n第二行") == 0);
    CHECK(strcmp(reply->rows[1].id, "1") == 0 && strcmp(reply->rows[1].label, "你") == 0);
    codua_chat_packet_dispose(&packet);

    const char markdown[] = "xui-preview-2\n7361\nstream\n7361\nT\t标题\nI\t\n"
        "M\theading\t2\t\t\t标题\n"
        "M\tparagraph\t0\t\t1:8\tA中😀\\n下一行\n"
        "M\tcode\t0\tlua\t\t\\tlocal p = C:\\\\work\\n  return p\n"
        "M\trule\t0\t\t\t\nxui-preview-end\nxui-packet-end\n";
    CHECK(codua_chat_decode_preview(markdown, sizeof(markdown) - 1, "7361", &packet) == CODUA_CHAT_PACKET_OK);
    reply = codua_chat_packet_reply(packet);
    CHECK(reply && reply->row_count == 4 && reply->styles[0].kind == XUI_TEXT_HEADING);
    CHECK(reply->styles[0].heading == 2 && strcmp(reply->rows[0].label, "标题") == 0);
    CHECK(reply->styles[1].bold_count == 1 && reply->styles[1].bold[0].start == 1 &&
        reply->styles[1].bold[0].end == 8 && strcmp(reply->rows[1].label, "A中😀\n下一行") == 0);
    CHECK(reply->styles[2].kind == XUI_TEXT_CODE && strcmp(reply->styles[2].language, "lua") == 0 &&
        strcmp(reply->rows[2].label, "\tlocal p = C:\\work\n  return p") == 0);
    CHECK(reply->styles[3].kind == XUI_TEXT_RULE && !*reply->rows[3].label);
    codua_chat_packet_dispose(&packet);

    const char bad_span[] = "xui-preview-2\n7361\nstream\n7361\nT\t标题\nI\t\n"
        "M\tparagraph\t0\t\t0:1,2:4\tA中\nxui-preview-end\nxui-packet-end\n";
    CHECK(codua_chat_decode_preview(bad_span, sizeof(bad_span) - 1, "7361", &packet) ==
        CODUA_CHAT_PACKET_INVALID);
    CHECK(!packet);

    const char final[] = "xui-preview-2\nnew\nsent\n7361\nT\t标题\nI\t\nW\t工作区\nxui-preview-end\n"
        "xui-history-2\nG\t6461\t工作区\nS\t7361\t\t新会话\nxui-history-end\nxui-packet-end\n";
    CHECK(codua_chat_decode_preview(final, sizeof(final) - 1, "new", &packet) == CODUA_CHAT_PACKET_OK);
    reply = codua_chat_packet_reply(packet);
    CHECK(reply && reply->kind == CODUA_CHAT_SENT && strcmp(reply->resolved_id, "7361") == 0);
    CHECK(strcmp(reply->status, "") == 0 && reply->row_count == 0);
    history = codua_chat_packet_catalog(packet);
    CHECK(history && history->row_count == 2 && strcmp(history->rows[1].label, "新会话") == 0);
    CHECK(codua_chat_packet_workspace(packet) && strcmp(codua_chat_packet_workspace(packet), "工作区") == 0);
    codua_chat_packet_dispose(&packet);
    CHECK(!packet);
    codua_chat_packet_dispose(&packet);
    const char invalid[] = "xui-preview-2\nnew\nsent\n7361\nT\t标题\nI\t\nxui-preview-end\n"
        "xui-history-2\nG\t6461\t工作区\nxui-packet-end\n";
    CHECK(codua_chat_decode_preview(invalid, sizeof(invalid) - 1, "new", &packet) == CODUA_CHAT_PACKET_INVALID);
    CHECK(!packet);

    char *request = codua_chat_encode_request("7361", "send", 12, "中文\n第二行");
    CHECK(request && strcmp(request, "XUI_SESSION 7361 send 12\n中文\n第二行\nXUI_REQUEST_END\n") == 0);
    free(request);
    request = codua_chat_encode_request("new", "open", 0, "");
    CHECK(request && strcmp(request, "XUI_SESSION new open 0\n\nXUI_REQUEST_END\n") == 0);
    free(request);
    CHECK(!codua_chat_encode_request("bad id", "send", 1, ""));
    puts("PASS portable chat protocol");
}

typedef struct {
    char id[32];
    char action[16];
    char text[128];
    unsigned profile, requests, cancels;
    bool fail_request, fail_cancel;
    bool drew_partial;
} fixture;

static bool request(void *context, const char *id, const char *action, unsigned profile, const char *text)
{
    fixture *test = context;
    if (test->fail_request) return false;
    snprintf(test->id, sizeof(test->id), "%s", id);
    snprintf(test->action, sizeof(test->action), "%s", action);
    snprintf(test->text, sizeof(test->text), "%s", text);
    test->profile = profile;
    ++test->requests;
    return true;
}

static bool cancel(void *context)
{
    fixture *test = context;
    if (test->fail_cancel) return false;
    ++test->cancels;
    return true;
}

static void clip(void *context, xui_rect rect) { (void)context; (void)rect; }
static void fill(void *context, xui_rect rect, xui_color color) { (void)context; (void)rect; (void)color; }

static bool match_history(void *context, const char *label)
{
    return strstr(label, context) != NULL;
}

static void draw_history_text(void *context, xui_rect rect, const char *text, float size,
    xui_color color, xui_text_alignment alignment)
{
    (void)rect;
    (void)size;
    (void)color;
    (void)alignment;
    unsigned *rows = context;
    if (strcmp(text, "工作区") == 0) *rows |= 1;
    if (strcmp(text, "[置顶] 会话") == 0) *rows |= 2;
    if (strcmp(text, "归档会话") == 0) *rows |= 4;
}

static void record_history_highlight(void *context, xui_rect rect, float radius, xui_color color)
{
    const xui_color selected = codua_chat_colors(CODUA_THEME_CLASSIC)->theme.tree.selected;
    if (rect.x == 12 && rect.y == CODUA_HISTORY_TOP + 32 && rect.height == 29 && radius == 7 &&
        color.r == selected.r && color.g == selected.g && color.b == selected.b && color.a == selected.a) {
        *(unsigned *)context |= 8;
    }
}

static void test_history(void)
{
    const char bytes[] = "xui-history-2\nM\t离线模型\nG\t6461\t工作区\n"
        "S\t7361\tp\t会话\nS\t7362\ta\t归档会话\n";
    codua_chat_packet *decoded = NULL;
    CHECK(codua_chat_decode_catalog(bytes, sizeof(bytes) - 1, &decoded) == CODUA_CHAT_PACKET_OK);
    codua_chat_history *history = codua_chat_history_create(codua_chat_packet_catalog(decoded));
    codua_chat_packet_dispose(&decoded);
    CHECK(history && codua_chat_history_session_count(history) == 2);
    CHECK(codua_chat_history_profile_count(history) == 1);
    CHECK(strcmp(codua_chat_history_profile(history, 0), "离线模型") == 0);
    CHECK(codua_chat_history_flags(history, "7361") == (CODUA_HISTORY_SESSION | CODUA_HISTORY_PINNED));
    CHECK(codua_chat_history_flags(history, "7362") == CODUA_HISTORY_SESSION);
    CHECK(!codua_chat_history_flags(history, "new"));

    xui_ui *ui = xui_create((xui_color){20, 27, 39, 255});
    codua_chat_view view;
    CHECK(ui && build_chat(&view, ui));
    codua_chat_layout(&view, ui, 960, 630, false, true, 0);
    unsigned visible = 0;
    const xui_renderer renderer = {&visible, clip, fill, draw_history_text, NULL, NULL, NULL};
    CHECK(codua_chat_history_show(history, ui, view.history, "7361", NULL, NULL));
    xui_draw(ui, &renderer);
    CHECK(visible == 7);
    visible = 0;
    CHECK(codua_chat_history_show(history, ui, view.history, "7361", match_history, "工作区"));
    xui_draw(ui, &renderer);
    CHECK(visible == 7);
    visible = 0;
    CHECK(codua_chat_history_show(history, ui, view.history, "", match_history, "置顶"));
    xui_draw(ui, &renderer);
    CHECK(visible == 0);
    CHECK(codua_chat_history_show(history, ui, view.history, "", match_history, "会话"));
    xui_draw(ui, &renderer);
    CHECK(visible == 7);
    CHECK(codua_chat_apply_theme(&view, ui, CODUA_THEME_CLASSIC));
    codua_chat_layout(&view, ui, 960, 630, false, true, 0);
    CHECK(codua_chat_history_show(history, ui, view.history, "7361", NULL, NULL));
    visible = 0;
    const xui_renderer rounded = {&visible, clip, fill, draw_history_text, NULL, NULL, record_history_highlight};
    xui_draw(ui, &rounded);
    CHECK(visible == 15);
    xui_destroy(ui);
    codua_chat_history_destroy(history);
    puts("PASS portable chat history");
}

static void draw_text(void *context, xui_rect rect, const char *text, float size, xui_color color,
                      xui_text_alignment alignment)
{
    (void)rect;
    (void)size;
    (void)color;
    (void)alignment;
    fixture *test = context;
    if (strcmp(text, "流式回复") == 0) test->drew_partial = true;
}

static const char *finish(codua_chat_session *session, codua_chat_reply_kind kind, const char *token,
                          const char *resolved_id, const char *status, const char *editor)
{
    const codua_chat_reply reply = {kind, token, resolved_id, "会话标题", status, NULL, 0, NULL, NULL};
    const char *update;
    CHECK(codua_chat_receive(session, &reply, editor, 2, &update) == CODUA_CHAT_CHANGED);
    return update;
}

typedef struct {
    int first, last;
    float first_y;
} visible_transcript;

static void draw_transcript_row(void *context, xui_rect rect, const char *text, float size, xui_color color,
    xui_text_alignment alignment)
{
    (void)size;
    (void)color;
    (void)alignment;
    if (strncmp(text, "row ", 4) != 0) return;
    visible_transcript *visible = context;
    const int row = atoi(text + 4);
    if (!visible->first) {
        visible->first = row;
        visible->first_y = rect.y;
    }
    visible->last = row;
}

static visible_transcript read_transcript(xui_ui *ui)
{
    visible_transcript visible = {0};
    const xui_renderer renderer = {&visible, clip, fill, draw_transcript_row, NULL, NULL, NULL};
    xui_draw(ui, &renderer);
    return visible;
}

static void test_stream_scroll(void)
{
    static const xui_tree_node rows[] = {
        {"1", "row 1", 0, false}, {"2", "row 2", 0, false}, {"3", "row 3", 0, false},
        {"4", "row 4", 0, false}, {"5", "row 5", 0, false}, {"6", "row 6", 0, false},
        {"7", "row 7", 0, false}, {"8", "row 8", 0, false}, {"9", "row 9", 0, false},
        {"10", "row 10", 0, false}, {"11", "row 11", 0, false}, {"12", "row 12", 0, false},
    };
    fixture transport_data = {0};
    xui_ui *ui = xui_create((xui_color){20, 27, 39, 255});
    codua_chat_view view;
    CHECK(ui && build_chat(&view, ui));
    codua_chat_layout(&view, ui, 960, 386, false, true, 0);
    codua_chat_session *session = codua_chat_session_create(ui, &view,
        (codua_chat_transport){&transport_data, request, cancel});
    CHECK(session);
    CHECK(codua_chat_request(session, CODUA_CHAT_OPEN, "aa", 2) == CODUA_CHAT_CHANGED);
    finish(session, CODUA_CHAT_IDLE, "aa", "aa", "", "");
    CHECK(codua_chat_request(session, CODUA_CHAT_SEND, "测试", 2) == CODUA_CHAT_CHANGED);

    const char *update;
    codua_chat_reply reply = {CODUA_CHAT_STREAM, "aa", "aa", "会话", "生成中", rows, 6, NULL, NULL};
    CHECK(codua_chat_receive(session, &reply, NULL, 2, &update) == CODUA_CHAT_CHANGED);
    CHECK(xui_tree_at_end(ui, view.transcript) && read_transcript(ui).last == 6);
    reply.row_count = 8;
    CHECK(codua_chat_receive(session, &reply, NULL, 2, &update) == CODUA_CHAT_CHANGED);
    CHECK(xui_tree_at_end(ui, view.transcript) && read_transcript(ui).last == 8);

    const xui_point transcript = {CODUA_CONVERSATION_X + 26, CODUA_TRANSCRIPT_TOP + 28};
    xui_input_event scroll = {.type = XUI_INPUT_SCROLL, .data.scroll = {transcript, 0, -1.5f}};
    CHECK(xui_dispatch_input(ui, &scroll) & XUI_INPUT_REDRAW);
    CHECK(!xui_tree_at_end(ui, view.transcript));
    const visible_transcript reading = read_transcript(ui);
    CHECK(reading.first > 1 && reading.last < 8);
    reply.row_count = 9;
    CHECK(codua_chat_receive(session, &reply, NULL, 2, &update) == CODUA_CHAT_CHANGED);
    visible_transcript after = read_transcript(ui);
    CHECK(after.first == reading.first && after.last == reading.last && after.first_y == reading.first_y);
    reply.kind = CODUA_CHAT_SENT;
    reply.row_count = 10;
    CHECK(codua_chat_receive(session, &reply, "", 2, &update) == CODUA_CHAT_CHANGED);
    after = read_transcript(ui);
    CHECK(after.first == reading.first && after.last == reading.last && after.first_y == reading.first_y);

    CHECK(codua_chat_request(session, CODUA_CHAT_SEND, "继续", 2) == CODUA_CHAT_CHANGED);
    scroll.data.scroll.y = 100;
    CHECK(xui_dispatch_input(ui, &scroll) & XUI_INPUT_REDRAW);
    CHECK(xui_tree_at_end(ui, view.transcript));
    reply.kind = CODUA_CHAT_STREAM;
    reply.row_count = 11;
    CHECK(codua_chat_receive(session, &reply, NULL, 2, &update) == CODUA_CHAT_CHANGED);
    CHECK(xui_tree_at_end(ui, view.transcript) && read_transcript(ui).last == 11);
    reply.kind = CODUA_CHAT_SENT;
    reply.row_count = 12;
    CHECK(codua_chat_receive(session, &reply, "", 2, &update) == CODUA_CHAT_CHANGED);
    CHECK(xui_tree_at_end(ui, view.transcript) && read_transcript(ui).last == 12);

    codua_chat_session_destroy(session);
    xui_destroy(ui);
    puts("PASS transcript follows only at the end");
}

static void record_classic_frames(void *context, xui_rect rect, float radius, xui_color color)
{
    const xui_color border = codua_chat_colors(CODUA_THEME_CLASSIC)->outline;
    if (color.r != border.r || color.g != border.g || color.b != border.b || color.a != border.a) return;
    unsigned *frames = context;
    if (rect.x == 12 && rect.y == 116 && rect.width == 221 && rect.height == 27 && radius == 6) *frames |= 1;
    if (rect.x == 320 && rect.y == 721 && rect.width == 860 && rect.height == 142 && radius == 17) *frames |= 2;
    if (rect.x == 20 && rect.y == 140 && rect.width == 1160 && rect.height == 562 && radius == 17) *frames |= 4;
}

static xui_rect control_bounds(const codua_chat_view *view, const xui_ui *ui, codua_chat_control control)
{
    xui_rect bounds;
    xui_get_visible_bounds(ui, view->control_slots[control], &bounds);
    return bounds;
}

static void test_classic_layout(void)
{
    xui_ui *ui = xui_create((xui_color){0});
    codua_chat_view view;
    CHECK(ui && build_chat(&view, ui));
    for (int theme = 0; theme < CODUA_THEME_COUNT; ++theme) {
        CHECK(codua_chat_apply_theme(&view, ui, (codua_chat_theme)theme));
        const xui_tree_style style = xui_get_theme(ui).tree;
        CHECK(style.text_size == 14 && style.row_height == 31);
    }
    CHECK(codua_chat_apply_theme(&view, ui, CODUA_THEME_CLASSIC));
    codua_chat_layout(&view, ui, 1200, 876, true, true, 0);
    const xui_rect tab_slot = control_bounds(&view, ui, CODUA_CLASSIC_TAB);
    const xui_rect search = control_bounds(&view, ui, CODUA_SEARCH);
    CHECK(tab_slot.x == 6 && tab_slot.y == 41);
    CHECK(search.x == 12 && search.y == 116 && search.width == 221 && search.height == 27);
    xui_rect history;
    CHECK(xui_get_visible_bounds(ui, view.history, &history));
    CHECK(history.x == 12 && history.y == CODUA_HISTORY_TOP && history.width == 276 && history.height == 708);
    codua_chat_layout(&view, ui, 1200, 700, true, true, 0);
    CHECK(xui_get_visible_bounds(ui, view.history, &history) && history.height == 532);
    codua_chat_layout(&view, ui, 1200, 876, true, true, 0);
    const xui_rect editor = control_bounds(&view, ui, CODUA_EDITOR);
    const xui_rect send = control_bounds(&view, ui, CODUA_SEND);
    const xui_rect actions = control_bounds(&view, ui, CODUA_ACTIONS);
    const xui_rect project = control_bounds(&view, ui, CODUA_START_PROJECT);
    CHECK(editor.x == 332 && editor.y == 736);
    CHECK(send.x == 1136 && send.y == 815);
    CHECK(actions.x == 1148 && actions.width == 32);
    CHECK(project.y > 349 && project.y < 351);
    unsigned frames = 0;
    const xui_renderer renderer = {&frames, clip, fill, draw_history_text, NULL, NULL, record_classic_frames};
    xui_draw(ui, &renderer);
    CHECK(frames == 2); /* The native search edit paints its own frame. */
    codua_chat_layout(&view, ui, 1200, 876, false, false, 0);
    CHECK(control_bounds(&view, ui, CODUA_EDITOR).x == 32 && control_bounds(&view, ui, CODUA_SEARCH).width == 0);
    CHECK(!xui_get_visible_bounds(ui, view.history, &history));
    CHECK(control_bounds(&view, ui, CODUA_START_PROJECT).width == 0);
    xui_rect viewport;
    CHECK(xui_get_visible_bounds(ui, view.transcript_frame, &viewport) && viewport.x == 20 &&
        viewport.y == 140 && viewport.width == 1160 && viewport.height == 562);
    frames = 0;
    xui_draw(ui, &renderer);
    CHECK(frames == 0);
    CHECK(!xui_focus(ui, view.transcript));
    const xui_input_event tab = {.type = XUI_INPUT_KEY_DOWN, .data.key = {XUI_KEY_TAB, false}};
    xui_dispatch_input(ui, &tab);
    CHECK(xui_focused_widget(ui) != view.transcript);
    xui_draw(ui, &renderer);
    CHECK(frames == 0);
    codua_chat_layout(&view, ui, 1200, 876, false, true, true);
    CHECK(xui_get_visible_bounds(ui, view.transcript_frame, &viewport) && viewport.x == 320 && viewport.width == 586);
    CHECK(xui_get_visible_bounds(ui, view.inspector_slots[CODUA_INSPECTOR_TREE], &viewport) &&
        viewport.x == 934 && viewport.y == 148 && viewport.width == 258 && viewport.height == 720);
    codua_chat_layout(&view, ui, 650, 876, true, true, false);
    const xui_rect narrow_project = control_bounds(&view, ui, CODUA_START_PROJECT);
    const xui_rect narrow_debug = control_bounds(&view, ui, CODUA_START_DEBUG);
    CHECK(narrow_project.width > 96 && narrow_project.width < 97);
    const float edge = narrow_debug.x + narrow_debug.width;
    CHECK(edge > 629.99f && edge < 630.01f);

    codua_chat_layout(&view, ui, 1200, 700, false, true, false);
    xui_rect splitter;
    CHECK(codua_chat_history_splitter(&view, ui, &splitter) && splitter.x == 295 && splitter.height == 622);
    CHECK(xui_splitter_begin(&view.history_splitter, splitter, (xui_point){297, 100}));
    CHECK(codua_chat_drag_history(&view, ui, (xui_point){417, 50}) && view.history_width == 420);
    codua_chat_layout(&view, ui, 1200, 700, false, true, false);
    CHECK(codua_chat_history_splitter(&view, ui, &splitter) && splitter.x == 415);
    CHECK(control_bounds(&view, ui, CODUA_SEARCH).width == 341 && control_bounds(&view, ui, CODUA_EDITOR).x == 452);
    codua_chat_layout(&view, ui, 1000, 700, false, true, true);
    CHECK(codua_chat_history_splitter(&view, ui, &splitter) && splitter.x == 371);
    codua_chat_layout(&view, ui, 1200, 700, false, false, false);
    CHECK(!codua_chat_history_splitter(&view, ui, &splitter));
    CHECK(!view.history_splitter.dragging && !codua_chat_drag_history(&view, ui, (xui_point){500, 50}));
    CHECK(!codua_chat_resize_history(&view, ui, 250));
    codua_chat_layout(&view, ui, 1200, 700, false, true, false);
    CHECK(codua_chat_history_splitter(&view, ui, &splitter) && splitter.x == 415);
    CHECK(!codua_chat_drag_history(&view, ui, (xui_point){500, 100}));
    CHECK(codua_chat_resize_history(&view, ui, 0) && view.history_width == 240);
    CHECK(codua_chat_resize_history(&view, ui, 9999) && view.history_width == 850);
    xui_destroy(ui);
}

int main(void)
{
    FILE *asset = fopen("examples/chat.layout.json", "rb");
    CHECK(asset);
    chat_size = fread(chat_json, 1, sizeof(chat_json), asset);
    CHECK(chat_size && chat_size <= XUI_LAYOUT_MAX_BYTES && !ferror(asset));
    fclose(asset);
    test_protocol();
    test_history();
    test_classic_layout();
    test_stream_scroll();
    fixture test = {0};
    xui_ui *ui = xui_create((xui_color){20, 27, 39, 255});
    codua_chat_view view;
    CHECK(ui && build_chat(&view, ui));
    codua_chat_layout(&view, ui, 960, 630, false, true, 0);
    codua_chat_session *session = codua_chat_session_create(ui, &view,
        (codua_chat_transport){&test, request, cancel});
    CHECK(session);
    const codua_chat_state initial = codua_chat_get_state(session);
    CHECK(strcmp(initial.current_id, "new") == 0 && !*initial.pending_id);
    CHECK(initial.editor_enabled && initial.models_enabled && initial.send == CODUA_CHAT_SEND_READY);
    CHECK(codua_chat_request(session, CODUA_CHAT_SEND, "启动后直接发送", 2) == CODUA_CHAT_CHANGED);
    CHECK(strcmp(test.id, "new") == 0 && strcmp(test.action, "send") == 0 && test.profile == 2);
    CHECK(strcmp(test.text, "启动后直接发送") == 0);
    CHECK(strcmp(finish(session, CODUA_CHAT_SENT, "new", "ee", "回复完成", "启动后直接发送"), "") == 0);
    CHECK(strcmp(codua_chat_get_state(session).current_id, "ee") == 0);

    test.fail_request = true;
    CHECK(codua_chat_request(session, CODUA_CHAT_OPEN, "aa", 2) == CODUA_CHAT_FAILED);
    CHECK(!*codua_chat_get_state(session).pending_id);
    test.fail_request = false;
    CHECK(codua_chat_request(session, CODUA_CHAT_OPEN, "aa", 2) == CODUA_CHAT_CHANGED);
    CHECK(strcmp(test.id, "aa") == 0 && strcmp(test.action, "open") == 0 && test.profile == 2);
    CHECK(!codua_chat_accepts(session, "bb", CODUA_CHAT_IDLE));
    CHECK(!codua_chat_accepts(session, "aa", CODUA_CHAT_STREAM));
    CHECK(strcmp(finish(session, CODUA_CHAT_IDLE, "aa", "aa", "", ""), "") == 0);
    CHECK(codua_chat_get_state(session).send == CODUA_CHAT_SEND_READY);

    CHECK(codua_chat_request(session, CODUA_CHAT_OPEN, "bb", 2) == CODUA_CHAT_CHANGED);
    CHECK(codua_chat_request(session, CODUA_CHAT_OPEN, "cc", 2) == CODUA_CHAT_IGNORED);
    CHECK(codua_chat_request(session, CODUA_CHAT_OPEN, "aa", 2) == CODUA_CHAT_IGNORED);
    CHECK(codua_chat_request(session, CODUA_CHAT_OPEN, "new", 2) == CODUA_CHAT_IGNORED);
    CHECK(test.requests == 3);
    CHECK(strcmp(finish(session, CODUA_CHAT_IDLE, "bb", "bb", "", "我的草稿"), "") == 0);
    CHECK(test.requests == 4 && strcmp(test.id, "aa") == 0);
    CHECK(strcmp(finish(session, CODUA_CHAT_IDLE, "aa", "aa", "", ""), "我的草稿") == 0);

    CHECK(codua_chat_request(session, CODUA_CHAT_SEND, " \n\t", 2) == CODUA_CHAT_IGNORED);
    CHECK(codua_chat_request(session, CODUA_CHAT_SEND, "我的草稿", 2) == CODUA_CHAT_CHANGED);
    CHECK(strcmp(test.action, "send") == 0 && strcmp(test.text, "我的草稿") == 0);
    CHECK(finish(session, CODUA_CHAT_IDLE, "aa", "aa", "模型不可用", "我的草稿") == NULL);
    CHECK(codua_chat_get_state(session).editor_enabled);

    CHECK(codua_chat_request(session, CODUA_CHAT_SEND, "我的草稿", 2) == CODUA_CHAT_CHANGED);
    const codua_chat_state sending = codua_chat_get_state(session);
    CHECK(sending.send == CODUA_CHAT_SEND_STOP && !sending.editor_enabled && !sending.models_enabled);
    const xui_tree_node row = {"0", "流式回复", 0, false};
    const codua_chat_reply stream = {CODUA_CHAT_STREAM, "aa", "aa", "会话标题", "生成中", &row, 1, NULL, NULL};
    const char *update;
    CHECK(codua_chat_receive(session, &stream, NULL, 0, &update) == CODUA_CHAT_CHANGED && !update);
    const xui_renderer renderer = {&test, clip, fill, draw_text, NULL, NULL, NULL};
    xui_draw(ui, &renderer);
    CHECK(test.drew_partial);

    test.fail_cancel = true;
    CHECK(codua_chat_stop(session) == CODUA_CHAT_FAILED);
    CHECK(codua_chat_get_state(session).send == CODUA_CHAT_SEND_STOP);
    test.fail_cancel = false;
    CHECK(codua_chat_stop(session) == CODUA_CHAT_CHANGED);
    CHECK(codua_chat_stop(session) == CODUA_CHAT_IGNORED && test.cancels == 1);
    CHECK(codua_chat_get_state(session).send == CODUA_CHAT_SEND_STOPPING);
    CHECK(codua_chat_receive(session, &stream, NULL, 0, &update) == CODUA_CHAT_CHANGED && !update);
    CHECK(codua_chat_get_state(session).send == CODUA_CHAT_SEND_STOPPING);
    CHECK(strcmp(finish(session, CODUA_CHAT_SENT, "aa", "aa", "已停止", "我的草稿"), "") == 0);
    CHECK(codua_chat_get_state(session).send == CODUA_CHAT_SEND_READY);
    CHECK(codua_chat_receive(session, &stream, NULL, 0, &update) == CODUA_CHAT_IGNORED);

    CHECK(codua_chat_request(session, CODUA_CHAT_OPEN, "new", 2) == CODUA_CHAT_CHANGED);
    CHECK(strcmp(finish(session, CODUA_CHAT_IDLE, "new", "new", "", ""), "") == 0);
    CHECK(codua_chat_request(session, CODUA_CHAT_SEND, "第一条消息", 2) == CODUA_CHAT_CHANGED);
    CHECK(strcmp(finish(session, CODUA_CHAT_SENT, "new", "dd", "回复完成", "第一条消息"), "") == 0);
    CHECK(strcmp(codua_chat_get_state(session).current_id, "dd") == 0);

    codua_chat_session_destroy(session);
    xui_destroy(ui);
    puts("PASS portable chat session");
    return 0;
}
