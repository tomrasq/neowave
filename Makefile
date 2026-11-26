CXX ?= g++
CC ?= gcc

CPPFLAGS ?= -Iinclude
LV2_CFLAGS := -I/usr/include/lilv-0 -I/usr/include/lv2
LV2_LIBS := -llilv-0 -lserd-0 -lsord-0 -lsratom-0 -lzix-0
CPPFLAGS += -Ithird_party -DNW_ASSET_DIR='"$(CURDIR)/assets"' $(LV2_CFLAGS)
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Wpedantic
LDFLAGS ?= -Wl,-rpath-link,/usr/lib64:/lib
LDLIBS ?= -lglfw -lGL -lm

JACK_CFLAGS := $(shell pkg-config --cflags jack 2>/dev/null)
JACK_LIBS := $(shell pkg-config --libs jack 2>/dev/null)
ifneq ($(strip $(JACK_LIBS)),)
CPPFLAGS += $(JACK_CFLAGS)
CXXFLAGS += -DNW_HAVE_JACK=1
CFLAGS += -DNW_HAVE_JACK=1
else
JACK_LIBS :=
endif

TARGET := neowave

COMMON_CPP_SOURCES := \
	src/core/json.cpp \
	src/model/project.cpp \
	src/io/wav.cpp \
	src/io/project_io.cpp \
	src/io/app_settings.cpp \
	src/audio/click_samples.cpp

ENGINE_C_SOURCES := \
	src/audio/engine.c \
	src/audio/midi_core.c

ENGINE_CPP_SOURCES := \
	src/audio/project_bridge.cpp \
	src/audio/fx_runtime.cpp \
	src/audio/midi_bounce.cpp

EDITOR_SOURCES := \
	src/editor/editor.cpp \
	src/editor/midi_editor.cpp

APP_SOURCES := \
	src/app_state.cpp \
	src/project_io.cpp \
	src/audio_recording.cpp \
	src/midi_app.cpp \
	src/fx_plugins.cpp \
	src/file_browser.cpp \
	src/arrangement_gestures.cpp \
	src/ui_fx.cpp \
	src/ui_declare.cpp \
	src/ui_render.cpp \
	src/input_callbacks.cpp \
	src/main.cpp \
	src/render/assets.cpp \
	src/render/renderer.cpp \
	src/render/fbo_cache.cpp \
	src/ui/layout.cpp \
	src/ui/ui.cpp \
	src/ui/overlay.cpp \
	src/model/arrangement.cpp

SOURCES := $(COMMON_CPP_SOURCES) $(ENGINE_C_SOURCES) $(ENGINE_CPP_SOURCES) \
	$(EDITOR_SOURCES) $(APP_SOURCES)
OBJECTS := $(SOURCES:.cpp=.o)
OBJECTS := $(OBJECTS:.c=.o)

DEPS := $(OBJECTS:.o=.d)
DEPFLAGS := -MMD -MP

.PHONY: all clean run
.DEFAULT_GOAL := all

-include $(DEPS)

all: $(TARGET)

$(TARGET): $(OBJECTS)
	$(CXX) $(LDFLAGS) -o $@ $(OBJECTS) $(LDLIBS) $(JACK_LIBS) $(LV2_LIBS)

%.o: %.cpp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(DEPFLAGS) -c -o $@ $<

%.o: %.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(DEPFLAGS) -c -o $@ $<

run: $(TARGET)
	./$(TARGET)

clean:
	rm -f $(TARGET) $(OBJECTS) $(DEPS)
