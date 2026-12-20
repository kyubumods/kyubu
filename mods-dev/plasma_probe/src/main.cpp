// plasma_probe: makes plasma nodes from code and copies of the game's own, to see what the engine draws and does with them.
// The ServerX prototype's page will be built from these pieces:
//   a mesh   a plasma::StaticMeshShape whose fill drawing holds our triangles (a box with a colour at each corner)
//   a text   a plasma::TextShape in the menus' font
//   a clip   a node whose display clips its children to its own shape (a scrolling list's window)
//   a field  a copy of the game's own text field (the server address field), with the text read back from its shape
//   a frame, a button   copies of the game's, set to a size
// Console: plasma_probe:make   plasma_probe:read   plasma_probe:clear
#include <windows.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <array>
#include <cstring>
#include <string>
#include <vector>

#include <cubeworld/types.h>

#include "kyubu.hpp"

namespace {

kyubu::Mod* g_mod = nullptr;
using Fast = void*(__fastcall*)(void*, void*);

// ---------------------------------------------------------------- the game's memory
template <typename T>
T rd(uintptr_t a) {
    T v = {};
    if (a) std::memcpy(&v, reinterpret_cast<const void*>(a), sizeof v);
    return v;
}
template <typename T>
void wr(uintptr_t a, const T& v) {
    std::memcpy(reinterpret_cast<void*>(a), &v, sizeof v);
}
uintptr_t at(void* p, size_t off) { return reinterpret_cast<uintptr_t>(p) + off; }
uintptr_t at(uintptr_t p, size_t off) { return p + off; }

void* game_new(size_t n) { return g_mod->api()->game_alloc(static_cast<uint32_t>(n)); }
void game_del(void* p) { g_mod->api()->game_free(p); }

// MSVC 2012's std::wstring as the game lays it out: 8 wide characters inline, else a pointer; size, then capacity
struct Wstr {
    union {
        wchar_t buf[8];
        wchar_t* ptr;
    };
    uint32_t size, cap;
};
static_assert(sizeof(Wstr) == 24, "std::wstring is 24 bytes in the game");
Wstr borrow(const std::wstring& s) {
    Wstr w = {};
    w.size = static_cast<uint32_t>(s.size());
    if (s.size() <= 7) {
        std::memcpy(w.buf, s.c_str(), (s.size() + 1) * sizeof(wchar_t));
        w.cap = 7;
    } else {
        w.ptr = const_cast<wchar_t*>(s.c_str());
        w.cap = w.size;
    }
    return w;
}
// Puts text into a wstring the game owns, which is empty and inline now.
void assign(Wstr* w, const std::wstring& s) {
    if (s.size() <= 7) {
        std::memcpy(w->buf, s.c_str(), (s.size() + 1) * sizeof(wchar_t));
        w->size = static_cast<uint32_t>(s.size());
        w->cap = 7;
        return;
    }
    wchar_t* p = static_cast<wchar_t*>(game_new((s.size() + 1) * sizeof(wchar_t)));
    std::memcpy(p, s.c_str(), (s.size() + 1) * sizeof(wchar_t));
    w->ptr = p;
    w->size = w->cap = static_cast<uint32_t>(s.size());
}
std::string utf8(const Wstr& w) {
    const wchar_t* t = w.cap > 7 ? w.ptr : w.buf;
    if (!w.size || w.size > 4096) return "";
    char out[4 * 256];
    const int n = WideCharToMultiByte(CP_UTF8, 0, t, static_cast<int>(w.size < 256 ? w.size : 256), out, sizeof out, nullptr, nullptr);
    return std::string(out, n > 0 ? static_cast<size_t>(n) : 0);
}

// MSVC's std::vector: first, last, end of the block
struct Vec {
    uint8_t *first, *last, *end;
};
// Fills a vector the game owns with `bytes` of data.
void fill(void* vector, const void* data, size_t bytes) {
    Vec v = rd<Vec>(reinterpret_cast<uintptr_t>(vector));
    if (v.first && static_cast<size_t>(v.end - v.first) < bytes) {
        game_del(v.first);
        v = {};
    }
    if (!v.first && bytes) {
        v.first = static_cast<uint8_t*>(game_new(bytes));
        v.end = v.first + bytes;
    }
    if (bytes) std::memcpy(v.first, data, bytes);
    v.last = v.first + bytes;
    wr(reinterpret_cast<uintptr_t>(vector), v);
}

// ---------------------------------------------------------------- the engine
uintptr_t engine() { return rd<uintptr_t>(rd<uintptr_t>(g_mod->symbol("plasma::d3d9_engine")) ? g_mod->symbol("plasma::d3d9_engine") : 0); }
uintptr_t slot(uintptr_t object, int n) { return rd<uintptr_t>(rd<uintptr_t>(object) + n * sizeof(void*)); }

using CreateNode = void*(__fastcall*)(void* engine, void* edx, void* transformation, void* shape, void* display, void* parent,
                                      const void* name);
using CreateText = void*(__fastcall*)(void* engine, void* edx, const void* text, const void* name);
using MeshCtor = void*(__fastcall*)(void* self, void* edx, void* engine, void* fill, void* stroke, void* extrusion, const void* name);
using SetText = void(__fastcall*)(void* node, void* edx, const void* text);

// A node with a shape, under `parent` (0: the root). The shape's name is the node's.
void* make_node(void* shape, const wchar_t* name, void* parent) {
    const auto create = reinterpret_cast<CreateNode>(g_mod->symbol("plasma::create_node"));
    const std::wstring name_text = name;   // borrow() points into it: it must live as long as `n`
    const Wstr n = borrow(name_text);
    const uintptr_t e = engine();
    return create(reinterpret_cast<void*>(e), nullptr, nullptr, shape, nullptr, parent ? parent : reinterpret_cast<void*>(rd<uintptr_t>(e + offsetof(plasma_D3D9Engine, root))), &n);
}

// Triangles with a colour at each vertex: x, y, r, g, b, a. Every three vertices make a triangle (a quad is two).
struct Vtx {
    float x, y, r, g, b, a;
};
void* make_mesh(const std::vector<Vtx>& v, const wchar_t* name, void* parent) {
    const uintptr_t e = engine();
    const std::wstring name_text = name;
    const Wstr n = borrow(name_text);
    g_mod->info("plasma_probe: engine %08lX vtable %08lX slot12 %08lX", static_cast<unsigned long>(e), static_cast<unsigned long>(rd<uintptr_t>(e)), static_cast<unsigned long>(slot(e, 12)));
    void* drawing = reinterpret_cast<Fast>(slot(e, 12))(reinterpret_cast<void*>(e), nullptr);   // createDrawing
    g_mod->info("plasma_probe: drawing %p", drawing);
    // The constructor leaves the texture adjustments at 0 and the shader multiplies a plain colour by the contrast, so a new
    // drawing is invisible until they are 1 (opacity, brightness, contrast, saturation)
    for (const size_t off : {0xACu, 0xB0u, 0xB4u, 0xB8u}) wr(at(drawing, off), 1.0f);
    std::vector<float> pos, uv, col;
    std::vector<int32_t> idx;
    for (size_t i = 0; i < v.size(); ++i) {
        pos.insert(pos.end(), {v[i].x, v[i].y});
        uv.insert(uv.end(), {0.0f, 0.0f});
        col.insert(col.end(), {v[i].r, v[i].g, v[i].b, v[i].a});
        idx.push_back(static_cast<int32_t>(i));
    }
    fill(reinterpret_cast<void*>(at(drawing, offsetof(plasma_D3D9Drawing, path_vertices))), pos.data(), pos.size() * 4);
    fill(reinterpret_cast<void*>(at(drawing, offsetof(plasma_D3D9Drawing, path_texture_coordinates))), uv.data(), uv.size() * 4);
    fill(reinterpret_cast<void*>(at(drawing, offsetof(plasma_D3D9Drawing, path_colors))), col.data(), col.size() * 4);
    fill(reinterpret_cast<void*>(at(drawing, offsetof(plasma_D3D9Drawing, path_indices))), idx.data(), idx.size() * 4);
    g_mod->info("plasma_probe: vectors filled (%zu vertices)", v.size());
    reinterpret_cast<Fast>(slot(reinterpret_cast<uintptr_t>(drawing), 1))(drawing, nullptr);   // update: the buffers
    g_mod->info("plasma_probe: drawing updated");

    void* shape = game_new(0x78);
    std::memset(shape, 0, 0x78);
    reinterpret_cast<MeshCtor>(g_mod->symbol("plasma::StaticMeshShape::StaticMeshShape"))(shape, nullptr, reinterpret_cast<void*>(e), drawing, nullptr, nullptr, &n);
    g_mod->info("plasma_probe: shape %p made", shape);
    reinterpret_cast<Fast>(slot(reinterpret_cast<uintptr_t>(shape), 19))(shape, nullptr);   // updateDrawing: the bounds
    g_mod->info("plasma_probe: bounds taken");
    return make_node(shape, name, parent);
}
void put_at(void* node, float x, float y);
// A box drawn from the node's own origin, then put at (x, y): a child's place is measured from the node's, not from the screen's corner.
void* make_box(float x, float y, float w, float h, const float (&top)[4], const float (&bottom)[4], const wchar_t* name, void* parent) {
    std::vector<Vtx> v = {{0, 0, top[0], top[1], top[2], top[3]},         {w, 0, top[0], top[1], top[2], top[3]},
                          {w, h, bottom[0], bottom[1], bottom[2], bottom[3]},
                          {0, 0, top[0], top[1], top[2], top[3]},         {w, h, bottom[0], bottom[1], bottom[2], bottom[3]},
                          {0, h, bottom[0], bottom[1], bottom[2], bottom[3]}};
    void* node = make_mesh(v, name, parent);
    put_at(node, x, y);
    return node;
}

// A text shape in the menus' font; the node stands at (x, baseline).
void* make_text(const std::wstring& text, float size, const float (&rgba)[4], const wchar_t* name, void* parent, float stroke = -1.0f, uint32_t w1e0 = 0xD, float w1e4 = 0, uint32_t w1ec = 0, uint32_t w1f0 = 0) {
    const uintptr_t e = engine();
    const std::wstring name_text = name;
    const Wstr t = borrow(text), n = borrow(name_text);
    void* shape = reinterpret_cast<CreateText>(g_mod->symbol("plasma::create_text_shape"))(reinterpret_cast<void*>(e), nullptr, &t, &n);
    assign(reinterpret_cast<Wstr*>(at(shape, offsetof(plasma_TextShape, font_name))), L"resource1.dat");
    wr(at(shape, offsetof(plasma_TextShape, pixel_size)), size);
    wr(at(shape, offsetof(plasma_TextShape, stroke)), stroke >= 0 ? stroke : std::fmax(0.3f, size * 0.04f));
    const float black[4] = {0, 0, 0, 1};
    const auto put = [&](size_t key_at, size_t values_at, const float (&c)[4]) {
        const int32_t key = rd<int32_t>(at(shape, key_at));
        wr(rd<uintptr_t>(at(shape, values_at)) + key * 16, c);
    };
    put(offsetof(plasma_TextShape, color_key), offsetof(plasma_TextShape, color_values), rgba);
    put(offsetof(plasma_TextShape, stroke_color_key), offsetof(plasma_TextShape, stroke_color_values), black);
    wr(at(shape, 0x1E0), w1e0);
    wr(at(shape, 0x1E4), w1e4);
    wr(at(shape, 0x1EC), w1ec);
    wr(at(shape, 0x1F0), w1f0);
    reinterpret_cast<void(__fastcall*)(void*, void*, int)>(slot(reinterpret_cast<uintptr_t>(shape), 1))(shape, nullptr, 1);   // attributesChanged(1): finds the font
    void* node = make_node(shape, name, parent);
    // the third colour table (key at 0x184, values at 0x1B0): what a stock text holds and what a new one does
    {
        const int32_t k3 = rd<int32_t>(at(shape, 0x184));
        const uintptr_t v3 = rd<uintptr_t>(at(shape, 0x1B0));
        const auto c = rd<std::array<float, 4>>(v3 + k3 * 16);
        g_mod->info("plasma_probe: third colour of a new text: key %d %.2f %.2f %.2f %.2f", k3, c[0], c[1], c[2], c[3]);
        const float none[4] = {0, 0, 0, 0};
        wr(v3 + k3 * 16, none);
    }
    return node;
}

// Where a node stands in its parent: the transformation's translation (less its pivot).
void put_at(void* node, float x, float y) {
    const uintptr_t tr = rd<uintptr_t>(at(node, offsetof(plasma_Node, transformation)));
    const int32_t tk = rd<int32_t>(tr + offsetof(plasma_Transformation, translation_key)), pk = rd<int32_t>(tr + offsetof(plasma_Transformation, pivot_key));
    const uintptr_t tv = rd<uintptr_t>(tr + offsetof(plasma_Transformation, translation_values)), pv = rd<uintptr_t>(tr + offsetof(plasma_Transformation, pivot_values));
    const float pivot[2] = {rd<float>(pv + pk * 8), rd<float>(pv + pk * 8 + 4)};
    const float pos[2] = {x - pivot[0], y - pivot[1]};
    wr(tv + tk * 8, pos);
    reinterpret_cast<void(__fastcall*)(void*, void*, int)>(slot(tr, 1))(reinterpret_cast<void*>(tr), nullptr, 1);
}
// The node's children are drawn into a surface cut to the node's own shape.
// With `modulation` the children show as they are, cut to the shape (a white opaque shape): without it the shape's own colour and
// alpha are laid over them.
void clip(void* node, bool modulation = false) {
    const uintptr_t d = rd<uintptr_t>(at(node, offsetof(plasma_Node, display)));
    const int32_t key = rd<int32_t>(d + offsetof(plasma_Display, clipping_key));
    wr(rd<uintptr_t>(d + offsetof(plasma_Display, clipping_values)) + key * 4, static_cast<int32_t>(1));
    if (modulation) wr(d + offsetof(plasma_Display, flags), rd<uint32_t>(d + offsetof(plasma_Display, flags)) | 2u);
}

// ---------------------------------------------------------------- what a fault looked like
// A vectored handler: it only writes down where an access violation inside make() happened (the instruction, the registers and
// the return addresses on the stack that lie in Cube.exe) and lets the loader's own guard handle it as before.
bool g_in_make = false;
LONG CALLBACK on_fault(EXCEPTION_POINTERS* p) {
    if (!g_in_make || p->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    const uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    const CONTEXT* c = p->ContextRecord;
    g_mod->info("plasma_probe: FAULT eip=0x%08lX (Cube.exe+0x%lX) address=0x%08lX %s", c->Eip, c->Eip - base,
                static_cast<unsigned long>(p->ExceptionRecord->ExceptionInformation[1]), p->ExceptionRecord->ExceptionInformation[0] ? "write" : "read");
    g_mod->info("plasma_probe: eax=%08lX ebx=%08lX ecx=%08lX edx=%08lX esi=%08lX edi=%08lX ebp=%08lX esp=%08lX", c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi, c->Ebp, c->Esp);
    const uint32_t* sp = reinterpret_cast<const uint32_t*>(c->Esp);
    char line[512] = "plasma_probe: stack in Cube.exe:";
    for (int i = 0; i < 96 && std::strlen(line) < 440; ++i) {
        uint32_t v = 0;
        if (!ReadProcessMemory(GetCurrentProcess(), sp + i, &v, sizeof v, nullptr)) break;
        if (v > base && v < base + 0x400000) std::snprintf(line + std::strlen(line), sizeof line - std::strlen(line), " +0x%X(@%d)", v - base, i);
    }
    g_mod->info("%s", line);
    return EXCEPTION_CONTINUE_SEARCH;
}

// ---------------------------------------------------------------- the demo
std::vector<uintptr_t> g_made;
uintptr_t g_field = 0;

uintptr_t clone_of(const char* key, float x, float y, float w, float h) {
    KyubuUiNode src = {};
    src.size = sizeof src;
    if (g_mod->ui_node_game(key, &src) != KY_OK) return 0;
    uintptr_t copy = 0;
    if (g_mod->ui_node_clone(src.node, 0, &copy) != KY_OK) return 0;
    KyubuUiTransform t = {};
    t.size = sizeof t;
    t.fields = KY_UI_CORNER;
    t.left = x, t.top = y;
    if (w > 0) {
        t.fields |= KY_UI_SIZE;
        t.width = w, t.height = h;
    }
    g_mod->ui_node_transform_set(copy, t);
    g_mod->ui_node_set_visible(copy, 1);
    return copy;
}

// The shape of the first text at or under `node`.
uintptr_t first_text(uintptr_t node, int depth = 0) {
    KyubuUiNode info = {};
    info.size = sizeof info;
    if (depth > 8 || g_mod->ui_node_get(node, &info) != KY_OK) return 0;
    if (info.flags & KY_UI_NODE_TEXT) return rd<uintptr_t>(node + offsetof(plasma_Node, shape));
    for (uint32_t i = 0; i < info.children; ++i) {
        KyubuUiNode c = {};
        c.size = sizeof c;
        if (g_mod->api()->ui_node_child(g_mod->handle(), node, i, &c) != KY_OK) continue;
        if (const uintptr_t s = first_text(c.node, depth + 1)) return s;
    }
    return 0;
}
// The text shape inside the node named `name` at or under `node`, found by walking the tree.
uintptr_t text_shape_under(uintptr_t node, const char* name, int depth = 0) {
    KyubuUiNode info = {};
    info.size = sizeof info;
    if (depth > 8 || g_mod->ui_node_get(node, &info) != KY_OK) return 0;
    if (std::strcmp(info.name, name) == 0) return first_text(node);
    for (uint32_t i = 0; i < info.children; ++i) {
        KyubuUiNode c = {};
        c.size = sizeof c;
        if (g_mod->api()->ui_node_child(g_mod->handle(), node, i, &c) != KY_OK) continue;
        if (const uintptr_t s = text_shape_under(c.node, name, depth + 1)) return s;
    }
    return 0;
}

// The node named `name` at or under `node`.
uintptr_t find_child(uintptr_t node, const char* name, int depth = 0) {
    KyubuUiNode info = {};
    info.size = sizeof info;
    if (depth > 8 || g_mod->ui_node_get(node, &info) != KY_OK) return 0;
    if (depth > 0 && std::strcmp(info.name, name) == 0) return node;
    for (uint32_t i = 0; i < info.children; ++i) {
        KyubuUiNode c = {};
        c.size = sizeof c;
        if (g_mod->api()->ui_node_child(g_mod->handle(), node, i, &c) != KY_OK) continue;
        if (const uintptr_t f = find_child(c.node, name, depth + 1)) return f;
    }
    return 0;
}

// The mouse hand: the root's child with no name whose only child is a mesh named "Mesh" (the cursor's own scene)
uintptr_t find_cursor() {
    KyubuUiNode root = {};
    root.size = sizeof root;
    if (g_mod->ui_node_get(0, &root) != KY_OK) return 0;
    uintptr_t found = 0;
    for (uint32_t i = 0; i < root.children; ++i) {
        KyubuUiNode c = {};
        c.size = sizeof c;
        if (g_mod->api()->ui_node_child(g_mod->handle(), 0, i, &c) != KY_OK || c.name[0] || c.children != 1) continue;
        KyubuUiNode k = {};
        k.size = sizeof k;
        if (g_mod->api()->ui_node_child(g_mod->handle(), c.node, 0, &k) == KY_OK && std::strcmp(k.name, "Mesh") == 0) found = c.node;
    }
    return found;
}

void step(const char* what) { g_mod->info("plasma_probe: %s", what); }

void make_all();
void make() {
    if (!g_made.empty()) return g_mod->info("plasma_probe: already made; plasma_probe:clear first");
    g_in_make = true;
    make_all();
    g_in_make = false;
}
void make_all() {
    const float navy[4] = {0.0f, 0.04f, 0.12f, 0.9f}, blue[4] = {0.0f, 0.3f, 0.9f, 1.0f}, white[4] = {1, 1, 1, 1}, cyan[4] = {0.2f, 1, 1, 1};
    const float dark[4] = {0.0f, 0.0f, 0.1f, 0.85f};
    void* root = nullptr;
    // 1. a navy backing with a gradient strip, then text on it
    step("a box");
    void* back = make_box(40, 120, 560, 330, navy, dark, L"probe back", root);
    step("the box is made");
    g_made.push_back(reinterpret_cast<uintptr_t>(back));
    g_made.push_back(reinterpret_cast<uintptr_t>(make_box(60, 140, 200, 30, cyan, blue, L"probe strip", root)));
    g_made.push_back(reinterpret_cast<uintptr_t>(make_box(280, 140, 30, 30, white, white, L"probe tile", root)));
    step("a text");
    void* title = make_text(L"Mesh and text from code", 16.0f, white, L"probe title", root);
    step("the text is made");
    put_at(title, 60, 200);
    g_made.push_back(reinterpret_cast<uintptr_t>(title));
    void* small = make_text(L"Smaller cyan text", 11.0f, cyan, L"probe small", root);
    put_at(small, 60, 224);
    g_made.push_back(reinterpret_cast<uintptr_t>(small));

    // strokes compared: size 14 (the stock Back's); A stroke 3 alone, B + word 1E0, C 1.2 + 1E0, D 3 + 1E0 + flags 5, E 3 + all four words, F 2 + 1E0
    struct V { float w; uint32_t a; float b; uint32_t c, d; const char* tag; };
    const V vs[6] = {{3.0f, 0xD, 0, 0, 0, "A"}, {3.0f, 0xF, 0, 0, 0, "B"}, {1.2f, 0xF, 0, 0, 0, "C"}, {3.0f, 0xF, 0, 5, 0, "D"}, {3.0f, 0xF, 200.0f, 5, 1, "E"}, {2.0f, 0xF, 0, 0, 0, "F"}};
    for (int i = 0; i < 6; ++i) {
        char label[40];
        std::snprintf(label, sizeof label, "%s stroke %.1f ABC", vs[i].tag, vs[i].w);
        void* t = make_text(std::wstring(label, label + std::strlen(label)), 14.0f, white, L"probe stroke", root, vs[i].w, vs[i].a, vs[i].b, vs[i].c, vs[i].d);
        put_at(t, 400, 160 + i * 22);
        g_made.push_back(reinterpret_cast<uintptr_t>(t));
    }
    // 2. a clip: a window 160 x 40 with text 3 lines tall inside it, the lines beyond the window cut off
    void* window = make_box(60, 250, 160, 40, dark, dark, L"probe window", root);
    clip(window);
    g_made.push_back(reinterpret_cast<uintptr_t>(window));
    for (int i = 0; i < 4; ++i) {
        void* line = make_text(L"CLIPPED LINE " + std::to_wstring(i + 1), 13.0f, white, L"probe line", window);
        put_at(line, 6, 16 + i * 18);
        g_made.push_back(reinterpret_cast<uintptr_t>(line));
    }

    // the clip that leaves the children as they are: a dark box under it, a white opaque window in modulation mode over the same place
    void* under = make_box(240, 250, 160, 40, dark, dark, L"probe under", root);
    g_made.push_back(reinterpret_cast<uintptr_t>(under));
    void* plain = make_box(240, 250, 160, 40, white, white, L"probe modulated window", root);
    clip(plain, true);
    g_made.push_back(reinterpret_cast<uintptr_t>(plain));
    for (int i = 0; i < 4; ++i) {
        void* line = make_text(L"MODULATED LINE " + std::to_wstring(i + 1), 13.0f, white, L"probe line", plain);
        put_at(line, 6, 16 + i * 18);
        g_made.push_back(reinterpret_cast<uintptr_t>(line));
    }
    step("the clip is made");
    // 3. the game's own pieces, set to a size
    g_field = clone_of("server_name", 320, 220, 0, 0);
    if (g_field) {
        g_made.push_back(g_field);
        // the widget is the "edit" node inside the copy: place and size that one
        if (const uintptr_t edit = find_child(g_field, "edit")) {
            KyubuUiTransform t = {};
            t.size = sizeof t;
            t.fields = KY_UI_CORNER | KY_UI_SIZE;
            t.left = 320, t.top = 400, t.width = 200, t.height = 30;
            g_mod->info("plasma_probe: the field's edit node %08lX placed: %d", static_cast<unsigned long>(edit), static_cast<int>(g_mod->ui_node_transform_set(edit, t)));
        } else g_mod->info("plasma_probe: no edit node in the field copy");
    }
    const uintptr_t frame = clone_of("blackwidget_template", 320, 300, 240, 40);
    if (frame) g_made.push_back(frame);
    const uintptr_t big = clone_of("creation_back_button", 60, 320, 200, 68);
    if (big) g_made.push_back(big);
    const uintptr_t small_button = clone_of("creation_back_button", 60, 400, 120, 28);
    if (small_button) g_made.push_back(small_button);
    // the stock Back's own text node, cloned out of its button, set to other sizes and outlines
    {
        // v0: word 1F0 cleared; v1: + flags 0; v2: + 1E4 0; v3: 1F0 and flags only at size 10; v4: 1F0 cleared, size 24, text set after; v5 plain 24
        for (int i = 0; i < 6; ++i) {
            const uintptr_t btn = clone_of("creation_back_button", 0, 0, 0, 0);
            const uintptr_t txt = btn ? find_child(btn, "text") : 0;
            if (!txt) continue;
            const float size = i == 3 ? 10.0f : 24.0f;
            char label[40];
            std::snprintf(label, sizeof label, "V%d size %.0f ABC", i, size);
            g_mod->ui_node_set_text(btn, "text", label);
            g_mod->ui_node_set_parent(txt, 0);
            g_mod->ui_node_set_visible(btn, 0);
            const uintptr_t shape = rd<uintptr_t>(txt + offsetof(plasma_Node, shape));
            const auto changed = [&] { reinterpret_cast<void(__fastcall*)(void*, void*, int)>(slot(shape, 1))(reinterpret_cast<void*>(shape), nullptr, 1); };
            if (i != 5) wr(shape + 0x1F0, static_cast<uint32_t>(0));
            if (i == 1 || i == 2 || i == 3) wr(shape + 0x1EC, static_cast<uint32_t>(0));
            if (i == 2) wr(shape + 0x1E4, 0.0f);
            wr(shape + offsetof(plasma_TextShape, pixel_size), size);
            wr(shape + offsetof(plasma_TextShape, stroke), size * 3.0f / 14.0f);
            changed();
            if (i == 4) g_mod->ui_node_set_text(txt, nullptr, label);
            put_at(reinterpret_cast<void*>(txt), 700, 160 + i * 36);
            g_made.push_back(txt);
        }
    }
    // the hand is drawn last
    if (const uintptr_t hand = find_cursor()) g_mod->info("plasma_probe: the hand %08lX, brought to the front: %d", static_cast<unsigned long>(hand), static_cast<int>(g_mod->ui_node_set_parent(hand, 0)));
    else g_mod->info("plasma_probe: the hand was not found");
    g_mod->info("plasma_probe: made %zu nodes (field %s, frame %s, buttons %s %s)", g_made.size(), g_field ? "ok" : "MISSING", frame ? "ok" : "MISSING",
                big ? "ok" : "MISSING", small_button ? "ok" : "MISSING");
}

// ---------------------------------------------------------------- trio: the three fixes of 2026-12-12
// plasma::Node::initializeWidgets (0x635700 at base 0x400000, not mapped yet): gives each widget of the subtree its node's
// shape (an Edit its text) and sets the enclosing widgets. A copy made by Node::clone has not had it.
void init_widgets(uintptr_t node) {
    const uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    reinterpret_cast<void(__fastcall*)(void*, void*)>(base - 0x400000 + 0x635700)(reinterpret_cast<void*>(node), nullptr);
}
// The subtree with each node's widget (+0x40) and enclosing widget (+0x44), and a text's size and stroke.
void log_tree(uintptr_t node, int depth = 0) {
    KyubuUiNode n = {};
    n.size = sizeof n;
    if (depth > 6 || g_mod->ui_node_get(node, &n) != KY_OK) return;
    const uintptr_t shape = rd<uintptr_t>(node + offsetof(plasma_Node, shape));
    char text[96] = "";
    if (n.flags & KY_UI_NODE_TEXT)
        std::snprintf(text, sizeof text, " size %.1f stroke %.1f flags %u hint %u", rd<float>(shape + offsetof(plasma_TextShape, pixel_size)),
                      rd<float>(shape + offsetof(plasma_TextShape, stroke)), rd<uint32_t>(shape + 0x1EC), rd<uint32_t>(shape + 0x1F0));
    g_mod->info("plasma_probe: tree %*s%s [%s] node %08lX widget %08lX enclosing %08lX%s", depth * 2, "", n.name,
                (n.flags & KY_UI_NODE_TEXT) ? "text" : (n.flags & KY_UI_NODE_MESH) ? "mesh" : "node", static_cast<unsigned long>(node),
                static_cast<unsigned long>(rd<uintptr_t>(node + 0x40)), static_cast<unsigned long>(rd<uintptr_t>(node + 0x44)), text);
    for (uint32_t i = 0; i < n.children; ++i) {
        KyubuUiNode c = {};
        c.size = sizeof c;
        if (g_mod->api()->ui_node_child(g_mod->handle(), node, i, &c) == KY_OK) log_tree(c.node, depth + 1);
    }
}
// The first node at or under `node` that owns a widget.
uintptr_t widget_node(uintptr_t node, int depth = 0) {
    if (rd<uintptr_t>(node + 0x40)) return node;
    KyubuUiNode n = {};
    n.size = sizeof n;
    if (depth > 6 || g_mod->ui_node_get(node, &n) != KY_OK) return 0;
    for (uint32_t i = 0; i < n.children; ++i) {
        KyubuUiNode c = {};
        c.size = sizeof c;
        if (g_mod->api()->ui_node_child(g_mod->handle(), node, i, &c) == KY_OK)
            if (const uintptr_t w = widget_node(c.node, depth + 1)) return w;
    }
    return 0;
}
// The game's outlined text: an outlined layer (white fill, black stroke) with a plain white text over it as its child.
void* make_label(const std::wstring& text, float size, float stroke, uint32_t flags, uint32_t hint, void* parent) {
    const float white[4] = {1, 1, 1, 1};
    void* back = make_text(text, size, white, L"probe label", parent, stroke, 0xD, 0, flags, hint);
    make_text(text, size, white, L"probe label", back, 0.0f, 0xD, 0, flags, hint);
    return back;
}
void set_size(uintptr_t shape, float size, float stroke) {
    wr(shape + offsetof(plasma_TextShape, pixel_size), size);
    wr(shape + offsetof(plasma_TextShape, stroke), stroke);
    reinterpret_cast<void(__fastcall*)(void*, void*, int)>(slot(shape, 1))(reinterpret_cast<void*>(shape), nullptr, 1);
}

void trio() {
    if (!g_made.empty()) return g_mod->info("plasma_probe: already made; plasma_probe:clear first");
    g_in_make = true;
    const float navy[4] = {0.0f, 0.04f, 0.12f, 0.95f}, dark[4] = {0.0f, 0.0f, 0.1f, 0.95f};
    g_made.push_back(reinterpret_cast<uintptr_t>(make_box(40, 40, 640, 480, navy, dark, L"probe back", nullptr)));
    // 1. text: rows of two-layer labels, one single-layer label as before, and the stock Back text with both its layers resized
    struct Row { const wchar_t* text; float size, stroke; uint32_t hint; bool two; };
    const Row rows[] = {{L"A TWO LAYERS SIZE 14", 14, 3, 0, true},  {L"B TWO LAYERS SIZE 24", 24, 3, 0, true},
                        {L"C TWO LAYERS SIZE 10", 10, 2, 0, true},  {L"D TWO LAYERS 14 HINTED", 14, 3, 1, true},
                        {L"E ONE LAYER SIZE 14 (OLD)", 14, 3, 0, false}};
    float y = 80;
    for (const Row& r : rows) {
        const float white[4] = {1, 1, 1, 1};
        void* t = r.two ? make_label(r.text, r.size, r.stroke, 0, r.hint, nullptr) : make_text(r.text, r.size, white, L"probe label", nullptr, r.stroke);
        put_at(t, 60, y);
        g_made.push_back(reinterpret_cast<uintptr_t>(t));
        y += r.size + 22;
    }
    // F: the stock Back's text node, cloned out of its button, every text layer in it set to 24
    if (const uintptr_t btn = clone_of("creation_back_button", 0, 0, 0, 0)) {
        g_mod->ui_node_set_text(btn, "text", "F STOCK TEXT AT 24");
        g_mod->info("plasma_probe: trio: the stock Back copy");
        log_tree(btn);
        if (const uintptr_t txt = find_child(btn, "text")) {
            g_mod->ui_node_set_parent(txt, 0);
            g_mod->ui_node_set_visible(btn, 0);
            std::vector<uintptr_t> stack = {txt};
            while (!stack.empty()) {
                const uintptr_t n = stack.back();
                stack.pop_back();
                KyubuUiNode k = {};
                k.size = sizeof k;
                if (g_mod->ui_node_get(n, &k) != KY_OK) continue;
                if (k.flags & KY_UI_NODE_TEXT) {
                    const uintptr_t s = rd<uintptr_t>(n + offsetof(plasma_Node, shape));
                    set_size(s, 24.0f, rd<float>(s + offsetof(plasma_TextShape, stroke)));
                }
                for (uint32_t i = 0; i < k.children; ++i) {
                    KyubuUiNode c = {};
                    c.size = sizeof c;
                    if (g_mod->api()->ui_node_child(g_mod->handle(), n, i, &c) == KY_OK) stack.push_back(c.node);
                }
            }
            put_at(reinterpret_cast<void*>(txt), 200, y + 6);
            g_made.push_back(txt);
        }
    }
    // the stock Back button itself, to compare
    if (const uintptr_t b = clone_of("creation_back_button", 420, 60, 200, 50)) g_made.push_back(b);

    // 2. the field: a copy of the game's address field with its widgets initialized, as the game does after building a screen
    g_field = clone_of("server_name", 340, 400, 0, 0);
    if (g_field) {
        g_made.push_back(g_field);
        g_mod->info("plasma_probe: trio: the field copy before initializeWidgets");
        log_tree(g_field);
        init_widgets(g_field);
        g_mod->info("plasma_probe: trio: after initializeWidgets");
        log_tree(g_field);
        if (const uintptr_t w = widget_node(g_field)) {
            KyubuUiTransform t = {};
            t.size = sizeof t;
            t.fields = KY_UI_CORNER | KY_UI_SIZE;
            t.left = 340, t.top = 420, t.width = 220, t.height = 28;
            const int r = static_cast<int>(g_mod->ui_node_transform_set(w, t));
            KyubuUiTransform got = {};
            got.size = sizeof got;
            g_mod->ui_node_transform_get(w, &got);
            g_mod->info("plasma_probe: trio: field widget node %08lX placed %d: corner %.0f, %.0f size %.0f x %.0f", static_cast<unsigned long>(w), r, got.left, got.top,
                        got.width, got.height);
        } else g_mod->info("plasma_probe: trio: no widget in the field copy");
    }
    if (const uintptr_t hand = find_cursor()) g_mod->ui_node_set_parent(hand, 0);
    g_in_make = false;
    g_mod->info("plasma_probe: trio made %zu nodes", g_made.size());
}

// 3. the world list put out of sight: world_select and the root's shown "button" nodes moved under a hidden holder of ours. The
// game still finds world_select shown (its own switch), so it keeps the HUD hidden, and its buttons' switches no longer matter.
uintptr_t g_holder = 0;
std::vector<uintptr_t> g_moved;
uint64_t g_cover_at = 0;
void cover() {
    if (!g_moved.empty()) return g_mod->info("plasma_probe: already covered");
    if (!g_holder) g_holder = reinterpret_cast<uintptr_t>(make_node(nullptr, L"probe holder", nullptr));
    g_mod->info("plasma_probe: cover: holder %08lX hidden %d", static_cast<unsigned long>(g_holder), static_cast<int>(g_mod->ui_node_set_visible(g_holder, 0)));
    KyubuUiNode ws = {};
    ws.size = sizeof ws;
    if (g_mod->ui_node_game("world_select", &ws) == KY_OK) g_moved.push_back(ws.node);
    KyubuUiNode c = {};
    c.size = sizeof c;
    for (uint32_t i = 0; g_mod->api()->ui_node_child(g_mod->handle(), 0, i, &c) == KY_OK; ++i)
        if (std::strcmp(c.name, "button") == 0 && (c.flags & KY_UI_NODE_VISIBLE)) g_moved.push_back(c.node);
    for (const uintptr_t n : g_moved)
        g_mod->info("plasma_probe: cover: moved %08lX: %d", static_cast<unsigned long>(n), static_cast<int>(g_mod->ui_node_set_parent(n, g_holder)));
    g_cover_at = GetTickCount64();
}
void uncover() {
    for (const uintptr_t n : g_moved)
        g_mod->info("plasma_probe: uncover: moved back %08lX: %d", static_cast<unsigned long>(n), static_cast<int>(g_mod->ui_node_set_parent(n, 0)));
    g_moved.clear();
    g_cover_at = 0;
    if (const uintptr_t hand = find_cursor()) g_mod->ui_node_set_parent(hand, 0);
}
// Two seconds after cover: what the game has done to the moved nodes' own switches meanwhile.
void cover_watch() {
    if (!g_cover_at || GetTickCount64() - g_cover_at < 2000) return;
    g_cover_at = 0;
    for (const uintptr_t n : g_moved) {
        KyubuUiNode k = {};
        k.size = sizeof k;
        if (g_mod->ui_node_get(n, &k) == KY_OK)
            g_mod->info("plasma_probe: cover: after 2 s %s %08lX own switch %s", k.name, static_cast<unsigned long>(n), (k.flags & KY_UI_NODE_VISIBLE) ? "shown" : "hidden");
    }
}

void clear() {
    for (const uintptr_t n : g_made) g_mod->ui_node_set_visible(n, 0);
    g_mod->info("plasma_probe: hid %zu nodes", g_made.size());
    g_made.clear();
    g_field = 0;
}


// What the tree holds: the root's children (with ours marked), our nodes' colours, and the numbers of a stock text.
void dump_node(uintptr_t node, int depth, int max_depth) {
    KyubuUiNode n = {};
    n.size = sizeof n;
    if (g_mod->ui_node_get(node, &n) != KY_OK) return;
    bool ours = false;
    for (const uintptr_t m : g_made) ours = ours || m == node;
    g_mod->info("plasma_probe: dump %*s%s%s [%s] node %08lX flags %u children %u colour %.2f %.2f %.2f %.2f", depth * 2, "", ours ? "* " : "", n.name,
                (n.flags & KY_UI_NODE_TEXT) ? "text" : (n.flags & KY_UI_NODE_MESH) ? "mesh" : "node", static_cast<unsigned long>(node), n.flags, n.children,
                n.colour[0], n.colour[1], n.colour[2], n.colour[3]);
    if (depth >= max_depth) return;
    for (uint32_t i = 0; i < n.children; ++i) {
        KyubuUiNode c = {};
        c.size = sizeof c;
        if (g_mod->api()->ui_node_child(g_mod->handle(), node, i, &c) == KY_OK) dump_node(c.node, depth + 1, max_depth);
    }
}
void dump_text(const char* key, const char* child) {
    KyubuUiNode src = {};
    src.size = sizeof src;
    if (g_mod->ui_node_game(key, &src) != KY_OK) return g_mod->info("plasma_probe: dump: no game node %s", key);
    const uintptr_t shape = text_shape_under(src.node, child);
    if (!shape) return g_mod->info("plasma_probe: dump: no text under %s", key);
    const auto colour = [&](size_t key_at, size_t values_at) {
        const int32_t k = rd<int32_t>(at(shape, key_at));
        return rd<std::array<float, 4>>(rd<uintptr_t>(at(shape, values_at)) + k * 16);
    };
    const auto c = colour(offsetof(plasma_TextShape, color_key), offsetof(plasma_TextShape, color_values));
    const auto sc = colour(offsetof(plasma_TextShape, stroke_color_key), offsetof(plasma_TextShape, stroke_color_values));
    const Wstr font = rd<Wstr>(at(shape, offsetof(plasma_TextShape, font_name)));
    g_mod->info("plasma_probe: dump: text %s of %s: pixel_size %.2f stroke %.2f spacing %.2f line_spacing %.2f colour %.2f %.2f %.2f %.2f stroke colour %.2f %.2f %.2f %.2f font %s flags %08X",
                child, key, rd<float>(at(shape, offsetof(plasma_TextShape, pixel_size))), rd<float>(at(shape, offsetof(plasma_TextShape, stroke))),
                rd<float>(at(shape, 0x1C4)), rd<float>(at(shape, 0x1C8)), c[0], c[1], c[2], c[3], sc[0], sc[1], sc[2], sc[3], utf8(font).c_str(),
                rd<uint32_t>(at(shape, offsetof(plasma_TextShape, flags))));
}
// The words of a text shape's own part (after its colour tables), to compare a stock text with a made one
void dump_words(const char* what, uintptr_t shape) {
    if (!shape) return;
    std::string line;
    char one[24];
    for (size_t off = 0x1B0; off < 0x1F8; off += 4) {
        std::snprintf(one, sizeof one, " %zX=%08X", off, rd<uint32_t>(shape + off));
        line += one;
    }
    g_mod->info("plasma_probe: words of %s:%s", what, line.c_str());
}
// What differs between two nodes' own parts: the node, its display and its transformation, word by word
void diff_words(const char* what, uintptr_t a, uintptr_t b, size_t size, size_t from = 0) {
    std::string line;
    char one[40];
    for (size_t off = from; off < size; off += 4) {
        const uint32_t x = rd<uint32_t>(a + off), y = rd<uint32_t>(b + off);
        if (x == y) continue;
        std::snprintf(one, sizeof one, " %zX:%08X/%08X", off, x, y);
        line += one;
    }
    g_mod->info("plasma_probe: differs %s (stock/made):%s", what, line.c_str());
}
void dump_diffs() {
    KyubuUiNode back = {};
    back.size = sizeof back;
    if (g_mod->ui_node_game("creation_back_button", &back) != KY_OK) return;
    uintptr_t stock = 0, made = 0;
    const uintptr_t shape = text_shape_under(back.node, "text");
    for (uint32_t i = 0; i < back.children; ++i) {
        KyubuUiNode c = {};
        c.size = sizeof c;
        if (g_mod->api()->ui_node_child(g_mod->handle(), back.node, i, &c) == KY_OK && rd<uintptr_t>(c.node + offsetof(plasma_Node, shape)) == shape) stock = c.node;
    }
    for (const uintptr_t m : g_made) {
        KyubuUiNode n = {};
        n.size = sizeof n;
        if (g_mod->ui_node_get(m, &n) == KY_OK && (n.flags & KY_UI_NODE_TEXT)) { made = m; break; }
    }
    g_mod->info("plasma_probe: diff nodes stock %08lX made %08lX (shape %08lX)", static_cast<unsigned long>(stock), static_cast<unsigned long>(made), static_cast<unsigned long>(shape));
    if (!stock || !made) return;
    diff_words("node", stock, made, 0x60);
    diff_words("display", rd<uintptr_t>(stock + offsetof(plasma_Node, display)), rd<uintptr_t>(made + offsetof(plasma_Node, display)), 0x240, 0x1F8);
    diff_words("shape", shape, rd<uintptr_t>(made + offsetof(plasma_Node, shape)), 0x1B0, 0x100);
    diff_words("shape tail", shape, rd<uintptr_t>(made + offsetof(plasma_Node, shape)), 0x230, 0x1F8);
}
void dump() {
    {
        KyubuUiNode back = {};
        back.size = sizeof back;
        if (g_mod->ui_node_game("creation_back_button", &back) == KY_OK)
            if (const uintptr_t sh = text_shape_under(back.node, "text")) {
                const int32_t k3 = rd<int32_t>(at(sh, 0x184));
                const auto c = rd<std::array<float, 4>>(rd<uintptr_t>(at(sh, 0x1B0)) + k3 * 16);
                g_mod->info("plasma_probe: third colour of the stock text: key %d %.2f %.2f %.2f %.2f", k3, c[0], c[1], c[2], c[3]);
            }
    }
    dump_diffs();
    KyubuUiNode back = {};
    back.size = sizeof back;
    if (g_mod->ui_node_game("creation_back_button", &back) == KY_OK) dump_words("stock back text", text_shape_under(back.node, "text"));
    for (const uintptr_t m : g_made) {
        KyubuUiNode n = {};
        n.size = sizeof n;
        if (g_mod->ui_node_get(m, &n) == KY_OK && (n.flags & KY_UI_NODE_TEXT)) {
            dump_words("a made text", rd<uintptr_t>(m + offsetof(plasma_Node, shape)));
            break;
        }
    }
    dump_node(0, 0, 2);
    for (const uintptr_t m : g_made) dump_node(m, 0, 0);
    dump_text("server_name", "edit");
    dump_text("creation_back_button", "text");
}

// What the copied field holds, written to the log when it changes; and the keys and clicks the mod is shown while it exists
std::string g_last_text = "<none>";
void field_text_watch(KyubuEvent&) {
    if (!g_field) return;
    const uintptr_t shape = text_shape_under(g_field, "edit");
    if (!shape) return;
    const int32_t key = rd<int32_t>(shape + offsetof(plasma_TextShape, string_key));
    const std::string now = utf8(rd<Wstr>(rd<uintptr_t>(shape + offsetof(plasma_TextShape, string_values)) + key * sizeof(Wstr)));
    if (now != g_last_text) {
        g_mod->info("plasma_probe: the field now holds \"%s\"", now.c_str());
        g_last_text = now;
    }
}
void on_frame(KyubuEvent& ev) {
    field_text_watch(ev);
    cover_watch();
}
void on_char(KyubuEvent& ev) {
    if (!g_field) return;
    if (const auto* d = kyubu::Mod::data<KyubuCharData>(ev)) g_mod->info("plasma_probe: char %u reaches the mod", d->codepoint);
}
void on_button(KyubuEvent& ev) {
    if (!g_field) return;
    if (const auto* d = kyubu::Mod::data<KyubuMouseButtonData>(ev)) g_mod->info("plasma_probe: mouse button %d %s at %d, %d", d->button, d->down ? "down" : "up", static_cast<int>(d->x), static_cast<int>(d->y));
}

void KYUBU_CALL command(const char* args, KyubuPrintFn print, void* ctx, void* user) {
    const std::string a = args ? args : "";
    switch (reinterpret_cast<intptr_t>(user)) {
        case 0: make(); print(ctx, "made: look at the top left of the screen"); break;
        case 1: {
            if (!g_field) return print(ctx, "no field: plasma_probe:make first");
            const uintptr_t shape = text_shape_under(g_field, "edit");
            if (!shape) return print(ctx, "no text shape named edit under the field");
            const int32_t key = rd<int32_t>(shape + offsetof(plasma_TextShape, string_key));
            const Wstr w = rd<Wstr>(rd<uintptr_t>(shape + offsetof(plasma_TextShape, string_values)) + key * sizeof(Wstr));
            const std::string text = "the field holds: \"" + utf8(w) + "\"";
            print(ctx, text.c_str());
            g_mod->info("plasma_probe: %s", text.c_str());
            break;
        }
        case 2: clear(); print(ctx, "hidden"); break;
        case 3: dump(); print(ctx, "written to the log"); break;
        case 4: trio(); print(ctx, "trio made"); break;
        case 5: cover(); print(ctx, "covered"); break;
        case 6: uncover(); print(ctx, "uncovered"); break;
    }
}

}  // namespace

struct PlasmaProbe {
    explicit PlasmaProbe(kyubu::Mod& m) {
        if (m.side() != KY_SIDE_CLIENT) return;
        g_mod = &m;
        AddVectoredExceptionHandler(1, on_fault);
        m.on("frame.begin", on_frame);
        m.on("input.char", on_char);
        m.on("input.mouse_button", on_button);
        const struct {
            const char* name;
            const char* help;
            intptr_t what;
        } commands[] = {{"plasma_probe:make", "plasma_probe:make: a mesh, texts, a clip and copies of the game's field, frame and buttons", 0},
                        {"plasma_probe:read", "plasma_probe:read: the text typed in the copied field", 1},
                        {"plasma_probe:clear", "plasma_probe:clear: hide them", 2},
                        {"plasma_probe:dump", "plasma_probe:dump: write the tree, our nodes and a stock text to the log", 3},
                        {"plasma_probe:trio", "plasma_probe:trio: two-layer texts and an initialized copy of the game's field", 4},
                        {"plasma_probe:cover", "plasma_probe:cover: move the world list under a hidden holder", 5},
                        {"plasma_probe:uncover", "plasma_probe:uncover: put the world list back", 6}};
        for (const auto& c : commands)
            if (m.api()->register_command(m.handle(), c.name, c.help, command, reinterpret_cast<void*>(c.what)) != KY_OK)
                m.warn("plasma_probe: could not register %s", c.name);
        m.info("plasma_probe: loaded");
    }
};

KYUBU_MOD("plasma_probe", KY_SIDE_CLIENT, PlasmaProbe)
