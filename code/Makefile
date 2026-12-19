CXX ?= clang++
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra $(shell pkg-config --cflags sdl2 SDL2_image)
LDLIBS := $(shell pkg-config --libs sdl2 SDL2_image)

truth-tables: main.cpp font.h
	$(CXX) $(CXXFLAGS) main.cpp -o $@ $(LDLIBS)

run: truth-tables
	./truth-tables

clean:
	rm -f truth-tables

.PHONY: run clean
