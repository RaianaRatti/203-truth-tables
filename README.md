# Truth Tables

A small C++ / SDL2 game for learning truth tables (EECS 203).

Pillars scroll toward you in pairs. Solid pillars are **true**, see-through pillars are **false**, and the symbol between them (∨, ∧, →, ↔, or ¬ on a single pillar) tells you how to combine them. Land on the ones that come out true. False ones blink and drop out from under you, so double jump over them.

![Title screen](README-images/truth-tables-starter.png)

![Gameplay](README-images/truth-tables-gameplay.png)

## Run

Requires SDL2 and SDL2_image (`brew install sdl2 sdl2_image`).

```
cd code
make run
```

Space, click, or Up to jump (twice for a double jump).
