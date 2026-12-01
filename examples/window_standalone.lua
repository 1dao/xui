-- Run with a Lua interpreter matching the compiled xui module.
local xui = require('xui')
local window <close> = assert(xui.open{width = 420, height = 301, title = 'xui settings'})
local self_test = arg and arg[1] == '--self-test'
if self_test then
    assert(not window:load_layout('{"type":"select","id":"broken","items":[1]}'))
    assert(not window:load_layout('{"type":"edit","id":"broken","text":"first\\nsecond"}'))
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
        {"type":"label","id":"theme_status","left":16,"top":255,"right":16,"height":28,"text":""}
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
show_theme()

if self_test then
    assert(xui.open_chat == nil)
    assert(not pcall(xui.open, {height = 190}))
    assert(not pcall(xui.open, {width = 420, height = 0}))
    local content_width, content_height = window:size()
    assert(math.abs(content_width - 420) <= 1 and math.abs(content_height - 301) <= 1)
    local x, y, width, height = save:bounds()
    assert(x == 16 and y == 173 and width == 110 and height == 34)
    assert(not window:find('missing'))
    assert(save:set_visible(false))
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
    local original = assert(window:get_theme())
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
    assert(window:get_theme().button.normal == themed.button.normal and window:get_theme().tree.row_height == 26)
    do
        local other <close> = assert(xui.open{width = 320, height = 160})
        assert(other:get_theme().button.normal == original.button.normal)
    end
    assert(window:set_theme(nil))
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
        if event.type == 'click' and event.id == 'preview' then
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
