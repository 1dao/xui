-- Run with LUA_CPATH pointing at the xui module built for the active Lua host.
local xui = require('xui')

local json = [[{"name":"测试🙂","null":null,"empty":[],"object":{},"integer":-9223372036854775808,"unsigned":18446744073709551615,"array":[true,false,null],"text":"a\u0000b"}]]
local value = assert(xui.json_decode(json))
assert(value.name == '测试🙂' and value.null == xui.json_null and value.array[3] == xui.json_null)
assert(value.text == 'a\0b' and value.array[1] and value.array[2] == false)
assert(value.integer == math.mininteger and math.type(value.integer) == 'integer')
assert(tostring(value.unsigned) == '18446744073709551615')
assert(xui.json_encode(value.empty) == '[]' and xui.json_encode(value.object) == '{}')
assert(xui.json_encode(xui.json_array()) == '[]' and xui.json_encode(xui.json_array({42})) == '[42]')
assert(xui.json_encode(value.unsigned) == '18446744073709551615')
assert(xui.json_encode(value.integer) == '-9223372036854775808')
local encoded = assert(xui.json_encode(value, true))
assert(encoded:sub(-1) == '\n' and xui.json_decode(encoded).text == value.text)
assert(xui.json_decode('null') == xui.json_null and xui.json_encode(nil) == 'null')
assert(xui.json_decode('[1,') == nil and xui.json_encode(math.huge) == nil)
assert(xui.json_encode({[1] = true, [3] = false}) == nil and xui.json_encode({true, named = 1}) == nil)
assert(xui.json_encode(string.char(255)) == nil)
local cycle = {}
cycle.self = cycle
assert(xui.json_encode(cycle) == nil)
local alias = {42}
assert(xui.json_encode({alias, alias}) == '[[42],[42]]')

local path = os.tmpname()
if path:sub(1, 1) == '\\' and path:sub(2, 2) ~= '\\' then
    -- Some Windows CRTs choose the current drive root for tmpnam.
    path = '.' .. path
end
local ok, err = xpcall(function()
    local source = [[{"type":"panel","id":"root","metadata":{"theme":"light","unknown":[]},
        "children":[{"type":"button","id":"ok","text":"OK","on_click":{"source":"c","name":"ok"}}]}]]
    assert(xui.save_layout_file(path, source))
    local original = assert(io.open(path, 'rb'))
    assert(original:read('*a') == source)
    assert(original:close())
    assert(xui.layout_metadata(path, 'theme') == 'light')
    assert(xui.layout_metadata(path, 'theme', 'dark'))
    assert(xui.layout_metadata(path, 'other', {value = 42}))
    assert(xui.layout_metadata(path, 'other').value == 42)
    assert(xui.layout_metadata(path, 'theme') == 'dark')
    local layout = assert(xui.read_layout_file(path))
    layout.metadata.theme = 'dark'
    layout.children[1].text = 'Apply'
    assert(xui.save_layout_file(path, layout))
    local saved = assert(xui.read_layout_file(path))
    assert(saved.metadata.theme == 'dark' and xui.json_encode(saved.metadata.unknown) == '[]')
    assert(saved.children[1].text == 'Apply' and saved.children[1].on_click.source == 'c')
    assert(xui.save_layout_file(path, '{"type":"unknown"}') == nil)
    assert(xui.save_layout_file(path, '[]') == nil and xui.save_layout_file(path, '{') == nil)
    assert(xui.read_layout_file(path).children[1].text == 'Apply')
    assert(xui.save_layout_file(path, layout, false))
    local compact = assert(io.open(path, 'rb'))
    assert(not compact:read('*a'):find('\n', 1, true))
    assert(compact:close())
end, debug.traceback)
os.remove(path)
assert(ok, err)
print('XUI_LUA_JSON_LAYOUT_PASS')
