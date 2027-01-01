.DEFAULT_GOAL := all
.DELETE_ON_ERROR:

AR ?= ar
ifeq ($(origin CC),default)
    CC := gcc
endif
BUILD_MODE ?= release

ifeq ($(BUILD_MODE),debug)
    MODE_FLAGS := -O0 -g -DDEBUG
    SUFFIX := _debug
else ifeq ($(BUILD_MODE),release)
    MODE_FLAGS := -O2 -DNDEBUG
else
    $(error Unsupported BUILD_MODE '$(BUILD_MODE)'; expected debug or release)
endif

WARNINGS := -Wall -Wextra
INCLUDES := -I.
PLATFORM := native
BIN_DIR := bin

ifeq ($(OS),Windows_NT)
    WINDRES ?= windres
    SHELL := cmd.exe
    .SHELLFLAGS := /d /c
    PLATFORM := mingw
    BIN_DIR := bin/mingw
    WINDOWS_FLAGS := -DWIN32_LEAN_AND_MEAN -DNOMINMAX -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00
    WINDOWS_LIBS := -ld3d11 -ldxgi -ld2d1 -ldwrite -luser32 -lshell32 -lgdi32
    mkdir_if_needed = if not exist "$(subst /,\,$(1))\" mkdir "$(subst /,\,$(1))"
    remove_files = $(if $(wildcard $(1)),del /q $(foreach file,$(wildcard $(1)),"$(subst /,\,$(file))"))
    remove_empty_dir = if exist "$(subst /,\,$(1))\" rd "$(subst /,\,$(1))" 2>nul || exit /b 0
    copy_file = copy /Y "$(subst /,\,$(1))" "$(subst /,\,$(2))" >nul
else
    ifeq ($(shell uname -s),Darwin)
        PLATFORM := macos
    endif
    mkdir_if_needed = mkdir -p "$(1)"
    remove_files = rm -f $(1)
    remove_empty_dir = rmdir "$(1)" 2>/dev/null || true
    copy_file = cp "$(1)" "$(2)"
endif

OBJ_DIR := obj/$(PLATFORM)-$(BUILD_MODE)
ifneq ($(strip $(LUA_INCLUDE_DIR)),)
    BIN_DIR := $(BIN_DIR)/system
    OBJ_DIR := $(OBJ_DIR)-system
    LUA_HEADERS := -DXUI_USE_SYSTEM_LUA -I"$(LUA_INCLUDE_DIR)"
else
    LUA_HEADERS := -I"$(XNET_ROOT)/3rd"
endif
LUA_OBJ_DIR := $(OBJ_DIR)/xlua
CORE_LIB := $(BIN_DIR)/libxui$(SUFFIX).a
LAYOUT_LIB := $(BIN_DIR)/libxui_layout$(SUFFIX).a
LAYOUT_OBJECTS := $(OBJ_DIR)/layout.o $(OBJ_DIR)/json.o
TARGETS := $(CORE_LIB) $(LAYOUT_LIB)
CORE_OBJECTS := $(OBJ_DIR)/ui_c.o $(OBJ_DIR)/ui_tree.o $(OBJ_DIR)/utils.o $(OBJ_DIR)/markdown.o
OBJECTS := $(CORE_OBJECTS) $(LAYOUT_OBJECTS)
C_TEST := $(BIN_DIR)/xui_c_test$(SUFFIX)
CHAT_TEST := $(BIN_DIR)/xui_chat_test$(SUFFIX)
CHAT_LAYOUT_ASSET := $(BIN_DIR)/chat.layout.json
CHAT_OBJECTS := $(OBJ_DIR)/chat_view.o $(OBJ_DIR)/chat_session.o $(OBJ_DIR)/chat_protocol.o $(OBJ_DIR)/chat_history.o
WORKSPACE_OBJECT := $(OBJ_DIR)/workspace_directory.o
OBJECTS += $(CHAT_OBJECTS) $(WORKSPACE_OBJECT)

MARKDOWN_EXT := so
MARKDOWN_LINK := -shared -fPIC -fvisibility=hidden
ifeq ($(OS),Windows_NT)
    MARKDOWN_EXT := dll
    MARKDOWN_LINK := -shared
    RENDER_LIB := $(BIN_DIR)/libxui_d3d11$(SUFFIX).a
    WIN32_LIB := $(BIN_DIR)/libxui_win32$(SUFFIX).a
    WIN32_OBJECTS := $(OBJ_DIR)/win32_input.o $(OBJ_DIR)/win32.o
    DEMO := $(BIN_DIR)/xui_demo$(SUFFIX).exe
    TARGETS += $(RENDER_LIB) $(WIN32_LIB) $(DEMO) $(CHAT_LAYOUT_ASSET)
    DEMO_WIN32_OBJECTS := $(OBJ_DIR)/win32_tests.o $(OBJ_DIR)/win32_host.o $(OBJ_DIR)/win32_controls.o $(OBJ_DIR)/win32_inspector.o $(OBJ_DIR)/win32_settings.o $(OBJ_DIR)/win32_workspace.o
    DEMO_WIN32_RESOURCE := $(OBJ_DIR)/win32_manifest.o
    EMBED_LIB := $(BIN_DIR)/libxui_embed$(SUFFIX).a
    LUA_MODULE := $(BIN_DIR)/lua$(SUFFIX)/xui.dll
    LUA_OBJECTS := $(LUA_OBJ_DIR)/lua_xui.o $(LUA_OBJ_DIR)/lua_xui_markdown.o
    EMBED_MARKDOWN := $(LUA_OBJ_DIR)/lua_xui_markdown_static.o
    WINDOW_LIB := $(BIN_DIR)/libxui_window$(SUFFIX).a
    WINDOW_SHARED := $(BIN_DIR)/xui_window$(SUFFIX).dll
    WINDOW_IMPORT := $(BIN_DIR)/libxui_window_import$(SUFFIX).a
    WINDOW_EXAMPLE := $(BIN_DIR)/xui_window_example$(SUFFIX).exe
    WINDOW_OBJECTS := $(OBJ_DIR)/xui.o $(OBJ_DIR)/xui_app_win32.o $(OBJ_DIR)/xui_host_win32.o $(OBJ_DIR)/image_win32.o $(CORE_OBJECTS) $(LAYOUT_OBJECTS) $(WIN32_OBJECTS) $(OBJ_DIR)/d3d11_renderer.o $(OBJ_DIR)/d3d11_sdk_c.o
    DLL_WIN32_RESOURCE := $(OBJ_DIR)/dll_manifest.o
    OBJECTS += $(OBJ_DIR)/d3d11_renderer.o $(OBJ_DIR)/d3d11_sdk_c.o $(DEMO_WIN32_OBJECTS) $(DEMO_WIN32_RESOURCE) $(WIN32_OBJECTS)
    OBJECTS += $(OBJ_DIR)/lua_chat.o $(LUA_OBJECTS) $(DLL_WIN32_RESOURCE) $(EMBED_MARKDOWN)
    C_TEST := $(C_TEST).exe
    CHAT_TEST := $(CHAT_TEST).exe
    D3D_TEST := $(BIN_DIR)/xui_d3d11_c_test$(SUFFIX).exe
    OBJECTS += $(OBJ_DIR)/d3d11_c_test.o
endif

ifeq ($(PLATFORM),macos)
    MARKDOWN_EXT := dylib
    MARKDOWN_LINK := -dynamiclib -fPIC -fvisibility=hidden
    METAL_LIB := $(BIN_DIR)/libxui_metal$(SUFFIX).a
    APPKIT_LIB := $(BIN_DIR)/libxui_appkit$(SUFFIX).a
    APPKIT_TEST := $(BIN_DIR)/xui_appkit_test$(SUFFIX)
    METAL_TEST := $(BIN_DIR)/xui_metal_test$(SUFFIX)
    METAL_LIBS := -framework Foundation -framework CoreGraphics -framework CoreText -framework Metal
    DEMO := $(BIN_DIR)/xui_demo$(SUFFIX)
    LUA_MODULE := $(BIN_DIR)/lua$(SUFFIX)/xui.so
    EMBED_LIB := $(BIN_DIR)/libxui_embed$(SUFFIX).a
    LUA_OBJECTS := $(LUA_OBJ_DIR)/lua_xui.o $(LUA_OBJ_DIR)/lua_xui_markdown.o
    WINDOW_LIB := $(BIN_DIR)/libxui_window$(SUFFIX).a
    WINDOW_SHARED := $(BIN_DIR)/xui_window$(SUFFIX).dylib
    WINDOW_EXPORTS := $(OBJ_DIR)/window_exports.txt
    WINDOW_EXAMPLE := $(BIN_DIR)/xui_window_example$(SUFFIX)
    WINDOW_OBJECTS := $(OBJ_DIR)/xui.o $(OBJ_DIR)/xui_app_appkit.o $(OBJ_DIR)/xui_host_appkit.o $(OBJ_DIR)/image_appkit.o $(CORE_OBJECTS) $(LAYOUT_OBJECTS) $(OBJ_DIR)/appkit.o $(OBJ_DIR)/metal_renderer.o
    TARGETS += $(METAL_LIB) $(APPKIT_LIB) $(DEMO) $(CHAT_LAYOUT_ASSET)
    OBJECTS += $(OBJ_DIR)/metal_renderer.o $(OBJ_DIR)/metal_renderer_test.o $(OBJ_DIR)/appkit.o $(OBJ_DIR)/macos.o $(OBJ_DIR)/macos_settings.o $(LUA_OBJECTS)
endif

MARKDOWN_MODULE := $(BIN_DIR)/xui_markdown$(SUFFIX).$(MARKDOWN_EXT)
.PHONY: markdown
markdown: $(MARKDOWN_MODULE)

$(MARKDOWN_MODULE): markdown.c markdown.h markdown_internal.h Makefile | $(BIN_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) -std=c11 -DXUI_MARKDOWN_BUILD_DLL $(MARKDOWN_LINK) $(LDFLAGS) -o $@ $< $(LDLIBS)

ifneq ($(WINDOW_LIB),)
TARGETS += $(WINDOW_LIB)
OBJECTS += $(filter-out $(OBJECTS),$(WINDOW_OBJECTS))
.PHONY: window window-shared window-example
window: $(WINDOW_LIB)
window-shared: $(WINDOW_SHARED)
window-example: $(WINDOW_EXAMPLE)

$(OBJ_DIR)/xui.o: xui.c Makefile | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(INCLUDES) -std=c11 -MMD -MP -c $< -o $@

$(WINDOW_LIB): $(WINDOW_OBJECTS) | $(BIN_DIR)
	$(call remove_files,$@)
	$(AR) rcs $@ $^
endif

.PHONY: all test clean

all: $(TARGETS)

$(OBJ_DIR) $(BIN_DIR):
	$(call mkdir_if_needed,$@)

$(LUA_OBJ_DIR): | $(OBJ_DIR)
	$(call mkdir_if_needed,$@)

$(OBJ_DIR)/ui_c.o: ui.c Makefile | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(INCLUDES) -std=c11 -MMD -MP -c $< -o $@

$(OBJ_DIR)/ui_tree.o: ui_tree.c Makefile | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(INCLUDES) -std=c11 -MMD -MP -c $< -o $@

$(OBJ_DIR)/utils.o: utils.c Makefile | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(WINDOWS_FLAGS) $(INCLUDES) -std=c11 -MMD -MP -c $< -o $@

$(OBJ_DIR)/markdown.o: markdown.c Makefile | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(INCLUDES) -std=c11 -MMD -MP -c $< -o $@

$(CORE_LIB): $(CORE_OBJECTS) | $(BIN_DIR)
	$(call remove_files,$@)
	$(AR) rcs $@ $^

$(OBJ_DIR)/layout.o: layout.c Makefile | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(INCLUDES) -std=c11 -MMD -MP -c $< -o $@

$(OBJ_DIR)/json.o: json.c Makefile | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(INCLUDES) -std=c11 -MMD -MP -c $< -o $@

$(LAYOUT_LIB): $(LAYOUT_OBJECTS) | $(BIN_DIR)
	$(call remove_files,$@)
	$(AR) rcs $@ $^

$(C_TEST): tests/ui_c_test.c $(WORKSPACE_OBJECT) $(LAYOUT_LIB) $(CORE_LIB) ui.h layout.h Makefile
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(INCLUDES) -std=c11 $(LDFLAGS) -o $@ $< $(WORKSPACE_OBJECT) $(LAYOUT_LIB) $(CORE_LIB) -lm $(LDLIBS)

$(CHAT_OBJECTS) $(WORKSPACE_OBJECT): $(OBJ_DIR)/%.o: examples/%.c Makefile | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(INCLUDES) -std=c11 -MMD -MP -c $< -o $@

$(CHAT_TEST): tests/chat_session_test.c $(CHAT_OBJECTS) $(LAYOUT_LIB) $(CORE_LIB) examples/chat_history.h Makefile
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(INCLUDES) -Iexamples -std=c11 $(LDFLAGS) -o $@ $< $(CHAT_OBJECTS) $(LAYOUT_LIB) $(CORE_LIB) -lm $(LDLIBS)

$(CHAT_LAYOUT_ASSET): examples/chat.layout.json | $(BIN_DIR)
	$(call copy_file,$<,$@)

ifeq ($(OS),Windows_NT)
.PHONY: embed lua
embed: $(EMBED_LIB) $(WIN32_LIB) $(RENDER_LIB) $(LAYOUT_LIB) $(CORE_LIB) $(CHAT_LAYOUT_ASSET)

lua: $(LUA_MODULE)

$(LUA_OBJ_DIR)/lua_xui.o: xlua/lua_xui.c xlua/lua_xui_images.inl xlua/lua_xui_json.inl Makefile | $(LUA_OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(WINDOWS_FLAGS) $(INCLUDES) $(LUA_HEADERS) -std=c11 -MMD -MP -c $< -o $@

$(LUA_OBJ_DIR)/lua_xui_markdown.o: xlua/lua_xui_markdown.c Makefile | $(LUA_OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(WINDOWS_FLAGS) $(INCLUDES) $(LUA_HEADERS) -std=c11 -MMD -MP -c $< -o $@

$(EMBED_MARKDOWN): xlua/lua_xui_markdown.c Makefile | $(LUA_OBJ_DIR)
	$(CC) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(WINDOWS_FLAGS) $(INCLUDES) -DXUI_LUA_STATIC -I"$(XNET_ROOT)/3rd" -std=c11 -MMD -MP -c $< -o $@

$(OBJ_DIR)/xui_app_win32.o $(OBJ_DIR)/xui_host_win32.o: $(OBJ_DIR)/%.o: %.c Makefile | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(WINDOWS_FLAGS) $(INCLUDES) -std=c11 -MMD -MP -c $< -o $@

$(OBJ_DIR)/image_win32.o: image_win32.c Makefile | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(WINDOWS_FLAGS) $(INCLUDES) -std=c11 -MMD -MP -c $< -o $@

$(OBJ_DIR)/lua_chat.o: examples/lua_chat.c Makefile | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(WINDOWS_FLAGS) $(INCLUDES) -DXUI_LUA_STATIC -I"$(XNET_ROOT)/3rd" -std=c11 -MMD -MP -c $< -o $@

$(EMBED_LIB): $(OBJ_DIR)/lua_chat.o $(DEMO_WIN32_OBJECTS) $(CHAT_OBJECTS) $(WORKSPACE_OBJECT) $(EMBED_MARKDOWN) Makefile | $(BIN_DIR)
	$(call remove_files,$@)
	$(AR) rcs $@ $(filter %.o,$^)

WINDOW_LIBS := $(WINDOWS_LIBS) -lcomctl32 -ldwmapi -lole32 -luuid -lwindowscodecs

$(LUA_MODULE): $(LUA_OBJECTS) $(DLL_WIN32_RESOURCE) $(WINDOW_LIB) $(LUA_IMPORT_LIB)
	$(if $(LUA_IMPORT_LIB),,$(error Set LUA_IMPORT_LIB to the import library for the selected Lua runtime))
	$(call mkdir_if_needed,$(@D))
	$(CC) $(LDFLAGS) -shared -static -o $@ $^ $(WINDOW_LIBS) $(LDLIBS)

$(WINDOW_SHARED): xui_window.def $(DLL_WIN32_RESOURCE) $(WINDOW_LIB) Makefile
	$(CC) $(LDFLAGS) -shared -static -o $@ $(filter-out Makefile,$^) -Wl,--exclude-all-symbols,--out-implib,$(WINDOW_IMPORT) $(WINDOW_LIBS) $(LDLIBS)

$(WINDOW_EXAMPLE): examples/window.c $(DEMO_WIN32_RESOURCE) $(WINDOW_LIB)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(INCLUDES) -std=c11 $(LDFLAGS) -o $@ $^ $(WINDOW_LIBS) $(LDLIBS)

# DLLs use resource 2 to resolve Common Controls v6 in a generic host.
$(DLL_WIN32_RESOURCE): examples/win32_manifest.rc examples/win32.manifest Makefile | $(OBJ_DIR)
	$(WINDRES) --define XUI_MANIFEST_ID=2 --include-dir examples --input $< --output $@ --output-format coff

$(DEMO_WIN32_OBJECTS): $(OBJ_DIR)/%.o: examples/%.c Makefile | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(WINDOWS_FLAGS) $(INCLUDES) -std=c11 -MMD -MP -c $< -o $@

# MinGW imports Common Controls subclass functions by name from v6.
$(DEMO_WIN32_RESOURCE): examples/win32_manifest.rc examples/win32.manifest Makefile | $(OBJ_DIR)
	$(WINDRES) --include-dir examples --input $< --output $@ --output-format coff

$(OBJ_DIR)/win32_input.o: win32_input.c Makefile | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(WINDOWS_FLAGS) $(INCLUDES) -std=c11 -MMD -MP -c $< -o $@

$(OBJ_DIR)/win32.o: win32.c Makefile | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(WINDOWS_FLAGS) $(INCLUDES) -std=c11 -MMD -MP -c $< -o $@

$(OBJ_DIR)/d3d11_renderer.o: d3d11_renderer.c Makefile | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(WINDOWS_FLAGS) $(INCLUDES) -std=c11 -MMD -MP -c $< -o $@

$(OBJ_DIR)/d3d11_sdk_c.o: d3d11_sdk.c Makefile | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(WINDOWS_FLAGS) $(INCLUDES) -std=c11 -MMD -MP -c $< -o $@

$(RENDER_LIB): $(OBJ_DIR)/d3d11_renderer.o $(OBJ_DIR)/d3d11_sdk_c.o | $(BIN_DIR)
	$(call remove_files,$@)
	$(AR) rcs $@ $^

$(WIN32_LIB): $(WIN32_OBJECTS) | $(BIN_DIR)
	$(call remove_files,$@)
	$(AR) rcs $@ $^

$(DEMO): $(DEMO_WIN32_OBJECTS) $(DEMO_WIN32_RESOURCE) $(CHAT_OBJECTS) $(WORKSPACE_OBJECT) $(WIN32_LIB) $(RENDER_LIB) $(LAYOUT_LIB) $(CORE_LIB) | $(CHAT_LAYOUT_ASSET)
	$(CC) $(LDFLAGS) -municode -mwindows -o $@ $^ $(WINDOWS_LIBS) -lcomctl32 -lole32 -luuid -ldwmapi -ladvapi32 -lwinhttp $(LDLIBS)

$(OBJ_DIR)/d3d11_c_test.o: tests/d3d11_c_test.c Makefile | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(WINDOWS_FLAGS) $(INCLUDES) -std=c11 -MMD -MP -c $< -o $@

$(D3D_TEST): $(OBJ_DIR)/d3d11_c_test.o $(RENDER_LIB) $(CORE_LIB)
	$(CC) $(LDFLAGS) -o $@ $^ $(WINDOWS_LIBS) $(LDLIBS)

test: $(DEMO) $(C_TEST) $(CHAT_TEST) $(D3D_TEST) $(WINDOW_EXAMPLE)
	$(subst /,\,$(C_TEST))
	$(subst /,\,$(CHAT_TEST))
	$(subst /,\,$(D3D_TEST))
	$(subst /,\,$(DEMO)) --self-test
	$(subst /,\,$(WINDOW_EXAMPLE)) --self-test
else
test: $(C_TEST) $(CHAT_TEST) $(APPKIT_TEST) $(METAL_TEST) $(DEMO) $(WINDOW_EXAMPLE)
	./$(C_TEST)
	./$(CHAT_TEST)
ifeq ($(PLATFORM),macos)
	./$(METAL_TEST)
	./$(APPKIT_TEST)
	./$(DEMO) --dropdown-self-test
	./$(WINDOW_EXAMPLE) --self-test
endif
endif

ifeq ($(PLATFORM),macos)
.PHONY: lua embed
embed: $(EMBED_LIB)

$(EMBED_LIB): $(LUA_OBJECTS) $(WINDOW_OBJECTS) Makefile | $(BIN_DIR)
	$(RM) $@
	$(AR) rcs $@ $(LUA_OBJECTS) $(WINDOW_OBJECTS)

lua: $(LUA_MODULE)

$(LUA_OBJ_DIR)/lua_xui.o: xlua/lua_xui.c xlua/lua_xui_images.inl xlua/lua_xui_json.inl Makefile | $(LUA_OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(INCLUDES) $(LUA_HEADERS) -std=c11 -MMD -MP -c $< -o $@

$(LUA_OBJ_DIR)/lua_xui_markdown.o: xlua/lua_xui_markdown.c Makefile | $(LUA_OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(INCLUDES) $(LUA_HEADERS) -std=c11 -MMD -MP -c $< -o $@

$(OBJ_DIR)/image_appkit.o: image_appkit.m Makefile | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(INCLUDES) -fobjc-arc -std=c11 -MMD -MP -c $< -o $@

$(OBJ_DIR)/xui_app_appkit.o $(OBJ_DIR)/xui_host_appkit.o: $(OBJ_DIR)/%.o: %.m Makefile | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(INCLUDES) -fobjc-arc -std=c11 -MMD -MP -c $< -o $@

WINDOW_LIBS := $(METAL_LIBS) -framework AppKit -framework MetalKit -framework ImageIO

$(LUA_MODULE): $(LUA_OBJECTS) $(WINDOW_LIB) $(LUA_IMPORT_LIB)
	$(call mkdir_if_needed,$(@D))
	$(CC) $(LDFLAGS) -bundle -undefined dynamic_lookup -o $@ $^ $(WINDOW_LIBS) $(LDLIBS)

$(WINDOW_EXPORTS): xui_window.def | $(OBJ_DIR)
	awk '/^ *xui_(window|app)_/ && !/^ *xui_window_win32_/ { print "_" $$1 }' $< > $@

$(WINDOW_SHARED): $(WINDOW_OBJECTS) $(WINDOW_EXPORTS) Makefile | $(BIN_DIR)
	$(CC) $(LDFLAGS) -dynamiclib -Wl,-exported_symbols_list,$(WINDOW_EXPORTS) -o $@ $(WINDOW_OBJECTS) $(WINDOW_LIBS) $(LDLIBS)

$(WINDOW_EXAMPLE): examples/window.c $(WINDOW_LIB)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(INCLUDES) -std=c11 $(LDFLAGS) -o $@ $^ $(WINDOW_LIBS) $(LDLIBS)

$(OBJ_DIR)/macos.o: examples/macos.m Makefile | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(INCLUDES) -fobjc-arc -std=c11 -MMD -MP -c $< -o $@

$(OBJ_DIR)/macos_settings.o: examples/macos_settings.m Makefile | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(INCLUDES) -fobjc-arc -std=c11 -MMD -MP -c $< -o $@

$(OBJ_DIR)/appkit.o: appkit.m Makefile | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(INCLUDES) -fobjc-arc -std=c11 -MMD -MP -c $< -o $@

$(APPKIT_LIB): $(OBJ_DIR)/appkit.o | $(BIN_DIR)
	$(call remove_files,$@)
	$(AR) rcs $@ $<

$(DEMO): $(OBJ_DIR)/macos.o $(OBJ_DIR)/macos_settings.o $(CHAT_OBJECTS) $(WORKSPACE_OBJECT) $(APPKIT_LIB) $(METAL_LIB) $(LAYOUT_LIB) $(CORE_LIB) | $(CHAT_LAYOUT_ASSET)
	$(CC) $(LDFLAGS) -o $@ $^ $(METAL_LIBS) -framework AppKit -framework MetalKit $(LDLIBS)

$(OBJ_DIR)/metal_renderer.o: metal_renderer.m Makefile | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(INCLUDES) -fobjc-arc -std=c11 -MMD -MP -c $< -o $@

$(OBJ_DIR)/metal_renderer_test.o: tests/metal_renderer_test.m Makefile | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(INCLUDES) -fobjc-arc -std=c11 -MMD -MP -c $< -o $@

$(METAL_LIB): $(OBJ_DIR)/metal_renderer.o | $(BIN_DIR)
	$(AR) rcs $@ $<

$(APPKIT_TEST): tests/appkit_test.m $(WINDOW_LIB)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(INCLUDES) -fobjc-arc -std=c11 $(LDFLAGS) -o $@ $^ $(WINDOW_LIBS) $(LDLIBS)

$(METAL_TEST): $(OBJ_DIR)/metal_renderer_test.o $(METAL_LIB) $(CORE_LIB)
	$(CC) $(LDFLAGS) -o $@ $^ $(METAL_LIBS) $(LDLIBS)
endif

clean:
	$(call remove_files,$(TARGETS) $(C_TEST) $(CHAT_TEST) $(D3D_TEST) $(METAL_TEST) $(APPKIT_TEST) $(WINDOW_EXAMPLE) $(WINDOW_SHARED) $(WINDOW_IMPORT) $(WINDOW_EXPORTS) $(LUA_MODULE) $(EMBED_LIB) $(MARKDOWN_MODULE) $(OBJECTS) $(OBJECTS:.o=.d))
ifneq ($(LUA_MODULE),)
	@$(call remove_empty_dir,$(dir $(LUA_MODULE)))
	@$(call remove_empty_dir,$(LUA_OBJ_DIR))
endif
	@$(call remove_empty_dir,$(OBJ_DIR))
	@$(call remove_empty_dir,$(BIN_DIR))
	@$(call remove_empty_dir,obj)

-include $(OBJECTS:.o=.d)
