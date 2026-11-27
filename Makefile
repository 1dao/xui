.DEFAULT_GOAL := all
.DELETE_ON_ERROR:

CXX ?= g++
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
INCLUDES := -Isrc
PLATFORM := native
BIN_DIR := bin

ifeq ($(OS),Windows_NT)
    SHELL := cmd.exe
    .SHELLFLAGS := /d /c
    PLATFORM := mingw
    BIN_DIR := bin/mingw
    WINDOWS_FLAGS := -DWIN32_LEAN_AND_MEAN -DNOMINMAX -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00
    WINDOWS_LIBS := -ld3d11 -ldxgi -ld2d1 -ldwrite -luser32 -lshell32 -lgdi32
    mkdir_if_needed = if not exist "$(subst /,\,$(1))\" mkdir "$(subst /,\,$(1))"
    remove_files = $(if $(wildcard $(1)),del /q $(foreach file,$(wildcard $(1)),"$(subst /,\,$(file))"))
    remove_empty_dir = if exist "$(subst /,\,$(1))\" rd "$(subst /,\,$(1))" 2>nul || exit /b 0
else
    ifeq ($(shell uname -s),Darwin)
        PLATFORM := macos
    endif
    mkdir_if_needed = mkdir -p "$(1)"
    remove_files = rm -f $(1)
    remove_empty_dir = rmdir "$(1)" 2>/dev/null || true
endif

OBJ_DIR := obj/$(PLATFORM)-$(BUILD_MODE)
CORE_LIB := $(BIN_DIR)/libxui$(SUFFIX).a
TARGETS := $(CORE_LIB)
OBJECTS := $(OBJ_DIR)/ui_c.o
C_TEST := $(BIN_DIR)/xui_c_test$(SUFFIX)
CHAT_TEST := $(BIN_DIR)/xui_chat_test$(SUFFIX)
CHAT_OBJECTS := $(OBJ_DIR)/chat_view.o $(OBJ_DIR)/chat_session.o $(OBJ_DIR)/chat_protocol.o $(OBJ_DIR)/chat_history.o
OBJECTS += $(CHAT_OBJECTS)

ifeq ($(OS),Windows_NT)
    RENDER_LIB := $(BIN_DIR)/libxui_d3d11$(SUFFIX).a
    WIN32_LIB := $(BIN_DIR)/libxui_win32$(SUFFIX).a
    WIN32_OBJECTS := $(OBJ_DIR)/win32_input.o $(OBJ_DIR)/win32_controls.o
    DEMO := $(BIN_DIR)/xui_demo$(SUFFIX).exe
    TARGETS += $(RENDER_LIB) $(WIN32_LIB) $(DEMO)
    OBJECTS += $(OBJ_DIR)/d3d11_renderer.o $(OBJ_DIR)/win32.o $(WIN32_OBJECTS)
    C_TEST := $(C_TEST).exe
    CHAT_TEST := $(CHAT_TEST).exe
    D3D_TEST := $(BIN_DIR)/xui_d3d11_c_test$(SUFFIX).exe
    OBJECTS += $(OBJ_DIR)/d3d11_c_test.o
endif

ifeq ($(PLATFORM),macos)
    METAL_LIB := $(BIN_DIR)/libxui_metal$(SUFFIX).a
    METAL_TEST := $(BIN_DIR)/xui_metal_test$(SUFFIX)
    METAL_LIBS := -framework Foundation -framework CoreGraphics -framework CoreText -framework Metal
    TARGETS += $(METAL_LIB)
    OBJECTS += $(OBJ_DIR)/metal_renderer.o $(OBJ_DIR)/metal_renderer_test.o
endif

.PHONY: all test clean

all: $(TARGETS)

$(OBJ_DIR) $(BIN_DIR):
	$(call mkdir_if_needed,$@)

$(OBJ_DIR)/%.o: src/%.cpp Makefile | $(OBJ_DIR)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(WARNINGS) $(MODE_FLAGS) $(WINDOWS_FLAGS) $(INCLUDES) -std=c++17 -MMD -MP -c $< -o $@

$(OBJ_DIR)/ui_c.o: src/ui.c Makefile | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(INCLUDES) -std=c11 -MMD -MP -c $< -o $@

$(CORE_LIB): $(OBJ_DIR)/ui_c.o | $(BIN_DIR)
	$(call remove_files,$@)
	$(AR) rcs $@ $<

$(C_TEST): tests/ui_c_test.c $(CORE_LIB) src/ui.h Makefile
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(INCLUDES) -std=c11 $(LDFLAGS) -o $@ $< $(CORE_LIB) -lm $(LDLIBS)

$(CHAT_OBJECTS): $(OBJ_DIR)/%.o: examples/%.c Makefile | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(INCLUDES) -std=c11 -MMD -MP -c $< -o $@

$(CHAT_TEST): tests/chat_session_test.c $(CHAT_OBJECTS) $(CORE_LIB) examples/chat_history.h Makefile
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(INCLUDES) -Iexamples -std=c11 $(LDFLAGS) -o $@ $< $(CHAT_OBJECTS) $(CORE_LIB) -lm $(LDLIBS)

ifeq ($(OS),Windows_NT)
$(OBJ_DIR)/win32.o: examples/win32.cpp Makefile | $(OBJ_DIR)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(WARNINGS) $(MODE_FLAGS) $(WINDOWS_FLAGS) $(INCLUDES) -std=c++17 -MMD -MP -c $< -o $@

$(OBJ_DIR)/win32_input.o: src/win32_input.c Makefile | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(WINDOWS_FLAGS) $(INCLUDES) -std=c11 -MMD -MP -c $< -o $@

$(RENDER_LIB): $(OBJ_DIR)/d3d11_renderer.o | $(BIN_DIR)
	$(AR) rcs $@ $<

$(WIN32_LIB): $(WIN32_OBJECTS) | $(BIN_DIR)
	$(AR) rcs $@ $^

$(DEMO): $(OBJ_DIR)/win32.o $(CHAT_OBJECTS) $(WIN32_LIB) $(RENDER_LIB) $(CORE_LIB)
	$(CXX) $(LDFLAGS) -municode -mwindows -o $@ $^ $(WINDOWS_LIBS) -lcomctl32 -lcomdlg32 -ldwmapi -ladvapi32 -lwinhttp $(LDLIBS)

$(OBJ_DIR)/d3d11_c_test.o: tests/d3d11_c_test.c Makefile | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(WINDOWS_FLAGS) $(INCLUDES) -std=c11 -MMD -MP -c $< -o $@

$(D3D_TEST): $(OBJ_DIR)/d3d11_c_test.o $(RENDER_LIB) $(CORE_LIB)
	$(CXX) $(LDFLAGS) -o $@ $^ $(WINDOWS_LIBS) $(LDLIBS)

test: $(DEMO) $(C_TEST) $(CHAT_TEST) $(D3D_TEST)
	$(subst /,\,$(C_TEST))
	$(subst /,\,$(CHAT_TEST))
	$(subst /,\,$(D3D_TEST))
	$(subst /,\,$(DEMO)) --self-test
else
test: $(C_TEST) $(CHAT_TEST) $(METAL_TEST)
	./$(C_TEST)
	./$(CHAT_TEST)
ifeq ($(PLATFORM),macos)
	./$(METAL_TEST)
endif
endif

ifeq ($(PLATFORM),macos)
$(OBJ_DIR)/metal_renderer.o: src/metal_renderer.m Makefile | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(INCLUDES) -fobjc-arc -std=c11 -MMD -MP -c $< -o $@

$(OBJ_DIR)/metal_renderer_test.o: tests/metal_renderer_test.m Makefile | $(OBJ_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(MODE_FLAGS) $(INCLUDES) -fobjc-arc -std=c11 -MMD -MP -c $< -o $@

$(METAL_LIB): $(OBJ_DIR)/metal_renderer.o | $(BIN_DIR)
	$(AR) rcs $@ $<

$(METAL_TEST): $(OBJ_DIR)/metal_renderer_test.o $(METAL_LIB) $(CORE_LIB)
	$(CC) $(LDFLAGS) -o $@ $^ $(METAL_LIBS) $(LDLIBS)
endif

clean:
	$(call remove_files,$(TARGETS) $(C_TEST) $(CHAT_TEST) $(D3D_TEST) $(METAL_TEST) $(OBJECTS) $(OBJECTS:.o=.d))
	@$(call remove_empty_dir,$(OBJ_DIR))
	@$(call remove_empty_dir,$(BIN_DIR))
	@$(call remove_empty_dir,obj)

-include $(OBJECTS:.o=.d)
