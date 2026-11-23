CXX ?= g++
CC ?= gcc

CPPFLAGS ?= -Iinclude
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Wpedantic
LDFLAGS ?= -Wl,-rpath-link,/usr/lib64:/lib
LDLIBS ?= -lglfw -lGL -lm

TARGET := neowave-poc

CPP_SOURCES := \
	src/main.cpp \
	src/render/renderer.cpp \
	src/render/fbo_cache.cpp \
	src/ui/layout.cpp \
	src/ui/ui.cpp \
	src/ui/overlay.cpp \
	src/model/arrangement.cpp

C_SOURCES := \
	src/audio/engine.c

OBJECTS := $(CPP_SOURCES:.cpp=.o) $(C_SOURCES:.c=.o)

.PHONY: all clean run

all: $(TARGET)

$(TARGET): $(OBJECTS)
	$(CXX) $(LDFLAGS) -o $@ $(OBJECTS) $(LDLIBS)

%.o: %.cpp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c -o $@ $<

%.o: %.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

run: $(TARGET)
	./$(TARGET)

clean:
	rm -f $(TARGET) $(OBJECTS)
