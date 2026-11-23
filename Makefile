CXX ?= g++
CC ?= gcc

CPPFLAGS ?= -Iinclude
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Wpedantic
LDFLAGS ?= -Wl,-rpath-link,/usr/lib64:/lib
LDLIBS ?= -lglfw -lGL -lm

TARGET := neowave-poc
DUMP_TARGET := project-dump
TEST_TARGET := phase1-tests

COMMON_CPP_SOURCES := \
	src/core/json.cpp \
	src/model/project.cpp \
	src/io/wav.cpp \
	src/io/project_io.cpp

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

APP_OBJECTS := $(APP_CPP_SOURCES:.cpp=.o) $(C_SOURCES:.c=.o)
COMMON_OBJECTS := $(COMMON_CPP_SOURCES:.cpp=.o)
OBJECTS := $(APP_OBJECTS) $(COMMON_OBJECTS)
DUMP_OBJECTS := tools/project_dump.o $(COMMON_OBJECTS)
TEST_OBJECTS := tests/phase1_tests.o $(COMMON_OBJECTS)

.PHONY: all clean run test

all: $(TARGET) $(DUMP_TARGET) $(TEST_TARGET)

$(TARGET): $(OBJECTS)
	$(CXX) $(LDFLAGS) -o $@ $(OBJECTS) $(LDLIBS)

$(DUMP_TARGET): $(DUMP_OBJECTS)
	$(CXX) -o $@ $(DUMP_OBJECTS)

$(TEST_TARGET): $(TEST_OBJECTS)
	$(CXX) -o $@ $(TEST_OBJECTS)

%.o: %.cpp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c -o $@ $<

%.o: %.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

run: $(TARGET)
	./$(TARGET)

test: $(TEST_TARGET)
	./$(TEST_TARGET)

clean:
	rm -f $(TARGET) $(DUMP_TARGET) $(TEST_TARGET) $(OBJECTS) \
		tools/project_dump.o tests/phase1_tests.o
