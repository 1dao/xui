-- Run from the xui root with the xnet.exe used to link bin/lua/xui.dll.
package.cpath = 'bin/lua/?.dll;' .. package.cpath

local xui = require('xui')
local xthread = require('xthread')
local window, clicks = nil, 0

return {
    __tick_ms = 16,
    __thread_handle = function() end,
    __init = function()
        window = assert(xui.open(360, 220, 'xui Lua example'))
        local invalid, layout_error = window:load_layout('{}')
        assert(invalid == nil and type(layout_error) == 'string')
        assert(window:load_layout([[
            {"type":"panel","id":"root","left":0,"top":0,"right":0,"bottom":0,"children":[
                {"type":"label","id":"count","left":24,"top":24,"width":250,"height":32,"text":"点击次数 0"},
                {"type":"button","id":"increment","left":24,"top":70,"width":120,"height":36,"text":"增加一次",
                 "on_click":{"source":"lua","name":"increment"}}
            ]}
        ]]))
        assert(not window:set_text('missing', '未使用'))
        print('XUI_LUA_READY')
    end,
    __update = function()
        assert(window:step())
        if window:should_close() then xthread.stop(0); return end
        local event = window:poll_event()
        while event do
            assert(event.type == 'click' and event.action == 'increment')
            clicks = clicks + 1
            assert(window:set_text('count', '点击次数 ' .. clicks))
            print('XUI_LUA_CLICKS=' .. clicks)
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
