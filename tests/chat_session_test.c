#include "chat_session.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { \
    if (!(condition)) { fprintf(stderr, "line %d: %s\n", __LINE__, #condition); exit(1); } \
} while (0)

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
    const codua_chat_reply reply = {kind, token, resolved_id, "会话标题", status, NULL, 0};
    const char *update;
    CHECK(codua_chat_receive(session, &reply, editor, 2, &update) == CODUA_CHAT_CHANGED);
    return update;
}

int main(void)
{
    fixture test = {0};
    xui_ui *ui = xui_create((xui_color){20, 27, 39, 255});
    codua_chat_view view;
    CHECK(ui && codua_chat_build(&view, ui, NULL, NULL, NULL));
    xui_rect controls[CODUA_CONTROL_COUNT];
    codua_chat_layout(&view, ui, 960, 630, controls);
    codua_chat_session *session = codua_chat_session_create(ui, &view,
        (codua_chat_transport){&test, request, cancel});
    CHECK(session);
    CHECK(!codua_chat_get_state(session).editor_enabled && codua_chat_get_state(session).models_enabled);
    CHECK(codua_chat_request(session, CODUA_CHAT_SEND, "消息", 2) == CODUA_CHAT_IGNORED);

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
    CHECK(test.requests == 2);
    CHECK(strcmp(finish(session, CODUA_CHAT_IDLE, "bb", "bb", "", "我的草稿"), "") == 0);
    CHECK(test.requests == 3 && strcmp(test.id, "aa") == 0);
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
    const codua_chat_reply stream = {CODUA_CHAT_STREAM, "aa", "aa", "会话标题", "生成中", &row, 1};
    const char *update;
    CHECK(codua_chat_receive(session, &stream, NULL, 0, &update) == CODUA_CHAT_CHANGED && !update);
    const xui_renderer renderer = {&test, clip, fill, draw_text, NULL, NULL};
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
