-- Run from the xui root with the xnet minilua runtime used to build the module.
local module_dir = os.getenv('XUI_LUA_MODULE_DIR') or 'bin/lua'
package.cpath = module_dir .. '/?.dll;' .. module_dir .. '/?.so;' .. package.cpath

local xui = require('xui')
local xthread = require('xthread')
local window, clicks = nil, 0
local self_test = os.getenv('XUI_LUA_SELF_TEST') == '1'
local history = {
    {id = 'today', label = '今天', expanded = true},
    {id = 'first', label = '第一个会话', depth = 1},
    {id = 'second', label = '第二个会话', depth = 1},
}

return {
    __tick_ms = 16,
    __thread_handle = function() end,
    __init = function()
        window = assert(xui.open(540, 320, 'xui Lua example'))
        local invalid, layout_error = window:load_layout('{}')
        assert(invalid == nil and type(layout_error) == 'string')
        assert(window:load_layout([[
            {"type":"panel","id":"root","left":0,"top":0,"right":0,"bottom":0,"children":[
                {"type":"label","id":"count","left":24,"top":24,"width":250,"height":32,"text":"点击次数 0"},
                {"type":"button","id":"increment","left":24,"top":70,"width":120,"height":36,"text":"增加一次",
                 "on_click":{"source":"lua","name":"increment"}},
                {"type":"label","id":"selection","left":24,"top":122,"right":24,"height":28,"text":"选择一个历史会话"},
                {"type":"tree","id":"history","left":228,"right":24,"top":24,"height":92,"folders":true,
                 "on_select":"select_history"},
                {"type":"slot","id":"editor","left":24,"right":24,"bottom":24,"height":28}
            ]}
        ]]))
        assert(not window:set_text('missing', '未使用'))
        assert(window:set_tree_nodes('history', history))
        assert(not window:attach_edit('selection', '不是插槽'))
        assert(window:attach_edit('editor', '输入中文'))
        assert(not window:attach_edit('editor', '重复插槽'))
        assert(window:get_edit_text('editor') == '输入中文')
        assert(window:set_edit_text('editor', '输入中文和 emoji 🙂'))
        assert(window:get_edit_text('editor') == '输入中文和 emoji 🙂')
        assert(window:set_edit_text('editor', ''))
        assert(window:get_edit_text('editor') == '')
        assert(window:set_edit_text('editor', '输入中文'))
        if self_test then
            local edit = assert(window:find('editor'))
            assert(edit:focus() and edit:has_focus())
            assert(edit:set_enabled(false) and not edit:has_focus() and not edit:focus())
            assert(edit:set_enabled(true) and edit:focus())
            assert(edit:set_visible(false) and not edit:has_focus() and not edit:focus())
            assert(edit:set_visible(true) and edit:focus() and edit:has_focus())
            assert(edit:set_text('甲🙂乙'))
            assert(edit:set_edit_selection(3, 7))
            local first, last = edit:get_edit_selection()
            assert(first == 3 and last == 7)
            assert(not edit:set_edit_selection(4, 7))
            assert(not edit:set_edit_selection(0, 16))
            assert(not edit:replace_selection('两\n行'))
            assert(edit:replace_selection('X') and edit:get_text() == '甲X乙')
            first, last = edit:get_edit_selection()
            assert(first == 4 and last == 4)
            assert(edit:set_edit_selection(0) and edit:replace_selection('中'))
            assert(edit:get_text() == '中甲X乙' and window:poll_event() == nil)
            assert(edit:set_text('输入中文'))
            assert(window:set_shortcut('enter', {'primary'}, 'send', 'editor'))
            assert(window:set_shortcut('enter', {'primary'}, nil, 'editor'))
            assert(not window:set_shortcut('F1', {}, 'help', 'missing'))
            assert(not pcall(window.set_shortcut, window, 'enter', {'shift', 'shift'}, 'duplicate'))
            assert(not pcall(window.popup_menu, window, {}, 10, 10))
            assert(not pcall(window.popup_menu, window, {{label = 'Invalid', enabled = 'yes'}}, 10, 10))
            assert(not pcall(window.popup_menu, window, {'Outside'}, -1, 10))
        end
        print('XUI_LUA_READY')
    end,
    __update = function()
        assert(window:step())
        if window:should_close() then xthread.stop(0); return end
        if self_test then
            assert(not window:set_tree_nodes('missing', history))
            assert(window:set_tree_nodes('history', {}))
            assert(not pcall(window.set_tree_nodes, window, 'history', {{id = 'broken', label = 42}}))
            assert(window:set_tree_nodes('history', history))
            local tree = assert(window:find('history'))
            assert(tree:get_selection() == nil)
            assert(tree:set_selection('first'))
            local id, label = tree:get_selection()
            assert(id == 'first' and label == '第一个会话')
            assert(not tree:set_selection('missing') and tree:get_selection() == 'first')
            assert(tree:refresh_nodes({{id = 'first', label = '已改名'}}))
            id, label = tree:get_selection()
            assert(id == 'first' and label == '已改名')
            assert(tree:refresh_nodes({{id = 'second', label = '第二个会话'}}))
            assert(tree:get_selection() == nil)
            assert(tree:set_selection('second') and tree:set_selection(nil))
            assert(tree:get_selection() == nil)
            assert(tree:set_nodes(history) and window:poll_event() == nil)
            local rich = {{id = 'intro', label = '中😀', bold = {{0, 7}}, bubble = true},
                {id = 'code', label = ('local answer = 42\n'):rep(20), kind = 'code', language = 'lua'}}
            assert(tree:set_rich_nodes(rich))
            local offset, limit = tree:scroll_position()
            assert(offset == limit and limit > 0)
            assert(tree:scroll_to(0))
            rich[3] = {id = 'next', label = 'More output'}
            assert(tree:set_rich_nodes(rich) and tree:scroll_position() == 0)
            assert(not tree:set_rich_nodes({{id = 'bad', label = '中', bold = {{0, 1}}}}))
            assert(not tree:set_rich_nodes({{id = 'bad', label = 'code', kind = 'code', bubble = true}}))
            assert(tree:get_selected_text() == nil)
            assert(tree:set_tree_copy_enabled(true))
            assert(tree:set_tree_copy_enabled(false))
            assert(not window:find('editor'):set_tree_copy_enabled(true))
            window:close()
            assert(window:should_close())
            print('XUI_LUA_SELF_TEST_PASS')
            xthread.stop(0)
            return
        end
        local event = window:poll_event()
        while event do
            if event.type == 'click' and event.action == 'increment' then
                clicks = clicks + 1
                assert(window:set_text('count', '点击次数 ' .. clicks))
                print('XUI_LUA_CLICKS=' .. clicks)
            elseif event.type == 'select' and event.action == 'select_history' then
                assert(window:set_text('selection', '已选择 ' .. event.node_label))
                print('XUI_LUA_SELECT=' .. event.node_id .. ' TEXT=' .. assert(window:get_edit_text('editor')))
            end
            event = window:poll_event()
        end
    end,
    __uninit = function()
        if window then
            window:close()
            window:close()
            assert(window:should_close())
        end
    end,
}
