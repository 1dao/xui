# xui

[English](README.md)

xui 是一个可嵌入的桌面 UI 库，提供 C API 和 Lua 绑定。它将 JSON 布局、原生控件和 GPU 渲染控件组合在同一窗口中。应用自行管理 UI 线程和事件循环，可以独立运行 xui 窗口，也可以将它接入已有的应用循环。

| 平台 | 可用组件 |
| --- | --- |
| Windows | Win32 窗口和原生控件、Direct3D 11 渲染、Direct2D 和 DirectWrite 文本、C 窗口库、Lua 模块 |
| macOS | AppKit 窗口和原生控件、Metal 渲染、Core Text、C 窗口库、Lua 模块 |
| Linux | 可移植的 C 控件、布局和 Markdown 代码 |

## 功能

- 使用 JSON 定义可随窗口调整大小的界面，支持边缘锚点、行列布局、滚动面板、分割条和命名主题样式。
- 在同一窗口中组合面板、标签、按钮、富文本树视图，以及原生输入框、复选框和下拉选择框。窗口还提供快捷键、弹出菜单、文件对话框和剪贴板文本 API。
- 通过 C API 或 Lua 绑定将轻量 Markdown 转换为带样式的显示行。C 解析器也可以单独构建为动态库。
- Windows 和 macOS 共用的[图像 API](image.h) 支持解码 PNG 和 JPEG、上传纹理，以及接收粘贴的图片。

## 构建并运行 C 示例

在 xui 仓库根目录执行以下命令。C 窗口库和示例可独立于 Lua 和 xnet 构建。

**Windows · MinGW-w64**（将 GCC、GNU Make 和 `windres` 加入 PATH）

```powershell
mingw32-make window window-shared window-example
.\bin\mingw\xui_window_example.exe
mingw32-make test
```

**Windows · MSVC**（安装 Visual Studio 或 Build Tools 的「使用 C++ 的桌面开发」工作负载）

```powershell
.\build.bat release shared test
.\bin\xui_window_example.exe
```

**macOS**（需要 Xcode 命令行工具和图形会话）

```sh
make window window-shared window-example
./bin/xui_window_example
make test
```

在应用中包含 [`xui.h`](xui.h)，并链接窗口静态库或动态库。链接参数、产物路径和动态库用法见 [C 接入指南](LAYOUT.md#using-a-native-window-from-c-or-c)。Linux 上可运行 `make test markdown`，执行可移植测试并构建独立的 Markdown 动态库。

在同一个 UI 线程创建、驱动和销毁窗口。macOS 要求使用进程主线程。在已有循环中调用 `xui_window_step(window, 0, ...)`，再用 `xui_window_poll_event()` 逐条取完队列中的事件。需要保留的事件字符串应在下一次取事件前复制。窗口 API 返回的需自行释放的文本应交给 `xui_window_free_text()`。

## 构建并运行 Lua 示例

使用标准 Lua 5.4 或 5.5 时，头文件和解释器应来自同一 Lua 构建。Windows 还需提供对应 DLL 的导入库。按实际安装位置替换以下路径。

**Windows · MinGW-w64**

```powershell
mingw32-make lua "LUA_INCLUDE_DIR=C:/path/to/lua/include" "LUA_IMPORT_LIB=C:/path/to/lua/lib/liblua.dll.a"
lua -e "package.cpath = './bin/mingw/system/lua/?.dll;' .. package.cpath" examples/window_standalone.lua
```

**macOS**

```sh
make lua LUA_INCLUDE_DIR=/path/to/lua/include
lua -e "package.cpath = './bin/system/lua/?.so;' .. package.cpath" examples/window_standalone.lua
```

在脚本路径后加上 `--self-test`，可以运行 API 自测并退出。构建 xnet/minilua 版本时，请使用对应 xnet2lua 源码的头文件，具体命令见 [Lua 接入指南](LAYOUT.md#using-xui-from-lua-on-windows-and-macos)。

将模块目录加入 `package.cpath` 后，可以用下面的代码创建一个最小窗口。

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

`window:step()` 处理待办的 UI 工作，调用会立即继续执行，无需等待新消息。独立窗口可以像示例一样传入正数超时来等待消息。需要同时处理网络或其他 I/O 时，由宿主统一协调等待，每次推进 UI 后取完事件队列。

## 文档和示例

| 资源 | 内容 |
| --- | --- |
| [布局和接入指南](LAYOUT.md) | JSON 布局规则、事件绑定、原生控件、主题，以及 C 和 Lua 接入 |
| [公开 C 头文件](xui.h) | `xui.h` 提供窗口 API，[`ui.h`](ui.h) 提供控件和渲染 API，[`layout.h`](layout.h) 提供 JSON 布局 API，[`markdown.h`](markdown.h) 提供 Markdown API |
| [C 窗口示例](examples/window.c) | 原生控件、分割条、主题绑定和事件处理 |
| [独立 Lua 示例](examples/window_standalone.lua) | 设置窗口、主题预览、文件对话框和剪贴板 |
| [聊天布局示例](examples/chat.layout.json) | Windows 和 macOS 演示程序使用的较完整布局 |
