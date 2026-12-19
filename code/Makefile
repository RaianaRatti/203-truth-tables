CXX ?= clang++
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra $(shell pkg-config --cflags sdl2 SDL2_image)
LDLIBS := $(shell pkg-config --libs sdl2 SDL2_image)

truth-tables: main.cpp font.h
	$(CXX) $(CXXFLAGS) main.cpp -o $@ $(LDLIBS)

run: truth-tables
	./truth-tables

# Browser build (needs Emscripten: brew install emscripten). Output goes to
# ../web/, which Cloudflare serves (see ../wrangler.jsonc). Commit it after building.
WEB_DIR := ../web
WEB_IMAGES := $(wildcard ../images/mountain.png ../images/player.png)
EMFLAGS := -std=c++17 -O2 -sUSE_SDL=2 -sUSE_SDL_IMAGE=2 -sSDL2_IMAGE_FORMATS='["png"]' \
	-sALLOW_MEMORY_GROWTH=1 --shell-file shell.html \
	$(foreach img,$(WEB_IMAGES),--preload-file $(img)@/images/$(notdir $(img)))

web: main.cpp font.h shell.html $(WEB_IMAGES)
	mkdir -p $(WEB_DIR)
	em++ $(EMFLAGS) main.cpp -o $(WEB_DIR)/index.html

clean:
	rm -f truth-tables

.PHONY: run web clean
