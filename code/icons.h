// Multi-color pixel-art icons. '.' = transparent.
#pragma once

#include <SDL.h>

namespace icons {

// Open book. '#' = outline, 'p' = page, '-' = a line of text.
constexpr int BOOK_W = 15;
constexpr int BOOK_H = 11;
constexpr const char* BOOK[BOOK_H] = {
    "..###.....###..",
    ".#ppp##.##ppp#.",
    ".#p--pp#pp--p#.",
    ".#ppppp#ppppp#.",
    ".#p---p#p---p#.",
    ".#ppppp#ppppp#.",
    ".#p---p#p---p#.",
    ".#ppppp#ppppp#.",
    "##pppp###pppp##",
    "#.####.#.####.#",
    ".######.######.",
};

inline void drawBook(SDL_Renderer* r, int x, int y, int scale, SDL_Color outline, SDL_Color page, SDL_Color text) {
    for (int row = 0; row < BOOK_H; ++row) {
        for (int col = 0; col < BOOK_W; ++col) {
            char ch = BOOK[row][col];
            if (ch == '.') continue;
            SDL_Color c = ch == '#' ? outline : ch == 'p' ? page : text;
            SDL_SetRenderDrawColor(r, c.r, c.g, c.b, c.a);
            SDL_Rect px{x + col * scale, y + row * scale, scale, scale};
            SDL_RenderFillRect(r, &px);
        }
    }
}

}  // namespace icons
