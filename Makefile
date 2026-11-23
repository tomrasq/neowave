CXX ?= g++
CC ?= gcc

CPPFLAGS ?= -Iinclude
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

COMMON_CPP_SOURCES := \
	src/core/json.cpp \
	src/model/project.cpp \
	src/io/wav.cpp \
	src/io/project_io.cpp

ENGINE_C_SOURCES := \
	src/audio/engine.c

ENGINE_CPP_SOURCES := \
	src/audio/project_bridge.cpp

APP_CPP_SOURCES := \
	src/main.cpp \
	src/render/renderer.cpp \
	src/render/fbo_cache.cpp \
	src/ui/layout.cpp \
	src/ui/ui.cpp \
	src/ui/overlay.cpp \
	src/model/arrangement.cpp

C_SOURCES := \
	src/audio/engine.c

APP_OBJECTS := $(APP_CPP_SOURCES:.cpp=.o) $(C_SOURCES:.c=.o) \
	src/audio/project_bridge.o
COMMON_OBJECTS := $(COMMON_CPP_SOURCES:.cpp=.o)
OBJECTS := $(APP_OBJECTS) $(COMMON_OBJECTS)
DUMP_OBJECTS := tools/project_dump.o $(COMMON_OBJECTS)
TEST_OBJECTS := tests/phase1_tests.o $(COMMON_OBJECTS)
PHASE2_TEST_OBJECTS := tests/phase2_tests.o \
	$(ENGINE_C_SOURCES:.c=.o) $(ENGINE_CPP_SOURCES:.cpp=.o) \
	$(COMMON_OBJECTS)

.PHONY: all clean run test

all: $(TARGET) $(DUMP_TARGET) $(TEST_TARGET) $(PHASE2_TEST_TARGET)

$(TARGET): $(OBJECTS)
	$(CXX) $(LDFLAGS) -o $@ $(OBJECTS) $(LDLIBS) $(JACK_LIBS)

$(DUMP_TARGET): $(DUMP_OBJECTS)
	$(CXX) -o $@ $(DUMP_OBJECTS)

$(TEST_TARGET): $(TEST_OBJECTS)
	$(CXX) -o $@ $(TEST_OBJECTS)

$(PHASE2_TEST_TARGET): $(PHASE2_TEST_OBJECTS)
	$(CXX) $(LDFLAGS) -o $@ $(PHASE2_TEST_OBJECTS) $(JACK_LIBS)

%.o: %.cpp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c -o $@ $<

%.o: %.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

run: $(TARGET)
	./$(TARGET)

test: $(TEST_TARGET) $(PHASE2_TEST_TARGET)
	./$(TEST_TARGET)
	./$(PHASE2_TEST_TARGET)

clean:
	rm -f $(TARGET) $(DUMP_TARGET) $(TEST_TARGET) $(PHASE2_TEST_TARGET) \
		$(OBJECTS) $(COMMON_OBJECTS) $(ENGINE_C_SOURCES:.c=.o) \
		$(ENGINE_CPP_SOURCES:.cpp=.o) tools/project_dump.o \
		tests/phase1_tests.o tests/phase2_tests.o
