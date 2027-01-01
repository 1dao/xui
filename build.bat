@echo off
setlocal EnableExtensions DisableDelayedExpansion
pushd "%~dp0" || exit /b 1

set "BUILD_MODE=release"
set "RUN_TEST=0"
set "BUILD_LUA=0"
set "BUILD_SHARED=0"
set "CLEAN=0"
set "OBJDIR="

:parse_args
if "%~1"=="" goto build
if /I "%~1"=="help" goto help
if /I "%~1"=="debug" (
    set "BUILD_MODE=debug"
) else if /I "%~1"=="release" (
    set "BUILD_MODE=release"
) else if /I "%~1"=="test" (
    set "RUN_TEST=1"
) else if /I "%~1"=="lua" (
    set "BUILD_LUA=1"
) else if /I "%~1"=="shared" (
    set "BUILD_SHARED=1"
) else if /I "%~1"=="clean" (
    set "CLEAN=1"
) else (
    echo [ERROR] Unknown option: "%~1"
    popd
    exit /b 1
)
shift
goto parse_args

:help
echo Usage: build.bat [debug^|release] [test] [lua] [shared]
echo        Set XNET_ROOT to a built xnet2lua checkout when building lua.
echo        build.bat clean
popd
exit /b 0

:build
if "%CLEAN%"=="1" goto clean
if /I "%VSCMD_ARG_TGT_ARCH%"=="x64" goto have_msvc

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" set "VSWHERE=%ProgramFiles%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo [ERROR] Install Visual Studio or Build Tools with Desktop development with C++.
    goto failed
)

set "VCVARS="
for /f "usebackq delims=" %%V in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -find VC\Auxiliary\Build\vcvarsall.bat`) do set "VCVARS=%%V"
if not defined VCVARS (
    echo [ERROR] MSVC x64 tools were not found.
    goto failed
)
call "%VCVARS%" x64
if errorlevel 1 goto failed

:have_msvc
set "OBJDIR=.obj-msvc\%BUILD_MODE%"
set "SUFFIX="
set "FLAGS=/O2 /MD /DNDEBUG"
set "DEBUG_LINK="
if /I "%BUILD_MODE%"=="debug" (
    set "SUFFIX=_debug"
    set "FLAGS=/Od /Z7 /MDd /DDEBUG"
    set "DEBUG_LINK=/DEBUG /PDB:bin\xui_demo_debug.pdb"
)
set "COMMON=/nologo /std:c11 /utf-8 /W3 /I. /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DWINVER=0x0A00 /D_WIN32_WINNT=0x0A00"

if not exist "%OBJDIR%\" mkdir "%OBJDIR%" || goto failed
if not exist "bin\" mkdir "bin" || goto failed

echo [INFO] Building xui with MSVC x64 (%BUILD_MODE%)...
cl /nologo /std:c11 /utf-8 /W3 /I. %FLAGS% /c ui.c /Fo"%OBJDIR%\ui.obj" || goto failed
cl /nologo /std:c11 /utf-8 /W3 /I. %FLAGS% /c ui_tree.c /Fo"%OBJDIR%\ui_tree.obj" || goto failed
cl /nologo /std:c11 /utf-8 /W3 /I. %FLAGS% /c utils.c /Fo"%OBJDIR%\utils.obj" || goto failed
cl /nologo /std:c11 /utf-8 /W3 /I. %FLAGS% /c markdown.c /Fo"%OBJDIR%\markdown.obj" || goto failed
cl /nologo /std:c11 /utf-8 /W3 /I. %FLAGS% /c layout.c /Fo"%OBJDIR%\layout.obj" || goto failed
cl /nologo /std:c11 /utf-8 /W3 /I. %FLAGS% /c json.c /Fo"%OBJDIR%\json.obj" || goto failed
cl /nologo /std:c11 /utf-8 /W3 /I. %FLAGS% /c examples\chat_view.c /Fo"%OBJDIR%\chat_view.obj" || goto failed
cl /nologo /std:c11 /utf-8 /W3 /I. %FLAGS% /c examples\chat_session.c /Fo"%OBJDIR%\chat_session.obj" || goto failed
cl /nologo /std:c11 /utf-8 /W3 /I. %FLAGS% /c examples\chat_protocol.c /Fo"%OBJDIR%\chat_protocol.obj" || goto failed
cl /nologo /std:c11 /utf-8 /W3 /I. %FLAGS% /c examples\chat_history.c /Fo"%OBJDIR%\chat_history.obj" || goto failed
cl /nologo /std:c11 /utf-8 /W3 /I. /DWIN32_LEAN_AND_MEAN /DWINVER=0x0A00 /D_WIN32_WINNT=0x0A00 %FLAGS% /c win32_input.c /Fo"%OBJDIR%\win32_input.obj" || goto failed
cl /nologo /std:c11 /utf-8 /W3 /I. /DWIN32_LEAN_AND_MEAN /DWINVER=0x0A00 /D_WIN32_WINNT=0x0A00 %FLAGS% /c win32.c /Fo"%OBJDIR%\win32.obj" || goto failed
cl /nologo /std:c11 /utf-8 /W3 /I. /DWIN32_LEAN_AND_MEAN /DWINVER=0x0A00 /D_WIN32_WINNT=0x0A00 %FLAGS% /c d3d11_renderer.c /Fo"%OBJDIR%\d3d11_renderer.obj" || goto failed
cl /nologo /std:c11 /utf-8 /W3 /I. /DWIN32_LEAN_AND_MEAN /DWINVER=0x0A00 /D_WIN32_WINNT=0x0A00 %FLAGS% /c d3d11_sdk.c /Fo"%OBJDIR%\d3d11_sdk.obj" || goto failed
cl %COMMON% %FLAGS% /c examples\win32_tests.c /Fo"%OBJDIR%\win32_tests.obj" || goto failed
cl /nologo /std:c11 /utf-8 /W3 /I. /DWIN32_LEAN_AND_MEAN /DWINVER=0x0A00 /D_WIN32_WINNT=0x0A00 %FLAGS% /c examples\win32_host.c /Fo"%OBJDIR%\win32_host.obj" || goto failed
cl /nologo /std:c11 /utf-8 /W3 /I. /DWIN32_LEAN_AND_MEAN /DWINVER=0x0A00 /D_WIN32_WINNT=0x0A00 %FLAGS% /c examples\win32_controls.c /Fo"%OBJDIR%\win32_controls.obj" || goto failed
cl /nologo /std:c11 /utf-8 /W3 /I. /DWIN32_LEAN_AND_MEAN /DWINVER=0x0A00 /D_WIN32_WINNT=0x0A00 %FLAGS% /c examples\win32_settings.c /Fo"%OBJDIR%\win32_settings.obj" || goto failed
cl /nologo /std:c11 /utf-8 /W3 /I. /DWIN32_LEAN_AND_MEAN /DWINVER=0x0A00 /D_WIN32_WINNT=0x0A00 %FLAGS% /c examples\win32_workspace.c /Fo"%OBJDIR%\win32_workspace.obj" || goto failed
cl /nologo /std:c11 /utf-8 /W3 /I. /DWIN32_LEAN_AND_MEAN /DWINVER=0x0A00 /D_WIN32_WINNT=0x0A00 %FLAGS% /c examples\workspace_directory.c /Fo"%OBJDIR%\workspace_directory.obj" || goto failed
cl /nologo /std:c11 /utf-8 /W3 /I. /DWIN32_LEAN_AND_MEAN /DWINVER=0x0A00 /D_WIN32_WINNT=0x0A00 %FLAGS% /c examples\win32_inspector.c /Fo"%OBJDIR%\win32_inspector.obj" || goto failed
lib /nologo /OUT:"bin\xui%SUFFIX%.lib" "%OBJDIR%\ui.obj" "%OBJDIR%\ui_tree.obj" "%OBJDIR%\utils.obj" "%OBJDIR%\markdown.obj" || goto failed
lib /nologo /OUT:"bin\xui_layout%SUFFIX%.lib" "%OBJDIR%\layout.obj" "%OBJDIR%\json.obj" || goto failed
lib /nologo /OUT:"bin\xui_d3d11%SUFFIX%.lib" "%OBJDIR%\d3d11_renderer.obj" "%OBJDIR%\d3d11_sdk.obj" || goto failed
lib /nologo /OUT:"bin\xui_win32%SUFFIX%.lib" "%OBJDIR%\win32_input.obj" "%OBJDIR%\win32.obj" || goto failed
set CHAT_OBJECTS="%OBJDIR%\chat_view.obj" "%OBJDIR%\chat_session.obj" "%OBJDIR%\chat_protocol.obj" "%OBJDIR%\chat_history.obj"
set WIN32_LIBS=d3d11.lib dxgi.lib d2d1.lib dwrite.lib user32.lib shell32.lib ole32.lib uuid.lib gdi32.lib comctl32.lib dwmapi.lib advapi32.lib winhttp.lib
cl %COMMON% %FLAGS% /c xui.c /Fo"%OBJDIR%\xui.obj" || goto failed
cl %COMMON% %FLAGS% /c xui_app_win32.c /Fo"%OBJDIR%\xui_app_win32.obj" || goto failed
cl %COMMON% %FLAGS% /c xui_host_win32.c /Fo"%OBJDIR%\xui_host_win32.obj" || goto failed
cl %COMMON% %FLAGS% /c image_win32.c /Fo"%OBJDIR%\image_win32.obj" || goto failed
lib /nologo /OUT:"bin\xui_window%SUFFIX%.lib" "%OBJDIR%\xui.obj" "%OBJDIR%\xui_app_win32.obj" "%OBJDIR%\xui_host_win32.obj" "%OBJDIR%\image_win32.obj" "bin\xui_win32%SUFFIX%.lib" "bin\xui_d3d11%SUFFIX%.lib" "bin\xui_layout%SUFFIX%.lib" "bin\xui%SUFFIX%.lib" || goto failed
if "%BUILD_SHARED%"=="1" (
    rc /nologo /d XUI_MANIFEST_ID=2 /i examples /fo "%OBJDIR%\dll_manifest.res" examples\win32_manifest.rc || goto failed
    link /nologo /DLL /MACHINE:X64 /MANIFEST:NO /INCREMENTAL:NO /DEF:xui_window.def /OUT:"bin\xui_window%SUFFIX%.dll" /IMPLIB:"bin\xui_window_import%SUFFIX%.lib" "%OBJDIR%\dll_manifest.res" "bin\xui_window%SUFFIX%.lib" %WIN32_LIBS% windowscodecs.lib || goto failed
)
if "%BUILD_LUA%"=="1" (
    if not exist "%XNET_ROOT%\bin\xnet.lib" (
        echo [ERROR] Set XNET_ROOT to the built xnet2lua checkout with the Lua import library.
        goto failed
    )
    cl /nologo /std:c11 /utf-8 /W3 /I. /DWIN32_LEAN_AND_MEAN /DWINVER=0x0A00 /D_WIN32_WINNT=0x0A00 %FLAGS% /I"%XNET_ROOT%\3rd" /c xlua\lua_xui.c /Fo"%OBJDIR%\lua_xui.obj" || goto failed
    cl /nologo /std:c11 /utf-8 /W3 /I. /DWIN32_LEAN_AND_MEAN /DWINVER=0x0A00 /D_WIN32_WINNT=0x0A00 %FLAGS% /I"%XNET_ROOT%\3rd" /c xlua\lua_xui_markdown.c /Fo"%OBJDIR%\lua_xui_markdown.obj" || goto failed
    if not exist "bin\lua%SUFFIX%\" mkdir "bin\lua%SUFFIX%" || goto failed
    link /nologo /DLL /INCREMENTAL:NO /OUT:"bin\lua%SUFFIX%\xui.dll" "%OBJDIR%\lua_xui.obj" "%OBJDIR%\lua_xui_markdown.obj" "bin\xui_window%SUFFIX%.lib" "%XNET_ROOT%\bin\xnet.lib" %WIN32_LIBS% windowscodecs.lib || goto failed
)
link /nologo /SUBSYSTEM:WINDOWS /INCREMENTAL:NO %DEBUG_LINK% /OUT:"bin\xui_demo%SUFFIX%.exe" "%OBJDIR%\win32_tests.obj" "%OBJDIR%\win32_host.obj" "%OBJDIR%\win32_controls.obj" "%OBJDIR%\win32_settings.obj" "%OBJDIR%\win32_workspace.obj" "%OBJDIR%\workspace_directory.obj" "%OBJDIR%\win32_inspector.obj" %CHAT_OBJECTS% "bin\xui_win32%SUFFIX%.lib" "bin\xui_d3d11%SUFFIX%.lib" "bin\xui_layout%SUFFIX%.lib" "bin\xui%SUFFIX%.lib" %WIN32_LIBS% || goto failed
copy /Y "examples\chat.layout.json" "bin\chat.layout.json" >nul || goto failed

echo [INFO] Output: %CD%\bin\xui_demo%SUFFIX%.exe
if "%RUN_TEST%"=="1" (
    cl %COMMON% %FLAGS% /c examples\window.c /Fo"%OBJDIR%\window_example.obj" || goto failed
    link /nologo /INCREMENTAL:NO /OUT:"bin\xui_window_example%SUFFIX%.exe" "%OBJDIR%\window_example.obj" "bin\xui_window%SUFFIX%.lib" %WIN32_LIBS% windowscodecs.lib || goto failed
    "bin\xui_window_example%SUFFIX%.exe" --self-test || goto failed
    cl /nologo /std:c11 /utf-8 /W3 /I. %FLAGS% /c tests\ui_c_test.c /Fo"%OBJDIR%\ui_c_test.obj" || goto failed
    link /nologo /INCREMENTAL:NO /OUT:"%OBJDIR%\xui_c_test.exe" "%OBJDIR%\ui_c_test.obj" "%OBJDIR%\workspace_directory.obj" "bin\xui_layout%SUFFIX%.lib" "bin\xui%SUFFIX%.lib" || goto failed
    "%OBJDIR%\xui_c_test.exe" || goto failed
    cl /nologo /std:c11 /utf-8 /W3 /I. /Iexamples %FLAGS% /c tests\chat_session_test.c /Fo"%OBJDIR%\chat_session_test.obj" || goto failed
    link /nologo /INCREMENTAL:NO /OUT:"%OBJDIR%\xui_chat_test.exe" "%OBJDIR%\chat_session_test.obj" %CHAT_OBJECTS% "bin\xui_layout%SUFFIX%.lib" "bin\xui%SUFFIX%.lib" || goto failed
    "%OBJDIR%\xui_chat_test.exe" || goto failed
    cl /nologo /std:c11 /utf-8 /W3 /I. %FLAGS% /c tests\d3d11_c_test.c /Fo"%OBJDIR%\d3d11_c_test.obj" || goto failed
    link /nologo /INCREMENTAL:NO /OUT:"%OBJDIR%\xui_d3d11_c_test.exe" "%OBJDIR%\d3d11_c_test.obj" "bin\xui_d3d11%SUFFIX%.lib" "bin\xui%SUFFIX%.lib" d3d11.lib dxgi.lib d2d1.lib dwrite.lib user32.lib || goto failed
    "%OBJDIR%\xui_d3d11_c_test.exe" || goto failed
    "bin\xui_demo%SUFFIX%.exe" --self-test
    if errorlevel 1 goto failed
)
call :clean_objects "%OBJDIR%"
popd
exit /b 0

:clean
call :clean_objects .obj-msvc\release
call :clean_objects .obj-msvc\debug
for %%F in (xui.lib xui_layout.lib xui_d3d11.lib xui_win32.lib xui_window.lib xui_window.dll xui_window_import.lib xui_window_import.exp xui_window_example.exe xui_demo.exe xui_debug.lib xui_layout_debug.lib xui_d3d11_debug.lib xui_win32_debug.lib xui_window_debug.lib xui_window_debug.dll xui_window_import_debug.lib xui_window_import_debug.exp xui_window_example_debug.exe xui_demo_debug.exe xui_demo_debug.pdb chat.layout.json) do (
    if exist "bin\%%F" del /q "bin\%%F" || goto failed
)
if exist "bin\" rd "bin" 2>nul
popd
exit /b 0

:clean_objects
if exist "%~1\" (
    for %%F in (ui.obj ui_tree.obj utils.obj markdown.obj layout.obj json.obj chat_view.obj chat_session.obj chat_protocol.obj chat_history.obj d3d11_renderer.obj d3d11_sdk.obj win32_tests.obj win32_host.obj win32_controls.obj win32_settings.obj win32_workspace.obj workspace_directory.obj win32_inspector.obj win32_input.obj win32.obj xui.obj xui_host_win32.obj image_win32.obj dll_manifest.res window_example.obj lua_xui.obj lua_xui_markdown.obj lua_xui_win32.obj lua_chat.obj ui_c_test.obj xui_c_test.exe chat_session_test.obj xui_chat_test.exe d3d11_c_test.obj xui_d3d11_c_test.exe) do if exist "%~1\%%F" del /q "%~1\%%F"
    rd "%~1" 2>nul
)
if exist ".obj-msvc\" rd ".obj-msvc" 2>nul
exit /b 0

:failed
if defined OBJDIR call :clean_objects "%OBJDIR%"
echo [ERROR] xui build or test failed.
popd
exit /b 1
