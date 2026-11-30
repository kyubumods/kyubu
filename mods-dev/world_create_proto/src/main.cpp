// world_create_proto: the Ascent difficulty button on the world-creation screen, and the menu backdrop that follows it.
//
// The button is the game's own: a clone of the character-creation Back button (a clone gets no connection), put in the
// world-creation screen, sized and labelled like Create World, centred under the Name field. Its click goes through plasma's
// event map: a connection of ours is put in the widget's map for "pointer released" (the map's own operator[]), as the game's
// connect does for its buttons. The Seed and Name fields move up 60 px to make room, each frame the screen is shown (the game's
// onResize puts them back on a resize).
//
// The backdrop: the scene behind the screen is the live menu world (no name, a random seed), whose spawn region the game always
// makes mild. A click picks the next tier (Normal, Hard, Treacherous) and reloads the menu world with a new seed through the game's
// change_world, as the return to the title does. While that world is generated, cube::World::generateRegionRecord is hooked: for
// the spawn region of a world with that seed, Hard gets a hot, dry climate (desert) and Treacherous the fire lands. Normal keeps
// the game's. Worlds the player creates are never touched (another seed), and nothing is saved: the tier only lives in the menu.
//
// The buffer (0.2.0): the reload takes the game 2 to 3 s, during which the terrain is gone. So a click first copies the scene
// (the render target at the entry of plasma::Engine::drawWindow, the world without the UI) into a texture, then reloads, and the
// copy is drawn over the scene, under the UI, until the chunks within 2 of the camera are meshed in the new world (their grid
// position set and their new meshes swapped in, 3 frames running) or 2.5 s have passed, whichever comes first; then it fades out
// over 700 ms while the rest streams in (0.2.1: a world load measured 10.7 s for the chunks within 6, probe gen-timing-0720). The UI stays live. While the copy holds,
// the zone and chunk threads skip their Sleep(20) and Sleep(5) between passes, so the new world comes sooner.
//
//   world_create_proto:state         the tier, the menu seed, the counters
#include <windows.h>
#include <d3d9.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>

#include "kyubu.hpp"

namespace {

kyubu::Mod* g_mod = nullptr;

// ---- the game (07-20 build; the entries are in mapping/, the offsets in types/) ---------------------------------------
constexpr uint32_t kGcWindowW = 0x11C, kGcWindowH = 0x120;   // cube::GameController.window_width, window_height
constexpr uint32_t kGcWorldCreate = 0x800890;               // .world_create: the world-creation screen
constexpr uint32_t kGcCreationBack = 0x80099C;              // .creation_back_button: a clone of it gets no connection
constexpr uint32_t kGcWorldSeedNode = 0x8009B8, kGcWorldNameNode = 0x8009BC;   // .world_seed, .world_name: label nodes, the edits are their children
constexpr uint32_t kGcWorld = 0x2E4;                        // .world (cube::World, embedded)
constexpr uint32_t kWorldSeed = 0x800164;                   // cube::World.seed
constexpr uint32_t kWorldSpawn = 0x8000F0;                  // cube::World spawn point: float x, y, z (generateRegionRecord reads it)
constexpr uint32_t kNodeTransformation = 0x38, kNodeDisplay = 0x3C, kNodeWidget = 0x40;
// an attribute's current value: values array at +0x94 indexed by the key at +0x68 (Transformation.translation, Display.visibility)
constexpr uint32_t kAttrKey = 0x68, kAttrValues = 0x94;
constexpr uint32_t kWidgetConnections = 0x150;              // plasma::Widget's std::map<int, Connection*>
constexpr int kEventPointerReleased = 3;
// a region record (generateRegionRecord): fire lands byte +8, humidity +0xC, temperature +0x10
constexpr uint32_t kRecordFirelands = 0x8, kRecordHumidity = 0xC, kRecordTemperature = 0x10;
constexpr int kBlocksPerRegion = 256 * 64;
// the chunk grid (cube::GameController.chunk_origin, view_distance, chunks; cube::Chunk is 0x268 bytes)
constexpr uint32_t kGcChunkOrigin = 0x2AC, kGcViewDistance = 0x2DC, kGcChunks = 0x2E0;
constexpr uint32_t kChunkSize = 0x268, kChunkNewMeshCount = 0x14, kChunkPosition = 0x18;
constexpr int kChunksPerWorld = 0x80000;

// the buffer
constexpr int kReadyRadius = 2;          // chunks (32 blocks) around the camera that must be meshed before the fade: the ground
                                         // under the character (a world load measured 5.3 s for 3 chunks, 10.7 s for 6: gen-timing-0720)
constexpr int kReadyFrames = 3;          // ... for this many frames running
constexpr DWORD kFadeMs = 700;           // long enough to soften the terrain that still streams in behind
constexpr DWORD kHoldCapMs = 2500;       // the still never holds longer: past it the fade starts, ready or not

constexpr float kButtonW = 300.0f, kButtonH = 40.0f;        // as Create World
constexpr float kButtonBottom = 20.0f;                      // its gap to the window's bottom, as Create World's
constexpr float kFieldLift = 60.0f;                         // Seed and Name go up by this (the game puts them at H-100 and H-50)

using CloneFn = void*(__attribute__((thiscall)) *)(void* node, void* parent);
using SetTextFn = void(__attribute__((thiscall)) *)(void* node, const void* text);
using SetXYFn = void(__attribute__((thiscall)) *)(void* widget, float x, float y, int update);
using MapIndexFn = void**(__attribute__((thiscall)) *)(void* map, const int* key);
using ChangeWorldFn = void(__attribute__((thiscall)) *)(void* gc, int32_t seed, const void* name);
using ChangedFn = void(__attribute__((thiscall)) *)(void* self, int reason);
using RecordFn = void*(__attribute__((thiscall)) *)(void* world, int32_t x, int32_t y);
using NewFn = void*(__cdecl*)(size_t);
using DrawWindowFn = void(__attribute__((thiscall)) *)(void* engine);

CloneFn g_clone = nullptr;
SetTextFn g_set_text = nullptr;
SetXYFn g_set_position = nullptr, g_set_size = nullptr;
MapIndexFn g_map_index = nullptr;
ChangeWorldFn g_change_world = nullptr;
RecordFn g_record_next = nullptr;
NewFn g_new = nullptr;
DrawWindowFn g_draw_window_next = nullptr;
uintptr_t g_gc_global = 0;
uintptr_t g_chunk_sleep_site = 0, g_zone_sleep_site = 0;

template <typename T>
T at(uintptr_t base, uint32_t off) {
    return *reinterpret_cast<T*>(base + off);
}

// The game's std::wstring and std::string (MSVC 2012): inline buffer (8 wide or 16 narrow characters) or a pointer; size; capacity.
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
struct Str {
    char buf[16];
    uint32_t size;
    uint32_t cap;
};

// ---- tiers -------------------------------------------------------------------------------------------------------------
enum Tier { kNormal, kHard, kTreacherous, kTierCount };
const wchar_t* const kLabels[kTierCount] = {L"Difficulty: Normal", L"Difficulty: Hard", L"Difficulty: Treacherous"};
const char* const kNames[kTierCount] = {"Normal", "Hard", "Treacherous"};
// The climates, inside the game's own ranges for such regions: desert (humidity 0 to 0.1, temperature 0.9 to 1: sand everywhere),
// fire lands (the flag, temperature 0.8 to 1, humidity 0 to 0.5: burnt rock, red sky).
struct Climate {
    bool firelands;
    float humidity, temperature;
};
const Climate kClimates[kTierCount] = {{false, 0, 0}, {false, 0.05f, 0.95f}, {true, 0.25f, 0.9f}};

volatile int g_tier = kNormal;       // shown on the button
volatile int32_t g_menu_seed = 0;    // the seed of the menu world this mod last loaded (0: none)
volatile int g_menu_tier = kNormal;  // the tier that world was loaded for
volatile uint32_t g_clicks = 0, g_reloads = 0, g_records = 0, g_layouts = 0;
void* g_button = nullptr;            // our clone
bool g_was_shown = false;

// ---- the button's connection: what the game's connect puts in a widget's event map -------------------------------------
// plasma::Widget::Connection: vtable (slot 0 invoke), enabled-only flag. The game deletes it with its plain operator delete
// (no virtual destructor) when the widget goes, so it is made with its operator new.
struct Connection {
    void** vtable;
    uint8_t enabled_only;
    uint8_t pad[3];
};
void on_click_impl();
void __attribute__((thiscall)) connection_invoke(void*) { on_click_impl(); }
void* g_connection_vtable[1] = {reinterpret_cast<void*>(&connection_invoke)};
struct Linked {
    void* widget;
    void* connection;
};
Linked g_linked[8];
int g_linked_count = 0;

void connect_released(void* widget) {
    if (!widget || g_linked_count >= 8) return;
    auto* c = static_cast<Connection*>(g_new(0x18));
    if (!c) return;
    std::memset(c, 0, 0x18);
    c->vtable = g_connection_vtable;
    c->enabled_only = 1;
    const int key = kEventPointerReleased;
    void** slot = g_map_index(reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(widget) + kWidgetConnections), &key);
    if (!slot) return;
    *slot = c;   // a clone's map is empty: nothing to delete
    g_linked[g_linked_count++] = {widget, c};
}

// ---- helpers -----------------------------------------------------------------------------------------------------------
uintptr_t controller() { return g_gc_global ? at<uintptr_t>(g_gc_global, 0) : 0; }
void* widget_of(uintptr_t node) { return node ? at<void*>(node, kNodeWidget) : nullptr; }
int32_t* visible_word(uintptr_t node) {
    const uintptr_t display = node ? at<uintptr_t>(node, kNodeDisplay) : 0;
    if (!display) return nullptr;
    int32_t* values = at<int32_t*>(display, kAttrValues);
    return values ? values + at<int32_t>(display, kAttrKey) : nullptr;
}
bool visible(uintptr_t node) {
    const int32_t* w = visible_word(node);
    return w && *w != 0;
}
// a node's translation (Transformation.translation), set only when it changes
void place_node(uintptr_t node, float x, float y) {
    const uintptr_t t = node ? at<uintptr_t>(node, kNodeTransformation) : 0;
    if (!t) return;
    float* values = at<float*>(t, kAttrValues);
    if (!values) return;
    float* v = values + 2 * at<int32_t>(t, kAttrKey);
    if (v[0] == x && v[1] == y) return;
    v[0] = x;
    v[1] = y;
    const auto changed = reinterpret_cast<ChangedFn>(at<void**>(t, 0)[1]);
    changed(reinterpret_cast<void*>(t), 1);
    g_layouts = g_layouts + 1;
}
int32_t world_seed(uintptr_t gc) { return at<int32_t>(gc + kGcWorld, kWorldSeed); }

void set_label() {
    if (!g_button) return;
    WStr s;
    set_wstr(s, kLabels[g_tier]);
    g_set_text(g_button, &s);
}

// the menu world again, with a new seed: the zone thread clears it and generates it (generateRegionRecord below gives its spawn
// region the tier's climate); change_world also deletes every creature but the player, as on the return to the title
int32_t g_prev_seed = 0;   // the world's seed when the last reload was asked (the old menu world)

void reload_menu_world(uintptr_t gc) {
    int32_t seed = static_cast<int32_t>((GetTickCount() * 2654435761u) & 0x3FFFFFFF) | 1;
    if (seed == world_seed(gc)) seed ^= 0x2;
    g_prev_seed = world_seed(gc);
    g_menu_tier = g_tier;
    g_menu_seed = seed;
    Str empty;
    std::memset(&empty, 0, sizeof empty);
    empty.cap = 15;
    g_change_world(reinterpret_cast<void*>(gc), seed, &empty);
    g_reloads = g_reloads + 1;
    g_mod->info("world_create_proto: tier %s, menu world reloaded with seed %d", kNames[g_tier], static_cast<int>(seed));
}

// ---- the buffer --------------------------------------------------------------------------------------------------------
// All of it runs on the main thread: the click (plasma's input), frame.begin and the drawWindow hook (inside render).
enum Phase { kIdle, kCapture, kHold, kFade };
Phase g_phase = kIdle;
bool g_reload_pending = false;          // the copy is made: reload at the next frame.begin
DWORD g_hold_start = 0, g_fade_start = 0;
int g_ready_frames = 0;
IDirect3DTexture9* g_snap = nullptr;    // the copy of the scene (D3DPOOL_DEFAULT: released on a device loss)
UINT g_snap_w = 0, g_snap_h = 0;
D3DFORMAT g_snap_format = D3DFMT_UNKNOWN;
bool g_have_snap = false;               // g_snap holds the copy of the last click
KyubuId g_fast_ids[2] = {0, 0};
volatile uint32_t g_captures = 0, g_holds = 0, g_capped = 0, g_aborted = 0;
volatile DWORD g_last_hold_ms = 0;

void release_snap() {
    if (g_snap) g_snap->Release();
    g_snap = nullptr;
    g_have_snap = false;
}

// the zone and chunk threads' Sleep(20) and Sleep(5) become Sleep(0) while the copy holds (the push's immediate byte)
void set_fast(bool on) {
    const KyubuApi* api = g_mod->api();
    if (on) {
        const uint8_t zero = 0;
        const uintptr_t sites[2] = {g_zone_sleep_site, g_chunk_sleep_site};
        for (int i = 0; i < 2; ++i) {
            if (g_fast_ids[i] || !sites[i]) continue;
            if (api->patch_bytes(g_mod->handle(), sites[i] + 1, &zero, 1, &g_fast_ids[i]) != KY_OK) g_fast_ids[i] = 0;
        }
    } else {
        for (KyubuId& id : g_fast_ids) {
            if (id) api->unhook(g_mod->handle(), id);
            id = 0;
        }
    }
}

IDirect3DDevice9* device() {
    KyubuRenderData rd{};
    if (g_mod->api()->render_get(g_mod->handle(), &rd) != KY_OK) return nullptr;
    return static_cast<IDirect3DDevice9*>(rd.device);
}

// the render target as it is now (the world, and the copy if one is drawn) into g_snap
bool capture(IDirect3DDevice9* dev) {
    IDirect3DSurface9* rt = nullptr;
    if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt) return false;
    D3DSURFACE_DESC d;
    bool ok = SUCCEEDED(rt->GetDesc(&d));
    if (ok && (!g_snap || d.Width != g_snap_w || d.Height != g_snap_h || d.Format != g_snap_format)) {
        release_snap();
        ok = SUCCEEDED(dev->CreateTexture(d.Width, d.Height, 1, D3DUSAGE_RENDERTARGET, d.Format, D3DPOOL_DEFAULT, &g_snap, nullptr)) && g_snap;
        if (ok) {
            g_snap_w = d.Width;
            g_snap_h = d.Height;
            g_snap_format = d.Format;
        }
    }
    IDirect3DSurface9* dst = nullptr;
    if (ok) ok = SUCCEEDED(g_snap->GetSurfaceLevel(0, &dst)) && dst;
    if (ok) ok = SUCCEEDED(dev->StretchRect(rt, nullptr, dst, nullptr, D3DTEXF_NONE));
    if (dst) dst->Release();
    rt->Release();
    if (ok) g_captures = g_captures + 1;
    return ok;
}

// g_snap over the whole render target at this opacity, the device's state put back after
void draw_snap(IDirect3DDevice9* dev, float alpha) {
    IDirect3DSurface9* rt = nullptr;
    if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt) return;
    D3DSURFACE_DESC d;
    const bool ok = SUCCEEDED(rt->GetDesc(&d));
    rt->Release();
    if (!ok) return;
    IDirect3DStateBlock9* saved = nullptr;
    if (FAILED(dev->CreateStateBlock(D3DSBT_ALL, &saved)) || !saved) return;
    const D3DVIEWPORT9 vp = {0, 0, d.Width, d.Height, 0.0f, 1.0f};
    dev->SetViewport(&vp);
    dev->SetVertexShader(nullptr);
    dev->SetPixelShader(nullptr);
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
    dev->SetTexture(0, g_snap);
    dev->SetTexture(1, nullptr);
    dev->SetRenderState(D3DRS_ZENABLE, FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE);
    const DWORD a = static_cast<DWORD>(alpha * 255.0f + 0.5f);
    dev->SetRenderState(D3DRS_TEXTUREFACTOR, (a > 255 ? 255u : a) << 24);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TFACTOR);
    dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, 0);
    struct V {
        float x, y, z, rhw, u, v;
    };
    const float w = static_cast<float>(d.Width) - 0.5f, h = static_cast<float>(d.Height) - 0.5f;
    const V quad[4] = {{-0.5f, -0.5f, 0, 1, 0, 0}, {w, -0.5f, 0, 1, 1, 0}, {-0.5f, h, 0, 1, 0, 1}, {w, h, 0, 1, 1, 1}};
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(V));
    saved->Apply();
    saved->Release();
}

void __attribute__((thiscall)) draw_window_hook(void* engine) {
    if (g_phase != kIdle) {
        if (IDirect3DDevice9* dev = device()) {
            const DWORD now = GetTickCount();
            float alpha = 1.0f;
            if (g_phase == kFade) alpha = 1.0f - static_cast<float>(now - g_fade_start) / static_cast<float>(kFadeMs);
            if (g_have_snap && (g_phase == kHold || g_phase == kFade) && alpha > 0.0f) draw_snap(dev, alpha);
            if (g_phase == kCapture) {
                g_have_snap = capture(dev);   // without a copy the reload still runs, only unhidden
                g_phase = kHold;
                g_hold_start = now;
                g_ready_frames = 0;
                g_reload_pending = true;
            }
        }
    }
    g_draw_window_next(engine);
}

// the chunks within kReadyRadius of the grid's middle (the camera) hold the new world's meshes: placed and swapped in
bool ring_ready(uintptr_t gc) {
    const int vd = at<int32_t>(gc, kGcViewDistance);
    const uintptr_t chunks = at<uintptr_t>(gc, kGcChunks);
    if (vd <= 2 || !chunks) return false;
    const int cx = at<int32_t>(gc, kGcChunkOrigin) + vd / 2, cy = at<int32_t>(gc, kGcChunkOrigin + 4) + vd / 2;
    int r = kReadyRadius;
    if (r > vd / 2 - 1) r = vd / 2 - 1;
    for (int dx = -r; dx <= r; ++dx) {
        for (int dy = -r; dy <= r; ++dy) {
            if (dx * dx + dy * dy > r * r) continue;
            const int x = cx + dx, y = cy + dy;
            if (x < 0 || y < 0 || x >= kChunksPerWorld || y >= kChunksPerWorld) continue;
            const uintptr_t c = chunks + static_cast<uintptr_t>((y % vd) * vd + x % vd) * kChunkSize;
            if (at<int32_t>(c, kChunkPosition) != x || at<int32_t>(c, kChunkPosition + 4) != y) return false;
            if (at<uint32_t>(c, kChunkNewMeshCount) != 0) return false;
        }
    }
    return true;
}

void end_hold(Phase next) {
    set_fast(false);
    g_last_hold_ms = GetTickCount() - g_hold_start;
    g_phase = next;
    g_fade_start = GetTickCount();
}

// each frame.begin, whatever the screen
void buffer_frame(uintptr_t gc) {
    if (g_reload_pending) {
        g_reload_pending = false;
        reload_menu_world(gc);
        set_fast(true);
        g_holds = g_holds + 1;
        return;
    }
    const DWORD now = GetTickCount();
    if (g_phase == kHold) {
        const int32_t seed = world_seed(gc);
        if (seed != g_menu_seed && seed != g_prev_seed) {
            // another world came in (Create World, a saved world): no copy over it
            g_aborted = g_aborted + 1;
            end_hold(kIdle);
            return;
        }
        g_ready_frames = seed == g_menu_seed && ring_ready(gc) ? g_ready_frames + 1 : 0;
        if (g_ready_frames >= kReadyFrames) {
            end_hold(kFade);
            g_mod->info("world_create_proto: new backdrop ready after %u ms", static_cast<unsigned>(g_last_hold_ms));
        } else if (now - g_hold_start > kHoldCapMs) {
            g_capped = g_capped + 1;
            end_hold(kFade);
            g_mod->info("world_create_proto: backdrop not ready after %u ms: fading anyway", static_cast<unsigned>(kHoldCapMs));
        }
    } else if (g_phase == kFade && now - g_fade_start >= kFadeMs) {
        g_phase = kIdle;
    }
}

void on_click_impl() {
    const uintptr_t gc = controller();
    if (!gc) return;
    g_clicks = g_clicks + 1;
    g_tier = (g_tier + 1) % kTierCount;
    set_label();
    if (!g_draw_window_next) {
        reload_menu_world(gc);   // no buffer: as 0.1.0
        return;
    }
    if (g_phase == kHold) {
        // the copy already shows the old backdrop: just load the newer tier
        g_reload_pending = true;
        g_ready_frames = 0;
        g_hold_start = GetTickCount();
    } else {
        g_phase = kCapture;   // idle or fading: copy what is on screen, then reload
    }
}

// ---- the climate -------------------------------------------------------------------------------------------------------
void* __attribute__((thiscall)) record_hook(void* world, int32_t x, int32_t y) {
    void* record = g_record_next(world, x, y);
    const int tier = g_menu_tier;
    if (!record || tier == kNormal || !g_menu_seed) return record;
    const uintptr_t w = reinterpret_cast<uintptr_t>(world);
    if (at<int32_t>(w, kWorldSeed) != g_menu_seed) return record;
    const float* spawn = reinterpret_cast<const float*>(w + kWorldSpawn);
    if (x != static_cast<int>(spawn[0]) / kBlocksPerRegion || y != static_cast<int>(spawn[1]) / kBlocksPerRegion) return record;
    const uintptr_t r = reinterpret_cast<uintptr_t>(record);
    *reinterpret_cast<uint8_t*>(r + kRecordFirelands) = kClimates[tier].firelands ? 1 : 0;
    *reinterpret_cast<float*>(r + kRecordHumidity) = kClimates[tier].humidity;
    *reinterpret_cast<float*>(r + kRecordTemperature) = kClimates[tier].temperature;
    g_records = g_records + 1;
    return record;
}

// ---- the screen, each frame --------------------------------------------------------------------------------------------
void make_button(uintptr_t gc) {
    const uintptr_t screen = at<uintptr_t>(gc, kGcWorldCreate), back = at<uintptr_t>(gc, kGcCreationBack);
    if (!screen || !back) return;
    g_button = g_clone(reinterpret_cast<void*>(back), reinterpret_cast<void*>(screen));
    if (!g_button) return;
    // the clone has its own Display, copied from Back's, which the game hides outside the character and world screens
    if (int32_t* w = visible_word(reinterpret_cast<uintptr_t>(g_button))) *w = 1;
    g_set_size(widget_of(reinterpret_cast<uintptr_t>(g_button)), kButtonW, kButtonH, 1);
    set_label();
    connect_released(widget_of(reinterpret_cast<uintptr_t>(g_button)));
    g_mod->info("world_create_proto: difficulty button made (%d connection)", g_linked_count);
}

void frame(uintptr_t gc) {
    if (!g_button) make_button(gc);
    if (!g_button) return;
    const bool shown = visible(at<uintptr_t>(gc, kGcWorldCreate));
    if (shown && !g_was_shown) {
        // a fresh visit to the screen: the button says what the backdrop shows
        const int tier = world_seed(gc) == g_menu_seed ? g_menu_tier : kNormal;
        if (tier != g_tier) {
            g_tier = tier;
            set_label();
        }
    }
    g_was_shown = shown;
    if (!shown) return;
    const float w = static_cast<float>(at<int32_t>(gc, kGcWindowW)), h = static_cast<float>(at<int32_t>(gc, kGcWindowH));
    const float cx = static_cast<float>(at<int32_t>(gc, kGcWindowW) / 2);
    place_node(at<uintptr_t>(gc, kGcWorldSeedNode), cx, h - 100.0f - kFieldLift);
    place_node(at<uintptr_t>(gc, kGcWorldNameNode), cx, h - 50.0f - kFieldLift);
    g_set_position(widget_of(reinterpret_cast<uintptr_t>(g_button)), (w - kButtonW) * 0.5f, h - kButtonBottom - kButtonH, 1);
}

void KYUBU_CALL cmd_state(const char*, KyubuPrintFn print, void* ctx, void*) {
    char line[600];
    const uintptr_t gc = controller();
    std::snprintf(line, sizeof line,
                  "world_create_proto: tier %s, menu seed %d (tier %s), world seed %d, clicks %u, reloads %u, records %u, layouts %u, "
                  "button %p; buffer: phase %d, captures %u, holds %u, last hold %u ms, capped %u, aborted %u, ring %s, fast %s",
                  kNames[g_tier], static_cast<int>(g_menu_seed), kNames[g_menu_tier], gc ? static_cast<int>(world_seed(gc)) : 0,
                  static_cast<unsigned>(g_clicks), static_cast<unsigned>(g_reloads), static_cast<unsigned>(g_records),
                  static_cast<unsigned>(g_layouts), g_button, static_cast<int>(g_phase), static_cast<unsigned>(g_captures),
                  static_cast<unsigned>(g_holds), static_cast<unsigned>(g_last_hold_ms), static_cast<unsigned>(g_capped),
                  static_cast<unsigned>(g_aborted), gc && ring_ready(gc) ? "ready" : "not ready",
                  g_fast_ids[0] || g_fast_ids[1] ? "on" : "off");
    print(ctx, line);
    g_mod->info("%s", line);
}

}  // namespace

struct WorldCreateProto {
    explicit WorldCreateProto(kyubu::Mod& m) : mod(m) {
        if (m.side() != KY_SIDE_CLIENT) return;
        g_mod = &m;
        const KyubuApi* api = m.api();
        g_clone = reinterpret_cast<CloneFn>(m.symbol("plasma::Node::clone"));
        g_set_text = reinterpret_cast<SetTextFn>(m.symbol("plasma::Node::setText"));
        g_set_position = reinterpret_cast<SetXYFn>(m.symbol("plasma::Widget::setPosition"));
        g_set_size = reinterpret_cast<SetXYFn>(m.symbol("plasma::Widget::setSize"));
        g_map_index = reinterpret_cast<MapIndexFn>(m.symbol("IntMap::operator[]"));
        g_change_world = reinterpret_cast<ChangeWorldFn>(m.symbol("change_world"));
        g_new = reinterpret_cast<NewFn>(m.symbol("operator_new"));
        g_gc_global = m.symbol("cube::game_controller");
        if (!g_clone || !g_set_text || !g_set_position || !g_set_size || !g_map_index || !g_change_world || !g_new || !g_gc_global) {
            m.warn("world_create_proto: an entry of the symbol map is missing: the screen stays vanilla");
            return;
        }
        KyubuId id = 0;
        if (api->hook_symbol(m.handle(), "cube::World::generateRegionRecord", reinterpret_cast<void*>(&record_hook), 0,
                             reinterpret_cast<void**>(&g_record_next), &id) != KY_OK || !g_record_next) {
            m.warn("world_create_proto: could not hook cube::World::generateRegionRecord: the screen stays vanilla");
            return;
        }
        // the buffer: without the draw hook a click reloads at once, as 0.1.0
        if (api->hook_symbol(m.handle(), "plasma::Engine::drawWindow", reinterpret_cast<void*>(&draw_window_hook), 0,
                             reinterpret_cast<void**>(&g_draw_window_next), &id) != KY_OK || !g_draw_window_next) {
            g_draw_window_next = nullptr;
            m.warn("world_create_proto: could not hook plasma::Engine::drawWindow: a reload shows the empty world");
        }
        g_zone_sleep_site = m.symbol("cube::GameController::zoneThreadSleepSite");
        g_chunk_sleep_site = m.symbol("cube::GameController::chunkThreadSleepSite");
        m.on("frame.begin", [](KyubuEvent&) {
            const uintptr_t gc = controller();
            if (!gc) return;
            buffer_frame(gc);
            if (at<uintptr_t>(gc, kGcWorldCreate)) frame(gc);
        });
        m.on("render.device_lost", [](KyubuEvent&) { release_snap(); });
        api->register_command(m.handle(), "world_create_proto:state", "world_create_proto:state: print the tier and the counters", cmd_state, nullptr);
        m.info("world_create_proto: loaded");
    }
    ~WorldCreateProto() {
        // the button outlives the DLL: its connections must not call into it (a missing connection is skipped by the engine)
        if (!g_mod) return;
        const int key = kEventPointerReleased;
        for (int i = 0; i < g_linked_count; ++i) {
            void** slot = g_map_index(reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(g_linked[i].widget) + kWidgetConnections), &key);
            if (slot && *slot == g_linked[i].connection) *slot = nullptr;
        }
        g_linked_count = 0;
        release_snap();
    }
    kyubu::Mod& mod;
};

KYUBU_MOD("world_create_proto", KY_SIDE_CLIENT, WorldCreateProto)
