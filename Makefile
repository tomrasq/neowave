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

TARGET := neowave-poc
DUMP_TARGET := project-dump
TEST_TARGET := phase1-tests
PHASE2_TEST_TARGET := phase2-tests
PHASE3_TEST_TARGET := phase3-tests
PHASE4_TEST_TARGET := phase4-tests
PHASE5_TEST_TARGET := phase5-tests
PHASE6_TEST_TARGET := phase6-tests
PHASE7_TEST_TARGET := phase7-tests
PHASE8_TEST_TARGET := phase8-tests
PHASE9_TEST_TARGET := phase9-tests

COMMON_CPP_SOURCES := \
	src/core/json.cpp \
	src/model/project.cpp \
	src/io/wav.cpp \
	src/io/project_io.cpp \
	src/audio/click_samples.cpp

ENGINE_C_SOURCES := \
	src/audio/engine.c \
	src/audio/midi_core.c

ENGINE_CPP_SOURCES := \
	src/audio/project_bridge.cpp \
	src/audio/fx_runtime.cpp \
	src/audio/midi_bounce.cpp

CORE_EDITOR_SOURCES := \
	src/editor/editor.cpp

EDITOR_SOURCES := \
	$(CORE_EDITOR_SOURCES) \
	src/editor/midi_editor.cpp

APP_CPP_SOURCES := \
	src/main.cpp \
	src/core/perf.cpp \
	src/render/assets.cpp \
	src/render/renderer.cpp \
	src/render/fbo_cache.cpp \
	src/ui/layout.cpp \
	src/ui/ui.cpp \
	src/ui/overlay.cpp \
	src/model/arrangement.cpp

C_SOURCES := \
	src/audio/engine.c \
	src/audio/midi_core.c

APP_OBJECTS := $(APP_CPP_SOURCES:.cpp=.o) $(C_SOURCES:.c=.o) \
	$(ENGINE_CPP_SOURCES:.cpp=.o) $(EDITOR_SOURCES:.cpp=.o)
COMMON_OBJECTS := $(COMMON_CPP_SOURCES:.cpp=.o)
OBJECTS := $(APP_OBJECTS) $(COMMON_OBJECTS)
DUMP_OBJECTS := tools/project_dump.o $(COMMON_OBJECTS)
TEST_OBJECTS := tests/phase1_tests.o $(COMMON_OBJECTS)
PHASE2_TEST_OBJECTS := tests/phase2_tests.o \
	$(ENGINE_C_SOURCES:.c=.o) $(ENGINE_CPP_SOURCES:.cpp=.o) \
	$(COMMON_OBJECTS)
PHASE3_TEST_OBJECTS := tests/phase3_tests.o \
	$(CORE_EDITOR_SOURCES:.cpp=.o) \
	$(ENGINE_C_SOURCES:.c=.o) $(ENGINE_CPP_SOURCES:.cpp=.o) \
	$(COMMON_OBJECTS)
PHASE4_TEST_OBJECTS := tests/phase4_tests.o \
	$(CORE_EDITOR_SOURCES:.cpp=.o) \
	$(ENGINE_C_SOURCES:.c=.o) $(ENGINE_CPP_SOURCES:.cpp=.o) \
	$(COMMON_OBJECTS)
PHASE5_TEST_OBJECTS := tests/phase5_tests.o \
	src/render/assets.o src/render/renderer.o src/ui/layout.o src/ui/ui.o
PHASE6_TEST_OBJECTS := tests/phase6_tests.o \
	src/model/arrangement.o src/ui/layout.o \
	src/render/assets.o src/render/renderer.o $(EDITOR_SOURCES:.cpp=.o) \
	$(ENGINE_C_SOURCES:.c=.o) $(ENGINE_CPP_SOURCES:.cpp=.o) $(COMMON_OBJECTS)
PHASE7_TEST_OBJECTS := tests/phase7_tests.o \
	src/render/assets.o src/render/renderer.o src/ui/layout.o src/ui/ui.o \
	$(EDITOR_SOURCES:.cpp=.o) $(ENGINE_C_SOURCES:.c=.o) \
	$(ENGINE_CPP_SOURCES:.cpp=.o) $(COMMON_OBJECTS)
PHASE8_TEST_OBJECTS := tests/phase8_tests.o \
	src/render/assets.o src/render/renderer.o src/ui/layout.o src/ui/ui.o \
	$(EDITOR_SOURCES:.cpp=.o) $(ENGINE_C_SOURCES:.c=.o) \
	$(ENGINE_CPP_SOURCES:.cpp=.o) $(COMMON_OBJECTS)
PHASE9_TEST_OBJECTS := tests/phase9_tests.o \
	src/render/assets.o src/render/renderer.o src/ui/layout.o src/ui/ui.o \
	$(EDITOR_SOURCES:.cpp=.o) $(ENGINE_C_SOURCES:.c=.o) \
	$(ENGINE_CPP_SOURCES:.cpp=.o) $(COMMON_OBJECTS)

ALL_OBJECTS := $(OBJECTS) tools/project_dump.o tests/phase1_tests.o \
	tests/phase2_tests.o tests/phase3_tests.o tests/phase4_tests.o \
	tests/phase5_tests.o tests/phase6_tests.o tests/phase7_tests.o \
	tests/phase8_tests.o tests/phase9_tests.o src/render/assets.o
DEPS := $(ALL_OBJECTS:.o=.d)
DEPFLAGS := -MMD -MP

.PHONY: all clean run test
.DEFAULT_GOAL := all

-include $(DEPS)

all: $(TARGET) $(DUMP_TARGET) $(TEST_TARGET) $(PHASE2_TEST_TARGET) $(PHASE3_TEST_TARGET) $(PHASE4_TEST_TARGET) $(PHASE5_TEST_TARGET) $(PHASE6_TEST_TARGET) $(PHASE7_TEST_TARGET) $(PHASE8_TEST_TARGET) $(PHASE9_TEST_TARGET)

$(TARGET): $(OBJECTS)
	$(CXX) $(LDFLAGS) -o $@ $(OBJECTS) $(LDLIBS) $(JACK_LIBS) $(LV2_LIBS)

$(DUMP_TARGET): $(DUMP_OBJECTS)
	$(CXX) -o $@ $(DUMP_OBJECTS)

$(TEST_TARGET): $(TEST_OBJECTS)
	$(CXX) -o $@ $(TEST_OBJECTS)

$(PHASE2_TEST_TARGET): $(PHASE2_TEST_OBJECTS)
	$(CXX) $(LDFLAGS) -o $@ $(PHASE2_TEST_OBJECTS) $(JACK_LIBS) $(LV2_LIBS)

$(PHASE3_TEST_TARGET): $(PHASE3_TEST_OBJECTS)
	$(CXX) $(LDFLAGS) -o $@ $(PHASE3_TEST_OBJECTS) $(JACK_LIBS) $(LV2_LIBS)

$(PHASE4_TEST_TARGET): $(PHASE4_TEST_OBJECTS)
	$(CXX) $(LDFLAGS) -o $@ $(PHASE4_TEST_OBJECTS) $(JACK_LIBS) $(LV2_LIBS)

$(PHASE5_TEST_TARGET): $(PHASE5_TEST_OBJECTS)
	$(CXX) $(LDFLAGS) -o $@ $(PHASE5_TEST_OBJECTS) -lGL

$(PHASE6_TEST_TARGET): $(PHASE6_TEST_OBJECTS)
	$(CXX) $(LDFLAGS) -o $@ $(PHASE6_TEST_OBJECTS) -lGL $(JACK_LIBS) $(LV2_LIBS)

$(PHASE7_TEST_TARGET): $(PHASE7_TEST_OBJECTS)
	$(CXX) $(LDFLAGS) -o $@ $(PHASE7_TEST_OBJECTS) -lGL $(JACK_LIBS) $(LV2_LIBS)

$(PHASE8_TEST_TARGET): $(PHASE8_TEST_OBJECTS)
	$(CXX) $(LDFLAGS) -o $@ $(PHASE8_TEST_OBJECTS) -lGL $(JACK_LIBS) $(LV2_LIBS)

$(PHASE9_TEST_TARGET): $(PHASE9_TEST_OBJECTS)
	$(CXX) $(LDFLAGS) -o $@ $(PHASE9_TEST_OBJECTS) -lGL $(JACK_LIBS) $(LV2_LIBS)

%.o: %.cpp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(DEPFLAGS) -c -o $@ $<

%.o: %.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(DEPFLAGS) -c -o $@ $<

run: $(TARGET)
	./$(TARGET)

test: $(TEST_TARGET) $(PHASE2_TEST_TARGET) $(PHASE3_TEST_TARGET) $(PHASE4_TEST_TARGET) $(PHASE5_TEST_TARGET) $(PHASE6_TEST_TARGET) $(PHASE7_TEST_TARGET) $(PHASE8_TEST_TARGET) $(PHASE9_TEST_TARGET)
	./$(TEST_TARGET)
	./$(PHASE2_TEST_TARGET)
	./$(PHASE3_TEST_TARGET)
	./$(PHASE4_TEST_TARGET)
	./$(PHASE5_TEST_TARGET)
	./$(PHASE6_TEST_TARGET)
	./$(PHASE7_TEST_TARGET)
	./$(PHASE8_TEST_TARGET)
	./$(PHASE9_TEST_TARGET)

clean:
	rm -f $(TARGET) $(DUMP_TARGET) $(TEST_TARGET) $(PHASE2_TEST_TARGET) \
		$(PHASE3_TEST_TARGET) $(PHASE4_TEST_TARGET) $(PHASE5_TEST_TARGET) \
		$(PHASE6_TEST_TARGET) $(PHASE7_TEST_TARGET) $(PHASE8_TEST_TARGET) \
		$(PHASE9_TEST_TARGET) $(OBJECTS) \
		$(COMMON_OBJECTS) $(ENGINE_C_SOURCES:.c=.o) \
		$(ENGINE_CPP_SOURCES:.cpp=.o) $(EDITOR_SOURCES:.cpp=.o) \
		tools/project_dump.o tests/phase1_tests.o tests/phase2_tests.o \
		tests/phase3_tests.o tests/phase4_tests.o tests/phase5_tests.o \
		tests/phase6_tests.o tests/phase7_tests.o tests/phase8_tests.o \
		tests/phase9_tests.o $(DEPS)
