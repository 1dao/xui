-- Set LUA_CPATH to the directory containing the xui module for this Lua host.
local markdown = require('xui').markdown
assert(debug.getinfo(markdown.parse, 'S').what == 'C')
assert(debug.getinfo(markdown.rich_rows, 'S').what == 'C')
assert(debug.getinfo(markdown.strip_inline, 'S').what == 'C')

local rows = markdown.parse('# **中🙂**\r\n\t1) [标题](u_(rl))\r\n> \96local\96\r\n--*\r\n', {
    heading = 'h', bullet = 'b', quote = 'q', hr = 'r',
})
assert(#rows == 4 and rows[1].text == '中🙂' and rows[1].heading_level == 1 and rows[1].color == 'h')
assert(rows[1].bold_spans[1].first == 1 and rows[1].bold_spans[1].last == #'中🙂')
assert(rows[2].text == '\t1) 标题' and rows[2].syntax[1].kind == 'link')
assert(rows[3].text == '┃ local' and rows[3].syntax[1].first == #'┃ ' + 1)
assert(rows[4].hr and rows[4].text == '')
assert(markdown.strip_inline('[**中**](url) __文__ \96code\96') == '中 文 code')
assert(markdown.parse('a | b', nil, false)[1].cells == nil)

local code = markdown.rich_rows('~~~~lua opt=1\r\n中🙂\r\n~~~\r\n\r\n~~~~', function(text, info)
    assert(text == '中🙂\n~~~\n' and info == 'lua opt=1')
    return {{first = 1, last = #'中🙂', kind = 'string'}}
end)[1]
assert(code.kind == 'code' and code.language == 'lua' and code.syntax[1].last == #'中🙂')
assert(markdown.rich_rows('~~~lua\ntext')[1].label == 'text')

local table_rows = markdown.rich_rows('| **A** | B\\|C |\n| :-- | --: |\n| \96x\96 | y |')
assert(#table_rows == 2 and table_rows[1].table_header and table_rows[1].table_columns == 2)
assert(table_rows[1].label == 'A\tB|C' and table_rows[1].bold[1][2] == #'A\tB|C')
assert(table_rows[2].label == 'x\ty' and table_rows[2].table_header == nil and table_rows[2].id == '2')

local long = ('**中🙂** '):rep(600)
local styled = markdown.rich_rows(long)[1]
assert(styled.label == ('中🙂 '):rep(600) and #styled.bold == 600)
assert(styled.bold[600][2] == #styled.label - 1)
print('XUI_NATIVE_MARKDOWN_PASS')
