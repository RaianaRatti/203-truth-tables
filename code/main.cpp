// Truth Tables — EECS 203 game, level 1.
//
// Pairs of pillars scroll toward you. A solid pillar is TRUE, a hollow
// (translucent) pillar is FALSE. Between them is an operator:
//   OR  (∨): the pair stays if at least one pillar is TRUE.
//   AND (∧): the pair stays only if both pillars are TRUE.
// Land on pairs that evaluate to TRUE. Pairs that evaluate to FALSE vanish
// under your feet, so jump over them. You can double jump.

#include <SDL.h>
#include <SDL_image.h>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

#include <algorithm>
#include <cmath>
#include <random>
#include <string>
#include <vector>

#include "font.h"

namespace {

constexpr int W = 960;
constexpr int H = 810;

constexpr float SPEED = 330.0f;  // constant, so pair spacing always matches the jump
constexpr int MAX_JUMPS = 2;

constexpr float PLAYER_X = 200.0f;
constexpr float PLAYER_R = 18.0f;

constexpr float PILLAR_W = 52.0f;
constexpr float INNER_GAP = 48.0f;  // where the operator sits
constexpr float GROUP_W = PILLAR_W * 2 + INNER_GAP;
constexpr float NOT_W = 84.0f;  // NOT is a single, wider pole
constexpr float GROUP_GAP = 150.0f;  // between two pairs at the same height

// The jump is derived from the spacing: a single jump travels exactly
// GROUP_GAP + half a pair. Jump from the middle of a pair and you land on the
// start of the next one; jump from the end and you land on its middle. Where
// you land depends only on where you jumped, so nothing drifts over time.
// (Pairs at different heights get their gap adjusted to keep this true.)
constexpr float JUMP_HEIGHT = 110.0f;
constexpr float JUMP_DIST = GROUP_GAP + GROUP_W / 2;
constexpr float AIR_TIME = JUMP_DIST / SPEED;
constexpr float GRAVITY = 8 * JUMP_HEIGHT / (AIR_TIME * AIR_TIME);
constexpr float JUMP_V = GRAVITY * AIR_TIME / 2;
// The mid-air jump is stronger so a double jump clears a whole FALSE pair.
constexpr float AIR_JUMP_V = JUMP_V * 1.6f;

// Land on a FALSE pair and it blinks BLINK_COUNT times, then drops away.
constexpr int BLINK_COUNT = 2;
constexpr float BLINK_PERIOD = 0.18f;  // seconds per on/off cycle
constexpr float MIN_TOP = 440.0f;
constexpr float MAX_TOP = 680.0f;
constexpr float MAX_STEP = 40.0f;  // max height change between neighbors

constexpr char OR_SYM = '\x01';
constexpr char AND_SYM = '\x02';
constexpr char IMPLIES_SYM = '\x03';
constexpr char IFF_SYM = '\x04';
constexpr char NOT_SYM = '\x05';

const SDL_Color WHITE{235, 242, 255, 255};
const SDL_Color OUTLINE{170, 210, 255, 255};
const SDL_Color GOOD{120, 255, 170, 255};
const SDL_Color BAD{255, 110, 110, 255};

enum class Op { And, Or, Implies, Iff, Not };  // Not uses only `a`

struct Group {
    float x;
    float top;
    bool a, b;
    Op op;
    enum class State { Pending, Stayed, Blinking, Vanishing } state = State::Pending;
    float fade = 1.0f;  // alpha multiplier while vanishing
    float sink = 0.0f;  // how far it has dropped while vanishing
    float blinkTime = 0.0f;
    bool scored = false;

    bool blinkOn() const {
        return state != State::Blinking || std::fmod(blinkTime, BLINK_PERIOD) < BLINK_PERIOD / 2;
    }

    bool result() const {
        switch (op) {
            case Op::And: return a && b;
            case Op::Or: return a || b;
            case Op::Implies: return !a || b;
            case Op::Iff: return a == b;
            case Op::Not: return !a;
        }
        return false;
    }
    float width() const { return op == Op::Not ? NOT_W : GROUP_W; }
    float right() const { return x + width(); }
    bool solid() const { return state != State::Vanishing; }

    char symbol() const {
        switch (op) {
            case Op::And: return AND_SYM;
            case Op::Or: return OR_SYM;
            case Op::Implies: return IMPLIES_SYM;
            case Op::Iff: return IFF_SYM;
            case Op::Not: return NOT_SYM;
        }
        return '?';
    }

    std::string expr() const {
        std::string s;
        if (op == Op::Not) {
            s += NOT_SYM;
            s += a ? 'T' : 'F';
        } else {
            s += a ? 'T' : 'F';
            s += ' ';
            s += symbol();
            s += ' ';
            s += b ? 'T' : 'F';
        }
        s += " = ";
        s += result() ? 'T' : 'F';
        return s;
    }
};

struct Platform {
    float x, w, top;
};

struct Drop {
    float x, y, vx, vy, r;
};

struct Popup {
    std::string text;
    float x, y, t;
    SDL_Color color;
};

enum class Mode { Title, Rules, Playing, GameOver };

struct Game {
    Mode mode = Mode::Title;
    std::mt19937 rng{std::random_device{}()};

    Platform start{};
    std::vector<Group> groups;
    std::vector<Popup> popups;

    float y = 0, vy = 0;
    // Jiggle: a bouncy spring. squash > 0 is flattened, < 0 is stretched tall.
    float squash = 0, squashVel = 0;
    float roll = 0;  // rolling angle, for the dot on the rim
    int jumps = MAX_JUMPS;
    bool grounded = false;
    bool doomed = false;   // stepped on a FALSE pair; falling to defeat
    bool crashed = false;  // hit a pillar's side; world stops and the ball drops
    float wallX = 0;       // the side you splatted against
    float wallStick = 0;   // seconds left stuck to the wall before sliding off
    std::vector<Drop> drops;  // splatter
    float time = 0;
    float gameOverTimer = 0;

    int score = 0;
    int best = 0;
    std::string deathTitle;
    std::string deathExpr;


    void reset() {
        start = {-20, PLAYER_X + 260, 600};
        groups.clear();
        popups.clear();
        y = start.top - PLAYER_R;
        vy = 0;
        squash = squashVel = 0;
        jumps = MAX_JUMPS;
        grounded = true;
        doomed = false;
        crashed = false;
        drops.clear();
        score = 0;
        deathTitle.clear();
        deathExpr.clear();
        spawnUntil(W + 300);
    }

    void spawnUntil(float limit) {
        while (true) {
            float lastRight = groups.empty() ? start.x + start.w : groups.back().right();
            float lastTop = groups.empty() ? start.top : groups.back().top;
            if (lastRight > limit) break;
            // Never two FALSE pairs in a row: a double jump clears only one pair.
            bool prevFalse = !groups.empty() && !groups.back().result();
            float lastHalfW = (groups.empty() ? GROUP_W : groups.back().width()) / 2;
            groups.push_back(makeGroup(lastRight - lastHalfW, lastTop, prevFalse));
        }
    }

    // Horizontal distance a single jump covers when landing `rise` px higher.
    static float jumpDist(float rise) {
        float airTime = (JUMP_V + std::sqrt(JUMP_V * JUMP_V - 2 * GRAVITY * rise)) / GRAVITY;
        return SPEED * airTime;
    }

    // prevMid: the middle of the previous pair. Jumping from there lands on this one's start.
    Group makeGroup(float prevMid, float prevTop, bool mustBeTrue) {
        std::uniform_real_distribution<float> step(-MAX_STEP, MAX_STEP);
        std::bernoulli_distribution coin(0.5);
        Group g{};
        g.top = std::clamp(prevTop + step(rng), MIN_TOP, MAX_TOP);
        g.x = prevMid + jumpDist(prevTop - g.top);
        std::uniform_int_distribution<int> pickOp(0, 4);
        do {
            g.a = coin(rng);
            g.b = coin(rng);
            g.op = static_cast<Op>(pickOp(rng));
        } while (mustBeTrue && !g.result());
        return g;
    }

    void jump() {
        if (mode == Mode::Rules) {
            mode = Mode::Title;
            return;
        }
        if (mode == Mode::Title) {
            reset();
            mode = Mode::Playing;
            return;
        }
        if (mode == Mode::GameOver) {
            if (gameOverTimer > 0.4f) {
                reset();
                mode = Mode::Playing;
            }
            return;
        }
        if (doomed || jumps <= 0) return;
        vy = jumps == MAX_JUMPS ? -JUMP_V : -AIR_JUMP_V;
        --jumps;
        squashVel -= 7.0f;  // spring up tall
        grounded = false;
    }

    void addPopup(const Group& g) {
        popups.push_back({g.expr(), g.x + g.width() / 2, g.top - 95, 0, g.result() ? GOOD : BAD});
    }

    void die(const std::string& title, const Group* cause) {
        mode = Mode::GameOver;
        gameOverTimer = 0;
        best = std::max(best, score);
        deathTitle = title;
        if (cause) {
            deathExpr = cause->expr();
        }
    }

    void update(float dt) {
        time += dt;
        for (auto& p : popups) {
            p.t += dt;
            p.y -= 40 * dt;
        }
        popups.erase(std::remove_if(popups.begin(), popups.end(), [](const Popup& p) { return p.t > 1.4f; }),
                     popups.end());

        if (mode == Mode::GameOver) {
            gameOverTimer += dt;
            return;
        }
        if (mode != Mode::Playing) return;

        // Scroll the world (it stops if you crash, so the ball drops in place).
        float dx = crashed ? 0.0f : SPEED * dt;
        start.x -= dx;
        for (auto& g : groups) {
            g.x -= dx;
            if (g.state == Group::State::Blinking) {
                g.blinkTime += dt;
                if (g.blinkTime >= BLINK_COUNT * BLINK_PERIOD) g.state = Group::State::Vanishing;
            }
            if (g.state == Group::State::Vanishing) {
                g.fade = std::max(0.0f, g.fade - dt * 2.5f);
                g.sink += 400 * dt;
            }
        }
        groups.erase(std::remove_if(groups.begin(), groups.end(), [](const Group& g) { return g.right() < -60; }),
                     groups.end());
        spawnUntil(W + 300);

        // Player physics.
        float prevBottom = y + PLAYER_R;
        // Exact constant-acceleration step, so real jumps match jumpDist().
        if (wallStick > 0) {
            wallStick -= dt;  // stuck to the wall: hang there for a moment
        } else {
            y += vy * dt + 0.5f * GRAVITY * dt * dt;
            vy += GRAVITY * dt;
        }
        for (auto& d : drops) {
            d.x += d.vx * dt;
            d.y += d.vy * dt;
            d.vy += GRAVITY * dt;
        }
        float left = PLAYER_X - PLAYER_R;
        float right = PLAYER_X + PLAYER_R;

        bool supported = false;
        auto collide = [&](float pl, float pr, float top, Group* g) {
            if (right <= pl || left >= pr) return;
            if (vy >= 0 && prevBottom <= top + 1 && y + PLAYER_R >= top) {
                y = top - PLAYER_R;
                if (!grounded) squashVel += vy * 0.012f;  // splat on landing
                vy = 0;
                supported = true;
                if (!doomed) jumps = MAX_JUMPS;
                if (g && g->state == Group::State::Pending) {
                    if (g->result()) {
                        addPopup(*g);
                        g->state = Group::State::Stayed;
                        g->scored = true;
                        ++score;
                    } else {
                        // FALSE: blink, then drop out from under you. No escaping.
                        g->state = Group::State::Blinking;
                        doomed = true;
                        jumps = 0;
                        deathTitle = "IT VANISHED!";
                        deathExpr = g->expr();
                    }
                }
            } else if (y + PLAYER_R > top + 2) {
                // Splat against the side, hang for a beat, then slide off.
                crashed = doomed = true;
                jumps = 0;
                wallX = pl;
                wallStick = 0.35f;
                vy = 0;
                squash = -0.4f;  // pancaked flat against the wall
                squashVel = -12.0f;
                std::uniform_real_distribution<float> spreadX(-280.0f, -60.0f);
                std::uniform_real_distribution<float> spreadY(-420.0f, 120.0f);
                std::uniform_real_distribution<float> size(2.0f, 4.5f);
                for (int i = 0; i < 9; ++i) drops.push_back({pl, y, spreadX(rng), spreadY(rng), size(rng)});
                deathTitle = "CRASHED!";
            }
        };

        if (!crashed) {
            collide(start.x, start.x + start.w, start.top, nullptr);
            for (auto& g : groups) {
                if (g.solid()) collide(g.x, g.right(), g.top, &g);
                if (crashed) break;
            }
        }
        grounded = supported;

        // Underdamped spring so the blob wobbles several times before settling.
        constexpr float STIFFNESS = 700.0f;
        constexpr float DAMPING = 5.0f;
        squashVel += (-STIFFNESS * squash - DAMPING * squashVel) * dt;
        float maxSquash = crashed ? 0.7f : 0.45f;
        squash = std::clamp(squash + squashVel * dt, -maxSquash, maxSquash);
        roll += dx / PLAYER_R;

        for (auto& g : groups) {
            // Clearing a pair (by landing or jumping over) is worth a point.
            if (!doomed && !g.scored && g.right() < left) {
                g.scored = true;
                ++score;
            }
        }

        if (y - PLAYER_R > H) {
            if (doomed) {
                mode = Mode::GameOver;
                gameOverTimer = 0;
                best = std::max(best, score);
            } else {
                die("YOU FELL!", nullptr);
            }
        }
    }
};

// ---------- drawing helpers ----------

void fillEllipse(SDL_Renderer* r, float cx, float cy, float rx, float ry) {
    for (int dy = static_cast<int>(-ry); dy <= static_cast<int>(ry); ++dy) {
        float t = dy / ry;
        float half = rx * std::sqrt(std::max(0.0f, 1 - t * t));
        SDL_RenderDrawLineF(r, cx - half, cy + dy, cx + half, cy + dy);
    }
}

void outlineRect(SDL_Renderer* r, SDL_FRect rc, int thickness) {
    for (int i = 0; i < thickness; ++i) {
        SDL_FRect o{rc.x + i, rc.y + i, rc.w - 2 * i, rc.h - 2 * i};
        SDL_RenderDrawRectF(r, &o);
    }
}

Uint8 a8(float a) { return static_cast<Uint8>(std::clamp(a, 0.0f, 255.0f)); }

void drawPillar(SDL_Renderer* r, float x, float top, float w, bool value, float fade, SDL_Color outline) {
    SDL_FRect rc{x, top, w, H - top + 10};
    if (value) {
        SDL_SetRenderDrawColor(r, 8, 10, 16, a8(255 * fade));
    } else {
        SDL_SetRenderDrawColor(r, 200, 225, 255, a8(38 * fade));
    }
    SDL_RenderFillRectF(r, &rc);
    SDL_SetRenderDrawColor(r, outline.r, outline.g, outline.b, a8((value ? 255 : 170) * fade));
    outlineRect(r, rc, 2);
}

void drawGroup(SDL_Renderer* r, const Group& g) {
    float top = g.top + g.sink;
    float alpha = g.fade * (g.blinkOn() ? 1.0f : 0.1f);
    SDL_Color outline = g.state == Group::State::Stayed ? GOOD : OUTLINE;
    SDL_Color c = WHITE;
    c.a = a8(255 * alpha);
    std::string op(1, g.symbol());
    int cx = static_cast<int>(g.x + g.width() / 2);

    if (g.op == Op::Not) {
        // One pole with the ¬ drawn on its face.
        drawPillar(r, g.x, top, NOT_W, g.a, alpha, outline);
        font::drawTextCentered(r, op, cx, static_cast<int>(top + 10), 6, c);
        return;
    }
    drawPillar(r, g.x, top, PILLAR_W, g.a, alpha, outline);
    drawPillar(r, g.x + PILLAR_W + INNER_GAP, top, PILLAR_W, g.b, alpha, outline);
    // Biggest scale that fits the symbol in the gap (arrows are wider).
    int scale = std::min(6, static_cast<int>(INNER_GAP - 4) / font::glyphWidth(g.symbol()));
    font::drawTextCentered(r, op, cx, static_cast<int>(top + 8 + (6 - scale) * 3.5f), scale, c);
}

void drawPlayer(SDL_Renderer* r, SDL_Texture* sprite, const Game& game) {
    if (sprite) {
        SDL_FRect dst{PLAYER_X - PLAYER_R * 1.4f, game.y - PLAYER_R * 1.4f, PLAYER_R * 2.8f, PLAYER_R * 2.8f};
        SDL_RenderCopyF(r, sprite, nullptr, &dst);
        return;
    }
    // Placeholder black blob: spring jiggle, plus a stretch from vertical speed.
    float stretch = std::clamp(-std::abs(game.vy) / 3000.0f, -0.15f, 0.0f);
    float idle = game.grounded ? 0.05f * std::sin(game.time * 14) : 0.0f;
    float limit = game.crashed ? 0.75f : 0.5f;
    float s = std::clamp(game.squash + stretch + idle, -limit, limit);
    float rx = PLAYER_R * (1 + s);
    float ry = PLAYER_R * (1 - s);
    float cx = PLAYER_X;
    float cy = game.y + (PLAYER_R - ry);  // keep feet planted
    if (game.crashed) {
        cx = game.wallX - rx;  // stay pressed against the wall
        cy = game.y;
    }

    for (const auto& d : game.drops) {
        SDL_SetRenderDrawColor(r, OUTLINE.r, OUTLINE.g, OUTLINE.b, 255);
        fillEllipse(r, d.x, d.y, d.r + 1.5f, d.r + 1.5f);
        SDL_SetRenderDrawColor(r, 5, 5, 8, 255);
        fillEllipse(r, d.x, d.y, d.r, d.r);
    }

    SDL_SetRenderDrawColor(r, OUTLINE.r, OUTLINE.g, OUTLINE.b, 255);
    fillEllipse(r, cx, cy, rx + 2, ry + 2);
    SDL_SetRenderDrawColor(r, 5, 5, 8, 255);
    fillEllipse(r, cx, cy, rx, ry);

    // White dot near the rim, rolling clockwise so the ball looks like it moves.
    float dotX = cx + (rx - 5) * std::cos(game.roll);
    float dotY = cy + (ry - 5) * std::sin(game.roll);
    SDL_SetRenderDrawColor(r, 255, 255, 255, 255);
    fillEllipse(r, dotX, dotY, 2.5f, 2.5f);
}

constexpr int PANEL_W = 480;
constexpr int PANEL_X = (W - PANEL_W) / 2;

void drawPanel(SDL_Renderer* r, int y, int h) {
    SDL_SetRenderDrawColor(r, 4, 10, 22, 200);
    SDL_Rect rc{PANEL_X, y, PANEL_W, h};
    SDL_RenderFillRect(r, &rc);
    SDL_SetRenderDrawColor(r, OUTLINE.r, OUTLINE.g, OUTLINE.b, 255);
    SDL_RenderDrawRect(r, &rc);
}

void drawLegendPillar(SDL_Renderer* r, int x, int y, bool value) {
    SDL_FRect rc{static_cast<float>(x), static_cast<float>(y), 26, 40};
    if (value) {
        SDL_SetRenderDrawColor(r, 8, 10, 16, 255);
    } else {
        SDL_SetRenderDrawColor(r, 200, 225, 255, 38);
    }
    SDL_RenderFillRectF(r, &rc);
    SDL_SetRenderDrawColor(r, OUTLINE.r, OUTLINE.g, OUTLINE.b, value ? 255 : 170);
    outlineRect(r, rc, 2);
}

// Open book icon in the top-right of the title screen; opens the rules.
// '#' = outline, 'p' = page, '-' = a line of text.
constexpr const char* BOOK[] = {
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
constexpr int BOOK_SCALE = 3;
constexpr SDL_Rect BOOK_RECT{W - 15 * BOOK_SCALE - 20, 20, 15 * BOOK_SCALE, 11 * BOOK_SCALE};

void drawBook(SDL_Renderer* r, bool hover) {
    SDL_Color outline = hover ? WHITE : OUTLINE;
    SDL_Color page{20, 35, 60, 235};
    SDL_Color text = hover ? GOOD : WHITE;
    for (int row = 0; row < 11; ++row) {
        for (int col = 0; BOOK[row][col]; ++col) {
            char ch = BOOK[row][col];
            if (ch == '.') continue;
            SDL_Color c = ch == '#' ? outline : ch == 'p' ? page : text;
            SDL_SetRenderDrawColor(r, c.r, c.g, c.b, c.a);
            SDL_Rect px{BOOK_RECT.x + col * BOOK_SCALE, BOOK_RECT.y + row * BOOK_SCALE, BOOK_SCALE, BOOK_SCALE};
            SDL_RenderFillRect(r, &px);
        }
    }
}

bool overBook(int x, int y) {
    SDL_Point p{x, y};
    SDL_Rect hit{BOOK_RECT.x - 8, BOOK_RECT.y - 8, BOOK_RECT.w + 16, BOOK_RECT.h + 16};
    return SDL_PointInRect(&p, &hit);
}

void drawRules(SDL_Renderer* r) {
    drawPanel(r, 150, 330);
    font::drawTextCentered(r, "HOW TO PLAY", W / 2, 180, 5, WHITE);
    font::drawTextCentered(r, "LAND ON PILLARS THAT ARE TRUE.", W / 2, 260, 2, WHITE);
    font::drawTextCentered(r, "FALSE ONES VANISH - JUMP OVER!", W / 2, 295, 2, WHITE);
    font::drawTextCentered(r, "SPACE / CLICK TO JUMP (X2)", W / 2, 350, 2, OUTLINE);
    font::drawTextCentered(r, "CLICK OR PRESS SPACE TO GO BACK", W / 2, 430, 2, GOOD);
}

void drawTitle(SDL_Renderer* r, bool bookHover) {
    drawPanel(r, 150, 360);
    font::drawTextCentered(r, "TRUTH TABLES", W / 2, 180, 5, WHITE);

    drawLegendPillar(r, PANEL_X + 50, 260, true);
    font::drawText(r, "= TRUE", PANEL_X + 95, 272, 3, WHITE);
    drawLegendPillar(r, PANEL_X + 50, 330, false);
    font::drawText(r, "= FALSE", PANEL_X + 95, 342, 3, WHITE);

    const std::pair<char, const char*> ops[] = {
        {OR_SYM, "OR"}, {AND_SYM, "AND"}, {IMPLIES_SYM, "IMPLIES"}, {IFF_SYM, "IFF"}, {NOT_SYM, "NOT"}};
    int oy = 250;
    for (const auto& [sym, name] : ops) {
        font::drawTextCentered(r, std::string(1, sym), PANEL_X + 265, oy, 3, WHITE);
        font::drawText(r, std::string("= ") + name, PANEL_X + 300, oy, 3, WHITE);
        oy += 38;
    }

    if (static_cast<int>(SDL_GetTicks() / 500) % 2 == 0) {
        font::drawTextCentered(r, "PRESS SPACE TO START", W / 2, 465, 2, GOOD);
    }

    drawBook(r, bookHover);
}

void drawGameOver(SDL_Renderer* r, const Game& g) {
    drawPanel(r, 230, 220);
    font::drawTextCentered(r, g.deathTitle, W / 2, 260, 5, BAD);
    if (!g.deathExpr.empty()) font::drawTextCentered(r, g.deathExpr, W / 2, 330, 5, WHITE);
    font::drawTextCentered(r, "SCORE " + std::to_string(g.score), W / 2, 400, 3, WHITE);
}

void drawHud(SDL_Renderer* r, const Game& g) {
    font::drawTextCentered(r, std::to_string(g.score), W / 2, 40, 6, WHITE);
    // Jump pips: how many jumps are left.
    for (int i = 0; i < MAX_JUMPS; ++i) {
        SDL_Rect pip{20 + i * 22, 20, 14, 14};
        SDL_SetRenderDrawColor(r, OUTLINE.r, OUTLINE.g, OUTLINE.b, 255);
        if (i < g.jumps) {
            SDL_RenderFillRect(r, &pip);
        } else {
            SDL_RenderDrawRect(r, &pip);
        }
    }
}

// Images live in truth-tables/images/ on desktop; the web build preloads them into /images/.
std::string imagePath(const std::string& name) {
#ifdef __EMSCRIPTEN__
    return "/images/" + name;
#else
    char* base = SDL_GetBasePath();
    std::string path = (base ? std::string(base) : std::string()) + "../images/" + name;
    SDL_free(base);
    return path;
#endif
}

// On the web a failed start otherwise leaves a blank page, so say what happened.
void reportStartupFailure(const char* what) {
    SDL_Log("%s failed: %s", what, SDL_GetError());
#ifdef __EMSCRIPTEN__
    EM_ASM({
        var msg = document.createElement('p');
        msg.textContent = "Your browser couldn't start the game's graphics. " +
                          "Try a recent Chrome or Firefox with hardware acceleration turned on.";
        msg.style.cssText = 'color:#e8eefc;font:18px sans-serif;text-align:center;max-width:32em;padding:16px';
        document.body.replaceChildren(msg);
    });
#endif
}

struct App {
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    SDL_Texture* background = nullptr;
    SDL_Rect bgSrc{0, 0, 0, 0};
    SDL_Texture* sprite = nullptr;
    Game game;
    Uint64 last = 0;
    bool running = true;
    bool bookHover = false;
};

void frame(App& app) {
    Game& game = app.game;
    SDL_Renderer* renderer = app.renderer;

    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_QUIT) app.running = false;
        if (e.type == SDL_KEYDOWN && !e.key.repeat) {
            switch (e.key.keysym.sym) {
                case SDLK_ESCAPE:
                    if (game.mode == Mode::Rules) {
                        game.mode = Mode::Title;
                    } else {
                        app.running = false;
                    }
                    break;
                case SDLK_r:
                    if (game.mode == Mode::Title) game.mode = Mode::Rules;
                    break;
                case SDLK_SPACE:
                case SDLK_UP:
                case SDLK_w: game.jump(); break;
                default: break;
            }
        }
        if (e.type == SDL_MOUSEMOTION) app.bookHover = overBook(e.motion.x, e.motion.y);
        if (e.type == SDL_MOUSEBUTTONDOWN) {
            if (game.mode == Mode::Title && overBook(e.button.x, e.button.y)) {
                game.mode = Mode::Rules;
            } else {
                game.jump();
            }
        }
    }

    Uint64 now = SDL_GetPerformanceCounter();
    float dt = static_cast<float>(now - app.last) / SDL_GetPerformanceFrequency();
    app.last = now;
    game.update(std::min(dt, 1.0f / 30.0f));

    if (app.background) {
        SDL_RenderCopy(renderer, app.background, &app.bgSrc, nullptr);
    } else {
        SDL_SetRenderDrawColor(renderer, 10, 30, 55, 255);
        SDL_RenderClear(renderer);
    }

    if (game.mode == Mode::Playing || game.mode == Mode::GameOver) {
        SDL_FRect startRc{game.start.x, game.start.top, game.start.w, H - game.start.top + 10};
        SDL_SetRenderDrawColor(renderer, 8, 10, 16, 255);
        SDL_RenderFillRectF(renderer, &startRc);
        SDL_SetRenderDrawColor(renderer, OUTLINE.r, OUTLINE.g, OUTLINE.b, 255);
        outlineRect(renderer, startRc, 2);

        for (const auto& g : game.groups) drawGroup(renderer, g);
        drawPlayer(renderer, app.sprite, game);

        for (const auto& p : game.popups) {
            SDL_Color c = p.color;
            c.a = a8(255 * (1 - p.t / 1.4f));
            font::drawTextCentered(renderer, p.text, static_cast<int>(p.x), static_cast<int>(p.y), 3, c);
        }
        drawHud(renderer, game);
    }

    if (game.mode == Mode::Title) drawTitle(renderer, app.bookHover);
    if (game.mode == Mode::Rules) drawRules(renderer);
    if (game.mode == Mode::GameOver) drawGameOver(renderer, game);

    SDL_RenderPresent(renderer);
}

}  // namespace

int main(int, char*[]) {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        SDL_Log("SDL_Init failed: %s", SDL_GetError());
        return 1;
    }
    IMG_Init(IMG_INIT_PNG);

    SDL_Window* window = SDL_CreateWindow("Truth Tables", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, W, H,
                                          SDL_WINDOW_ALLOW_HIGHDPI);
    if (!window) {
        reportStartupFailure("SDL_CreateWindow");
        return 1;
    }
    SDL_Renderer* renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    // No GPU / WebGL (school laptops, headless browsers): fall back to the software renderer.
    if (!renderer) {
        SDL_Log("Accelerated renderer unavailable (%s); using software", SDL_GetError());
        renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
    }
    if (!renderer) {
        reportStartupFailure("SDL_CreateRenderer");
        return 1;
    }
    SDL_RenderSetLogicalSize(renderer, W, H);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);

    SDL_Texture* background = IMG_LoadTexture(renderer, imagePath("mountain.png").c_str());
    if (!background) SDL_Log("No background: %s", IMG_GetError());
    // The image is portrait; show a full-width band of it centered on the mountains.
    SDL_Rect bgSrc{0, 0, 0, 0};
    if (background) {
        SDL_QueryTexture(background, nullptr, nullptr, &bgSrc.w, &bgSrc.h);
        int bandH = bgSrc.w * H / W;
        bgSrc.y = std::clamp(bgSrc.h * 5 / 24, 0, bgSrc.h - bandH);
        bgSrc.h = bandH;
    }
    // Drop a PNG here to replace the placeholder blob.
    SDL_Texture* sprite = IMG_LoadTexture(renderer, imagePath("player.png").c_str());

    static App app;  // static: outlives main() when the browser drives the loop
    app.window = window;
    app.renderer = renderer;
    app.background = background;
    app.bgSrc = bgSrc;
    app.sprite = sprite;
    app.game.reset();
    app.last = SDL_GetPerformanceCounter();

#ifdef __EMSCRIPTEN__
    // The browser owns the loop; Esc/quit do nothing on the web.
    emscripten_set_main_loop_arg([](void* arg) { frame(*static_cast<App*>(arg)); }, &app, 0, true);
#else
    while (app.running) frame(app);
#endif

    if (sprite) SDL_DestroyTexture(sprite);
    if (background) SDL_DestroyTexture(background);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    IMG_Quit();
    SDL_Quit();
    return 0;
}
