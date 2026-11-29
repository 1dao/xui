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
  `text`, `size`, `align` (`leading` or `center`) and `color`.
  `button` accepts `text` and `radius`. `tree` accepts `folders` and
  `radius`. A `slot` reserves a rectangle for a control supplied by the
  host, such as a Win32 edit field. Fill in tree rows and `image` textures
  through the C API.
  Colors use `#RRGGBB` or `#RRGGBBAA`. A panel without a color is
  transparent. Buttons and trees use the UI theme.
- Resize the root with `xui_resize` or size a panel with `xui_set_bounds`.
  Its anchored children update automatically. Direct bounds replace that
  widget's own layout rules. Use `xui_set_visible` to hide a subtree while
  keeping its anchors. For native host controls, `xui_get_visible_bounds`
  returns the clipped logical window rectangle.
- An invalid layout leaves existing widgets intact. The loader accepts up
  to 1 MiB, 4,096 widgets and 64 levels of widgets. IDs may use up to 128
  UTF-8 bytes. The optional library uses the vendored MIT-licensed yyjson
  0.12.0 reader.

The Windows chat example loads `chat.layout.json` beside
`xui_demo.exe`. Both build entry points copy it from
[`examples/chat.layout.json`](examples/chat.layout.json).
Keep the resource and executable together when moving the demo. Edits to
the packaged resource take effect the next time the chat window opens.

## Placing native controls

After layout changes, call `xui_win32_sync_slot` from `win32.h` or
`xui_appkit_sync_slot` from `appkit.h` with the slot ID and its
native child control. The helpers use the clipped slot rectangle and hide
the control when the slot is hidden or fully clipped. Win32 callers pass
the host's current DPI. AppKit uses points in the parent view's coordinate
system. The caller creates and owns the native controls.

For custom geometry such as a Win32 combo box with a separate drop-down
height, read the slot bounds and use the platform's `place_control` helper
with the adjusted rectangle.

Native consumers include `win32.h` for Win32 helpers and modal forms, or
`win32.hpp` for optional C++ adapters. Include `d3d11_renderer.h` for swap chains and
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

## Using xui from Lua on Windows

Set `XNET_ROOT` to a Windows xnet2lua checkout built with the embedded Lua
API exports, then run `build.bat release lua`. This creates `bin/lua/xui.dll`.
Use the `xnet.exe` that supplied `bin/xnet.lib` to load the module so native
calls use its Lua runtime. Run `examples/window.lua` from the xui root for
a complete example.

Call `xui.open(width, height, title)` on the thread that will drive the
window. Load a JSON layout with `window:load_layout(json)`, call
`window:step()` each tick, and drain `window:poll_event()` until it returns
nil. Click and selection events include `type`, `action`, and `widget`.
Selections also include `node_id` and `node_label`. Use
`window:set_text(id, text)` with the layout's string ID and check
`window:should_close()` before shutting down. `window:close()` releases
the native window and may be called more than once. Open, layout, and
rendering errors return `nil` and an error string.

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
