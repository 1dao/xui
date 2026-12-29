# xui

[简体中文](README.zh-CN.md)

xui is an embeddable desktop UI library with a C API and Lua bindings. It combines JSON layouts, native controls, and GPU-rendered widgets. Applications own the UI thread and event loop, so xui can run as a standalone window or alongside an existing application loop.

| Platform | Available components |
| --- | --- |
| Windows | Win32 windows and native controls, Direct3D 11 rendering, Direct2D and DirectWrite text, C window library, Lua module |
| macOS | AppKit windows and native controls, Metal rendering, Core Text, C window library, Lua module |
| Linux | Portable C widget, layout, and Markdown code |

## Features

- Define resizable interfaces in JSON using edge anchors, row and column flows, scroll panels, splitters, and named theme styles.
- Combine panels, labels, buttons, and rich tree views with native text fields, checkboxes, and selection controls. Native windows also provide shortcuts, popup menus, file dialogs, and clipboard text.
- Compile lightweight Markdown into styled display rows through the C API or the Lua binding. The C parser can also be built as a separate shared library.
- Use the [shared image API](image.h) on Windows and macOS to decode PNG and JPEG files, upload textures, and receive pasted images.

## Build and run the C example

Run the commands from the xui repository root. The C window library and examples build independently of Lua and xnet.

**Windows with MinGW-w64** (GCC, GNU Make, and `windres` on PATH)

```powershell
mingw32-make window window-shared window-example
.\bin\mingw\xui_window_example.exe
mingw32-make test
```

**Windows with MSVC** (Visual Studio or Build Tools with Desktop development with C++)

```powershell
.\build.bat release shared test
.\bin\xui_window_example.exe
```

**macOS** (Xcode command-line tools and a graphical session)

```sh
make window window-shared window-example
./bin/xui_window_example
make test
```

Include [`xui.h`](xui.h) and link the static window library or the shared window library. See the [C integration guide](LAYOUT.md#using-a-native-window-from-c-or-c) for linker flags, output paths, and shared-library usage. On Linux, `make test markdown` runs the portable tests and builds the standalone Markdown shared library.

Open, drive, and destroy each window on the same UI thread. On macOS use the process main thread. Call `xui_window_step(window, 0, ...)` from an existing loop, then drain queued events with `xui_window_poll_event()`. Copy event strings before polling again if you need to keep them. Release owned text returned by the window API with `xui_window_free_text()`.

## Build and run the Lua example

For standard Lua 5.4 or 5.5, use headers and an interpreter from the same Lua build. On Windows, also supply its DLL import library. Adjust the paths below to match your installation.

**Windows with MinGW-w64**

```powershell
mingw32-make lua "LUA_INCLUDE_DIR=C:/path/to/lua/include" "LUA_IMPORT_LIB=C:/path/to/lua/lib/liblua.dll.a"
lua -e "package.cpath = './bin/mingw/system/lua/?.dll;' .. package.cpath" examples/window_standalone.lua
```

**macOS**

```sh
make lua LUA_INCLUDE_DIR=/path/to/lua/include
lua -e "package.cpath = './bin/system/lua/?.so;' .. package.cpath" examples/window_standalone.lua
```

Add `--self-test` after the script path to run its API checks and exit. For the xnet/minilua build, use the headers from the matching xnet2lua checkout and follow the [Lua integration guide](LAYOUT.md#using-xui-from-lua-on-windows-and-macos).

A minimal window looks like this once the module is on `package.cpath`.

```lua
local xui = require('xui')
local window <close> = assert(xui.open{width = 320, height = 180, title = 'Hello xui'})
assert(window:load_layout([[
    {"type":"label","id":"hello","left":16,"top":16,"right":16,"height":30,"text":"Hello, xui!"}
]]))

while not window:should_close() do
    assert(window:step(50))
    while true do
        local event = window:poll_event()
        if not event then break end
        if event.type == 'close' then return end
    end
end
```

`window:step()` processes pending UI work without waiting for new messages. A positive timeout, as in this standalone example, allows it to wait. When combining UI with network or other I/O, let the host coordinate waiting and drain the UI event queue after stepping.

## Documentation and examples

| Resource | Contents |
| --- | --- |
| [Layout and integration guide](LAYOUT.md) | JSON schema, event bindings, native controls, themes, and C and Lua integration |
| [Public C headers](xui.h) | Window API in `xui.h`, widget and renderer API in [`ui.h`](ui.h), JSON layout API in [`layout.h`](layout.h), Markdown API in [`markdown.h`](markdown.h) |
| [C window example](examples/window.c) | Native controls, splitters, theme bindings, and event handling |
| [Standalone Lua example](examples/window_standalone.lua) | Settings form, theme preview, file dialogs, and clipboard |
| [Chat layout example](examples/chat.layout.json) | Larger layout used by the Windows and macOS demos |
