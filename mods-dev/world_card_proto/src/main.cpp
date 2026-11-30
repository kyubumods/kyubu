// world_card_proto: the Ascent world-list card (concept B v2), built into the game's own plasma scene.
//
// The game builds the world list in cube::GameController::updateWorldList: one `blackwidget` panel per world (an instance of
// the template, with its own Display), and a cube::WorldPreviewWidget node appended to it that draws the voxel preview, the
// name, the explored area and the seed. This mod adds to each saved world's card, at the end of that function:
//   - the card's edge in the tier's colour: the edge node gets its own Display (as the game gives the card one) whose fill
//     colour is the tier's, so the game draws its own stepped edge, symmetric, in that colour;
//   - a plasma node of its own, placed between the panel's parts and the preview node, whose widget is a plasma::Widget
//     made by the game's constructor with one virtual changed (draw). The engine draws it in the card's frame during its
//     normal walk of the tree, so it moves, hides and is freed with the card. It draws the flair under the thumbnail and
//     the text: a radial glow, a plate behind the thumbnail, the light sweep, drifting pixel particles, and the pennant
//     with its pixel icon and the tier name (the game's FontEngine::renderText).
// The tier is a test pattern: seed mod 3 (0 Normal, 1 Hard, 2 Treacherous). Nothing is read from or written to a save.
//
// The world-creation screen also gets the Difficulty row and the Settings button and window (below).
//
//   world_card_proto:settings [n]  n placeholder rows in the settings window, to try the scrolling
//   world_card_proto:state         the counters
//   world_card_proto:tree          prints the node tree of the first saved world's card
//   world_card_proto:time <s>      holds the animation clock (for pictures); no argument: live again
#include <windows.h>

#include <d3d9.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "kyubu.hpp"

namespace {

kyubu::Mod* g_mod = nullptr;

// ---- the game (07-20 build; the entries are in mapping/, the offsets in types/) ---------------------------------------
constexpr int kWidgetSlots = 43;                            // plasma::Widget's primary vtable (classes.toml)
constexpr int kWidgetDraw = 1, kWidgetDelete = 0;           // its slots: draw(), the deleting destructor
constexpr uint32_t kWidgetSize = 0x160;                     // plasma::Widget (cube::WorldPreviewWidget's own members start there)

constexpr uint32_t kGcEngine = 0x800710;                    // cube::GameController.engine
constexpr uint32_t kGcWorldRows = 0x8009C0;                 // cube::GameController.world_rows: std::vector<plasma::Node*>
constexpr uint32_t kEngineFonts = 0x34, kEngineWorldView = 0x224;
constexpr uint32_t kNodeName = 0x0C, kNodeChildren = 0x2C, kNodeShape = 0x34, kNodeDisplay = 0x3C, kNodeWidget = 0x40;
constexpr uint32_t kShapeType = 0x48, kMeshMin = 0x878, kMeshMax = 0x880;
constexpr uint32_t kMeshSize = 0xC34;                       // plasma::SmoothMeshShape, as its clone allocates it
constexpr int kKeyableChanged = 1, kShapeClone = 13;        // virtuals: attributesChanged(reason), clone()
// a plasma::Attribute, from its name (an MSVC std::string): its `changed` flag and its values follow at fixed distances
constexpr uint32_t kAttrNameToChanged = 0x24, kAttrNameToValues = 0x28;
constexpr uint32_t kDisplayFillIndex = 0x118, kDisplayFillValues = 0x144, kDisplayFlags = 0x200;
constexpr uint32_t kPreviewWorldInfo = 0x160, kWorldInfoSeed = 0x20;

using CreateNodeFn = void*(__attribute__((thiscall)) *)(void* engine, void* transformation, void* shape, void* display, void* parent, const void* name);
using WidgetCtorFn = void*(__attribute__((thiscall)) *)(void* self, void* engine, void* node, const void* name);
using SetParentFn = void(__attribute__((thiscall)) *)(void* node, void* parent);
using MoveIntoWidgetFn = int(__attribute__((thiscall)) *)(void* node, const void* name, void* widget, int fit);
using DeleteFn = void*(__attribute__((thiscall)) *)(void* self, unsigned flags);
using SetShapeFn = void(__attribute__((thiscall)) *)(void* node, void* shape);
using CloneFn = void*(__attribute__((thiscall)) *)(void* self);
using ChangedFn = void(__attribute__((thiscall)) *)(void* self, int reason);
using GetSizeFn = float(__attribute__((thiscall)) *)(void* widget);
using NewFn = void*(__cdecl*)(size_t);
using RenderTextFn = void(__attribute__((thiscall)) *)(void* fonts, const void* path, const void* text, float spacing, float leading, float x,
                                                        float y, float size, float stroke, const float* fill, const float* outline,
                                                        const float* extrusion, int flags, float width, int hinted);

CreateNodeFn g_create_node = nullptr;
WidgetCtorFn g_widget_ctor = nullptr;
SetParentFn g_set_parent = nullptr;
MoveIntoWidgetFn g_move_into_widget = nullptr;
SetShapeFn g_set_shape = nullptr;
GetSizeFn g_size_w = nullptr, g_size_h = nullptr;
NewFn g_new = nullptr;
RenderTextFn g_render_text = nullptr;
DeleteFn g_game_widget_delete = nullptr;
uintptr_t g_gc_global = 0, g_device_global = 0, g_preview_draw = 0;
void* g_vtable[kWidgetSlots] = {};          // plasma::Widget's, with draw and the deleting destructor replaced
uintptr_t g_game_widget_vtable = 0;         // plasma::Widget's own, read from the first widget the game's constructor makes

template <typename T>
T at(uintptr_t base, uint32_t off) {
    return *reinterpret_cast<T*>(base + off);
}

// The game's std::wstring (MSVC 2012): 8 characters inline, else a pointer; then size and capacity.
struct WStr {
    union {
        wchar_t buf[8];
        const wchar_t* ptr;
    };
    uint32_t size;
    uint32_t cap;
};
void set_wstr(WStr& s, const wchar_t* t) {
    const size_t n = std::wcslen(t);
    std::memset(&s, 0, sizeof s);
    s.size = static_cast<uint32_t>(n);
    if (n < 8) {
        std::memcpy(s.buf, t, (n + 1) * sizeof(wchar_t));
        s.cap = 7;
    } else {
        s.ptr = t;
        s.cap = static_cast<uint32_t>(n);
    }
}
std::wstring node_name(uintptr_t node) {
    const uint32_t size = at<uint32_t>(node, kNodeName + 0x10), cap = at<uint32_t>(node, kNodeName + 0x14);
    const wchar_t* w = cap >= 8 ? at<const wchar_t*>(node, kNodeName) : reinterpret_cast<const wchar_t*>(node + kNodeName);
    return std::wstring(w, std::min<uint32_t>(size, 64));
}
// MSVC std::list: the head is a sentinel; a link is {next, prev, value}
template <typename Fn>
void each_child(uintptr_t node, Fn fn) {
    const uintptr_t head = at<uintptr_t>(node, kNodeChildren);
    if (!head) return;
    for (uintptr_t it = at<uintptr_t>(head, 0); it && it != head; it = at<uintptr_t>(it, 0))
        if (const uintptr_t c = at<uintptr_t>(it, 8)) fn(c);
}
uintptr_t widget_vtable(uintptr_t node) {
    const uintptr_t w = at<uintptr_t>(node, kNodeWidget);
    return w ? at<uintptr_t>(w, 0) : 0;
}

// ---- tiers and the design's numbers (concept-B-v2.html) ----------------------------------------------------------------
struct Rgb {
    float r, g, b;
};
struct Stop {
    float t;   // fraction of the gradient's radius
    float r, g, b, a;
};
struct Tier {
    const wchar_t* name;
    Rgb c;
    Rgb text;
    bool outline;
    // the glow: centre (fractions of the card), the CSS farthest-corner ellipse, its stops; its pulse (period s, low alpha)
    float gx, gy;
    Stop glow[3];
    int glow_stops;
    float pulse_period, pulse_low;
    Rgb particle[4];
    int particle_colours;
    int particles;
};
const Tier kTiers[3] = {
    {L"Normal", {0.788f, 0.816f, 0.847f}, {0.114f, 0.157f, 0.200f}, false,
     0.85f, 1.00f, {{0.0f, 0.788f, 0.816f, 0.847f, 0.16f}, {0.55f, 0.788f, 0.816f, 0.847f, 0.0f}}, 2, 0.0f, 1.0f,
     {{1, 1, 1}, {0.875f, 0.902f, 0.933f}}, 2, 9},
    {L"Hard", {0.933f, 0.141f, 0.188f}, {1, 1, 1}, true,
     0.80f, 1.12f, {{0.0f, 1.0f, 0.353f, 0.157f, 0.42f}, {0.40f, 0.933f, 0.141f, 0.188f, 0.14f}, {0.68f, 0.933f, 0.141f, 0.188f, 0.0f}}, 3, 2.6f, 0.8f,
     {{1.0f, 0.353f, 0.165f}, {1.0f, 0.690f, 0.180f}, {0.933f, 0.141f, 0.188f}, {1.0f, 0.827f, 0.420f}}, 4, 16},
    {L"Treacherous", {0.651f, 0.298f, 0.706f}, {1, 1, 1}, true,
     0.82f, 1.08f, {{0.0f, 0.745f, 0.392f, 0.843f, 0.38f}, {0.42f, 0.471f, 0.196f, 0.627f, 0.14f}, {0.70f, 0.471f, 0.196f, 0.627f, 0.0f}}, 3, 4.2f, 0.55f,
     {{0.773f, 0.416f, 0.847f}, {0.541f, 0.247f, 0.690f}, {0.886f, 0.690f, 0.941f}}, 3, 13},
};
constexpr float kSheenAlpha = 0.12f;      // the light sweep's peak (the design's 0.10, a touch brighter on the game's darker panel)
constexpr float kSheenPeriod = 7.0f;      // seconds; it crosses in the last 30 %
constexpr float kSheenWidth = 70.0f, kSheenSkew = 0.4040f;   // px; tan(22 deg)
constexpr float kEdge = 3.0f;             // the panel's edge, px: the flair is clipped inside it
constexpr float kDesignH = 190.0f;        // the design's card height: vertical travel is scaled from it

// 8 x 8 pixel icons
const char* const kIcons[3][8] = {
    {"........", "...##...", "..####.#", "..#####.", ".#######", ".#######", "########", "########"},   // a peak
    {"....#...", "...##...", "...###.#", "..#####.", ".######.", ".##.###.", ".##..##.", "..####.."},   // a flame
    {"..####..", ".######.", "##.##.##", "##.##.##", ".######.", "..####..", "..#.#.#.", "..#.#.#."},   // a skull
};

int tier_of(int32_t seed) { return static_cast<int>(static_cast<uint32_t>(seed) % 3u); }   // the test pattern

// ---- drawing ----------------------------------------------------------------------------------------------------------
struct Vertex {
    float x, y, z, rhw;
    DWORD colour;
};
constexpr DWORD kFvf = D3DFVF_XYZRHW | D3DFVF_DIFFUSE;

DWORD argb(float r, float g, float b, float a) {
    auto q = [](float x) { return static_cast<DWORD>(std::fmin(std::fmax(x, 0.0f), 1.0f) * 255.0f + 0.5f); };
    return (q(a) << 24) | (q(r) << 16) | (q(g) << 8) | q(b);
}

struct Batch {
    static constexpr int kMax = 12288;
    Vertex v[kMax];
    int n = 0;
    const float* m = nullptr;   // the engine's transform: the card's frame
    void put(float lx, float ly, DWORD c) {
        if (n >= kMax) return;
        v[n++] = {lx * m[0] + ly * m[4] + m[12], lx * m[1] + ly * m[5] + m[13], 0.0f, 1.0f, c};
    }
    void quad(float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3, DWORD c0, DWORD c1, DWORD c2, DWORD c3) {
        put(x0, y0, c0), put(x1, y1, c1), put(x3, y3, c3);
        put(x1, y1, c1), put(x2, y2, c2), put(x3, y3, c3);
    }
    void rect(float x0, float y0, float x1, float y1, DWORD top, DWORD bottom) { quad(x0, y0, x1, y0, x1, y1, x0, y1, top, top, bottom, bottom); }
    void tri(float x0, float y0, float x1, float y1, float x2, float y2, DWORD c) { put(x0, y0, c), put(x1, y1, c), put(x2, y2, c); }
    // a radial gradient: rings between the stops, the last one fully transparent, so it never ends in an edge
    void ellipse(float cx, float cy, float rx, float ry, const Stop* s, int count, float alpha) {
        constexpr int kSegments = 64;
        for (int k = 0; k < kSegments; ++k) {
            const float a0 = 6.2831853f * k / kSegments, a1 = 6.2831853f * (k + 1) / kSegments;
            const float c0 = std::cos(a0), s0 = std::sin(a0), c1 = std::cos(a1), s1 = std::sin(a1);
            for (int i = 0; i + 1 < count; ++i) {
                const Stop &in = s[i], &out = s[i + 1];
                const DWORD ci = argb(in.r, in.g, in.b, in.a * alpha), co = argb(out.r, out.g, out.b, out.a * alpha);
                const float ri = in.t, ro = out.t;
                if (ri <= 0.0f) {
                    tri(cx, cy, cx + c1 * rx * ro, cy + s1 * ry * ro, cx + c0 * rx * ro, cy + s0 * ry * ro, ci);
                    // the fan's outer vertices take the outer colour
                    v[n - 2].colour = co, v[n - 1].colour = co;
                } else {
                    quad(cx + c0 * rx * ri, cy + s0 * ry * ri, cx + c1 * rx * ri, cy + s1 * ry * ri, cx + c1 * rx * ro, cy + s1 * ry * ro,
                         cx + c0 * rx * ro, cy + s0 * ry * ro, ci, ci, co, co);
                }
            }
        }
    }
};
Batch g_batch;

// The device state this draw changes; put back after it, so the game's own drawing that follows is as it would be.
struct SavedState {
    static constexpr D3DRENDERSTATETYPE kRs[14] = {D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_ALPHATESTENABLE, D3DRS_CULLMODE,
                                                   D3DRS_ALPHABLENDENABLE, D3DRS_SRCBLEND, D3DRS_DESTBLEND, D3DRS_BLENDOP,
                                                   D3DRS_SEPARATEALPHABLENDENABLE, D3DRS_SCISSORTESTENABLE, D3DRS_STENCILENABLE,
                                                   D3DRS_FOGENABLE, D3DRS_COLORWRITEENABLE, D3DRS_MULTISAMPLEANTIALIAS};
    static constexpr D3DTEXTURESTAGESTATETYPE kTs[4] = {D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1};
    IDirect3DDevice9* d;
    DWORD rs[14];
    DWORD ts[5];
    RECT scissor;
    IDirect3DVertexShader9* vs = nullptr;
    IDirect3DPixelShader9* ps = nullptr;
    IDirect3DVertexDeclaration9* decl = nullptr;
    DWORD fvf = 0;
    explicit SavedState(IDirect3DDevice9* dev) : d(dev) {
        for (int i = 0; i < 14; ++i) d->GetRenderState(kRs[i], &rs[i]);
        for (int i = 0; i < 4; ++i) d->GetTextureStageState(0, kTs[i], &ts[i]);
        d->GetTextureStageState(1, D3DTSS_COLOROP, &ts[4]);
        d->GetScissorRect(&scissor);
        d->GetVertexShader(&vs);
        d->GetPixelShader(&ps);
        d->GetVertexDeclaration(&decl);
        d->GetFVF(&fvf);
    }
    bool scissor_on() const { return rs[9] != FALSE; }
    ~SavedState() {
        for (int i = 0; i < 14; ++i) d->SetRenderState(kRs[i], rs[i]);
        for (int i = 0; i < 4; ++i) d->SetTextureStageState(0, kTs[i], ts[i]);
        d->SetTextureStageState(1, D3DTSS_COLOROP, ts[4]);
        d->SetScissorRect(&scissor);
        d->SetVertexShader(vs);
        d->SetPixelShader(ps);
        if (decl) d->SetVertexDeclaration(decl);
        else d->SetFVF(fvf);
        if (vs) vs->Release();
        if (ps) ps->Release();
        if (decl) decl->Release();
    }
};
constexpr D3DRENDERSTATETYPE SavedState::kRs[14];
constexpr D3DTEXTURESTAGESTATETYPE SavedState::kTs[4];

// mulberry32, as the design's rng: a stable layout per world
struct Rng {
    uint32_t a;
    float operator()() {
        a += 0x6D2B79F5u;
        uint32_t t = a;
        t = (t ^ (t >> 15)) * (t | 1u);
        t ^= t + (t ^ (t >> 7)) * (t | 61u);
        return static_cast<float>(t ^ (t >> 14)) / 4294967296.0f;
    }
};

// CSS steps(n) (jump-end) inside one keyframe interval
float stepped(float u, int n) { return std::floor(u * n) / n; }
// keyframes of one property: value at phase p, each interval eased by steps(n)
float keyed(const float* at_t, const float* val, int count, float p, int steps) {
    for (int i = 0; i + 1 < count; ++i)
        if (p <= at_t[i + 1]) {
            const float u = stepped((p - at_t[i]) / (at_t[i + 1] - at_t[i]), steps);
            return val[i] + (val[i + 1] - val[i]) * u;
        }
    return val[count - 1];
}
float ease_in_out(float u) { return u * u * (3.0f - 2.0f * u); }

// ---- the card's widget ------------------------------------------------------------------------------------------------
// Lives right after the plasma::Widget in the same allocation (made by the game's operator new, freed by its delete).
struct Flair {
    uint32_t magic;
    uintptr_t card;      // the card node (the blackwidget instance)
    uintptr_t preview;   // its cube::WorldPreviewWidget
};
constexpr uint32_t kFlairMagic = 0x41534346;   // 'ASCF'
Flair* flair_of(void* widget) { return reinterpret_cast<Flair*>(reinterpret_cast<uintptr_t>(widget) + kWidgetSize); }

std::vector<void*> g_live;   // our widgets that exist; their vtable is put back to the game's if the mod is unloaded
float g_fixed_time = -1.0f;   // world_card_proto:time: the animation clock held at this many seconds (< 0: live)
volatile uint32_t g_draws = 0, g_built = 0, g_tinted = 0, g_freed = 0, g_list_builds = 0;

void draw_text(uintptr_t engine, const wchar_t* text, float x, float y, float size, const Tier& tier) {
    if (!g_render_text) return;
    void* fonts = at<void*>(engine, kEngineFonts);
    if (!fonts) return;
    WStr path, label;
    set_wstr(path, L"resource1.dat");
    set_wstr(label, text);
    const float fill[4] = {tier.text.r, tier.text.g, tier.text.b, 1.0f};
    const float black[4] = {0, 0, 0, 1}, zero[4] = {0, 0, 0, 0};
    constexpr int kCentre = 1;   // 1 << plasma::TEXT_CENTER
    if (tier.outline) g_render_text(fonts, &path, &label, 0.0f, 0.0f, x, y, size, 3.0f, fill, black, zero, kCentre, 0.0f, 1);
    g_render_text(fonts, &path, &label, 0.0f, 0.0f, x, y, size, 0.0f, fill, zero, zero, kCentre, 0.0f, 1);
}

void build_flair(Batch& b, const Tier& tier, int ti, int32_t seed, float w, float h, float t) {
    const Rgb c = tier.c;
    Rng rng{static_cast<uint32_t>(seed)};
    const float sheen_delay = rng() * kSheenPeriod;

    // the glow: an ellipse centred below the card's lower right, as CSS's farthest-corner radial-gradient sizes it
    {
        const float cx = tier.gx * w, cy = tier.gy * h;
        const float rx = std::max(cx, w - cx) * 1.41421356f, ry = std::max(cy, h - cy) * 1.41421356f;
        float alpha = 1.0f;
        if (tier.pulse_period > 0.0f) {
            const float p = std::fmod(t / tier.pulse_period, 1.0f);
            const float u = ease_in_out(p < 0.5f ? p * 2.0f : 2.0f - p * 2.0f);
            alpha = tier.pulse_low + (1.0f - tier.pulse_low) * u;
        }
        b.ellipse(cx, cy, rx, ry, tier.glow, tier.glow_stops, alpha);
    }
    // the plate behind the thumbnail (the model's centre is 100, 110 in the card)
    {
        const Stop plate[2] = {{0.0f, c.r, c.g, c.b, 0.34f}, {0.65f, c.r, c.g, c.b, 0.0f}};
        b.ellipse(100.0f, 122.0f, 160.0f, 153.0f, plate, 2, 1.0f);
    }
    // the light sweep: still for 70 % of the period, then across the card (ease-in-out), skewed 22 degrees
    {
        const float p = std::fmod(t / kSheenPeriod + sheen_delay / kSheenPeriod, 1.0f);
        if (p > 0.7f) {
            const float u = ease_in_out((p - 0.7f) / 0.3f);
            const float left = -120.0f + (w * 1.125f + 120.0f) * u;
            const float y0 = -0.2f * h, y1 = 1.2f * h, yc = 0.5f * h;
            const float top = -kSheenSkew * (y0 - yc), bottom = -kSheenSkew * (y1 - yc);   // skewX(-22deg) about the centre
            const DWORD clear = argb(1, 1, 1, 0), lit = argb(1, 1, 1, kSheenAlpha);
            const float xm = left + kSheenWidth * 0.5f, xr = left + kSheenWidth;
            b.quad(left + top, y0, xm + top, y0, xm + bottom, y1, left + bottom, y1, clear, lit, lit, clear);
            b.quad(xm + top, y0, xr + top, y0, xr + bottom, y1, xm + bottom, y1, lit, clear, clear, lit);
        }
    }
    // particles: embers rise (Hard), motes drift (Treacherous), twinkles (Normal); the design's keyframes and steps
    const float rise = h / kDesignH;
    for (int i = 0; i < tier.particles; ++i) {
        const float x = std::round(w * 0.42f + rng() * w * 0.56f);
        const Rgb pc = tier.particle[static_cast<int>(rng() * tier.particle_colours) % tier.particle_colours];
        const float d = ti == 2 ? 4.5f + rng() * 3.0f : ti == 1 ? 1.8f + rng() * 1.8f : 2.5f + rng() * 3.0f;
        const float delay = rng() * 8.0f;
        const float s = ti == 0 ? 2.0f + std::floor(rng() * 2.0f) : 2.0f + std::floor(rng() * 3.0f);
        const float dx = std::round((rng() - 0.5f) * (ti == 2 ? 46.0f : 26.0f));
        const float top = ti == 0 ? std::round(10.0f + rng() * 160.0f) * rise : 0.0f;
        const float p = std::fmod((t + delay) / d, 1.0f);
        float px = x, py, a;
        if (ti == 1) {   // ember: steps(14)
            const float tt[2] = {0, 1}, ox[2] = {0, dx}, oy[2] = {0, -170.0f * rise};
            const float at_o[4] = {0, 0.12f, 0.70f, 1}, op[4] = {0, 0.95f, 0.7f, 0};
            px += keyed(tt, ox, 2, p, 14);
            py = h + 6.0f - s + keyed(tt, oy, 2, p, 14);
            a = keyed(at_o, op, 4, p, 14);
        } else if (ti == 2) {   // mote: steps(18)
            const float tt[3] = {0, 0.5f, 1}, ox[3] = {0, dx, -0.6f * dx}, oy[3] = {0, -80.0f * rise, -172.0f * rise};
            const float at_o[4] = {0, 0.15f, 0.85f, 1}, op[4] = {0, 0.9f, 0.5f, 0};
            px += keyed(tt, ox, 3, p, 18);
            py = h + 6.0f - s + keyed(tt, oy, 3, p, 18);
            a = keyed(at_o, op, 4, p, 18);
        } else {   // twinkle: steps(4)
            const float at_o[4] = {0, 0.45f, 0.55f, 1}, op[4] = {0, 0.9f, 0.9f, 0};
            py = top;
            a = keyed(at_o, op, 4, p, 4);
        }
        if (a <= 0.0f) continue;
        if (ti == 2) {   // the mote's glow (box-shadow 0 0 6px)
            const DWORD halo = argb(pc.r, pc.g, pc.b, a * 0.22f), outer = argb(pc.r, pc.g, pc.b, a * 0.08f);
            b.rect(px - 6.0f, py - 6.0f, px + s + 6.0f, py + s + 6.0f, outer, outer);
            b.rect(px - 3.0f, py - 3.0f, px + s + 3.0f, py + s + 3.0f, halo, halo);
        }
        const DWORD col = argb(pc.r, pc.g, pc.b, a);
        b.rect(px, py, px + s, py + s, col, col);
    }
}

// The pennant: 112 wide, 94 tall with an 85 % notch, hanging from the card's top 66 px from its right edge; the design's
// top highlight (white 0.26 fading out by 45 %) and the pixel icon with its shadow.
void build_pennant(Batch& b, const Tier& tier, int ti, float w, float& label_x) {
    const Rgb c = tier.c;
    const float x1 = w - 66.0f, x0 = x1 - 112.0f, xm = (x0 + x1) * 0.5f, h = 94.0f, notch = h * 0.85f, hi = h * 0.45f;
    const DWORD top = argb(c.r + (1 - c.r) * 0.26f, c.g + (1 - c.g) * 0.26f, c.b + (1 - c.b) * 0.26f, 1), base = argb(c.r, c.g, c.b, 1);
    b.rect(x0, 0, x1, hi, top, base);
    b.rect(x0, hi, x1, notch, base, base);
    b.tri(x0, notch, xm, notch, x0, h, base);
    b.tri(xm, notch, x1, notch, x1, h, base);
    const float cell = 3.5f, ix = xm - 4 * cell, iy = 14.0f;
    for (int pass = 0; pass < 2; ++pass) {
        const DWORD ic = pass == 0 ? (ti == 0 ? argb(1, 1, 1, 0.55f) : argb(0, 0, 0, 0.5f)) : argb(tier.text.r, tier.text.g, tier.text.b, 1);
        const float off = pass == 0 ? (ti == 0 ? 1.0f : 2.0f) : 0.0f;
        for (int yy = 0; yy < 8; ++yy)
            for (int xx = 0; xx < 8; ++xx)
                if (kIcons[ti][yy][xx] == '#')
                    b.rect(ix + xx * cell + off, iy + yy * cell + off, ix + (xx + 1) * cell + off, iy + (yy + 1) * cell + off, ic, ic);
    }
    label_x = xm;
}

RECT clip_rect(const float* m, float x0, float y0, float x1, float y1, const SavedState& s) {
    RECT r{static_cast<LONG>(std::ceil(x0 * m[0] + m[12])), static_cast<LONG>(std::ceil(y0 * m[5] + m[13])),
           static_cast<LONG>(std::floor(x1 * m[0] + m[12])), static_cast<LONG>(std::floor(y1 * m[5] + m[13]))};
    if (s.scissor_on()) {   // inside whatever the engine already clips to
        r.left = std::max(r.left, s.scissor.left), r.top = std::max(r.top, s.scissor.top);
        r.right = std::min(r.right, s.scissor.right), r.bottom = std::min(r.bottom, s.scissor.bottom);
    }
    if (r.right < r.left) r.right = r.left;
    if (r.bottom < r.top) r.bottom = r.top;
    return r;
}

void submit(IDirect3DDevice9* d, Batch& b, const RECT& clip) {
    if (b.n < 3) return;
    d->SetScissorRect(&clip);
    d->DrawPrimitiveUP(D3DPT_TRIANGLELIST, static_cast<UINT>(b.n / 3), b.v, sizeof(Vertex));
    b.n = 0;
}

// plasma::Widget::draw (vtable slot 1), called by plasma::Node::draw with the card's frame as the engine's transform
void __attribute__((thiscall)) flair_draw(void* self) {
    const Flair* f = flair_of(self);
    if (f->magic != kFlairMagic || !g_gc_global || !g_device_global) return;
    const uintptr_t gc = at<uintptr_t>(g_gc_global, 0);
    const uintptr_t device_ptr = at<uintptr_t>(g_device_global, 0);
    const uintptr_t engine = gc ? at<uintptr_t>(gc, kGcEngine) : 0;
    if (!engine || !device_ptr || !f->preview) return;
    const uintptr_t info = at<uintptr_t>(f->preview, kPreviewWorldInfo);
    if (!info) return;
    g_draws = g_draws + 1;
    static bool first = true;
    if (first) {
        first = false;
        g_mod->info("world_card_proto: first card drawn");
    }
    const int32_t seed = at<int32_t>(info, kWorldInfoSeed);
    const int ti = tier_of(seed);
    const Tier& tier = kTiers[ti];
    void* card_widget = at<void*>(f->card, kNodeWidget);
    const float w = card_widget && g_size_w ? g_size_w(card_widget) : 600.0f;
    const float h = card_widget && g_size_h ? g_size_h(card_widget) : 220.0f;
    const float t = g_fixed_time >= 0.0f ? g_fixed_time : static_cast<float>(GetTickCount() % 3600000u) * 0.001f;

    IDirect3DDevice9* device = reinterpret_cast<IDirect3DDevice9*>(device_ptr);
    Batch& b = g_batch;
    b.n = 0;
    b.m = reinterpret_cast<const float*>(engine + kEngineWorldView);
    float label_x = 0.0f;
    {
        SavedState saved(device);
        device->SetRenderState(D3DRS_ZENABLE, FALSE);
        device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
        device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
        device->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
        device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
        device->SetRenderState(D3DRS_FOGENABLE, FALSE);
        device->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
        device->SetRenderState(D3DRS_MULTISAMPLEANTIALIAS, FALSE);
        device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
        device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
        device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        device->SetVertexShader(nullptr);
        device->SetPixelShader(nullptr);
        device->SetFVF(kFvf);
        // the flair, clipped inside the edge; then the pennant, which hangs over the top edge, clipped to the card
        build_flair(b, tier, ti, seed, w, h, t);
        submit(device, b, clip_rect(b.m, kEdge, kEdge, w - kEdge, h - kEdge, saved));
        build_pennant(b, tier, ti, w, label_x);
        submit(device, b, clip_rect(b.m, 0, 0, w, h, saved));
    }
    // the tier name, with the game's text call (it brackets the font's drawing itself)
    draw_text(engine, tier.name, label_x, 62.0f, 11.0f, tier);
}

// vtable slot 0, the deleting destructor: forget the widget, then the game's own (plasma::Widget's destructor, operator delete)
void* __attribute__((thiscall)) flair_delete(void* self, unsigned flags) {
    g_live.erase(std::remove(g_live.begin(), g_live.end(), self), g_live.end());
    g_freed = g_freed + 1;
    return g_game_widget_delete(self, flags);
}

// ---- building ---------------------------------------------------------------------------------------------------------
// The card's preview node: the child whose widget is a cube::WorldPreviewWidget, known by its draw (updateWorldList appends it last)
uintptr_t preview_node(uintptr_t card) {
    uintptr_t found = 0;
    each_child(card, [&](uintptr_t c) {
        const uintptr_t vt = widget_vtable(c);
        if (vt && at<uintptr_t>(vt, 4 * kWidgetDraw) == g_preview_draw) found = c;
    });
    return found;
}
bool has_flair(uintptr_t card) {
    bool found = false;
    each_child(card, [&](uintptr_t c) { found = found || widget_vtable(c) == reinterpret_cast<uintptr_t>(g_vtable); });
    return found;
}

// The card's edge. The card is two meshes: its own (106 px in the template) is the black outline, and its child `Shape` (100 px)
// is the panel: a dark fill with a light stroke, the edge that shows. The child shares its mesh with the template and every other
// panel, so it gets its own copy first (the way updateWorldList gives the card its own Display), whose stroke colours are then
// multiplied by the tier's: the game draws its own stepped edge, symmetric, in the tier's colour, and the fill stays as it is.
uintptr_t find_attribute(uintptr_t object, uint32_t size, const char* name) {
    const size_t len = std::strlen(name);   // < 16: the string is inline
    for (uint32_t off = 4; off + 0x18 <= size; off += 4)
        if (at<uint32_t>(object, off + 0x10) == len && at<uint32_t>(object, off + 0x14) < 16 &&
            std::memcmp(reinterpret_cast<const void*>(object + off), name, len) == 0)
            return object + off;
    return 0;
}
void tint_edge(uintptr_t card, const Tier& tier) {
    if (!g_set_shape) return;
    uintptr_t node = 0;
    each_child(card, [&](uintptr_t c) {
        if (!node && node_name(c) == L"Shape") node = c;
    });
    const uintptr_t shape = node ? at<uintptr_t>(node, kNodeShape) : 0;
    if (!shape || at<int32_t>(shape, kShapeType) != 2) return;
    void** vtable = at<void**>(shape, 0);
    void* copy = reinterpret_cast<CloneFn>(vtable[kShapeClone])(reinterpret_cast<void*>(shape));
    if (!copy) return;
    g_set_shape(reinterpret_cast<void*>(node), copy);   // the template's mesh keeps its other nodes; the copy is freed with the card
    const uintptr_t name = find_attribute(reinterpret_cast<uintptr_t>(copy), kMeshSize, "strokeColors");
    if (!name) return;
    // the values: one array of RGBA per key (std::vector<std::vector<float[4]>*>)
    const uintptr_t* keys = reinterpret_cast<const uintptr_t*>(name + kAttrNameToValues);   // begin, end
    for (const uintptr_t* k = reinterpret_cast<const uintptr_t*>(keys[0]); k && k != reinterpret_cast<const uintptr_t*>(keys[1]); ++k) {
        float* const* arr = reinterpret_cast<float* const*>(*k);   // the key's std::vector: begin, end
        if (!arr) continue;
        for (float* c = arr[0]; c && c + 4 <= arr[1]; c += 4) c[0] *= tier.c.r, c[1] *= tier.c.g, c[2] *= tier.c.b;
    }
    *reinterpret_cast<uint8_t*>(name + kAttrNameToChanged) = 1;
    reinterpret_cast<ChangedFn>(at<void**>(reinterpret_cast<uintptr_t>(copy), 0)[kKeyableChanged])(copy, 1);   // ATTRIBUTES_CHANGED_ALL
    g_tinted = g_tinted + 1;
}

void decorate(uintptr_t gc, uintptr_t card) {
    const uintptr_t pnode = preview_node(card);
    if (!pnode || has_flair(card)) return;
    const uintptr_t preview = at<uintptr_t>(pnode, kNodeWidget);
    if (!at<uintptr_t>(preview, kPreviewWorldInfo)) return;   // the "New world" card stays as it is
    void* engine = at<void*>(gc, kGcEngine);
    WStr name, empty;
    set_wstr(name, L"ascent_card_flair");
    set_wstr(empty, L"");
    void* node = g_create_node(engine, nullptr, nullptr, nullptr, nullptr, &name);
    if (!node) return;
    void* mem = g_new(kWidgetSize + sizeof(Flair));
    if (!mem) return;
    std::memset(mem, 0, kWidgetSize + sizeof(Flair));
    g_widget_ctor(mem, engine, node, &empty);   // a plain plasma::Widget, registered with the engine and set as the node's widget
    if (!g_game_widget_vtable) {
        g_game_widget_vtable = at<uintptr_t>(reinterpret_cast<uintptr_t>(mem), 0);
        std::memcpy(g_vtable, reinterpret_cast<const void*>(g_game_widget_vtable), sizeof g_vtable);
        g_game_widget_delete = reinterpret_cast<DeleteFn>(g_vtable[kWidgetDelete]);
        g_vtable[kWidgetDelete] = reinterpret_cast<void*>(&flair_delete);
        g_vtable[kWidgetDraw] = reinterpret_cast<void*>(&flair_draw);
    }
    *reinterpret_cast<void***>(mem) = g_vtable;
    Flair* f = flair_of(mem);
    f->magic = kFlairMagic;
    f->card = card;
    f->preview = preview;
    g_live.push_back(mem);
    // attached as the game attaches the preview: appended to the card and fitted to the card's view (the card is a deformed
    // widget, its template drawn at -250 in its own frame); then the preview goes back to the end, so the flair is drawn
    // after the panel and before the thumbnail and the text
    g_move_into_widget(reinterpret_cast<void*>(card), reinterpret_cast<const void*>(card + kNodeName), mem, 1);
    g_set_parent(reinterpret_cast<void*>(pnode), reinterpret_cast<void*>(card));
    g_built = g_built + 1;
    tint_edge(card, kTiers[tier_of(at<int32_t>(at<uintptr_t>(preview, kPreviewWorldInfo), kWorldInfoSeed))]);
}

void decorate_all(uintptr_t gc) {
    const uintptr_t* begin = at<const uintptr_t*>(gc, kGcWorldRows);
    const uintptr_t* end = at<const uintptr_t*>(gc, kGcWorldRows + 4);
    if (!begin || end < begin || end - begin > 4096) return;
    for (const uintptr_t* it = begin; it != end; ++it)
        if (*it) decorate(gc, *it);
}

// the end of cube::GameController::updateWorldList: the rows are built, initializeWidgets is next
void KYUBU_CALL list_built(KyubuCpuContext* ctx, void*) {
    g_list_builds = g_list_builds + 1;
    const uint32_t before = g_built;
    decorate_all(ctx->edi);
    g_mod->info("world_card_proto: world list built (%u), %u cards decorated, %u widgets freed so far", static_cast<unsigned>(g_list_builds),
                static_cast<unsigned>(g_built - before), static_cast<unsigned>(g_freed));
}

// ---- the difficulty row on the world-creation screen (design B v2) ----------------------------------------
// Under the Name field: a "Difficulty" caption, the options screen's arrow buttons (clones of `leftbutton` and `rightbutton`
// found under options_panel) and the tier's name between them, drawn by a widget of ours on a node under the screen. Seed and
// Name move up to make room, and the whole block sits 40 px higher than the game's. The scene behind the screen takes the tier's
// look: after cube::World::lighting the sky colours, the front and back light and the fog are blended toward the tier's palette
// over 0.8 s (Normal keeps the game's own), and for Treacherous the render runs at 05:25 (the game's daylight 0.49: its own stars
// show), the time put back after it. Only the menu's look
// changes; nothing is saved and the worlds are generated as in the base game.
constexpr uint32_t kGcWindowW = 0x11C, kGcWindowH = 0x120;
constexpr uint32_t kGcWorldCreate = 0x800890;               // .world_create: the world-creation screen
constexpr uint32_t kGcWorldSeedNode = 0x8009B8, kGcWorldNameNode = 0x8009BC;
constexpr uint32_t kGcOptionsPanel = 0x800A00;              // .options_panel: the arrow buttons' clones live under it
constexpr uint32_t kGcWorld = 0x2E4, kWorldTime = 0x80015C; // cube::GameController.world (embedded), cube::World.time (ms)
constexpr uint32_t kNodeTransformation = 0x38;
constexpr uint32_t kAttrKey = 0x68, kAttrValues = 0x94;     // an attribute's current value: values[key]
constexpr uint32_t kWidgetConnections = 0x150;              // plasma::Widget's std::map<int, Connection*>
constexpr int kEventPointerReleased = 3;
constexpr float kBlockLift = 40.0f;                         // the whole block (Seed, Name, Difficulty) above the game's place
constexpr float kRowLift = 56.0f;                           // Seed and Name go up one row more (the game puts them at H-100, H-50)
constexpr float kArrowW = 19.0f, kFaceW = 170.0f, kGap = 4.0f;           // the face fits "Treacherous" at 16
constexpr float kCaptionDy = 12.0f, kArrowDy = 26.0f, kFaceDy = 36.5f;   // below the row's top (H-50-kBlockLift)
constexpr float kCaptionSize = 16.0f, kFaceSize = 16.0f;
constexpr DWORD kLookBlendMs = 800;
constexpr int32_t kNightTime = 19500000;                    // 05:25: daylight 0.49, just under the 0.5 where the stars show

using NodeCloneFn = void*(__attribute__((thiscall)) *)(void* node, void* parent);
using FindChildFn = void*(__attribute__((thiscall)) *)(void* node, const void* name);
using SetXYFn = void(__attribute__((thiscall)) *)(void* widget, float x, float y, int update);
using MapIndexFn = void**(__attribute__((thiscall)) *)(void* map, const int* key);
using LightingFn = void(__attribute__((thiscall)) *)(void* world, const void* position, float* sky0, float* sky1, float* sky2,
                                                     float* front, float* back, float* fog);
using RenderFn = void(__attribute__((thiscall)) *)(void* gc);

NodeCloneFn g_node_clone = nullptr;
FindChildFn g_find_child = nullptr;
SetXYFn g_set_position = nullptr;
MapIndexFn g_map_index = nullptr;
LightingFn g_lighting_next = nullptr;
RenderFn g_render_next = nullptr;

struct Look {
    Rgb sky[3];   // skyColor0 (the sky's body), 1 (the top), 2 (the horizon)
    Rgb front, back;   // the lights (the game's by day: front 1.1 1.1 0.9, back 0.5 0.6 0.8)
    Rgb fog;
};
// Normal is the game's own look; Hard a late afternoon in dust; Treacherous a blood-red night, lit red but not dark
const Look kLooks[3] = {
    {{{0, 0, 0}, {0, 0, 0}, {0, 0, 0}}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}},
    {{{0.85f, 0.50f, 0.35f}, {0.30f, 0.22f, 0.55f}, {1.00f, 0.58f, 0.28f}}, {1.01f, 0.81f, 0.50f}, {0.46f, 0.44f, 0.44f}, {0.95f, 0.62f, 0.40f}},
    {{{0.55f, 0.08f, 0.06f}, {0.20f, 0.02f, 0.04f}, {0.85f, 0.25f, 0.12f}}, {1.15f, 0.62f, 0.50f}, {0.80f, 0.28f, 0.26f}, {0.50f, 0.12f, 0.09f}},
};
const Rgb kFaceColours[3] = {{0.95f, 0.95f, 0.95f}, {0.933f, 0.141f, 0.188f}, {0.75f, 0.40f, 0.82f}};

int g_tier = 0;                                  // the tier picked on the screen (kept while the game runs)
float g_weight[3] = {1, 0, 0};                   // the look now: how much of each tier's palette
float g_weight_from[3] = {1, 0, 0};
int g_look_target = 0;
DWORD g_look_start = 0;
void* g_arrow[2] = {nullptr, nullptr};           // our clones: left, right
void* g_label = nullptr;                         // our label widget
volatile uint32_t g_label_draws = 0, g_lit = 0, g_night_frames = 0, g_arrow_clicks = 0;

uintptr_t controller() { return g_gc_global ? at<uintptr_t>(g_gc_global, 0) : 0; }
int32_t* visible_word(uintptr_t node) {
    const uintptr_t display = node ? at<uintptr_t>(node, kNodeDisplay) : 0;
    if (!display) return nullptr;
    int32_t* values = at<int32_t*>(display, kAttrValues);
    return values ? values + at<int32_t>(display, kAttrKey) : nullptr;
}
bool create_shown(uintptr_t gc) {
    const int32_t* w = visible_word(at<uintptr_t>(gc, kGcWorldCreate));
    return w && *w != 0;
}
// a node's translation, set only when it changes (the attribute's changed() recomputes the frame)
void place_node(uintptr_t node, float x, float y) {
    const uintptr_t t = node ? at<uintptr_t>(node, kNodeTransformation) : 0;
    if (!t) return;
    float* values = at<float*>(t, kAttrValues);
    if (!values) return;
    float* v = values + 2 * at<int32_t>(t, kAttrKey);
    if (v[0] == x && v[1] == y) return;
    v[0] = x;
    v[1] = y;
    reinterpret_cast<ChangedFn>(at<void**>(t, 0)[kKeyableChanged])(reinterpret_cast<void*>(t), 1);
}

// the look moves toward a tier over kLookBlendMs, from wherever it is
void set_look_target(int tier) {
    if (tier == g_look_target) return;
    std::memcpy(g_weight_from, g_weight, sizeof g_weight);
    g_look_target = tier;
    g_look_start = GetTickCount();
}
void step_look() {
    float u = static_cast<float>(GetTickCount() - g_look_start) / static_cast<float>(kLookBlendMs);
    u = u >= 1.0f ? 1.0f : ease_in_out(u);
    for (int i = 0; i < 3; ++i) g_weight[i] = g_weight_from[i] + ((i == g_look_target ? 1.0f : 0.0f) - g_weight_from[i]) * u;
}

void __attribute__((thiscall)) lighting_hook(void* world, const void* position, float* sky0, float* sky1, float* sky2, float* front,
                                             float* back, float* fog) {
    g_lighting_next(world, position, sky0, sky1, sky2, front, back, fog);
    const float keep = g_weight[0];
    if (keep >= 0.999f) return;
    float* sky[3] = {sky0, sky1, sky2};
    for (int s = 0; s < 3; ++s) {
        float* c = sky[s];
        const Rgb a = kLooks[1].sky[s], b = kLooks[2].sky[s];
        c[0] = c[0] * keep + a.r * g_weight[1] + b.r * g_weight[2];
        c[1] = c[1] * keep + a.g * g_weight[1] + b.g * g_weight[2];
        c[2] = c[2] * keep + a.b * g_weight[1] + b.b * g_weight[2];
    }
    auto blend = [&](float* c, Rgb Look::*field) {
        const Rgb a = kLooks[1].*field, b = kLooks[2].*field;
        c[0] = c[0] * keep + a.r * g_weight[1] + b.r * g_weight[2];
        c[1] = c[1] * keep + a.g * g_weight[1] + b.g * g_weight[2];
        c[2] = c[2] * keep + a.b * g_weight[1] + b.b * g_weight[2];
    };
    blend(front, &Look::front);
    blend(back, &Look::back);
    blend(fog, &Look::fog);
    g_lit = g_lit + 1;
}

// the frame is drawn at night while the look is mostly Treacherous: the game's own stars; the world's time is put back after
void __attribute__((thiscall)) render_hook(void* gc) {
    if (g_weight[2] <= 0.5f) return g_render_next(gc);
    int32_t* time = reinterpret_cast<int32_t*>(reinterpret_cast<uintptr_t>(gc) + kGcWorld + kWorldTime);
    const int32_t saved = *time;
    *time = kNightTime;
    g_render_next(gc);
    *time = saved;
    g_night_frames = g_night_frames + 1;
}

// the label's draw: the caption and the tier's name, placed in window pixels through the inverse of the engine's transform
void __attribute__((thiscall)) label_draw(void* self) {
    const uintptr_t gc = controller();
    const uintptr_t engine = gc ? at<uintptr_t>(gc, kGcEngine) : 0;
    if (!engine || !g_render_text || !create_shown(gc)) return;
    void* fonts = at<void*>(engine, kEngineFonts);
    if (!fonts) return;
    const float* m = reinterpret_cast<const float*>(engine + kEngineWorldView);
    const float det = m[0] * m[5] - m[1] * m[4];
    if (std::fabs(det) < 1e-6f) return;
    const float scale = std::sqrt(std::fabs(det));
    auto local = [&](float sx, float sy, float& lx, float& ly) {
        const float dx = sx - m[12], dy = sy - m[13];
        lx = (dx * m[5] - dy * m[4]) / det;
        ly = (dy * m[0] - dx * m[1]) / det;
    };
    const float cx = static_cast<float>(at<int32_t>(gc, kGcWindowW) / 2);
    const float top = static_cast<float>(at<int32_t>(gc, kGcWindowH)) - 50.0f - kBlockLift;
    WStr path, text;
    set_wstr(path, L"resource1.dat");
    const float black[4] = {0, 0, 0, 1}, zero[4] = {0, 0, 0, 0};
    constexpr int kCentred = 1 | 4;   // centred on x and on y
    auto line = [&](const wchar_t* s, float sy, float size, Rgb c) {
        float lx, ly;
        local(cx, sy, lx, ly);
        set_wstr(text, s);
        const float fill[4] = {c.r, c.g, c.b, 1.0f};
        g_render_text(fonts, &path, &text, 0.0f, 0.0f, lx, ly, size / scale, 3.0f / scale, fill, black, zero, kCentred, 0.0f, 1);
        g_render_text(fonts, &path, &text, 0.0f, 0.0f, lx, ly, size / scale, 0.0f, fill, zero, zero, kCentred, 0.0f, 1);
    };
    line(L"Difficulty", top + kCaptionDy, kCaptionSize, {1, 1, 1});
    line(kTiers[g_tier].name, top + kFaceDy, kFaceSize, kFaceColours[g_tier]);
    g_label_draws = g_label_draws + 1;
}
void* g_label_vtable[kWidgetSlots] = {};
void* __attribute__((thiscall)) label_delete(void* self, unsigned flags) {
    if (self == g_label) g_label = nullptr;
    return g_game_widget_delete(self, flags);
}

// the arrows' clicks: a connection of ours in the widget's event map, as the game's connect makes one (see world_create_proto)
struct Connection {
    void** vtable;
    uint8_t enabled_only;
    uint8_t pad[3];
};
void step_tier(int d) {
    g_tier = (g_tier + d + 3) % 3;
    g_arrow_clicks = g_arrow_clicks + 1;
    set_look_target(g_tier);
}
void __attribute__((thiscall)) left_invoke(void*) { step_tier(-1); }
void __attribute__((thiscall)) right_invoke(void*) { step_tier(1); }
void* g_left_vtable[1] = {reinterpret_cast<void*>(&left_invoke)};
void* g_right_vtable[1] = {reinterpret_cast<void*>(&right_invoke)};
struct Linked {
    void* widget;
    void* connection;
};
std::vector<Linked> g_linked;   // every connection of ours, to undo at unload
void connect_released(void* widget, void** vtable) {
    if (!widget) return;
    auto* c = static_cast<Connection*>(g_new(0x18));
    if (!c) return;
    std::memset(c, 0, 0x18);
    c->vtable = vtable;
    c->enabled_only = 1;
    const int key = kEventPointerReleased;
    void** slot = g_map_index(reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(widget) + kWidgetConnections), &key);
    if (!slot) return;
    *slot = c;   // a clone's map is empty
    g_linked.push_back({widget, c});
}

// the widget vtable copies, from plasma::Widget's own (read off the first widget the game's constructor makes for us)
void adopt_vtable(void* mem) {
    if (g_game_widget_vtable) return;
    g_game_widget_vtable = at<uintptr_t>(reinterpret_cast<uintptr_t>(mem), 0);
    std::memcpy(g_vtable, reinterpret_cast<const void*>(g_game_widget_vtable), sizeof g_vtable);
    g_game_widget_delete = reinterpret_cast<DeleteFn>(g_vtable[kWidgetDelete]);
    g_vtable[kWidgetDelete] = reinterpret_cast<void*>(&flair_delete);
    g_vtable[kWidgetDraw] = reinterpret_cast<void*>(&flair_draw);
}

// ---- the Settings button and window on the world-creation screen -------------------
// A button opposite Back opens a window with an on/off row per world setting; the list shows five whole rows and scrolls. It
// is made of the game's own nodes: a clone of the `blackwidget` panel, clones of the character-creation Back button for
// Settings and OK, of the options screen's arrows for the rows, and of the inventory list's up, down and scroll buttons. So the
// game draws them, with its own hover. Their clicks are connections of ours, as the difficulty arrows'. The row texts are the
// game's font drawn by a node of ours, as the options screen draws its rows. The wheel, the thumb's drag, Escape and Enter come
// from the loader's input events. Nothing is saved yet.
struct Setting {
    std::wstring name;
    const wchar_t* hint[2];
    bool on;
};
std::vector<Setting> g_settings = {
    {L"Faster sleeping", {L"No more daunting sleep times", L""}, false},
    {L"Faster crafting", {L"Crafting at the speed of light", L""}, false},
    {L"Idle regeneration", {L"Battle injuries will be mended", L""}, false},
};
constexpr int kRealSettings = 3, kShownRows = 5;
constexpr float kWinW = 440.0f, kWinH = 350.0f, kRowH = 34.0f, kListDy = 46.0f, kTextSize = 14.0f;
constexpr float kOkW = 120.0f, kButtonMinH = 67.0f;   // a `button` is never drawn shorter than this
constexpr float kBackX = 20.0f, kBackY = 20.0f;       // where the game puts creation_back_button
constexpr uint32_t kGcBlackwidget = 0x8008C8, kGcCreationBack = 0x80099C, kEngineRoot = 0xB4;
enum Press { kPressRows = 0, kPressOpen = kShownRows * 2, kPressOk, kPressUp, kPressDown, kPresses };

using SetTextFn = void(__attribute__((thiscall)) *)(void* node, const void* text);
SetTextFn g_set_text = nullptr;
SetXYFn g_set_size = nullptr;

struct WindowNodes {
    void* frame = nullptr;
    void* open = nullptr;
    void* ok = nullptr;
    void* arrow[kShownRows][2] = {};
    void* up = nullptr;      // the three scroll parts, all or none
    void* down = nullptr;
    void* thumb = nullptr;
};
WindowNodes g_win;
bool g_open = false, g_dragging = false;
int g_scroll = 0, g_wheel = 0, g_mouse_x = -1, g_mouse_y = -1;
float g_grab = 0.0f;                  // where on the thumb the drag took hold
float g_open_w = 200.0f, g_open_h = kButtonMinH;                          // the Settings button: Back's size
float g_scroll_w = 16.0f, g_up_h = 16.0f, g_down_h = 16.0f, g_thumb_min = 16.0f;   // read from the clones
int g_labelled = -1, g_laid_thumb = -1;
float g_laid_w = -1.0f, g_laid_h = -1.0f;
void* g_window = nullptr;             // our text widget
volatile uint32_t g_window_draws = 0, g_window_presses = 0;

struct Box {
    float x0, y0, x1, y1;
    bool has(int x, int y) const { return x >= x0 && x < x1 && y >= y0 && y < y1; }
};
struct Layout {
    float w, h;
    Box open, win, list, ok;
    float bar_x;
};
Layout layout(uintptr_t gc) {
    Layout l;
    l.w = static_cast<float>(at<int32_t>(gc, kGcWindowW));
    l.h = static_cast<float>(at<int32_t>(gc, kGcWindowH));
    l.open = {l.w - kBackX - g_open_w, kBackY, l.w - kBackX, kBackY + g_open_h};   // Back's place, mirrored
    const float x = std::floor((l.w - kWinW) * 0.5f), y = std::max(0.0f, std::floor((l.h - kWinH) * 0.5f) - 20.0f);
    l.win = {x, y, x + kWinW, y + kWinH};
    l.list = {x + 10.0f, y + kListDy, x + kWinW - 40.0f, y + kListDy + kShownRows * kRowH};
    l.ok = {x + (kWinW - kOkW) * 0.5f, y + kWinH - kButtonMinH - 14.0f, x + (kWinW + kOkW) * 0.5f, y + kWinH - 14.0f};
    l.bar_x = x + kWinW - 18.0f - g_scroll_w;
    return l;
}
Box row_box(const Layout& l, int shown) { return {l.list.x0, l.list.y0 + shown * kRowH, l.list.x1, l.list.y0 + (shown + 1) * kRowH}; }
int total_rows() { return static_cast<int>(g_settings.size()); }
int max_scroll() { return std::max(0, total_rows() - kShownRows); }
void scroll_to(int top) { g_scroll = std::min(std::max(top, 0), max_scroll()); }
// the thumb runs between the up and down buttons; its height is the share of rows shown
Box thumb_box(const Layout& l) {
    const float top = l.list.y0 + g_up_h, room = l.list.y1 - g_down_h - top;
    const float len = std::min(room, std::max(g_thumb_min, room * kShownRows / std::max(total_rows(), kShownRows)));
    const float at_y = max_scroll() ? (room - len) * g_scroll / max_scroll() : 0.0f;
    return {l.bar_x, top + std::floor(at_y), l.bar_x + g_scroll_w, top + std::floor(at_y) + std::floor(len)};
}
void drag_to(const Layout& l, int y) {
    const Box t = thumb_box(l);
    const float top = l.list.y0 + g_up_h, travel = l.list.y1 - g_down_h - top - (t.y1 - t.y0);
    if (travel > 0.0f) scroll_to(static_cast<int>(std::floor((y - g_grab - top) / travel * max_scroll() + 0.5f)));
}
void close_window() {
    g_open = false;
    g_dragging = false;
}

// a click on one of our clones (the engine calls it; the nodes themselves are changed by window_frame)
void press(int id) {
    const uintptr_t gc = controller();
    if (!gc || !create_shown(gc)) return;
    g_window_presses = g_window_presses + 1;
    if (id == kPressOpen) {
        g_open = true;
        g_mod->info("world_card_proto: settings window opened");
        return;
    }
    if (!g_open) return;
    if (id == kPressOk) {
        close_window();
        g_mod->info("world_card_proto: settings window closed");
    } else if (id == kPressUp) {
        scroll_to(g_scroll - 1);
    } else if (id == kPressDown) {
        scroll_to(g_scroll + 1);
    } else {
        const int index = g_scroll + (id - kPressRows) / 2;
        if (index >= total_rows()) return;
        Setting& s = g_settings[static_cast<size_t>(index)];
        s.on = !s.on;
        g_mod->info("world_card_proto: %ls %s", s.name.c_str(), s.on ? "on" : "off");
    }
}
template <int N>
void __attribute__((thiscall)) press_invoke(void*) {
    press(N);
}
void* g_press_vtable[kPresses][1];
template <int... N>
void fill_press_vtables(std::integer_sequence<int, N...>) {
    ((g_press_vtable[N][0] = reinterpret_cast<void*>(&press_invoke<N>)), ...);
}

// only the thumb's drag: its press is taken from the game, and the cursor's moves are left to it
void settings_mouse_button(KyubuEvent& ev) {
    const KyubuMouseButtonData* d = kyubu::Mod::data<KyubuMouseButtonData>(ev);
    const uintptr_t gc = controller();
    if (!d || !gc || d->button != 0) return;
    if (!d->down) {
        g_dragging = false;
        return;
    }
    if (!g_open || !g_win.thumb || !max_scroll() || !create_shown(gc)) return;
    const Box t = thumb_box(layout(gc));
    if (!t.has(d->x, d->y)) return;
    g_mod->cancel(ev);
    g_dragging = true;
    g_grab = d->y - t.y0;
}
void settings_mouse_move(KyubuEvent& ev) {
    const KyubuMouseMoveData* d = kyubu::Mod::data<KyubuMouseMoveData>(ev);
    const uintptr_t gc = controller();
    if (!d || !gc) return;
    g_mouse_x = d->x, g_mouse_y = d->y;
    if (g_open && g_dragging) drag_to(layout(gc), d->y);
}
void settings_wheel(KyubuEvent& ev) {
    const KyubuMouseWheelData* d = kyubu::Mod::data<KyubuMouseWheelData>(ev);
    if (!d || !g_open) return;
    g_mod->cancel(ev);
    g_wheel += d->delta;
    scroll_to(g_scroll - g_wheel / 120);
    g_wheel %= 120;
}
// while the window is open: Escape closes it, and neither Escape nor Enter reaches the screen below
void settings_key(KyubuEvent& ev) {
    const KyubuKeyData* d = kyubu::Mod::data<KyubuKeyData>(ev);
    if (!d || !g_open || !d->down || (d->vk != VK_ESCAPE && d->vk != VK_RETURN)) return;
    if (d->vk == VK_ESCAPE) close_window();
    g_mod->cancel(ev);
}

// the rows' texts, placed in window pixels through the inverse of the engine's transform
void __attribute__((thiscall)) window_draw(void*) {
    const uintptr_t gc = controller();
    const uintptr_t engine = gc ? at<uintptr_t>(gc, kGcEngine) : 0;
    if (!g_open || !engine || !g_render_text || !create_shown(gc)) return;
    void* fonts = at<void*>(engine, kEngineFonts);
    const float* m = reinterpret_cast<const float*>(engine + kEngineWorldView);
    const float det = m[0] * m[5] - m[1] * m[4];
    if (!fonts || std::fabs(det) < 1e-6f) return;
    const Layout l = layout(gc);
    const float scale = std::sqrt(std::fabs(det));
    WStr path, text;
    set_wstr(path, L"resource1.dat");
    const float black[4] = {0, 0, 0, 1}, zero[4] = {0, 0, 0, 0};
    auto line = [&](const std::wstring& s, float sx, float sy, bool centred, Rgb c) {
        const float dx = sx - m[12], dy = sy - m[13];
        const float lx = (dx * m[5] - dy * m[4]) / det, ly = (dy * m[0] - dx * m[1]) / det;
        const int flags = (centred ? 1 : 0) | 4;   // centred on x, on y
        set_wstr(text, s.c_str());
        const float fill[4] = {c.r, c.g, c.b, 1.0f};
        g_render_text(fonts, &path, &text, 0.0f, 0.0f, lx, ly, kTextSize / scale, 3.0f / scale, fill, black, zero, flags, 0.0f, 1);
        g_render_text(fonts, &path, &text, 0.0f, 0.0f, lx, ly, kTextSize / scale, 0.0f, fill, zero, zero, flags, 0.0f, 1);
    };
    const Rgb white{1, 1, 1}, off{0.79f, 0.82f, 0.85f}, on{0.49f, 1.0f, 0.42f}, pale{0.81f, 0.89f, 1.0f};
    const float cx = (l.win.x0 + l.win.x1) * 0.5f;
    line(L"World settings", cx, l.win.y0 + 24.0f, true, white);
    const Setting* described = nullptr;
    for (int i = 0; i < kShownRows && g_scroll + i < total_rows(); ++i) {
        const Setting& s = g_settings[static_cast<size_t>(g_scroll + i)];
        const Box r = row_box(l, i);
        const float mid = r.y0 + kRowH * 0.5f;
        line(s.name, r.x0 + 12.0f, mid, false, white);
        line(s.on ? L"On" : L"Off", r.x1 - 73.0f, mid, true, s.on ? on : off);
        if (!g_dragging && r.has(g_mouse_x, g_mouse_y)) described = &s;
    }
    if (described)
        for (int i = 0; i < 2; ++i)
            if (*described->hint[i]) line(described->hint[i], cx, l.list.y1 + 14.0f + i * 20.0f, true, pale);
    g_window_draws = g_window_draws + 1;
}
void* g_window_vtable[kWidgetSlots] = {};
void* __attribute__((thiscall)) window_delete(void* self, unsigned flags) {
    if (self == g_window) g_window = nullptr;
    return g_game_widget_delete(self, flags);
}

void* widget_of(void* node) { return node ? at<void*>(reinterpret_cast<uintptr_t>(node), kNodeWidget) : nullptr; }
void set_visible(void* node, bool on) {
    if (int32_t* w = node ? visible_word(reinterpret_cast<uintptr_t>(node)) : nullptr) *w = on ? 1 : 0;
}
void set_label(void* node, const wchar_t* s) {
    WStr text;
    set_wstr(text, s);
    g_set_text(node, &text);
}
void put(void* node, float x, float y) {
    if (void* w = widget_of(node)) g_set_position(w, x, y, 1);
}
void size_to(void* node, float w, float h) {
    if (void* widget = widget_of(node)) g_set_size(widget, w, h, 1);
}

// made after the difficulty row, so that it all draws over the seed, the name and that row: creation order is draw order
void connect_released(void* widget, void** vtable);
void make_window(uintptr_t gc, uintptr_t screen) {
    if (!g_set_text || !g_set_size) return;
    void* panel = at<void*>(gc, kGcBlackwidget);
    void* button = at<void*>(gc, kGcCreationBack);
    void* options = at<void*>(gc, kGcOptionsPanel);
    void* engine = at<void*>(gc, kGcEngine);
    void* root = engine ? at<void*>(reinterpret_cast<uintptr_t>(engine), kEngineRoot) : nullptr;
    if (!panel || !button || !options || !root) return;
    auto find = [&](void* under, const wchar_t* n) {
        WStr s;
        set_wstr(s, n);
        return g_find_child(under, &s);
    };
    void* left = find(options, L"leftbutton");
    void* right = find(options, L"rightbutton");
    void* up = find(root, L"upbutton");
    void* down = find(root, L"downbutton");
    void* thumb = find(root, L"scrollbutton");
    if (!left || !right) return;
    void* under = reinterpret_cast<void*>(screen);
    auto copy = [&](void* templ) { return g_node_clone(templ, under); };
    if (widget_of(button)) {
        g_open_w = std::max(g_size_w(widget_of(button)), 100.0f);
        g_open_h = std::max(g_size_h(widget_of(button)), kButtonMinH);
    }
    WindowNodes n;
    n.open = copy(button);
    n.frame = copy(panel);
    n.ok = copy(button);
    for (auto& row : n.arrow) row[0] = copy(left), row[1] = copy(right);
    if (up && down && thumb && widget_of(up) && widget_of(down) && widget_of(thumb)) {
        n.up = copy(up);
        n.down = copy(down);
        n.thumb = copy(thumb);
    } else {
        g_mod->warn("world_card_proto: no scroll buttons found: the settings list scrolls by the wheel only");
    }
    if (!widget_of(n.open) || !widget_of(n.frame) || !widget_of(n.ok)) return;
    if (n.thumb) {
        g_scroll_w = g_size_w(widget_of(n.thumb));
        g_thumb_min = g_size_h(widget_of(n.thumb));
        g_up_h = g_size_h(widget_of(n.up));
        g_down_h = g_size_h(widget_of(n.down));
        g_mod->info("world_card_proto: scroll parts %.0f wide, up %.0f, down %.0f, thumb %.0f tall", g_scroll_w, g_up_h, g_down_h, g_thumb_min);
    }
    set_label(n.open, L"Settings");
    set_label(n.ok, L"OK");
    fill_press_vtables(std::make_integer_sequence<int, kPresses>{});
    connect_released(widget_of(n.open), g_press_vtable[kPressOpen]);
    connect_released(widget_of(n.ok), g_press_vtable[kPressOk]);
    for (int i = 0; i < kShownRows; ++i)
        for (int side = 0; side < 2; ++side) connect_released(widget_of(n.arrow[i][side]), g_press_vtable[kPressRows + i * 2 + side]);
    connect_released(widget_of(n.up), g_press_vtable[kPressUp]);
    connect_released(widget_of(n.down), g_press_vtable[kPressDown]);
    g_win = n;

    WStr name, empty;
    set_wstr(name, L"ascent_settings");
    set_wstr(empty, L"");
    void* node = g_create_node(engine, nullptr, nullptr, nullptr, nullptr, &name);
    void* mem = node ? g_new(kWidgetSize + sizeof(Flair)) : nullptr;
    if (!mem) return;
    std::memset(mem, 0, kWidgetSize + sizeof(Flair));
    g_widget_ctor(mem, engine, node, &empty);
    std::memcpy(g_window_vtable, g_vtable, sizeof g_window_vtable);
    g_window_vtable[kWidgetDelete] = reinterpret_cast<void*>(&window_delete);
    g_window_vtable[kWidgetDraw] = reinterpret_cast<void*>(&window_draw);
    *reinterpret_cast<void***>(mem) = g_window_vtable;
    g_window = mem;
    g_set_parent(node, under);
    g_mod->info("world_card_proto: settings window made from the game's nodes");
}

// each frame on the creation screen: shows, places and labels the window's nodes
void window_frame(uintptr_t gc) {
    if (!g_win.frame) return;
    const Layout l = layout(gc);
    const bool bar = g_open && max_scroll() > 0;
    set_visible(g_win.open, true);
    set_visible(g_win.frame, g_open);
    set_visible(g_win.ok, g_open);
    for (int i = 0; i < kShownRows; ++i)
        for (void* a : g_win.arrow[i]) set_visible(a, g_open && g_scroll + i < total_rows());
    set_visible(g_win.up, bar);
    set_visible(g_win.down, bar);
    set_visible(g_win.thumb, bar);

    if (l.w != g_laid_w || l.h != g_laid_h) {   // sizes first: a widget is placed by its corner
        g_laid_w = l.w, g_laid_h = l.h;
        size_to(g_win.open, g_open_w, g_open_h);
        size_to(g_win.frame, kWinW, kWinH);
        size_to(g_win.ok, kOkW, kButtonMinH);
        g_laid_thumb = -1;
    }
    put(g_win.open, l.open.x0, l.open.y0);
    put(g_win.frame, l.win.x0, l.win.y0);
    put(g_win.ok, l.ok.x0, l.ok.y0);
    for (int i = 0; i < kShownRows; ++i) {
        const Box r = row_box(l, i);
        put(g_win.arrow[i][0], r.x1 - 136.0f, r.y0 + 6.0f);
        put(g_win.arrow[i][1], r.x1 - 29.0f, r.y0 + 6.0f);
    }
    if (g_win.thumb) {
        put(g_win.up, l.bar_x, l.list.y0);
        put(g_win.down, l.bar_x, l.list.y1 - g_down_h);
        const Box t = thumb_box(l);
        const int len = static_cast<int>(t.y1 - t.y0);
        if (len != g_laid_thumb) {
            g_laid_thumb = len;
            size_to(g_win.thumb, g_scroll_w, static_cast<float>(len));
        }
        put(g_win.thumb, t.x0, t.y0);
    }
    int chosen = 0;
    for (const Setting& s : g_settings) chosen += s.on ? 1 : 0;
    if (chosen != g_labelled) {
        g_labelled = chosen;
        wchar_t label[32];
        if (chosen) std::swprintf(label, 32, L"Settings (%d)", chosen);
        else std::swprintf(label, 32, L"Settings");
        set_label(g_win.open, label);
    }
}

// world_card_proto:settings [n]: n placeholder rows after the real ones, to try the scrolling; prints the window's state
void KYUBU_CALL cmd_settings(const char* args, KyubuPrintFn print, void* ctx, void*) {
    if (args && *args) {
        const int extra = std::min(std::max(std::atoi(args), 0), 50);
        g_settings.erase(g_settings.begin() + kRealSettings, g_settings.end());
        for (int i = 0; i < extra; ++i)
            g_settings.push_back({L"Placeholder setting " + std::to_wstring(i + 1), {L"Not a real setting:", L"it only fills the list."}, false});
        scroll_to(g_scroll);
        g_labelled = -1;
        g_laid_thumb = -1;
    }
    char line[200];
    std::snprintf(line, sizeof line, "world_card_proto: settings window %s, %u rows, top %d, draws %u, presses %u", g_open ? "open" : "closed",
                  static_cast<unsigned>(g_settings.size()), g_scroll, static_cast<unsigned>(g_window_draws),
                  static_cast<unsigned>(g_window_presses));
    print(ctx, line);
    g_mod->info("%s", line);
}

bool g_row_failed = false;
void make_row(uintptr_t gc) {
    const uintptr_t screen = at<uintptr_t>(gc, kGcWorldCreate), options = at<uintptr_t>(gc, kGcOptionsPanel);
    if (!screen || !options) return;
    const wchar_t* names[2] = {L"leftbutton", L"rightbutton"};
    void* templ[2];
    for (int i = 0; i < 2; ++i) {
        WStr n;
        set_wstr(n, names[i]);
        templ[i] = g_find_child(reinterpret_cast<void*>(options), &n);
        if (!templ[i]) {
            g_row_failed = true;
            g_mod->warn("world_card_proto: no %ls under options_panel: no difficulty row", names[i]);
            return;
        }
    }
    void* engine = at<void*>(gc, kGcEngine);
    WStr name, empty;
    set_wstr(name, L"ascent_difficulty");
    set_wstr(empty, L"");
    void* node = g_create_node(engine, nullptr, nullptr, nullptr, nullptr, &name);
    void* mem = node ? g_new(kWidgetSize + sizeof(Flair)) : nullptr;
    if (!mem) {
        g_row_failed = true;
        return;
    }
    std::memset(mem, 0, kWidgetSize + sizeof(Flair));
    g_widget_ctor(mem, engine, node, &empty);
    adopt_vtable(mem);
    std::memcpy(g_label_vtable, g_vtable, sizeof g_label_vtable);
    g_label_vtable[kWidgetDelete] = reinterpret_cast<void*>(&label_delete);
    g_label_vtable[kWidgetDraw] = reinterpret_cast<void*>(&label_draw);
    *reinterpret_cast<void***>(mem) = g_label_vtable;
    g_label = mem;
    g_set_parent(node, reinterpret_cast<void*>(screen));
    for (int i = 0; i < 2; ++i) {
        g_arrow[i] = g_node_clone(templ[i], reinterpret_cast<void*>(screen));
        if (!g_arrow[i]) continue;
        if (int32_t* w = visible_word(reinterpret_cast<uintptr_t>(g_arrow[i]))) *w = 1;
        connect_released(at<void*>(reinterpret_cast<uintptr_t>(g_arrow[i]), kNodeWidget), i == 0 ? g_left_vtable : g_right_vtable);
    }
    g_mod->info("world_card_proto: difficulty row made (arrows %p %p, %d connections)", g_arrow[0], g_arrow[1], static_cast<int>(g_linked.size()));
    make_window(gc, screen);
}

bool g_was_shown = false;
void create_frame(uintptr_t gc) {
    if (!at<uintptr_t>(gc, kGcWorldCreate)) return;
    if (!g_arrow[0] && !g_row_failed) make_row(gc);
    const bool shown = create_shown(gc);
    if (shown != g_was_shown) set_look_target(shown ? g_tier : 0);   // the look follows the screen; the pick is kept
    g_was_shown = shown;
    if (!shown) close_window();   // the switches are kept, as the tier is
    step_look();
    if (!shown || !g_arrow[0]) return;
    window_frame(gc);
    const float h = static_cast<float>(at<int32_t>(gc, kGcWindowH));
    const float cx = static_cast<float>(at<int32_t>(gc, kGcWindowW) / 2);
    place_node(at<uintptr_t>(gc, kGcWorldSeedNode), cx, h - 100.0f - kRowLift - kBlockLift);
    place_node(at<uintptr_t>(gc, kGcWorldNameNode), cx, h - 50.0f - kRowLift - kBlockLift);
    const float y = h - 50.0f - kBlockLift + kArrowDy;
    const float xs[2] = {cx - kFaceW * 0.5f - kGap - kArrowW, cx + kFaceW * 0.5f + kGap};
    for (int i = 0; i < 2; ++i)
        if (g_arrow[i]) g_set_position(at<void*>(reinterpret_cast<uintptr_t>(g_arrow[i]), kNodeWidget), xs[i], y, 1);
}

void KYUBU_CALL cmd_tier(const char* args, KyubuPrintFn print, void* ctx, void*) {
    if (args && *args) {
        g_tier = std::atoi(args) % 3;
        if (g_tier < 0) g_tier = 0;
        if (g_was_shown) set_look_target(g_tier);
    }
    char line[200];
    std::snprintf(line, sizeof line, "world_card_proto: tier %ls, look %.2f/%.2f/%.2f, label draws %u, lit %u, night frames %u, clicks %u",
                  kTiers[g_tier].name, g_weight[0], g_weight[1], g_weight[2], static_cast<unsigned>(g_label_draws),
                  static_cast<unsigned>(g_lit), static_cast<unsigned>(g_night_frames), static_cast<unsigned>(g_arrow_clicks));
    print(ctx, line);
    g_mod->info("%s", line);
}

// ---- inspection -------------------------------------------------------------------------------------------------------
void dump(uintptr_t node, int depth, KyubuPrintFn print, void* ctx) {
    char line[400];
    const uintptr_t shape = at<uintptr_t>(node, kNodeShape), display = at<uintptr_t>(node, kNodeDisplay);
    const int type = shape ? at<int32_t>(shape, kShapeType) : -1;
    const float* fill = display ? at<const float*>(display, kDisplayFillValues) + 4 * at<uint32_t>(display, kDisplayFillIndex) : nullptr;
    char bounds[80] = "";
    if (type == 2) {
        const float* lo = reinterpret_cast<const float*>(shape + kMeshMin);
        const float* hi = reinterpret_cast<const float*>(shape + kMeshMax);
        std::snprintf(bounds, sizeof bounds, " bounds (%.1f,%.1f)-(%.1f,%.1f)", lo[0], lo[1], hi[0], hi[1]);
    }
    const std::wstring nm = node_name(node);
    std::string name(nm.begin(), nm.end());
    std::snprintf(line, sizeof line, "%*s%s node %p shape %p type %d vt 0x%X display %p fill (%.2f %.2f %.2f %.2f) flags 0x%X widget vt 0x%X%s",
                  depth * 2, "", name.empty() ? "(unnamed)" : name.c_str(), reinterpret_cast<void*>(node), reinterpret_cast<void*>(shape), type,
                  shape ? static_cast<unsigned>(at<uintptr_t>(shape, 0)) : 0u, reinterpret_cast<void*>(display), fill ? fill[0] : -1,
                  fill ? fill[1] : -1, fill ? fill[2] : -1, fill ? fill[3] : -1, display ? at<uint32_t>(display, kDisplayFlags) : 0u,
                  static_cast<unsigned>(widget_vtable(node)), bounds);
    print(ctx, line);
    g_mod->info("%s", line);
    if (depth < 6) each_child(node, [&](uintptr_t c) { dump(c, depth + 1, print, ctx); });
}

void KYUBU_CALL cmd_tree(const char*, KyubuPrintFn print, void* ctx, void*) {
    const uintptr_t gc = g_gc_global ? at<uintptr_t>(g_gc_global, 0) : 0;
    if (!gc) return print(ctx, "world_card_proto: no game controller");
    const uintptr_t* begin = at<const uintptr_t*>(gc, kGcWorldRows);
    const uintptr_t* end = at<const uintptr_t*>(gc, kGcWorldRows + 4);
    for (const uintptr_t* it = begin; it && it != end; ++it) {
        const uintptr_t p = *it ? preview_node(*it) : 0;
        if (p && at<uintptr_t>(at<uintptr_t>(p, kNodeWidget), kPreviewWorldInfo)) {
            dump(*it, 0, print, ctx);
            return;
        }
    }
    print(ctx, "world_card_proto: no saved world's card");
}

void KYUBU_CALL cmd_state(const char*, KyubuPrintFn print, void* ctx, void*) {
    char line[300];
    std::snprintf(line, sizeof line, "world_card_proto: list_builds=%u built=%u live=%u freed=%u tinted=%u draws=%u",
                  static_cast<unsigned>(g_list_builds), static_cast<unsigned>(g_built), static_cast<unsigned>(g_live.size()),
                  static_cast<unsigned>(g_freed), static_cast<unsigned>(g_tinted), static_cast<unsigned>(g_draws));
    print(ctx, line);
    g_mod->info("%s", line);
}

void KYUBU_CALL cmd_time(const char* args, KyubuPrintFn print, void* ctx, void*) {
    g_fixed_time = args && *args ? static_cast<float>(std::atof(args)) : -1.0f;
    char line[120];
    std::snprintf(line, sizeof line, "world_card_proto: animation clock %s %.2f", g_fixed_time >= 0.0f ? "held at" : "live", g_fixed_time);
    print(ctx, line);
    g_mod->info("%s", line);
}

// a signal for the replay: the title menu is on screen
void KYUBU_CALL menu_seen(KyubuCpuContext*, void*) {
    static bool logged = false;
    if (logged) return;
    logged = true;
    g_mod->info("world_card_proto: start menu drawn");
}

}  // namespace

struct WorldCardProto {
    explicit WorldCardProto(kyubu::Mod& m) : mod(m) {
        if (m.side() != KY_SIDE_CLIENT) return;
        g_mod = &m;
        const KyubuApi* api = m.api();
        g_create_node = reinterpret_cast<CreateNodeFn>(m.symbol("plasma::create_node"));
        g_widget_ctor = reinterpret_cast<WidgetCtorFn>(m.symbol("plasma::Widget::Widget"));
        g_set_parent = reinterpret_cast<SetParentFn>(m.symbol("plasma::Node::setParent"));
        g_move_into_widget = reinterpret_cast<MoveIntoWidgetFn>(m.symbol("plasma::set_node_widget"));
        g_size_w = reinterpret_cast<GetSizeFn>(m.symbol("plasma::Widget::getSizeWidth"));
        g_size_h = reinterpret_cast<GetSizeFn>(m.symbol("plasma::Widget::getSizeHeight"));
        g_new = reinterpret_cast<NewFn>(m.symbol("operator_new"));
        g_gc_global = m.symbol("cube::game_controller");
        g_device_global = m.symbol("d3d9_device");
        g_set_shape = reinterpret_cast<SetShapeFn>(m.symbol("plasma::Node::setShape"));
        g_render_text = reinterpret_cast<RenderTextFn>(m.symbol("plasma::FontEngine::renderText"));
        g_preview_draw = m.symbol("cube::WorldPreviewWidget::draw");
        const uintptr_t site = m.symbol("cube::GameController::updateWorldListEndSite");
        if (!g_create_node || !g_widget_ctor || !g_set_parent || !g_move_into_widget || !g_set_shape || !g_new || !g_gc_global ||
            !g_device_global || !g_preview_draw || !site) {
            m.warn("world_card_proto: an entry of the symbol map is missing: the cards stay vanilla");
            return;
        }
        KyubuId id = 0;
        if (api->hook_mid(m.handle(), site, &list_built, nullptr, &id) != KY_OK) {
            m.warn("world_card_proto: could not hook the end of updateWorldList");
            return;
        }
        // the difficulty row and the backdrop's look: without one of these entries the creation screen stays vanilla
        g_node_clone = reinterpret_cast<NodeCloneFn>(m.symbol("plasma::Node::clone"));
        g_find_child = reinterpret_cast<FindChildFn>(m.symbol("plasma::Node::findChild"));
        g_set_position = reinterpret_cast<SetXYFn>(m.symbol("plasma::Widget::setPosition"));
        g_map_index = reinterpret_cast<MapIndexFn>(m.symbol("IntMap::operator[]"));
        g_set_size = reinterpret_cast<SetXYFn>(m.symbol("plasma::Widget::setSize"));
        g_set_text = reinterpret_cast<SetTextFn>(m.symbol("plasma::Node::setText"));
        bool row = g_node_clone && g_find_child && g_set_position && g_map_index && g_render_text;
        if (row && (api->hook_symbol(m.handle(), "cube::World::lighting", reinterpret_cast<void*>(&lighting_hook), 0,
                                     reinterpret_cast<void**>(&g_lighting_next), &id) != KY_OK || !g_lighting_next)) {
            row = false;
            m.warn("world_card_proto: could not hook cube::World::lighting: no difficulty row");
        }
        if (row && (api->hook_symbol(m.handle(), "cube::GameController::render", reinterpret_cast<void*>(&render_hook), 0,
                                     reinterpret_cast<void**>(&g_render_next), &id) != KY_OK || !g_render_next)) {
            g_render_next = nullptr;
            m.warn("world_card_proto: could not hook cube::GameController::render: Treacherous shows no stars");
        }
        if (!row) {
            g_row_failed = true;
            if (!g_node_clone || !g_find_child || !g_set_position || !g_map_index || !g_render_text)
                m.warn("world_card_proto: an entry for the difficulty row is missing from the symbol map: no difficulty row");
        }
        // the list may have been built before this mod was loaded: decorate it on the first frame that has it
        m.on("frame.begin", [](KyubuEvent&) {
            static bool done = false;
            if (!g_gc_global) return;
            const uintptr_t gc = at<uintptr_t>(g_gc_global, 0);
            if (!gc) return;
            if (!g_row_failed || g_lighting_next) create_frame(gc);
            if (done || !at<uintptr_t>(gc, kGcWorldRows)) return;
            done = true;
            decorate_all(gc);
        });
        // the settings window's input (it exists once the difficulty row was made)
        m.on("input.mouse_button", settings_mouse_button);
        m.on("input.mouse_move", settings_mouse_move);
        m.on("input.mouse_wheel", settings_wheel);
        m.on("input.key", settings_key);
        api->register_command(m.handle(), "world_card_proto:settings", "world_card_proto:settings [n]: add n placeholder rows; print the window's state", cmd_settings, nullptr);
        if (const uintptr_t menu = m.symbol("cube::StartMenuWidget::drawEndSite")) {
            KyubuId menu_id = 0;
            api->hook_mid(m.handle(), menu, &menu_seen, nullptr, &menu_id);
        }
        api->register_command(m.handle(), "world_card_proto:state", "world_card_proto:state: print the counters", cmd_state, nullptr);
        api->register_command(m.handle(), "world_card_proto:time", "world_card_proto:time <seconds>: hold the animation clock (no argument: live)", cmd_time, nullptr);
        api->register_command(m.handle(), "world_card_proto:tree", "world_card_proto:tree: print the first saved world's card's nodes", cmd_tree, nullptr);
        api->register_command(m.handle(), "world_card_proto:tier", "world_card_proto:tier [0|1|2]: set the creation screen's tier; print the look's state", cmd_tier, nullptr);
        m.info("world_card_proto: loaded, updateWorldList's end hooked at %p", reinterpret_cast<void*>(site));
    }
    ~WorldCardProto() {
        if (!g_mod) return;
        // the arrows outlive the DLL: their connections must not call into it (a missing connection is skipped by the engine)
        const int key = kEventPointerReleased;
        for (const Linked& link : g_linked) {
            void** slot = g_map_index(reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(link.widget) + kWidgetConnections), &key);
            if (slot && *slot == link.connection) *slot = nullptr;
        }
        g_linked.clear();
        // the window's clones stay in the scene: hide them
        set_visible(g_win.open, false);
        set_visible(g_win.frame, false);
        set_visible(g_win.ok, false);
        for (auto& row : g_win.arrow)
            for (void* a : row) set_visible(a, false);
        set_visible(g_win.up, false);
        set_visible(g_win.down, false);
        set_visible(g_win.thumb, false);
        if (g_label)
            g_mod->api()->mem_write(g_mod->handle(), reinterpret_cast<uintptr_t>(g_label), &g_game_widget_vtable, sizeof g_game_widget_vtable);
        g_label = nullptr;
        if (g_window)
            g_mod->api()->mem_write(g_mod->handle(), reinterpret_cast<uintptr_t>(g_window), &g_game_widget_vtable, sizeof g_game_widget_vtable);
        g_window = nullptr;
        // our widgets outlive the DLL if the mod is unloaded while the list exists: give them back the game's vtable
        if (g_live.empty()) return;
        for (void* w : g_live)
            g_mod->api()->mem_write(g_mod->handle(), reinterpret_cast<uintptr_t>(w), &g_game_widget_vtable, sizeof g_game_widget_vtable);
        g_live.clear();
    }
    kyubu::Mod& mod;
};

KYUBU_MOD("world_card_proto", KY_SIDE_CLIENT, WorldCardProto)
