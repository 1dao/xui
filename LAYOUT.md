# Loading an xui layout

Link the optional `xui_layout` library alongside `xui` and include `layout.h`.
Read a UTF-8 JSON file in the application and pass its bytes to
`xui_layout_load`. The caller chooses the parent panel, which can be
`XUI_ROOT`. One document describes one widget subtree.

```json
{
  "type": "panel", "id": "card", "left": 12, "right": 12, "top": 12, "bottom": 12,
  "children": [
    { "type": "label", "id": "title", "left": 8, "top": 8, "width": 160, "height": 24,
      "text": "Settings", "size": 16 },
    { "type": "button", "id": "apply", "right": 8, "bottom": 8, "width": 84, "height": 28,
      "text": "Apply", "radius": 6 }
  ]
}
```

- Give each widget a unique, nonempty `id` within the document. Separate
  loads can reuse the same IDs. Find a widget using `xui_layout_find`, then
  free the lookup with `xui_layout_free` when it is no longer needed.
  The widgets and any event bindings belong to the UI context.
- Use logical coordinates. A left or top inset positions a fixed-size
  widget from the near edge. A right or bottom inset paired with a size
  positions it from the far edge. Supply both opposing insets to stretch
  that axis, leaving out the size. An omitted origin or dimension defaults
  to zero. Insets and dimensions are nonnegative.
- `panel` accepts `children`, `color` and `radius`. `label` accepts
  `text`, `size`, `align` (`leading` or `center`), `color` and boolean `bold`.
  `button` accepts `text`, `size` and `radius`. `tree` accepts `folders`,
  `size`, `row_height`, background `color`, `overflow` and `radius`.
  In a selectable-text tree, the radius also applies to the
  viewport focus outline. A `slot` reserves a rectangle for a control supplied by the
  host, such as a Win32 edit field. Fill in tree rows and `image` textures
  through the C API.
  Colors use `#RRGGBB` or `#RRGGBBAA`. A panel without a color is
  transparent. Buttons and trees use the UI theme.
- A widget can set `"visible": false` to start hidden with its anchors intact.
- An `edit` can set a single-line `placeholder` for editable modes and
  `borderless` to `true` when the parent draws the edit frame. This suppresses
  the AppKit border and focus ring. Win32 edits are already borderless.
  The same option is available in Lua and C (`xui_edit_options.borderless`).
  Set `scrollbar` to `"default"`, `"auto"` or `"hidden"`. The latter two apply
  to multiline and read-only edits.
- Native `edit`, `checkbox` and `select` widgets accept logical font `size`
  and an optional UTF-8 `font` name. Use `xui_window_set_font` for runtime
  changes. Canvas labels, buttons and trees support size with a NULL family.
  Win32 recreates native fonts when the window changes DPI.

### Single-line lists and tree actions

```json
{"type":"tree","id":"events","left":0,"top":0,"right":0,"bottom":0,
 "size":12,"row_height":21,"overflow":"ellipsis","color":"#FFFFFF"}
```

Use `xui_window_set_lines` to replace plain rows or `xui_window_append_lines`
to append a batch to an empty tree or a previous line list. Pass one UTF-8
string per row without CR/LF. A nonzero limit drops the oldest rows.
Line IDs are decimal positions starting at zero. Ellipsis affects drawing
only, so selection callbacks receive the complete label. Rich text retains
its wrapping rules. `XUI_WINDOW_SCROLL_FOLLOW` follows only when already at
the end. Use `XUI_WINDOW_SCROLL_END` to resume and
`XUI_WINDOW_SCROLL_PRESERVE` to keep the viewport while reading.

Declare an ordinary button after a sibling tree. Attach it to the selection
with `xui_window_attach_tree_action`, or to a named node with
`xui_window_attach_node_action`. Set different right insets for multiple
buttons. Their click events carry the row's `node_id` and `node_label`.
The button uses its layout dimensions and hides when the visible row is
too small. `xui_window_tree_node_bounds` returns clipped window coordinates.
Pass `XUI_INVALID_WIDGET` as the tree to detach.

Win32 menus and selects derive background and foreground from the tree
theme. Override them with `xui_window_set_popup_colors`. When the tree
background is transparent, native menus, selects and edits inherit the
window root background, then the default tree background if both are
transparent. Explicit nontransparent colors take precedence. Native edit and
checkbox overrides survive theme changes. Win32 checkboxes use the nearest
opaque panel background by default. The native window and control handles
are borrowed and must be reacquired after replacing a control.

`tree:set_folder_icons({"id"})` shows the folder glyph on the listed rows,
including rows without children. Pass an empty table to clear those icons.
- Resize the root with `xui_resize` or size a panel with `xui_set_bounds`.
  Its anchored children update automatically. Direct bounds replace that
  widget's own layout rules. Use `xui_set_visible` to hide a subtree while
  keeping its anchors. For native host controls, `xui_get_visible_bounds`
  returns the clipped logical window rectangle.
- `widget:set_layout_insets{right = 240}` adds space inside existing
  layout anchors, for example when a side panel is shown. Insets stay
  active across parent resizes. Pass an empty table to restore the
  original edges. The C equivalents are `xui_set_layout_insets` and
  `xui_window_set_layout_insets`. Each inset requires a matching anchor.
- An invalid layout leaves existing widgets intact. The loader accepts up
  to 1 MiB, 4,096 widgets and 64 levels of widgets. IDs may use up to 128
  UTF-8 bytes. The optional library uses a small built-in JSON reader
  (`json.c`) instead of a vendored JSON library.
- The root widget may include a `metadata` object. The host can use it
  to store application settings alongside the layout.

The Windows chat example loads `chat.layout.json` beside
`xui_demo.exe`. Both build entry points copy it from
[`examples/chat.layout.json`](examples/chat.layout.json).
Keep the resource and executable together when moving the demo. Edits to
the packaged resource take effect the next time the chat window opens.

## Row and column panels

A panel can set `"flow": "row"` or `"flow": "column"` to lay out its JSON
children in declaration order. Optional `padding` applies to all four edges
and `gap` sets the spacing between visible children. Both default to zero
and use the same logical units as anchors.

```json
{
  "type": "panel", "id": "toolbar", "left": 12, "right": 12, "top": 8, "height": 36,
  "flow": "row", "padding": 3, "gap": 8,
  "children": [
    { "type": "label", "id": "status", "grow": 1, "text": "Ready" },
    { "type": "button", "id": "apply", "width": 84, "text": "Apply" }
  ]
}
```

Each item needs a positive main-axis size (`width` in a row, `height` in
a column) or a positive `grow` weight. Grow items divide the space left
after padding, gaps and fixed items. On the other axis, items stretch by
default. A positive size centers the item and caps its extent. Hidden items
leave the flow until shown again. When fixed sizes and gaps exhaust the
space, grow items receive zero space and overflowing content is clipped.

The panel itself can use anchors or be an item in another flow. Its flow
items get their bounds from the panel, so they cannot declare anchors or
be assigned explicit bounds or splitters at runtime. Native controls use
the same rectangles as other items.

## Scroll panels

Set `"scroll": "vertical"` on a panel to use its bounds as a viewport.
Its visible children determine the content height from their bottom
edges. Children can use anchors or a column flow. A gutter is reserved on
the right for the scrollbar. Wheel input uses the nearest scrollable
ancestor that can move in that direction, and the thumb can be dragged.

```json
{
  "type": "panel", "id": "settings", "left": 12, "right": 12, "top": 12, "height": 120,
  "scroll": "vertical", "flow": "column", "gap": 8,
  "children": [
    { "type": "label", "id": "heading", "height": 80, "text": "Settings" },
    { "type": "edit", "id": "name", "height": 48, "placeholder": "Name" }
  ]
}
```

The scroll position is in logical units. Read it with
`widget:scroll_position()` or `xui_window_get_scroll`, and set it with
`widget:scroll_to(position)` or `xui_window_set_scroll`.
Hosts using the core directly can use `xui_panel_set_scrollable`,
`xui_panel_get_scroll` and `xui_panel_set_scroll`, then sync their native
controls when input returns `XUI_INPUT_LAYOUT`.

## Placing native controls

After layout changes, call `xui_win32_sync_slot` from `win32.h` or
`xui_appkit_sync_slot` from `appkit.h` with the slot ID and its
native child control. The helpers use the clipped slot rectangle and hide
the control when the slot is hidden or fully clipped. Win32 callers pass
the host's current DPI. AppKit uses points in the parent view's coordinate
system. The caller creates and owns the native controls.
The `edit`, `checkbox` and `select` types expose declarations through
`xui_layout_find_control` and `xui_layout_control_at`. C hosts can use
these declarations with the same slot geometry. The Lua host creates the
controls as part of loading the layout.

For custom geometry such as a Win32 combo box with a separate drop-down
height, read the slot bounds and use the platform's `place_control` helper
with the adjusted rectangle.

Native consumers include `win32.h` for Win32 helpers and modal forms.
Include `d3d11_renderer.h` for swap chains and
`appkit.h` for the AppKit view and controls. Win32 programs using the native
controls and services link the Windows user, GDI, common controls, DWM,
Shell and COM libraries listed in the build scripts.
AppKit consumers link `libxui_appkit.a` and `libxui_metal.a` with the
frameworks listed in the Makefile.

## Handling layout events

A button accepts `on_click` and a tree accepts `on_select`. Use an
application action name such as `"on_click": "settings.save"`. The host
chooses which implementation handles that action. If a layout must pick a
specific handler source, use
`"on_click": {"source": "lua", "name": "settings.save"}`.
The supported explicit sources are `c` and `lua`.

Register actions in the host, then load with `xui_layout_load_events`.
Provide `emit` to receive the event and optionally `accept` to reject
unknown actions at load time. A rejected action aborts the layout load
without adding widgets. The event identifies the action, source, widget
and event type. Tree selections also include the node ID and label.
The Win32 chat host uses this path for `chat.history.open`.

The router is copied when the layout is loaded. Keep its application
context alive while the widgets use it. The input dispatcher calls
`emit` synchronously. A script host can copy the event into its queue
and invoke its handler after the native input dispatch returns.
Event pointers and strings are borrowed for the duration of `emit`.

For a programmatically bound C handler, use `xui_set_button_callback`
or `xui_set_tree_callback` as before.

## Using a native window from C or C++

`xui_window_load_layout_file` loads the same JSON from a native path
(UTF-16 on Windows) and applies the same 1 MiB limit as the buffer API.
In Lua, use `window:load_layout_file(path)` with a UTF-8 path on Windows.

Native windows can also declare window bindings in the layout. On an empty
divider panel, `"splitter": {"axis":"x","first":"sidebar","second":"content",
"size":8,"position":260}` inserts a horizontal split between its two sibling
panels. The axis can be `"x"` or `"y"`. Optional `first_min` and `second_min`
are the pane minimum sizes on that axis.

On Windows and macOS, a panel can declare
`"window_title_bar": {"drag":"drag","minimize":"min","maximize":"max","close":"close"}`.
The IDs refer to a drag panel and three buttons reserved for window commands.
Other platforms keep their native title bar. The lower-level widget loader
exposes these declarations to the caller without attaching native controls.

On Win32, an executable that drives its own UI thread can call
`xui_win32_enable_thread_message_pump()` from `win32.h` before opening the
window, as shown in `examples/window.c`. This lets `step()` dispatch IME and
TSF helper windows outside the xui window tree. Embedded hosts with their
own thread message loop can use the default window-scoped dispatch and let
their loop handle those helper messages.

Include [xui.h](xui.h) and link the standalone window library.
`mingw32-make window window-example` on Windows or
`make window window-example` on macOS builds `libxui_window.a` and
[the C example](examples/window.c). With MSVC, `build.bat release`
produces `bin/xui_window.lib`, and adding `test` builds and runs the example.
The example's link rules list the required system libraries.
These targets use neither Lua headers nor a script runtime.

Create and destroy the window on the same UI thread. AppKit requires the
process main thread. Call `xui_window_step(window, 0, ...)` in an existing
poll loop, then drain `xui_window_poll_event()`. Copy strings that must
outlive the next poll, and release owned text with `xui_window_free_text()`.

### Using the shared C window library

The standalone shared library exports the window functions in
[`xui.h`](xui.h) and uses the same types as the static library. It loads
without Lua or xnet.

| Build | Shared library | C import library |
| --- | --- | --- |
| Windows, `mingw32-make window-shared` | `bin/mingw/xui_window.dll` | `bin/mingw/libxui_window_import.a` |
| Windows, `build.bat release shared` | `bin/xui_window.dll` | `bin/xui_window_import.lib` |
| macOS, `make window-shared` | `bin/xui_window.dylib` | Link the dylib directly |

Use the caller's UI thread and follow the same event and string lifetimes
as for the static API. On Windows the DLL also exports
`xui_win32_enable_thread_message_pump()` for hosts that want xui to dispatch
the thread's IME and TSF helper messages. `xui_window_load_layout_file()`
takes UTF-16 paths on Windows. Text and layout JSON use UTF-8.

The [Python ctypes example](tests/window_ctypes_test.py) shows the structure
declarations and demonstrates layout loading, native edits, rich tree rows,
and queued events. Run it on Windows with the path to either built DLL.

#### Windows and macOS image APIs

[`image.h`](image.h) exposes the image APIs used by both the
shared window library and the Lua module.

- `xui_window_read_image_file()` reads PNG or JPEG bytes and reports the
  MIME type. `xui_window_decode_image()` produces premultiplied RGBA8
  pixels; pass a maximum side for a scaled preview or zero for the
  original size. Release outputs with the matching image free functions.
- `xui_window_create_texture()` uploads those pixels into the
  window's renderer. The texture can be used with an image widget or a
  rich tree row. Clear or replace all uses before releasing it with
  `xui_window_destroy_texture()`.
- `xui_window_enable_image_paste()` opts an attached editor into
  image paste. Poll `xui_window_take_image_paste()` on the window's
  UI thread after stepping the event loop. Successful calls transfer an
  owned PNG buffer to the caller.

Use `xui_window_enable_image_paste_with_capacity(window, target, capacity)`
for a queue of 1–64 images (default 4). Enable it on a multiline editor.
Re-enabling keeps the current queue and capacity. Static builds need
`windowscodecs.lib` on Windows or `-framework ImageIO` on macOS.
Existing Windows names in `image_win32.h` remain available.

See the [Python ctypes image example](tests/window_image_ctypes_test.py).

## Using xui from Lua on Windows and macOS

The Lua binding in `xlua/` links the same C window library.
The `xui` module uses the caller's UI thread and does not start a UI
thread or require an xnet event loop. Create, drive, and close the window
on the same thread. AppKit requires the process main thread.

Set `XNET_ROOT` to the xnet2lua checkout used to build your embedded minilua
runtime. On Windows, run `build.bat release lua` to create
`bin/lua/xui.dll`. Use the `xnet.exe` that supplied `bin/xnet.lib`.
Alternatively, run `mingw32-make lua XNET_ROOT=../core LUA_IMPORT_LIB=../core/bin/xnet_lua.lib`
to build the generic window module with MinGW using the host's import library.
On macOS, run `make lua XNET_ROOT=/path/to/xnet2lua` to create
`bin/lua/xui.so`. The module resolves Lua symbols from the running `xnet`
and uses AppKit on the main thread in a graphical session.

To build for a standard Lua 5.4 or 5.5 interpreter, set `LUA_INCLUDE_DIR`
to its headers instead of setting `XNET_ROOT`. On Windows also set
`LUA_IMPORT_LIB` to the matching Lua DLL import library. The Makefile
writes this variant to `bin/mingw/system/lua/xui.dll` on Windows and
`bin/system/lua/xui.so` on macOS. On macOS, set `LUA_IMPORT_LIB` to
the matching shared Lua library when that runtime requires explicit linking.
Put the module directory on `package.cpath` and run
`lua examples/window_standalone.lua` with the matching interpreter.

Run `examples/window.lua` from the xui root with the matching `xnet`
runtime. The example loads the platform's module from `bin/lua`.
Set `XUI_LUA_MODULE_DIR` for a different build path such as `bin/lua_debug`.
Set `XUI_LUA_SELF_TEST=1` to exercise the example's API assertions and exit.

Call `xui.open{width = 640, height = 400, title = "Settings"}` on the
thread that will drive the window. The positional form
`xui.open(width, height, title)` is also supported. Width and height
are required and the title defaults to `"xui"`. Load a JSON layout with
`window:load_layout(json)`, call the
nonblocking `window:step()` each tick, and drain `window:poll_event()` until
it returns nil. A standalone UI loop can use `window:step(timeout_ms)`
to wait for window activity or the timeout when the Lua event queue is
empty. A host that also drives network I/O should call `window:step()`
and leave waiting to its own loop. The optional wait covers platform UI
events only. Click and selection events include `type`, `action`, and
`widget`, plus the string `id` if the widget declares one.
Selections also include `node_id` and `node_label`. Use
`window:set_text(id, text)` with the layout's string ID and check
`window:should_close()` before shutting down. `window:close()` releases
the native window and may be called more than once. Open, layout, and
rendering errors return `nil` and an error string.

`window:size()` returns the width and height of the content area in
logical units. A `resize` event carries the latest `width` and `height`
observed by `step()` when the content size changes. Initial sizing does
not emit an event. After a native close, `step()` queues one `close`
event. Drain the queue after stepping even when `should_close()` is true
if you need that notification. Calling `window:close()` explicitly
releases the window and clears its queue.

`window:get_theme()` returns a snapshot of the current button, tree, and
control styles. `window:set_theme(theme)` updates only the fields supplied and
schedules a redraw. Pass `nil` to restore the xui defaults.

```lua
local defaults = assert(window:get_theme())
assert(window:set_theme{
    button = {normal = '#3C6F59', hover = '#518A71', text_size = 16},
    tree = {selected = '#345678AB', row_height = 26},
})
assert(window:set_theme(nil))
```

Button fields are `normal`, `hover`, `pressed`, `text` and `text_size`.
Tree fields are `background`, `hover`, `selected`, `text`, `indicator`,
`row_height`, `indent` and `text_size`. Colors accept `#RRGGBB` or
`#RRGGBBAA` and are returned in `#RRGGBBAA` form. Sizes and indentation
are logical units. Text sizes must be positive, row height must be at
least 1, and indentation can be zero. Unknown fields or invalid values
raise a Lua error before any theme changes are applied.

`control.outline` sets the button focus outline and the Win32 dropdown
and popup menu outlines. A color with zero alpha inherits `tree.indicator`.

On Windows 11, `window:set_frame_colors{caption = "#253040", text = "#FFFFFF",
border = "#456780"}` sets the native title bar, title text and border colors.
Omitted fields restore the corresponding system colors, and
`window:set_frame_colors(nil)` restores all three. Alpha is ignored. If the
platform cannot apply frame colors, the method returns nil and an error string.

On Windows and macOS, call `window:set_title_bar{drag = "title_drag", minimize = "minimize",
maximize = "maximize", close = "close"}` after loading a layout to draw a
single title bar in the client area. The drag ID names an empty panel and the
other IDs name distinct buttons without `on_click` bindings. xui wires the
window commands, paints the maximize or restore label, and keeps the drag
region and resize edges active. Without this call the system title bar remains.

### File drops

Call `window:set_file_drop_target("editor_panel")` to accept files inside
the visible, enabled widget. Calling it with `nil` disables file drops.
Poll `file_drag_enter` and `file_drag_leave` to show and clear a preview,
and `file_drop` to receive each UTF-8 `path`. A drop includes logical
window coordinates `x` and `y`. The Win32 fallback for shell messages
provides enter and leave events around the drop itself.

C callers use `xui_window_set_file_drop_target` and read the path from
`event.data.text` until the next poll. Files are processed in native
order, up to 64 per drop. The application decides how to use the paths.

### Layout theme bindings

Set `"theme": "name"` on a panel, label, button or edit to reference a
named style. Panels and labels use a color, buttons use a button style,
and native edits use background and text colors. A bound panel or label
can still provide a literal `color` for its initial appearance.
Apply a palette after loading the layout, and apply another to switch
themes. Each binding must resolve before any declared styles change.

```lua
assert(window:apply_layout_styles{
    {name = "heading", color = "#223344", text_size = 15},
    {name = "surface", color = "#FFFFFF", radius = 8, frame = {width = 1, color = "#CCDDEE"}},
    {name = "primary", button = {normal = "#336699", text = "#FFFFFF"}, radius = 6},
    {name = "editor", edit = {background = "#FFFFFF", text = "#223344"}},
})
```

The C equivalent is `xui_window_apply_layout_styles`. Panels and buttons
accept an optional `radius` and labels accept a positive `text_size`. If
omitted, radius and label size keep their current values. A panel frame
is drawn inside the panel bounds, uses the panel's outer radius, supports
transparent backgrounds, and does not move its children. A palette without
a frame removes the previous frame. Base button and tree styles are
controlled by `set_theme`.

### Modal forms

`window:show_form(form, submit)` shows a form on the UI thread. Set
`title`, `accept` and `cancel` to button and window labels. The optional
`fields` list contains `{label, value}` records. Set `password = true`
for a masked field or `options = {{label = "Display", value = "key"}}`
for a dropdown. The `submit(values)` callback receives an array in field
order. Return nil to accept or a string to show a validation message and
continue editing with the current values.

The call returns `"accepted"`, `"alternate"` for the optional `alternate`
button, nil on cancellation, or nil and an error message on failure.
Set `confirm_alternate` to prompt before returning `"alternate"`. The
owner must stay alive until the form returns. On C hosts, use
`xui_window_show_form` with the same field and button options.

### File dialogs and clipboard

`window:open_file(options)`, `window:save_file(options)`, and
`window:select_folder(options)` open native modal dialogs on the caller's
UI thread. The optional table accepts `title` and `directory` strings.
`save_file` also accepts a suggested file `name`. Call these methods in
response to user input and expect the call to return when the dialog
closes. On Win32, the UI thread must support STA COM. Each returns a
single UTF-8 path, nil on cancellation, or
`nil, error` on failure. File reads and writes remain the application's
responsibility.

`window:get_clipboard()` reads plain UTF-8 text, converting CRLF pairs
to LF. It returns nil when there is no text and returns the empty string
when the clipboard contains empty text.
`window:set_clipboard(text)` replaces the clipboard with plain UTF-8 text
and returns true on success. Clipboard failures return `nil, error`.
The standalone settings example demonstrates choosing paths and copying
or pasting the display name.

`window:find(id)` returns a widget handle or nil for an unknown ID.
`widget:bounds()` returns window-relative logical `x, y, width, height`.
`widget:set_bounds(x, y, width, height)` uses parent-relative logical
coordinates and replaces that widget's declarative anchors.
`widget:set_visible(visible)` also updates native editors attached to
slots in that subtree. `widget:focus()` sets keyboard focus in the xui
widget tree for focusable controls such as buttons and trees. On a slot
with an attached edit it gives focus to the native editor. The editor
must be visible and enabled. `widget:has_focus()` reports whether the
widget or attached editor currently owns keyboard focus.
`widget:set_enabled(enabled)` controls input for the widget and its
subtree, including native editors. `widget:is_enabled()` includes the
parent state. A disabled widget remains visible, and enabling a parent
preserves any child that was explicitly disabled.
Widget handles retain their owning Lua window and return an error once
that window closes.

`widget:get_text()` and `widget:set_text(text)` work on labels, buttons,
and slots with an attached native edit. A slot handle can use
`slot:attach_edit(initial_text, mode)` directly. The corresponding
window methods remain available for callers that use string IDs.

The Lua host also accepts native controls directly in the layout.

```json
{ "type": "panel", "id": "settings", "width": 280, "height": 110, "children": [
  { "type": "edit", "id": "name", "width": 260, "height": 28, "text": "Ada" },
  { "type": "checkbox", "id": "notify", "top": 36, "width": 260, "height": 24,
    "text": "Show notifications", "checked": true },
  { "type": "select", "id": "profile", "top": 68, "width": 260, "height": 28,
    "items": ["Personal", "Work"], "selected": 2 }
] }
```

`edit` accepts optional `text` and `mode`, using the same modes as
`attach_edit`. `checkbox` accepts optional `text` and boolean `checked`
(default false). `select` accepts an optional array of string `items`
(empty when omitted) and an optional integer `selected` (one-based, with
0 for no selection).
Checkbox and select handles expose `get_value()` and `set_value(value)`.
A user change queues `{type = "change", id = ..., widget = ..., value = ...}`
with a boolean for a checkbox and an index for a select. Programmatic
updates are silent. See [the standalone settings example](examples/window_standalone.lua).

`select:set_items(items[, selected])` replaces the options in the open
window. The optional selection defaults to 0, and duplicate labels are
allowed. Later `get_value()` and `set_value(value)` use the new list.
Invalid input leaves the prior list and selection in place. A successful
update discards queued change events for the old list of this control.

`window:set_tree_nodes(id, nodes)` replaces a tree's rows. Supply an array
in preorder. Each row has string `id` and `label` fields, an optional
integer `depth` (default 0) and an optional boolean `expanded` (default
false).

`tree:set_nodes(nodes)` accepts the same array and clears row selection.
`tree:refresh_nodes(nodes)` preserves scroll and expansion for matching
nodes and keeps the selected ID if it still exists.
`tree:get_selection()` returns the selected row's ID and label, or nil.
`tree:set_selection(id)` selects an existing row and
`tree:set_selection(nil)` clears it. Programmatic selection does not
scroll the tree or enqueue a `select` event.

`edit:set_edit_spans(spans [, reload [, first, last]])` takes sorted color spans
with zero-based, half-open UTF-8 byte offsets. Use `reload=true` only when loading
a new document. With `reload=false`, optional bounds clear and recolor just that
range. Span offsets remain relative to the whole document.

`tree:patch_code_nodes(nodes)` replaces flat code rows by existing ID without
changing their order. Submit the full list with `set_rich_nodes` if the structure
changes or the patch fails.

`tree:set_rich_nodes(nodes, scroll_mode)` draws wrapping, selectable text
using the active platform renderer. Rows use the same `id` and `label`
fields and can also set `kind` (`paragraph`, `heading`, `list`, `quote`,
`rule`, `code`, or `copy_action`), `heading` (1–6 for a heading), and code `language`.
A paragraph can set `bubble = true` for right alignment. `bold` accepts ordered
`{start, end}` pairs using zero-based, half-open UTF-8 byte offsets in
`label`. Pass parsed text and style data from Lua.

Add an empty-label `copy_action` row to display a copy icon and emit a
`select` event with that row's ID when activated. The caller supplies the
copy behavior. To show the icon on hover or focus, give the action and its
associated rows the same positive integer `action_group`. An omitted
group or zero leaves the icon visible at rest.

By default, `scroll_mode = 'follow'` follows new content when already
at the bottom and preserves the viewport when scrolled up. Use
`'top'`, `'end'`, or `'preserve'` to choose explicitly. Use stable row
IDs across updates to preserve text selection. `tree:scroll_position()`
returns the current offset and limit in logical units, and
`tree:scroll_to(offset)` clamps an offset to that range.
`tree:get_selected_text()` returns the selected text or nil.
`tree:set_tree_copy_enabled(true)` enables Ctrl+C on Windows or Cmd+C on
macOS when the tree has focus and selected text. It also shows a native Copy
menu when the user right-clicks that tree with a text selection. Menu tracking
waits for the user to choose or dismiss it. Other right-clicks still emit the
usual context menu event. Native controls keep their own copy behavior, and
registered shortcuts take precedence over the tree's default shortcut.
`tree:set_focus_enabled(false)` keeps a transcript out of keyboard
focus navigation while allowing mouse text selection and scrolling.

`window:attach_edit(slot_id, initial_text, mode)` attaches a native edit
to a JSON `slot`. The default mode is `single_line`. Use `multiline` for
editable text or `read_only` for a selectable, scrollable text display.
The control follows the slot on resize.
Pass an optional options table after the mode, either on the window or the slot.
For example, `slot:attach_edit("", "multiline", {placeholder = "Write a note", scrollbar = "auto"})`.
The placeholder is a single line of hint text for empty editable controls.
On Windows, a multiline edit shows it while unfocused. Multiline and read-only edits
accept `scrollbar = "default"` for the platform default, `"auto"` for an
overflow scrollbar, or `"hidden"` to hide the bar while keeping the text scrollable.
`window:get_edit_text(slot_id)` reads its current UTF-8 text and
`window:set_edit_text(slot_id, text)` replaces it. A slot can have one edit.
These methods and `set_tree_nodes` return `nil` and an error string when an
operation fails. Invalid argument types raise Lua errors.
Editable slots emit `change` events for user edits. A single-line edit
emits `submit` on an unmodified Enter. Multiline edits keep Enter for
line breaks. Both events carry the slot's `id`, numeric `widget`, and
UTF-8 `text` at the time of the event. Programmatic changes through
`set_edit_text` are silent. Input method composition does not submit
the field while text is still being composed.

An edit handle provides `get_edit_selection()` and
`set_edit_selection(start[, end])`. Offsets are zero-based UTF-8 bytes
in the text returned by `get_text()` and must fall on code point boundaries.
An equal start and end represent the caret. `replace_selection(text)`
replaces that range, or inserts at the caret, and moves the caret after the
new text. Like `set_text()`, it does not queue a user change event. A
read-only edit allows selection. Active input method composition must finish
before operating on a selection. On AppKit, a single-line field must have
focus so that its native field editor is available.

`window:set_shortcut(key, modifiers, action[, edit_id])` binds a shortcut
for the active window. Supply the ID of an edit slot to limit the binding
to that editor while it has focus. An edit-specific binding takes precedence
over a window binding for the same key and modifiers. Passing nil as
`action` removes the binding. For example:

```lua
assert(window:set_shortcut('enter', {'primary'}, 'send', 'composer'))
```

Keys include uppercase ASCII letters, digits, `F1` through `F12`, and
`enter`, `escape`, `tab`, `space`, `backspace`, `delete`, `insert`,
`left`, `right`, `up`, `down`, `home`, `end`, `page_up`, and `page_down`.
The modifier list matches exactly. It accepts `shift`, `control`, `alt`,
`super`, and `primary` (Ctrl on Windows, Command on macOS).
Matched keys queue a `shortcut` event with `action` and, if an edit has
focus, its slot `id`. Held keys are consumed without queuing repeats.
Keys handled by the input method during composition stay with the editor.

`window:attach_splitter(divider_id, first_id, second_id[, options])` arranges
three sibling panels within their parent and makes the empty divider panel
draggable. The two pane panels keep their children's layout rules. Use
`axis = 'x'` (left and right, the default) or `axis = 'y'` (top and bottom).
`size` is the divider thickness in logical units and defaults to 8.
`first_min` and `second_min` default to 0. `position` is the requested
size of the first pane and defaults to its current width or height.
When available space falls below both minimums, the first pane takes
priority. The requested size is restored as available space returns.
Each parent can contain one splitter.

`window:set_splitter_position(divider_id, position)` changes the requested
first pane size. Read the current clamped size via `first:bounds()`.
`window:set_splitter_collapsed(divider_id, true)` hides the first pane and
divider so the second pane fills the parent. Pass `false` to restore the
requested position, clamped to the available space.

### Markdown rows in Lua

The native `xui.markdown` module converts lightweight Markdown into rows for
`tree:set_rich_nodes`. It also exposes `parse(text [, palette [, loose_tables]])`
for logical blocks and `strip_inline(text)` for plain text.

```lua
local markdown = require("xui").markdown
assert(tree:set_rich_nodes(markdown.rich_rows("# Help\n\nChoose **Open**.")))
```

Pass UTF-8 display text. The supported markup includes headings, bold
spans, lists, quotes, rules, fenced code and pipe tables. Each row gets
a unique string ID within one conversion. An optional second argument
`highlight_code(text, language)` can annotate fenced blocks with syntax
spans for the caller to map to colors.

The native API in `markdown.h` is available from the xui static library or a
standalone shared library. It accepts UTF-8 and produces rows, table columns,
fenced-code info, and half-open byte ranges for bold, inline code and links.
Caller code can use the ranges for rendering and supply its own syntax colors.

```c
#include "markdown.h"

xui_markdown_document *doc = xui_markdown_compile(source, size);
for (size_t i = 0; i < xui_markdown_row_count(doc); ++i) {
    const xui_markdown_row *row = xui_markdown_row_at(doc, i);
    /* Consume row->text (pointer and length), row->spans, and row metadata. */
}
xui_markdown_free(doc);
```

The document owns its rows and text until `xui_markdown_free()`. To build
the shared library, run `make markdown` in the xui directory. On Windows
with MinGW this is `mingw32-make markdown` and the output is
`bin/mingw/xui_markdown.dll`. Run
`python tests/markdown_ctypes_test.py bin/mingw/xui_markdown.dll` to exercise
the same C API from Python. The shared library has no Lua or windowing
dependencies.

### Native popup menus

A secondary click on the xui canvas queues
`{type = 'context_menu', x = ..., y = ...}` with window-relative logical
coordinates. Native child controls retain their own context menus.
`window:popup_menu(items, x, y)` shows a native menu at the given logical
point and waits on the UI thread until it closes. It returns the selected
one-based item index, nil on dismissal, or nil and an error on setup failure.
Each item is a string label, a table with `label` and optional booleans
`enabled` and `checked`, or `false` for a separator. Separators count
toward the returned index.

```lua
if event.type == 'context_menu' then
    local index = window:popup_menu({'Copy', false, {label = 'Pinned', checked = true}},
        event.x, event.y)
end
```

`window:popup_menu_at(items, widget_id[, alignment])` opens the same menu
below a visible widget. The default `"left"` lines up the left edges.
Use `"right"` to line up the right edges, for example
`window:popup_menu_at({"Rename", "Delete"}, "actions", "right")`.
Placement uses the widget's visible bounds. When the menu fits above and
would overflow below the window, it opens above the widget. The operating
system may further adjust placement near screen edges.
A missing, hidden, or fully clipped anchor returns nil and an error.

On Windows and macOS, `select` controls and popup menus use the window background and
tree theme colors for their rows and selection. A select opens above its
field when there is less usable room below and the list would overflow.

On Windows, `mingw32-make embed XNET_ROOT=../core` separately builds libraries for
embedding the native C chat example and its [Lua bridge](examples/lua_chat.c).
A host using the same minilua can
register `luaopen_xui_native_chat` in its main Lua state's
`package.preload.xui_native_chat` to expose `open_chat`.

```text
┌──────────────── Title bar and tabs ────────────────┐
├──────────┬───────────────────────────┬─────────────┤
│ Sidebar  │ Conversation header       │ Inspector   │
│ Search   │ Transcript or welcome     │ Description │
│ History  │                           │ Tree        │
│          │ Composer and send controls│             │
└──────────┴───────────────────────────┴─────────────┘
```

The chat app decides when the sidebar, welcome view and inspector appear.
It fits the conversation between the visible side panels, then centers
and adapts the welcome action row to the available width.
## Lua JSON and layout files

```lua
local xui = require('xui')
local layout = assert(xui.read_layout_file('example.layout.json'))
layout.metadata = layout.metadata or {}
layout.metadata.theme = 'dark'
assert(xui.save_layout_file('example.layout.json', layout))
```

- `xui.read_layout_file(path)` reads a UTF-8 JSON object as a Lua table. Pass
  the path to `window:load_layout_file(path)` to load it into a window.
- `xui.save_layout_file(path, document [, pretty])` validates the layout
  document, then atomically replaces the destination. Pass a Lua table or
  encoded JSON. Tables are pretty-printed by default. JSON strings retain
  their original formatting. Both file APIs use the 1 MiB layout limit.
- `xui.json_decode(text)` and `xui.json_encode(value [, pretty])` work with
  general JSON data. Use `xui.json_null` for an explicit null and
  `xui.json_array()` for an empty array. Decoded empty arrays retain their
  type through re-encoding. Unsigned 64-bit integers above Lua's integer range
  are returned as opaque values that can be passed back to the encoder or
  read as decimal strings with `tostring`.
- File and conversion failures return `nil, message`. Layout saving uses
  the supplied document. Track any window changes you want to persist and
  put them in that document before saving.

## Windows and macOS Lua images and forms

Load these APIs with `require('xui')`. Use the same window for a texture and the
widget or rich text row that displays it.

- `window:create_texture(pixels, width, height [, pitch])` uploads premultiplied
  RGBA8. The pitch defaults to `width * 4` and the string includes all scanlines.
- `window:image_texture(bytes [, max_side])` returns a texture, width and height.
  The longest side defaults to 1024 pixels. Pass zero to keep the original size.
- `xui.read_image_file(path [, max_bytes])` returns the bytes and MIME type for PNG and JPEG
  files. The optional byte limit may lower the 20 MiB ceiling.
- `window:enable_image_paste(edit_id [, capacity])` enables image paste on an attached
  multiline edit. Capacity defaults to 4 and accepts 1–64.
  Call `window:take_image_paste(edit_id)` after `step()` to consume queued PNG
  bytes. An empty queue returns no values and a failed image read returns
  `nil, error`. Ordinary text paste uses the edit control's normal behavior.
- `window:set_background(color)` sets the root background. Pass a table with
  `background`, `text`, `heading`, `outline`, `button`, `button_pressed`, `focus`
  and `field` to `window:set_form_style(style)` to style future forms. Pass
  `nil` to restore automatic styling. Color strings use `#RRGGBB` or
  `#RRGGBBAA`.
- A `window:show_form(form, submit)` text field can set `color_swatch = true`
  and a `reset_value`. The form may supply `preview(values)`, an `apply` button
  label, a `reset` button label, and `preview_on_enter = true`. Preview receives
  the current values without closing the form. Reset repopulates the specified
  fields and runs preview. Return an error string from either callback to show
  it in the dialog. Use either `reset` or `alternate` for the secondary button.

## Image viewing, shortcuts and named themes

An image accepts "fit" with values "stretch" (default), "contain" or "cover".
Contain and cover preserve the aspect ratio and center the texture. Cover
clips overflow to the widget. Set "interactive" to true for wheel zoom around
the cursor and primary-button panning. Replacing the image resets both.
Use `widget:set_image_fit('contain', true)` or xui_window_set_image_fit at runtime.
The image_bounds method returns the destination in window coordinates before
clipping. The bounds method still returns the widget rectangle.

For optional Lua controllers install helpers.lua as xui/helpers.lua on
package.path. The caller owns the window, layout and event loop.

~~~lua
local helpers = require('xui.helpers')
local viewer = helpers.image_viewer(window, {
    panel = window:find('viewer'), picture = window:find('picture'),
    close = window:find('close'), content = window:find('main'),
    action = 'dismiss', insets = {top = 40},
})
assert(viewer:open(texture))
-- Call viewer:layout() after resizing. Route events through viewer:handle(event)
-- before application actions. Bind the close button to dismiss.
~~~

Start with the viewer panel hidden. Make the picture a direct child. Escape
and the close action restore content and focus. For other modal panels call
window:push_shortcuts() before hiding the current controls, then bind local
shortcuts and call window:pop_shortcuts() after showing the old controls.
An optional widget argument selects the focus target on return. Scopes nest.

~~~lua
local themes = helpers.themes(window)
themes:register('default'):register('night', {tree = {background = '#142233'}})
assert(themes:apply('night'))
local result, err = themes:edit({{'tree', 'background', label = 'Background'}})
if result == 'accepted' then
    assert(xui.layout_metadata(path, 'night', window:get_theme()))
end
-- themes:reset('night') restores the registered colors.
~~~

Applying a named theme with a second table argument saves the patch for this
registry. Edits remain in memory until the host saves them. C hosts can use
xui_window_edit_palette with RGB fields, local labels and an update callback.
Preview and cancellation call the callback with save=false. A non-null error
on submission keeps the editor open.

xui.layout_metadata(path, key) reads one entry. Supplying a third argument
atomically replaces that entry in an existing JSON object while preserving
other entries. The operation rewrites formatting. Serialize concurrent writers
in the host. The C equivalents are xui_layout_read_document, xui_layout_metadata
and xui_layout_write_metadata. Free the document with json_doc_free.

Splitter drags, position changes and collapse changes generate a single
`splitter_change` event per step (`XUI_WINDOW_SPLITTER_CHANGE` in C). Read the
updated pane bounds on this event or on resize instead of polling each frame.

### Application paths and window placement

Include xui_app.h and compile xui_app_win32.c (User32, Shell32) or
xui_app_appkit.m (ARC, AppKit) for a standalone launcher without a renderer.
Lua functions executable_dir(), resource_dir(), config_dir(name),
cache_dir(name) and is_bundle() describe the current process. In a hosted
runtime the process may differ from the launcher. Paths are UTF-8 and these
queries create no directories. On macOS resource_dir() uses the application
bundle resources. Call message(title, text, kind) on the main thread with
information, warning, error or confirm. Cancel returns false.

Save window:get_placement() before closing. Pass the table to
window:set_placement(table) after loading the layout. The x, y, width and
height describe the normal outer frame in Windows workspace pixels or AppKit
screen points. The maximized flag represents Windows maximize or AppKit zoom.
Full-screen AppKit windows do not return a placement. Keep records platform-local.
