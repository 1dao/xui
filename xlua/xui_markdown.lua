-- Lightweight Markdown parsing and rich tree rows for xui.
local M = {}

-- Strip inline markup down to its visible text.
local function strip_inline(s)
    s = s:gsub('%[(.-)%]%((.-)%)', '%1')   -- [text](url) -> text
    s = s:gsub('%*%*(.-)%*%*', '%1')       -- **bold** -> bold
    s = s:gsub('__(.-)__', '%1')           -- __bold__ -> bold
    s = s:gsub('`([^`]*)`', '%1')          -- `code` -> code
    return s
end

local function styled(s, color)
    local parts, spans, syntax, length = {}, {}, {}, 0
    local function append(value)
        parts[#parts + 1], length = value, length + #value
    end
    local function parse(fragment, depth)
        if depth >= 8 then append(fragment); return end
        local pos = 1
        while pos <= #fragment do
            local a, b, content = fragment:find('%*%*(.-)%*%*', pos)
            local kind = 'bold'
            local ua, ub, uc = fragment:find('__(.-)__', pos)
            if ua and (not a or ua < a) then a, b, content = ua, ub, uc end
            local ca, cb, cc = fragment:find('`([^`]*)`', pos)
            if ca and (not a or ca < a) then a, b, content, kind = ca, cb, cc, 'code' end
            local la, lb, lc = fragment:find('%[([^%[%]]+)%]%b()', pos)
            if la and (not a or la < a) then a, b, content, kind = la, lb, lc, 'link' end
            append(a and fragment:sub(pos, a - 1) or fragment:sub(pos))
            if not a then break end
            local first = length + 1
            if kind == 'code' or kind == 'link' then
                append(content)
                if length >= first then
                    syntax[#syntax + 1] = { first = first, last = length, kind = kind == 'link' and 'link' or 'string' }
                end
            else
                parse(content, depth + 1)
                spans[#spans + 1] = { first = first, last = length }
            end
            pos = b + 1
        end
    end
    parse(s, 0)
    return { text = table.concat(parts), color = color, bold_spans = spans, syntax = syntax }
end

local function classify(line, palette, loose_tables)
    if line == '' then return { text = '', color = palette.text } end

    local hashes, htext = line:match('^(#+)%s+(.*)$')
    if hashes then
        local row = styled(htext, palette.heading)
        row.bold = true
        row.heading_level = math.min(#hashes, 6)
        return row
    end

    if line:match('^%s*[%-%*_]%s*[%-%*_]%s*[%-%*_][%s%-%*_]*$') then
        return { text = '', color = palette.hr, hr = true }
    end

    local q = line:match('^%s*>%s?(.*)$')
    if q then return styled('┃ ' .. q, palette.quote) end

    local ind, _, rest = line:match('^(%s*)([%-%*%+])%s+(.*)$')
    if rest then return styled(ind .. '• ' .. rest, palette.bullet) end

    local ind2, num, rest2 = line:match('^(%s*)(%d+[%.%)])%s+(.*)$')
    if rest2 then return styled(ind2 .. num .. ' ' .. rest2, palette.bullet) end

    if line:match('^%s*|.*|%s*$') or loose_tables and line:find('|', 1, true) then
        local cells, separator = {}, true
        local body = line:match('^%s*(.-)%s*$'):gsub('^|', ''):gsub('|$', '')
        local start = 1
        for index in (body .. '|'):gmatch('()|') do
            if index > #body or body:sub(index - 1, index - 1) ~= '\\' then
                local cell = body:sub(start, index - 1):gsub('\\|', '|')
                start = index + 1
                cells[#cells + 1] = strip_inline(cell:match('^%s*(.-)%s*$'))
                if not cell:match('^%s*:?-+:?%s*$') then separator = false end
            end
        end
        if not loose_tables then
            return { text = line, color = palette.table, cells = cells, separator = separator }
        end
        local row = styled(line, palette.text)
        row.cells, row.separator = cells, separator
        return row
    end

    return styled(line, palette.text)
end

-- Return logical rows, keeping fenced code together. Legacy renderers can
-- request literal pipe-delimited table rows and supply their own colors.
function M.parse(text, palette, loose_tables)
    palette = palette or {}
    if loose_tables == nil then loose_tables = true end
    local rows, block = {}, nil
    local input = tostring(text or '') .. '\n'
    for raw, next_line in input:gmatch('(.-)\n()') do
        local line = raw:gsub('\r$', '')
        if next_line > #input and line == '' then break end
        local fence, info = line:match('^%s*(```+)%s*(.*)$')
        if not fence then fence, info = line:match('^%s*(~~~+)%s*(.*)$') end
        if block then
            if fence and fence:sub(1, 1) == block.fence:sub(1, 1)
                and #fence >= #block.fence and info == '' then
                block = nil
            else
                local lines = block.lines
                lines[#lines + 1] = line
            end
        elseif fence then
            block = {language = info, lines = {}, fence = fence}
            rows[#rows + 1] = {code = block}
        else
            rows[#rows + 1] = classify(line, palette, loose_tables)
        end
    end
    for _, row in ipairs(rows) do
        if row.code then row.text = table.concat(row.code.lines, '\n') end
    end
    return rows
end

function M.rich_rows(value, highlight_code)
    local rows = {}
    local blocks = M.parse(value)
    local columns, separator_index
    for index, block in ipairs(blocks) do
        local spans = {}
        for _, span in ipairs(block.bold_spans or {}) do
            if span.last >= span.first then
                spans[#spans + 1] = {span.first - 1, span.last}
            end
        end
        local next_block = blocks[index + 1]
        local header = block.cells and not block.separator and #block.cells <= 128 and
            next_block and next_block.separator and #next_block.cells == #block.cells
        if header then columns, separator_index = #block.cells, index + 1 end
        if columns and block.cells and not block.separator then
            local cells = {}
            for column = 1, columns do
                cells[column] = (block.cells[column] or ''):gsub('\t', ' ')
            end
            local label = table.concat(cells, '\t')
            rows[#rows + 1] = {label = label, kind = 'paragraph', table_header = header, table_columns = columns,
                bold = header and #label > 0 and {{0, #label}} or nil}
        elseif index ~= separator_index then
            columns = nil
            rows[#rows + 1] = {
                label = block.text,
                kind = block.code and 'code' or block.bold and 'heading' or block.hr and 'rule' or 'paragraph',
                heading = block.heading_level,
                language = block.code and (block.code.language:match('^%s*(%S*)') or '') or nil,
                bold = #spans > 0 and spans or nil,
                syntax = block.code and highlight_code and highlight_code(block.text, block.code.language) or block.syntax,
            }
        end
    end
    for index, row in ipairs(rows) do row.id = tostring(index) end
    return rows
end

M.strip_inline = strip_inline

return M
