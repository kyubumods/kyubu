// The interface calls' own arithmetic, without game memory: where the title menu's added rows and its moved Exit row are, which one
// the cursor is over, and the way from window pixels into a node's units.
#pragma once

#include <cmath>
#include <cstdint>

namespace kyubu::game::uimath {

// A node's units to window pixels: X = x * a + y * c + e, Y = x * b + y * d + f (the engine's world_view while the node draws).
struct Affine {
    float a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
};

inline float det(const Affine& m) { return m.a * m.d - m.b * m.c; }

// The node's own place of a window point. False for a transform that flattens the plane.
inline bool to_local(const Affine& m, float X, float Y, float& x, float& y) {
    const float k = det(m);
    if (!(std::fabs(k) > 1e-6f)) return false;
    const float dx = X - m.e, dy = Y - m.f;
    x = (dx * m.d - dy * m.c) / k;
    y = (dy * m.a - dx * m.b) / k;
    return true;
}

// How many window pixels one of the node's units covers (the same in both directions for the game's own panels).
inline float scale_of(const Affine& m) { return std::sqrt(std::fabs(det(m))); }

// ---- the title menu ----------------------------------------------------------------------------------------------------
// The game's three rows are text anchors at y 30, 80 and 130 in the start menu widget (200 x 100, at ((W - 200) / 2,
// H / 2 + 50) in the window), and a row is hovered from 20 above its anchor to 10 below it.
constexpr float kRowStep = 50.0f;
constexpr float kExitRowY = 130.0f;          // the game's Exit row: the first added row takes its place
constexpr float kRowAbove = 20.0f, kRowBelow = 10.0f;
constexpr float kMenuBelowCentre = 50.0f;    // the widget's top, below the window's middle
constexpr float kCornerMargin = 10.0f;       // window pixels from the left edge in the corner layout
constexpr float kCornerBaseline = 30.0f;     // and its baseline above the bottom edge
constexpr float kCornerBand = 70.0f;

// What the widget's hover word says. The game acts on 0, 1 and 2 only.
constexpr int kHoverNone = -1;
constexpr int kHoverStart = 0, kHoverOptions = 1, kHoverGameExit = 2;
constexpr int kHoverExit = 15;
constexpr int kHoverItem = 16;   // + the row's index

inline float item_y(int index) { return kExitRowY + kRowStep * static_cast<float>(index); }

// Exit below `items` added rows; in a window too short for it, in the bottom-left corner.
struct ExitRow {
    bool corner = false;
    float x = 0, y = 0;                    // text anchor, in the widget's frame
    int flags = 1;                         // 1 centres the text on x
    float x0 = 0, x1 = 0, y0 = 0, y1 = 0;  // the hovered band: x0 <= cx < x1, y0 <= cy < y1
};

inline ExitRow exit_row(int window_w, int window_h, float widget_w, int items) {
    ExitRow r;
    const float y = item_y(items);
    const float top = static_cast<float>(window_h) * 0.5f + kMenuBelowCentre;
    if (top + y + kRowBelow <= static_cast<float>(window_h)) {
        r.x = widget_w * 0.5f;
        r.y = y;
        r.x0 = 0.0f;
        r.x1 = widget_w;
        r.y0 = y - kRowAbove;
        r.y1 = y + kRowBelow;
        return r;
    }
    r.corner = true;
    r.flags = 0;
    r.x = kCornerMargin - (static_cast<float>(window_w) - widget_w) * 0.5f;
    r.y = static_cast<float>(window_h) - kCornerBaseline - top;
    r.x0 = r.x - 4.0f;
    r.x1 = r.x + kCornerBand;
    r.y0 = r.y - kRowAbove;
    r.y1 = r.y + kRowBelow;
    return r;
}

// The hover word with `items` added rows, from the cursor in the widget's frame and the word the game's draw left (which
// counts rows it still draws as its own). Start Game and Options stay the game's; its third row is the first added one.
inline int title_hover(int game_hover, float cx, float cy, float widget_w, int items, const ExitRow& exit) {
    if (game_hover == kHoverStart || game_hover == kHoverOptions) return game_hover;
    if (cx >= exit.x0 && cx < exit.x1 && cy >= exit.y0 && cy < exit.y1) return kHoverExit;
    if (cx >= 0.0f && cx < widget_w)
        for (int i = 0; i < items; ++i)
            if (cy >= item_y(i) - kRowAbove && cy < item_y(i) + kRowBelow) return kHoverItem + i;
    return kHoverNone;
}

}  // namespace kyubu::game::uimath
