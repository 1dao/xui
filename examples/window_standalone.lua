-- Run with a Lua interpreter matching the compiled xui module.
local xui = require('xui')
local window <close> = assert(xui.open{width = 420, height = 343, title = 'xui settings'})
local self_test = arg and arg[1] == '--self-test'
if self_test then
    assert(not window:load_layout('{"type":"select","id":"broken","items":[1]}'))
    assert(not window:load_layout('{"type":"edit","id":"broken","text":"first\\nsecond"}'))
    assert(not window:load_layout('{"type":"edit","id":"broken","borderless":1}'))
    assert(not window:load_layout('{"type":"label","id":"broken","borderless":true}'))
    assert(not window:load_layout('{"type":"image","id":"broken","fit":"unknown"}'))
    assert(not window:load_layout('{"type":"panel","id":"broken","interactive":true}'))
    assert(not window:find('broken'))
end
assert(window:load_layout([[
    {"type":"panel","id":"settings","left":0,"top":0,"right":0,"bottom":0,"children":[
        {"type":"label","id":"label","left":16,"top":16,"right":16,"height":28,"text":"Display name"},
        {"type":"edit","id":"name","left":16,"top":52,"right":16,"height":30,"text":"中文 🙂"},
        {"type":"checkbox","id":"notifications","left":16,"top":92,"right":16,"height":26,
         "text":"Show notifications","checked":true},
        {"type":"label","id":"profile_label","left":16,"top":128,"width":90,"height":26,"text":"Profile"},
        {"type":"select","id":"profile","left":110,"top":128,"right":16,"height":29,
         "items":["Personal","Work"],"selected":2},
        {"type":"button","id":"save","left":16,"top":173,"width":110,"height":34,"text":"Apply","on_click":"apply"},
        {"type":"button","id":"preview","left":136,"top":173,"width":132,"height":34,"text":"Preview theme","on_click":"preview"},
        {"type":"button","id":"reset","left":278,"top":173,"width":126,"height":34,"text":"Reset theme","on_click":"reset"},
        {"type":"label","id":"status","left":16,"top":221,"right":16,"height":28,"text":""},
        {"type":"label","id":"theme_status","left":16,"top":255,"right":16,"height":28,"text":""},
        {"type":"button","id":"open_file","left":16,"top":297,"width":68,"height":28,"text":"Open","on_click":"open_file"},
        {"type":"button","id":"save_file","left":96,"top":297,"width":68,"height":28,"text":"Save as","on_click":"save_file"},
        {"type":"button","id":"select_folder","left":176,"top":297,"width":68,"height":28,"text":"Folder","on_click":"select_folder"},
        {"type":"button","id":"copy_name","left":256,"top":297,"width":68,"height":28,"text":"Copy","on_click":"copy_name"},
        {"type":"button","id":"paste_name","left":336,"top":297,"width":68,"height":28,"text":"Paste","on_click":"paste_name"}
    ]}
]]))
local name = assert(window:find('name'))
local label = assert(window:find('label'))
local notifications = assert(window:find('notifications'))
local profile = assert(window:find('profile'))
local status = assert(window:find('status'))
local theme_status = assert(window:find('theme_status'))
local save = assert(window:find('save'))
assert(save:focus())

local function show_theme()
    local button = assert(window:get_theme()).button
    assert(theme_status:set_text(string.format('Button theme %s · size %g', button.normal, button.text_size)))
end

local preview = {
    button = {normal = '#3C6F59', hover = '#518A71', pressed = '#285441', text_size = 16},
}
local file_actions = {
    open_file = {title = 'Open a settings file'},
    save_file = {title = 'Choose a settings destination', name = 'settings.json'},
    select_folder = {title = 'Choose a settings folder'},
}
show_theme()

if self_test then
    assert(xui.open_chat == nil)
    assert(not pcall(xui.open, {height = 190}))
    assert(not pcall(xui.open, {width = 420, height = 0}))
    local content_width, content_height = window:size()
    assert(math.abs(content_width - 420) <= 1 and math.abs(content_height - 343) <= 1)
    local x, y, width, height = save:bounds()
    assert(x == 16 and y == 173 and width == 110 and height == 34)
    assert(not window:find('missing'))
    assert(not window:popup_menu_at({'Open'}, 'missing'))
    assert(not pcall(window.popup_menu_at, window, {'Open'}, 'save', 'center'))
    assert(save:set_visible(false))
    assert(not window:popup_menu_at({'Open'}, 'save'))
    assert(not save:focus())
    assert(save:set_visible(true))
    assert(save:focus())
    local settings = assert(window:find('settings'))
    assert(settings:set_enabled(false))
    assert(not save:is_enabled() and not save:focus())
    assert(settings:set_enabled(true))
    assert(save:is_enabled() and save:focus())
    assert(label:get_text() == 'Display name')
    assert(label:set_text('名称') and label:get_text() == '名称')
    assert(not settings:get_text() and not label:attach_edit())
    assert(name:get_text() == '中文 🙂')
    assert(not name:attach_edit('already attached'))
    assert(name:set_text('设置') and window:get_edit_text('name') == '设置')
    assert(not label:get_value())
    assert(not pcall(notifications.set_value, notifications, 1))
    assert(notifications:get_value() == true)
    assert(notifications:set_value(false) and notifications:get_value() == false)
    assert(profile:get_value() == 2 and not pcall(profile.set_value, profile, 3))
    assert(profile:set_value(0) and profile:get_value() == 0)
    assert(profile:set_value(1) and profile:get_value() == 1)
    local same_profile = assert(window:find('profile'))
    assert(not notifications:set_items({'Invalid'}))
    assert(not pcall(profile.set_items, profile, {'First', false}, 1))
    assert(not pcall(profile.set_items, profile, {'First'}, 2))
    assert(not profile:set_items({'First', string.char(255)}, 2))
    assert(profile:get_value() == 1 and profile:set_value(2))
    assert(profile:set_enabled(false))
    assert(profile:set_items({'个人', '团队 🙂', '团队 🙂'}, 3))
    assert(not same_profile:is_enabled() and same_profile:get_value() == 3)
    assert(same_profile:set_value(2) and profile:get_value() == 2)
    assert(profile:set_enabled(true) and profile:set_items({}))
    assert(profile:get_value() == 0 and not pcall(profile.set_value, profile, 1))
    assert(profile:set_items({'新选项'}) and profile:get_value() == 0)
    assert(profile:set_value(1) and profile:get_value() == 1)
    local original = assert(window:get_theme())
    assert(window:push_shortcuts() and window:set_shortcut('escape', {}, 'outer'))
    assert(window:push_shortcuts() and window:set_shortcut('escape', {}, 'inner'))
    assert(window:pop_shortcuts() and window:pop_shortcuts() and not window:pop_shortcuts())
    local helper_path = debug.getinfo(1, 'S').source:match('^@(.+[/\\])')
    local helpers = dofile((helper_path or 'examples/') .. '../helpers.lua')
    local themes = helpers.themes(window)
    themes:register('plain'):register('accent', {button = {normal = '#123456'}})
    assert(themes:apply('accent', {control = {outline = '#070809'}}))
    assert(window:get_theme().button.normal == '#123456FF')
    assert(themes:apply('plain') and window:get_theme().button.normal == original.button.normal)
    assert(themes:apply('accent') and window:get_theme().control.outline == '#070809FF')
    assert(themes:reset('accent') and window:get_theme().control.outline == original.control.outline)
    assert(themes:apply('plain'))
    local accept = false
    local editor = helpers.themes({
        get_theme = function() return window:get_theme() end,
        set_theme = function(_, theme) return window:set_theme(theme) end,
        show_form = function(_, form, submit)
            assert(form.preview({'invalid'}))
            assert(not form.preview({'#FF3300'}))
            assert(window:get_theme().button.normal == '#FF3300FF')
            if accept then
                assert(not submit({'#113355'}))
                return 'accepted'
            end
        end,
    }):register('test')
    local fields = {{'button', 'normal'}}
    assert(editor:apply('test') and not editor:edit(fields))
    assert(window:get_theme().button.normal == original.button.normal)
    accept = true
    assert(editor:edit(fields) == 'accepted' and editor:apply('test'))
    assert(window:get_theme().button.normal == '#113355FF' and editor:reset('test'))
    assert(window:set_theme{control = {outline = '#D0D8D7'}})
    assert(window:get_theme().control.outline == '#D0D8D7FF')
    assert(original.button.normal:match('^#%x%x%x%x%x%x%x%x$'))
    local copy = assert(window:get_theme())
    copy.button.normal = 'changed snapshot'
    assert(window:get_theme().button.normal == original.button.normal)
    assert(window:set_theme(preview))
    local themed = assert(window:get_theme())
    assert(themed.button.normal == '#3C6F59FF' and themed.button.text_size == 16)
    assert(themed.button.text == original.button.text and themed.tree.selected == original.tree.selected)
    assert(window:set_theme{tree = {selected = '#345678AB', row_height = 26, indent = 0}})
    assert(window:get_theme().tree.selected == '#345678AB' and window:get_theme().tree.indent == 0)
    assert(window:get_theme().button.normal == themed.button.normal)
    assert(not pcall(window.set_theme, window, {button = {normal = '#FFFFFF'}, tree = {row_height = 0}}))
    assert(not pcall(window.set_theme, window, {button = {unknown = true}}))
    assert(not pcall(window.set_theme, window, {tree = {text = '#xyzzzz'}}))
    assert(not pcall(window.set_frame_colors, window, {unknown = '#FFFFFF'}))
    assert(not pcall(window.set_frame_colors, window, {caption = '#xyzzzz'}))
    assert(not save:set_bounds(16, 173, -1, 34))
    assert(save:set_bounds(20, 173, 110, 34))
    assert(save:bounds() == 20)
    local frame_set, frame_error = window:set_frame_colors{caption = '#253040', text = '#FFFFFF', border = '#456780'}
    if frame_set then
        assert(window:set_frame_colors{caption = '#304050'})
        assert(window:set_frame_colors(nil))
    else
        assert(type(frame_error) == 'string')
    end
    assert(not pcall(window.open_file, window, {title = 123}))
    assert(not pcall(window.save_file, window, {name = 'settings\0.json'}))
    assert(not pcall(window.set_clipboard, window, 'text\0'))
    assert(window:get_theme().button.normal == themed.button.normal and window:get_theme().tree.row_height == 26)
    do
        local other <close> = assert(xui.open{width = 320, height = 160})
        assert(other:get_theme().button.normal == original.button.normal)
        assert(other:load_layout([[
            {"type":"panel","id":"root","width":320,"height":160,"children":[
                {"type":"slot","id":"notes","left":8,"top":8,"width":280,"height":60},
                {"type":"slot","id":"output","left":8,"top":80,"width":280,"height":60}
            ]}
        ]]))
        local notes = assert(other:find('notes'))
        assert(not notes:attach_edit('', 'single_line', {scrollbar = 'hidden'}))
        assert(not notes:attach_edit('', 'multiline', {placeholder = 'two\nlines'}))
        assert(not pcall(notes.attach_edit, notes, '', 'multiline', {scrollbar = 'invalid'}))
        assert(not pcall(notes.attach_edit, notes, '', 'multiline', {borderless = 'yes'}))
        assert(notes:attach_edit('', 'multiline', {placeholder = '写点什么…', scrollbar = 'auto', borderless = true}))
        assert(other:enable_image_paste('notes', 2))
        assert(not other:take_image_paste('notes'))
        assert(not other:image_texture('invalid'))
        assert(other:create_texture(string.char(255, 0, 0, 255), 1, 1))
        collectgarbage()
        assert(notes:get_text() == '')
        assert(notes:set_text(('一行\n'):rep(20)) and other:step())
        assert(notes:set_text('') and other:step())
        assert(other:attach_edit('output', 'one\ntwo', 'read_only', {scrollbar = 'hidden'}))
        assert(other:get_edit_text('output') == 'one\ntwo')
    end
    assert(window:set_theme(nil))
    assert(window:get_theme().control.outline == original.control.outline)
    assert(window:get_theme().button.normal == original.button.normal)
    assert(window:get_theme().tree.selected == original.tree.selected and window:get_theme().tree.indent == original.tree.indent)
    assert(window:step())
    assert(window:step(1))
    assert(window:poll_event() == nil)
    assert(not pcall(window.step, window, -1))
    window:close()
    assert(window:should_close())
    assert(not window:size())
    assert(not window:get_theme() and not window:set_theme(nil))
    local path, dialog_error = window:select_folder()
    assert(path == nil and type(dialog_error) == 'string')
    local copied, clipboard_error = window:set_clipboard('example')
    assert(copied == nil and type(clipboard_error) == 'string')
    assert(window:step() and window:poll_event() == nil)
    assert(not save:bounds())
    assert(not name:get_text())
    print('XUI_STANDALONE_SELF_TEST_PASS')
    return
end

while true do
    assert(window:step(50))
    while true do
        local event = window:poll_event()
        if not event then break end
        if event.type == 'close' then return end
        if window:should_close() then return end
        if event.type == 'click' and file_actions[event.id] then
            local path, message = window[event.id](window, file_actions[event.id])
            if not window:should_close() then
                assert(status:set_text(path or message or 'No path selected'))
            end
        elseif event.type == 'click' and event.id == 'copy_name' then
            local copied, message = window:set_clipboard(assert(name:get_text()))
            assert(status:set_text(copied and 'Name copied' or message))
        elseif event.type == 'click' and event.id == 'paste_name' then
            local text, message = window:get_clipboard()
            if text and not text:find('[\r\n]') then
                assert(name:set_text(text))
                assert(status:set_text('Name pasted'))
            else
                assert(status:set_text(message or (text and 'Paste a single line' or 'Clipboard has no text')))
            end
        elseif event.type == 'click' and event.id == 'preview' then
            assert(window:set_theme(preview))
            show_theme()
        elseif event.type == 'click' and event.id == 'reset' then
            assert(window:set_theme(nil))
            show_theme()
        elseif event.type == 'change' then
            assert(status:set_text('Unsaved changes'))
        elseif (event.type == 'click' and event.id == 'save') or
            (event.type == 'submit' and event.id == 'name') then
            local display_name = assert(name:get_text())
            local notify, selected = notifications:get_value(), profile:get_value()
            assert(notify ~= nil and selected ~= nil)
            local profile_name = ({'Personal', 'Work'})[selected] or 'No profile'
            assert(status:set_text(string.format('Applied: %s, %s, notifications %s',
                display_name, profile_name, notify and 'on' or 'off')))
        end
    end
end
