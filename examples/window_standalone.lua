-- Run with a Lua interpreter matching the compiled xui module.
local xui = require('xui')
local window <close> = assert(xui.open{width = 420, height = 270, title = 'xui settings'})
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
        {"type":"label","id":"status","left":16,"top":221,"right":16,"height":28,"text":""}
    ]}
]]))
local name = assert(window:find('name'))
local label = assert(window:find('label'))
local notifications = assert(window:find('notifications'))
local profile = assert(window:find('profile'))
local status = assert(window:find('status'))
local save = assert(window:find('save'))
assert(save:focus())

if self_test then
    assert(xui.open_chat == nil)
    assert(not pcall(xui.open, {height = 190}))
    assert(not pcall(xui.open, {width = 420, height = 0}))
    local content_width, content_height = window:size()
    assert(math.abs(content_width - 420) <= 1 and math.abs(content_height - 270) <= 1)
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
    assert(window:step())
    assert(window:step(1))
    assert(window:poll_event() == nil)
    assert(not pcall(window.step, window, -1))
    window:close()
    assert(window:should_close())
    assert(not window:size())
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
        if event.type == 'change' then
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
