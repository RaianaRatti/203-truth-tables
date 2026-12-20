CXX ?= clang++
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra $(shell pkg-config --cflags sdl2 SDL2_image)
LDLIBS := $(shell pkg-config --libs sdl2 SDL2_image)

# The binary stays in code/: the game loads images from <binary dir>/../images/.
BIN := code/truth-tables

$(BIN): code/main.cpp code/font.h code/icons.h
	$(CXX) $(CXXFLAGS) code/main.cpp -o $@ $(LDLIBS)

run: $(BIN)
	./$(BIN)

# Browser build (needs Emscripten: brew install emscripten). Output goes to
# web/, which Cloudflare serves (see wrangler.jsonc). Commit it after building.
WEB_DIR := web
WEB_IMAGES := $(wildcard images/mountain.png)
EMFLAGS := -std=c++17 -O2 -sUSE_SDL=2 -sUSE_SDL_IMAGE=2 -sSDL2_IMAGE_FORMATS='["png"]' \
	-sALLOW_MEMORY_GROWTH=1 --shell-file code/shell.html \
	$(foreach img,$(WEB_IMAGES),--preload-file $(img)@/images/$(notdir $(img)))

web: code/main.cpp code/font.h code/icons.h code/shell.html $(WEB_IMAGES)
	mkdir -p $(WEB_DIR)
	em++ $(EMFLAGS) code/main.cpp -o $(WEB_DIR)/index.html

clean:
	rm -f $(BIN)

.PHONY: run web clean
