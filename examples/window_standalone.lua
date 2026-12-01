-- Run with a Lua interpreter matching the compiled xui module.
local xui = require('xui')
local window <close> = assert(xui.open{width = 420, height = 190, title = 'xui settings'})
assert(window:load_layout([[
    {"type":"panel","id":"settings","left":0,"top":0,"right":0,"bottom":0,"children":[
        {"type":"label","id":"label","left":16,"top":16,"right":16,"height":28,"text":"Display name"},
        {"type":"slot","id":"name","left":16,"top":52,"right":16,"height":30},
        {"type":"button","id":"save","left":16,"top":98,"width":110,"height":34,"text":"Apply","on_click":"apply"}
    ]}
]]))
local name = assert(window:find('name'))
local label = assert(window:find('label'))
assert(name:attach_edit('中文 🙂'))
local save = assert(window:find('save'))
assert(save:focus())

if arg and arg[1] == '--self-test' then
    assert(xui.open_chat == nil)
    assert(not pcall(xui.open, {height = 190}))
    assert(not pcall(xui.open, {width = 420, height = 0}))
    local content_width, content_height = window:size()
    assert(math.abs(content_width - 420) <= 1 and math.abs(content_height - 190) <= 1)
    local x, y, width, height = save:bounds()
    assert(x == 16 and y == 98 and width == 110 and height == 34)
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
    assert(name:set_text('设置') and window:get_edit_text('name') == '设置')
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
        if (event.type == 'click' and event.id == 'save') or
            (event.type == 'submit' and event.id == 'name') then
            if not window:should_close() then
                assert(label:set_text('Applied: ' .. assert(name:get_text())))
            end
        end
    end
end
