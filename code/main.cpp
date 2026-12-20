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
#include "icons.h"

namespace {

constexpr int W = 960; // width of screen
constexpr int H = 810; // height of screen

constexpr float SPEED = 330.0f; // speed
constexpr int MAX_JUMPS = 2; // max jumps

constexpr float PLAYER_X = 200.0f; // player x-pos
constexpr float PLAYER_R = 18.0f; // player y-pos

constexpr float PILLAR_W = 52.0f; // pillar width
constexpr float INNER_GAP = 48.0f;  // gap between pillars (where operator sits)
constexpr float GROUP_W = PILLAR_W * 2 + INNER_GAP; // total width
constexpr float NOT_W = 84.0f;  // NOT --> single, wider pole
constexpr float GROUP_GAP = 150.0f; // gap between two groups

// Jump at middle of pair --> land on start of next one
// Jump at end of pair --> land in middle of next one
// Pairs at different heights get gap adjusted to keep this true
constexpr float JUMP_HEIGHT = 110.0f;
constexpr float JUMP_DIST = GROUP_GAP + GROUP_W / 2; // single jump
constexpr float AIR_TIME = JUMP_DIST / SPEED; // time in air
constexpr float GRAVITY = 8 * JUMP_HEIGHT / (AIR_TIME * AIR_TIME); // gravity
constexpr float JUMP_V = GRAVITY * AIR_TIME / 2; // jump initial velocity
constexpr float AIR_JUMP_V = JUMP_V * 1.6f; // second jump initial velocity

// False pair --> blinks BLINK_COUNT times + drops away
constexpr int BLINK_COUNT = 2;
constexpr float BLINK_PERIOD = 0.18f; // seconds per on/off cycle
constexpr float MIN_TOP = 440.0f; // min pillar height
constexpr float MAX_TOP = 680.0f; // max pillar height
constexpr float MAX_STEP = 40.0f;  // max height change between neighbors

// ∨, ∧, → are not single char in C++ (take several bytes each so font can't look them up one character at a time)
constexpr char OR_SYM = '\x01';
constexpr char AND_SYM = '\x02';
constexpr char IMPLIES_SYM = '\x03';
constexpr char IFF_SYM = '\x04';
constexpr char NOT_SYM = '\x05';

const SDL_Color WHITE{235, 242, 255, 255}; // text
const SDL_Color OUTLINE{170, 210, 255, 255}; // light blue, accents
const SDL_Color GOOD{120, 255, 170, 255}; // true
const SDL_Color BAD{255, 110, 110, 255}; // false

// Each pair (Group) stores two true/false values (a and b), except Not only stores a
enum class Op {And, Or, Implies, Iff, Not}; 

struct Group {
    float x; // how far from left edge of Group starts (in pixels)
    float top; // how far down top of window pair's top surface is (in pixels)
    bool a; // True / False
    bool b; // True / False
    Op op; // operator

    enum class State {Pending, Stayed, Blinking, Vanishing};
    State state = State::Pending;

    float fade = 1.0f; // alpha multiplier, how visible pair is
    float sink = 0.0f; // how many pixels the pair has dropped
    float blinkTime = 0.0f; // counts up while pair blinks (in seconds)
    bool scored = false; // whether point was counted for it

    // Returns whether a pair should look "on" (non-blinking) right now - false pair is on for first half of BLINK_PERIOD
    bool blinkOn() const {
        if (state != State::Blinking) {
            return true;
        }

        float timeInCycle = std::fmod(blinkTime, BLINK_PERIOD); // % (remainder) for decimals (float mod)
        bool inFirstHalf = timeInCycle < BLINK_PERIOD / 2;
        
        return inFirstHalf;
    }

    // result of operator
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

    // returns how wide the pair is (in pixels) - basically, a NOT will be different
    float width() const { 
        if (op == Op::Not) {
            return NOT_W;
        } else {
            return GROUP_W;
        }
    }

    // returns the location of the right edge of the pair (in pixels)
    float right() const { 
        return x + width();
    }

    // returns whether the pair is solid
    bool solid() const {
        return (state != State::Vanishing);
    }

    // returns symbol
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

    // builds text of the pair's logic expression as string so game can display it
    // Ex: ¬T = F, F → T = T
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
}; // Group

// Plain starting ledge player begins on
struct Platform {
    float x; // left edge of platform (in pixels)
    float w; // width in pixels
    float top; // height of top surface
};

// One splatter droplet, when you crash into side of pillar
struct Drop {
    float x; // current x-pos
    float y; // current y-pos
    float vx; // horizontal speed (randomly between -60 to -280)
    float vy; // vertical speed (mostly randomly upward, then acted on by gravity)
    float r; // radius (randomly 2 to 4.5 pixels)
};

// Floating text after landing on a pair
struct Popup {
    std::string text; // expression
    float x, y; // where it's drawn (y shrinks over time, so it floats up over time)
    float t; // age in seconds, controls fade
    SDL_Color color; // color (green vs red)
};

enum class Mode {Title, Rules, Playing, GameOver};

struct Game {

    // START - TITLE SCREEN
    Mode mode = Mode::Title;
    std::mt19937 rng{std::random_device{}()}; // creates game's random number generator (rng) + seeds it with fresh random starting value so each run is differnt

    Platform start{};
    std::vector<Group> groups;
    std::vector<Popup> popups;

    float y = 0, vy = 0;

    // JIGGLE
    float squash = 0;           // squash > 0 --> flattened, squash < 0 --> stretched tall
    float squashVel = 0;
    float roll = 0;             // rolling angle, for the dot on the rim
    int jumps = MAX_JUMPS;
    bool grounded = false;
    bool doomed = false;        // stepped on a FALSE pair; falling to defeat
    bool crashed = false;       // hit a pillar's side; world stops and the ball drops
    float wallX = 0;            // the side you splatted against
    float wallStick = 0;        // seconds left stuck to the wall before sliding off
    std::vector<Drop> drops;    // splatter
    float time = 0;
    float gameOverTimer = 0;

    int score = 0;
    int best = 0;

    std::string deathTitle;
    std::string deathExpr;

    // RESET
    void reset() {
        start = {-20, PLAYER_X + 260, 600}; // platform_X_pos, platform_width, platform_top
        groups.clear(); // curerntly existing + lined up pairs cleared
        popups.clear(); // all popups cleared
        y = start.top - PLAYER_R; // player y reset
        vy = 0; // player vy reset
        squash = squashVel = 0; // squash reset
        jumps = MAX_JUMPS;
        grounded = true; // player on platform again
        doomed = false;
        crashed = false;
        drops.clear(); // no splatters
        score = 0;
        deathTitle.clear();
        deathExpr.clear();
        spawnUntil(W + 300);
    }

    // keeps creating new pairs, until last one reaches past the x position - limit (to the right)
    void spawnUntil(float limit) {
        while (true) {
            float lastRight; // right pos. of last thing ball was on (i.e. is currently on)
            float lastTop; // top pos. of last thing ball was on (i.e. is currently on)

            if (groups.empty()) {
                lastRight = start.x + start.w;
                lastTop = start.top;
            } else {
                lastRight = groups.back().right();
                lastTop = groups.back().top;
            }

            if (lastRight > limit) break;

            // Avoid two FALSE pairs in a row
            bool prevFalse = !groups.empty() && !groups.back().result();

            // Creating the next pair + add it to end of list
            float lastHalfW; // half width of previous thing

            if (groups.empty()) {
                lastHalfW = GROUP_W;
            } else {
                lastHalfW = groups.back().width() / 2;
            }

            // make the pair, lastRight - lastHalfW because we want middle of previous pair
            // Why: RULE - if you jump from middle of previous pair, you will land at the start of the next
            groups.push_back(makeGroup(lastRight - lastHalfW, lastTop, prevFalse));
        }
    }

    // Horizontal distance a single jump covers when landing 'rise' px higher
    static float jumpDist(float rise) {
        float airTime = (JUMP_V + std::sqrt(JUMP_V * JUMP_V - 2 * GRAVITY * rise)) / GRAVITY;
        return SPEED * airTime;
    }

    // prevMid = middle of previous pair
    // prevTop = top of previous pair
    // mustBeTrue = true if last pair was false (prevFalse) - one case where new pair has to be true
    Group makeGroup(float prevMid, float prevTop, bool mustBeTrue) {

        // creating objects for distributions
        std::uniform_real_distribution<float> step(-MAX_STEP, MAX_STEP); // equal chance to 2*MAX_STEP steps
        std::bernoulli_distribution coin(0.5); // gives 50/50 chance
        std::uniform_int_distribution<int> pickOp(0, 4); // 5 steps, for opcode

        // new group
        Group g{};
        g.top = std::clamp(prevTop + step(rng), MIN_TOP, MAX_TOP); // clamp keeps a value inside a range (returns low / high if value generated too low / high)
        g.x = prevMid + jumpDist(prevTop - g.top); // jumpDist = horizontal dist. a single dist can cover when jumping 'rise' px higher

        // rng = random number generator
        do {
            g.a = coin(rng); // true / false
            g.b = coin(rng); // true / false
            g.op = static_cast<Op>(pickOp(rng));
        } while (mustBeTrue && !g.result());

        return g;
    }

    // Changes pages depending on if space / up pressed
    void jump() {

        // if on rules, move to title
        if (mode == Mode::Rules) {
            mode = Mode::Title;
            return;
        }

        // if on title, reset and move to playing
        if (mode == Mode::Title) {
            reset();
            mode = Mode::Playing;
            return;
        }

        // if on gameover, reset and go to playing
        if (mode == Mode::GameOver) {
            if (gameOverTimer > 0.4f) { // short timer to avoid restarting by accidental click meant to jump
                reset();
                mode = Mode::Playing;
            }
            return;
        }

        // perform the actual jump
        if (doomed || jumps <= 0) return; // jumps <= 0 means you've used up all your jumps

        // vy = vertical speed, negative means up
        // if you have all your jumps, you're on the ground, this is the first jump so uses JUMP_V
        // else it's a second jump mid-air, so uses AIR_JUMP_V
        if (jumps == MAX_JUMPS) {
            vy = -JUMP_V;
        } else {
            vy = -AIR_JUMP_V;
        }
    
        --jumps;

        // Stretch player tall due to jump
        squashVel -= 7.0f;

        // one jump, or two --> grouned = false
        grounded = false;
    }

    // adds popups to popups vector
    void addPopup(const Group& g) {
        popups.push_back({g.expr(), g.x + g.width() / 2, g.top - 95, 0, g.result() ? GOOD : BAD});
    }

    // state if you died
    void die(const std::string& title, const Group* cause) {
        mode = Mode::GameOver;
        gameOverTimer = 0;

        best = std::max(best, score);

        deathTitle = title;

        if (cause) deathExpr = cause->expr();
        else deathExpr = "TO THE VALLEY!";
    }

    // UPDATE
    void update(float dt) {

        // update time
        time += dt;

        // update popups' time + y-location
        for (auto& p : popups) {
            p.t += dt;
            p.y -= 40 * dt;
        }

        // remove popups after a certain time (1.4 seconds old or older)
        for (size_t i = 0; i < popups.size();) {
            if (popups[i].t > 1.4f) {
                popups.erase(popups.begin() + i);
            } else {
                ++i;
            }
        }

        // update only gameOverTimer ßon gameover and return
        if (mode == Mode::GameOver) {
            gameOverTimer += dt;
            return;
        }

        // do not update on anything except playing
        if (mode != Mode::Playing) return;

        // scroll the world
        // it stops if you crash, so ball drops in place
        float dx;
        if (crashed) dx = 0.0f;
        else dx = SPEED * dt;

        start.x -= dx; // scroll the platform

        for (auto& g : groups) {
            g.x -= dx; // scroll all the pairs

            if (g.state == Group::State::Blinking) { // if blinking, add to blink time
                g.blinkTime += dt;

                if (g.blinkTime >= BLINK_COUNT * BLINK_PERIOD) { // if blinktime too large, set to vanishing
                    g.state = Group::State::Vanishing;
                }
            }

            if (g.state == Group::State::Vanishing) {
                g.fade = std::max(0.0f, g.fade - dt * 2.5f); // 1.0 (fully visible) --> -2.5 per second (i.e. pair disappears in 0.4 seconds)
                g.sink += 400 * dt; // sink grows up 400 pixels per second (pair is drawn at top + sink so it slides down screen)
            }
        }

        // eliminate groups too far off to the left
        for (size_t i = 0; i < groups.size(); ) {
            if (groups[i].right() < -60) {
                groups.erase(groups.begin() + i);
            } else {
                ++i;
            }
        }
        
        spawnUntil(W + 300); // spawn new pairs

        // PLAYER PHYSICS
        float prevBottom = y + PLAYER_R; // where bottom of player was before this frame's movement - differentiates landing on top of pillar vs. hitting its side

        // stuck to wall - hang to it for wallStick seconds
        if (wallStick > 0) {
            wallStick -= dt;
        } 
        
        // else just fall
        else {
            y += vy * dt + 0.5f * GRAVITY * dt * dt;
            vy += GRAVITY * dt;
        }

        // animate all the drops
        for (auto& d : drops) {
            d.x += d.vx * dt;
            d.y += d.vy * dt;
            d.vy += GRAVITY * dt;
        }

        float left = PLAYER_X - PLAYER_R;
        float right = PLAYER_X + PLAYER_R;

        bool supported = false; // tracks whether player is standing on something in this frame

        // lambda - collide() - pl + pr = player left + player right edges
        auto collide = [&](float pl, float pr, float top, Group* g) {

            // not lined up horizontally (player to left or right of column), do nothing
            if (right <= pl || left >= pr) return;

            // if landed on top
            if (vy >= 0 && prevBottom <= top + 1 && y + PLAYER_R >= top) {

                y = top - PLAYER_R; // snap player exactly onto surface
                if (!grounded) squashVel += vy * 0.012f; // splat on landing (!grounded is true if player was in the air)
                vy = 0; // stop falling
                supported = true; // supported (player standing on something in this frame) = true

                if (!doomed) jumps = MAX_JUMPS; // reset jumps

                if (g && g->state == Group::State::Pending) { // player not landed on pair yet

                    // if g result = true (correct landing), update popup values, state, score
                    if (g->result()) { // returns a (operator) b (true / false)
                        addPopup(*g);
                        g->state = Group::State::Stayed;
                        g->scored = true;
                        ++score;
                    } 
                    
                    // if g result = false (wrong landing), blink and drop out
                    else {
                        g->state = Group::State::Blinking;
                        doomed = true;
                        jumps = 0;
                        deathTitle = "IT VANISHED!";
                        deathExpr = g->expr();
                    }
                }

            }
            
            // if did not land on top
            else if (y + PLAYER_R > top + 2) {

                // Splat against side + hang + slide off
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

                // create all 9 drops
                for (int i = 0; i < 9; ++i) {
                    drops.push_back({pl, y, spreadX(rng), spreadY(rng), size(rng)}); // rng = random number generator
                }
                deathTitle = "CRASHED!";
            }
        };

        // handles all contact with platforms (landing / standing, crashing into side, nothing nearby)
        if (!crashed) {
            collide(start.x, start.x + start.w, start.top, nullptr);

            // checks player against every pair in level
            for (auto& g : groups) {
                // g.solid() - skip pairs that are vanishing because you fall through those
                // collide() - checks whether player is touching this pair, collide...
                    // - lands you on it
                    // - detects a crash into its side
                    // - does nothing if pair not under / in front of you
                if (g.solid()) collide(g.x, g.right(), g.top, &g); 

                // if pair causes a crash, stop loop
                if (crashed) break;
            }
        }
        
        grounded = supported;

        // making blob underdamped - so wobbles several times before settling
        constexpr float STIFFNESS = 700.0f;
        constexpr float DAMPING = 5.0f;

        squashVel += (-STIFFNESS * squash - DAMPING * squashVel) * dt;

        float maxSquash;
        if (crashed) {
            maxSquash = 0.7f;
        } else {
            maxSquash = 0.45f;
        }

        squash = std::clamp(squash + squashVel * dt, -maxSquash, maxSquash);

        roll += dx / PLAYER_R;

        // go through all groups, and clearing a pair (by landing or jumping over, is worth a point)
        for (auto& g : groups) {
            if (!doomed && !g.scored && g.right() < left) {
                g.scored = true;
                ++score;
            }
        }

        // if top of ball below botto of window, gameOver (either by crash or falling without touching)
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
}; // Game

// ---------------------------------- Drawing Helpers ----------------------------------

// Draws a filled oval (for player) - 
    // r = point to SDL's renderer (0bject that does al the drawing onto the game window)
    // cx, cy = center
    // rx = horizontal radius, ry = vertical radius
void fillEllipse(SDL_Renderer* r, float cx, float cy, float rx, float ry) {
    int ry_int = static_cast<int>(ry);

    // draw oval as stack of horizontal lines, one per pixel row, from top (-ry) to bottom (ry)
    for (int dy = -ry_int; dy <= ry_int; ++dy) {

        // how far this row is from the center as a fraction (-1 = top, 1 = bottom)
        float t = dy / ry;

        // how wide oval is on this row - from ellipse equation
        float half = rx * std::sqrt(std::max(0.0f, 1 - t * t)); 

        // draw line
            // 1st argument = renderer to draw with
            // 2nd + 3rd = start point (cx - half, cy + dy)
            // 4th + 5th = end point (cx + half, cy + dy)
        SDL_RenderDrawLineF(r, cx - half, cy + dy, cx + half, cy + dy);
    }
}

// Outlines a rectangle (for pillars)
void outlineRect(SDL_Renderer* r, SDL_FRect rc, int thickness) {
    for (int i = 0; i < thickness; ++i) {

        // SDL_FRect = struct that describes rectangle using coordinates
        SDL_FRect o {
            rc.x + i, // left edge
            rc.y + i, // top edge
            rc.w - 2 * i, // width
            rc.h - 2 * i // height
        };

        // renders rectangle
        SDL_RenderDrawRectF(r, &o);
    }
}

// takes float and turns it into valid 8-bit color value (Uint8, 0-255)
Uint8 a8(float a) {
    return static_cast<Uint8>(std::clamp(a, 0.0f, 255.0f));
}

// draws pillar
void drawPillar(SDL_Renderer* r, float x, float top, float w, bool value, float fade, SDL_Color outline) {

    // describes rectangle rc
    SDL_FRect rc{x, top, w, H - top + 10};

    // value = bool that represents value of pillar (true / false) - this choses color of pillar
    if (value) {
        SDL_SetRenderDrawColor(r, 8, 10, 16, a8(255 * fade)); // if true, opaque (black)
    } else {
        SDL_SetRenderDrawColor(r, 200, 225, 255, a8(38 * fade)); // else, 15% opaque (black)
    }

    // render pillar (solid rectangle with set color)
    SDL_RenderFillRectF(r, &rc);

    // set color of outline - arguments = renderer, red, green, blue value of outline, alpha value of outlkne
    int alpha_value;

    if (value == 255) alpha_value = a8(170 * fade);
    else alpha_value = a8(value);

    SDL_SetRenderDrawColor(r, outline.r, outline.g, outline.b, alpha_value);

    // draw outline of rectangle
    outlineRect(r, rc, 2);
}

// draws a group
void drawGroup(SDL_Renderer* r, const Group& g) {
    
    // sink (downward movement when pillar disappearing) affects top of group
    float top = g.top + g.sink;
    float alpha = g.fade * (g.blinkOn() ? 1.0f : 0.1f);

    // picks color for pillar pair based on whether player landed on it correctly (green vs light blue)
    SDL_Color outline;
    
    if (g.state == Group::State::Stayed) outline = GOOD;
    else outline = OUTLINE;

    SDL_Color c = WHITE; // color variable c
    c.a = a8(255 * alpha); // set c's alpha value
    std::string op(1, g.symbol()); // turns operator's single character into std::string
    int cx = static_cast<int>(g.x + g.width() / 2); // find horizontal center of pair

    // NOT - special case
    if (g.op == Op::Not) {

        // one pole
        drawPillar(r, g.x, top, NOT_W, g.a, alpha, outline);

        // with the ¬ drawn on its face
        font::drawTextCentered(r, op, cx, static_cast<int>(top + 10), 6, c);
        return;
    }

    // draw both the pillars
    drawPillar(r, g.x, top, PILLAR_W, g.a, alpha, outline);
    drawPillar(r, g.x + PILLAR_W + INNER_GAP, top, PILLAR_W, g.b, alpha, outline);

    // biggest scale that fits the symbol in the gap - need this as arrows are wider
    int scale = std::min(6, static_cast<int>(INNER_GAP - 4) / font::glyphWidth(g.symbol()));

    // draw the text (centered now)
    font::drawTextCentered(r, op, cx, static_cast<int>(top + 8 + (6 - scale) * 3.5f), scale, c);
} // drawGroup

// draw player
void drawPlayer(SDL_Renderer* r, const Game& game) {

    // Black blob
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

    // render the drops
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

} // drawPlayer

constexpr int PANEL_W = 480;
constexpr int PANEL_X = (W - PANEL_W) / 2;

// draw panel (title, rules, etc.)
void drawPanel(SDL_Renderer* r, int y, int h) {
    SDL_SetRenderDrawColor(r, 4, 10, 22, 200); // set inner color
    SDL_Rect rc{PANEL_X, y, PANEL_W, h}; // create rectangle
    SDL_RenderFillRect(r, &rc); // fill rectangle with inner color
    SDL_SetRenderDrawColor(r, OUTLINE.r, OUTLINE.g, OUTLINE.b, 255); // set outline color
    SDL_RenderDrawRect(r, &rc); // draw outline
}

// draw legend pillar
void drawLegendPillar(SDL_Renderer* r, int x, int y, bool value) {

    SDL_FRect rc {static_cast<float>(x), static_cast<float>(y), 26, 40};

    if (value) {
        SDL_SetRenderDrawColor(r, 8, 10, 16, 255);
    } else {
        SDL_SetRenderDrawColor(r, 200, 225, 255, 38);
    }

    SDL_RenderFillRectF(r, &rc); // render rectangle
    SDL_SetRenderDrawColor(r, OUTLINE.r, OUTLINE.g, OUTLINE.b, value ? 255 : 170); // set outline color
    outlineRect(r, rc, 2); // render outline
}

// Book icon in the top-right of the title screen; opens the rules.
constexpr int BOOK_SCALE = 3;
constexpr SDL_Rect BOOK_RECT {W - icons::BOOK_W * BOOK_SCALE - 20, 20, icons::BOOK_W * BOOK_SCALE,icons::BOOK_H * BOOK_SCALE};
constexpr SDL_Color BOOK_PAGE{20, 35, 60, 235};

bool overBook(int x, int y) {
    SDL_Point p {x, y};
    SDL_Rect hit {BOOK_RECT.x - 8, BOOK_RECT.y - 8, BOOK_RECT.w + 16, BOOK_RECT.h + 16};
    return SDL_PointInRect(&p, &hit);
}

void drawRules(SDL_Renderer* r) {
    drawPanel(r, 150, 330);

    font::drawTextCentered(r, "HOW TO PLAY", W / 2, 180, 5, WHITE);
    font::drawTextCentered(r, "LAND ON PILLARS THAT ARE TRUE", W / 2, 260, 2, WHITE);
    font::drawTextCentered(r, "FALSE ONES VANISH - JUMP OVER!", W / 2, 295, 2, WHITE);
    font::drawTextCentered(r, "CLICK SPACE TO JUMP", W / 2, 350, 2, OUTLINE);
    font::drawTextCentered(r, "CLICK SPACE TO GO BACK", W / 2, 430, 2, GOOD);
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

    icons::drawBook(r, BOOK_RECT.x, BOOK_RECT.y, BOOK_SCALE, bookHover ? WHITE : OUTLINE, BOOK_PAGE, bookHover ? GOOD : WHITE);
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
        drawPlayer(renderer, game);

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
} // frame

} // namespace

// ---------------------------------- Main ----------------------------------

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

    static App app;  // static: outlives main() when the browser drives the loop
    app.window = window;
    app.renderer = renderer;
    app.background = background;
    app.bgSrc = bgSrc;
    app.game.reset();
    app.last = SDL_GetPerformanceCounter();

#ifdef __EMSCRIPTEN__
    // The browser owns the loop; Esc/quit do nothing on the web.
    emscripten_set_main_loop_arg([](void* arg) { frame(*static_cast<App*>(arg)); }, &app, 0, true);
#else
    while (app.running) frame(app);
#endif
    if (background) SDL_DestroyTexture(background);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    IMG_Quit();
    SDL_Quit();
    return 0;
}