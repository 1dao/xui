-- Optional controllers for xui windows. No event loop or persistence policy.
local M = {}

function M.image_viewer(window, options)
    local panel, picture = assert(options.panel), assert(options.picture)
    local content, close = options.content, options.close
    local margin = options.insets or {}
    local action = options.action or 'close_image'
    local viewer = {}
    assert(picture:set_image_fit(options.fit or 'contain', options.interactive ~= false))

    function viewer:layout()
        local _, _, width, height = panel:bounds()
        if self.width == width and self.height == height then return end
        local x, y = margin.left or 0, margin.top or 0
        assert(picture:set_bounds(x, y, math.max(0, width - x - (margin.right or 0)),
            math.max(0, height - y - (margin.bottom or 0))))
        self.width, self.height = width, height
    end

    function viewer:open(texture, focus)
        if self.visible then return false end
        assert(picture:set_image(texture))
        assert(window:push_shortcuts(focus))
        assert(window:set_shortcut('escape', {}, action))
        if content then assert(content:set_visible(false)) end
        assert(panel:set_visible(true))
        self:layout()
        if close then close:focus() end
        self.visible = true
        return true
    end

    function viewer:close()
        if not self.visible then return false end
        assert(panel:set_visible(false))
        assert(picture:set_image(nil))
        if content then assert(content:set_visible(true)) end
        assert(window:pop_shortcuts())
        self.visible = false
        return true
    end

    function viewer:handle(event)
        if not self.visible then return false end
        if event.action == action then self:close() end
        return true
    end
    return viewer
end

local function merge(base, patch)
    local result = {}
    for group, fields in pairs(base) do
        result[group] = {}
        for key, value in pairs(fields) do result[group][key] = value end
    end
    for group, fields in pairs(patch or {}) do
        for key, value in pairs(fields) do result[group][key] = value end
    end
    return result
end

-- Every preset inherits the same snapshot, so switching never leaks overrides.
function M.themes(window)
    local base, defaults, saved = assert(window:get_theme()), {}, {}
    local registry = {}

    function registry:register(name, patch)
        assert(type(name) == 'string' and name ~= '' and not defaults[name], 'invalid or duplicate theme')
        defaults[name] = merge(base, patch)
        return self
    end

    function registry:apply(name, patch)
        local theme = merge(assert(saved[name] or defaults[name], 'unknown theme'), patch)
        local ok, err = window:set_theme(theme)
        if ok then
            self.current = name
            if patch then saved[name] = theme end
        end
        return ok, err
    end

    function registry:reset(name)
        local ok, err = window:set_theme(assert(defaults[name], 'unknown theme'))
        if ok then self.current, saved[name] = name, nil end
        return ok, err
    end

    function registry:edit(fields, labels)
        local name = assert(self.current, 'apply a theme first')
        local original = assert(window:get_theme())
        local form = {title = 'Colors', accept = 'Save', cancel = 'Cancel', reset = 'Reset',
            apply = 'Preview', preview_on_enter = true}
        local items = {}
        for k, v in pairs(labels or {}) do form[k] = v end
        for i, field in ipairs(fields) do
            local group, key = field[1], field[2]
            items[i] = {label = field.label or key, value = original[group][key],
                reset_value = defaults[name][group][key], color_swatch = true}
        end
        form.fields = items
        local function preview(values)
            local theme = merge(original)
            for i, field in ipairs(fields) do
                theme[field[1]][field[2]] = values[i] ~= '' and values[i] or items[i].reset_value
            end
            local ok, applied, err = pcall(window.set_theme, window, theme)
            if not ok then return tostring(applied) end
            if not applied then return err or 'Could not apply theme' end
        end
        form.preview = preview
        local result, err = window:show_form(form, preview)
        if result == 'accepted' then saved[name] = assert(window:get_theme())
        else assert(window:set_theme(original)) end
        return result, err
    end
    return registry
end

return M
