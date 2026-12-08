// kyubu-structures' window (docs/dev-tools.md, "kyubu-structures, the structure preview"). The shape is kyubu-voxedit's: one Win32
// window, one Direct3D 9 device, Dear ImGui panels over a 3D view drawn with the fixed pipeline. The view draws the meshes of
// scene.h, the ones the offline picture draws, from three managed vertex buffers made again when the layout or an option changes.
#include "app.h"

#include <d3d9.h>
#include <windows.h>

#include <commdlg.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "camera.h"
#include "check.h"
#include "imgui.h"
#include "imgui_impl_dx9.h"
#include "imgui_impl_win32.h"
#include "pieceedit.h"
#include "preview.h"
#include "scene.h"
#include "shot.h"
#include "structgen/terrain.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace kstructures {

namespace {

using kanimator::Camera;
using kanimator::Mat4;
using kanimator::MeshVertex;
using kanimator::Ray;
using kanimator::Viewport;
using sg::Box;
using sg::Dir;
using sg::Vec3i;

IDirect3D9* g_d3d = nullptr;
IDirect3DDevice9* g_dev = nullptr;
D3DPRESENT_PARAMETERS g_pp = {};
bool g_device_lost = false;
UINT g_resize_w = 0, g_resize_h = 0;
bool g_close_requested = false;

bool create_device(HWND hwnd) {
    g_d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!g_d3d) return false;
    g_pp = {};
    g_pp.Windowed = TRUE;
    g_pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    g_pp.BackBufferFormat = D3DFMT_UNKNOWN;
    g_pp.EnableAutoDepthStencil = TRUE;
    g_pp.AutoDepthStencilFormat = D3DFMT_D24S8;
    g_pp.PresentationInterval = D3DPRESENT_INTERVAL_ONE;
    if (g_d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, &g_pp, &g_dev) >= 0) return true;
    g_pp.AutoDepthStencilFormat = D3DFMT_D16;
    return g_d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, &g_pp, &g_dev) >= 0;
}

void destroy_device() {
    if (g_dev) { g_dev->Release(); g_dev = nullptr; }
    if (g_d3d) { g_d3d->Release(); g_d3d = nullptr; }
}

void reset_device() {
    ImGui_ImplDX9_InvalidateDeviceObjects();
    if (g_dev->Reset(&g_pp) == D3DERR_INVALIDCALL) return;
    ImGui_ImplDX9_CreateDeviceObjects();
}

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp)) return TRUE;
    switch (msg) {
    case WM_SIZE:
        if (wp != SIZE_MINIMIZED) {
            g_resize_w = LOWORD(lp);
            g_resize_h = HIWORD(lp);
        }
        return 0;
    case WM_SYSCOMMAND:
        if ((wp & 0xfff0) == SC_KEYMENU) return 0;
        break;
    case WM_CLOSE:
        g_close_requested = true;
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Text and files

std::wstring wide(const std::string& s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (n <= 1) return std::wstring();
    std::wstring w(size_t(n - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
    return w;
}

std::string utf8(const wchar_t* w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return std::string();
    std::string out(size_t(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out.data(), n, nullptr, nullptr);
    return out;
}

std::string file_name(const std::string& path) {
    const size_t s = path.find_last_of("\\/");
    return s == std::string::npos ? path : path.substr(s + 1);
}

// Writes `bytes` to `path + ".tmp"`, then replaces the file with it; the first time a file is overwritten its old bytes are kept as
// `<file>.bak` (as kyubu-voxedit saves a model).
bool write_replacing(const std::string& path, const std::string& bytes, std::string& err) {
    const std::wstring w = wide(path), tmp = w + L".tmp", bak = w + L".bak";
    FILE* f = _wfopen(tmp.c_str(), L"wb");
    if (!f) {
        err = "cannot write " + path + ".tmp";
        return false;
    }
    const bool wrote = std::fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
    const bool closed = std::fclose(f) == 0;
    if (!wrote || !closed) {
        DeleteFileW(tmp.c_str());
        err = "cannot write " + path + ".tmp (disk full?)";
        return false;
    }
    if (GetFileAttributesW(w.c_str()) != INVALID_FILE_ATTRIBUTES && GetFileAttributesW(bak.c_str()) == INVALID_FILE_ATTRIBUTES)
        CopyFileW(w.c_str(), bak.c_str(), TRUE);
    if (!MoveFileExW(tmp.c_str(), w.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        err = "cannot replace " + path + " (is it open in another program?)";
        return false;
    }
    return true;
}

std::string pick_path(HWND owner, bool save_png) {
    wchar_t buf[MAX_PATH * 2] = {};
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = save_png ? L"PNG pictures (*.png)\0*.png\0"
                               : L"Structures (*.structure.toml)\0*.structure.toml\0All files (*.*)\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = DWORD(sizeof buf / sizeof buf[0]);
    ofn.lpstrTitle = save_png ? L"Save the picture as" : L"Open a structure";
    ofn.lpstrDefExt = save_png ? L"png" : nullptr;
    ofn.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_HIDEREADONLY | OFN_PATHMUSTEXIST |
                (save_png ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    if (!(save_png ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn))) return std::string();
    return utf8(buf);
}

// A line on stdout when the tool was started with it attached (a console, a pipe): what was opened or reloaded, and load errors.
void log_line(const std::string& line) {
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (out == nullptr || out == INVALID_HANDLE_VALUE) return;
    std::printf("%s\n", line.c_str());
    std::fflush(stdout);
}

// ---------------------------------------------------------------------------------------------------------------------------------
// State

constexpr float kLeftW = 330;
constexpr float kRightW = 330;
constexpr float kStatusH = 26;
constexpr float kClickSlopPx = 4;
constexpr double kPollSeconds = 0.5;

struct Gpu {
    IDirect3DVertexBuffer9* vb = nullptr;
    UINT tris = 0;
};

enum class Pending { None, Open, SavePicture, Quit };

struct App {
    // the structure
    std::string path;
    std::string opened;                     // the file last loaded without an error
    bool loaded = false;
    sg::Structure s;
    std::string load_error;                 // shown in place of the view
    std::vector<std::string> dirs;          // the piece folders last read, for watching
    std::vector<FileStamp> stamps;
    double next_poll = 0;
    int reloads = 0;

    // the layout
    uint64_t seed = 1;
    Ground ground = Ground::Flat;
    sg::Layout layout;
    sg::GrowLog log;
    uint32_t attempts = 0;
    std::vector<std::string> problems;
    std::vector<int> depth;
    std::vector<std::string> summary;

    // what is drawn
    SceneOptions opt;
    bool slice_on = false;
    int slice_z = 0;
    bool cut_on = false;
    int cut[6] = {0, 0, 0, 0, 0, 0};
    PropModels models;
    bool have_models = false;
    Cells cells;
    Scene scene;
    bool cells_dirty = true, scene_dirty = true;
    Gpu gpu_solid, gpu_marks, gpu_glass;

    // the piece view
    bool piece_mode = false;
    int piece = -1;                         // index into s.pieces
    sg::Structure edit_s;                   // s with the piece's connectors as edited
    std::vector<sg::Connector> edit;
    bool edit_dirty = false;
    int sel = -1;                           // the selected connector
    bool add_on_click = false;
    int add_kind = 0;
    int add_w = 2, add_h = 3;
    std::string edit_check;                 // empty when the edited sidecar loads, else why not
    bool ask_discard = false;
    bool discard_then_exit = false;

    // real terrain: the structure built on captured or made-up zones by the mod's own code
    bool terrain_mode = false;
    TerrainRun run;
    std::string terrain_error;
    char terrain_folder[512] = {};
    int terrain_ground = 0;                 // 0 captures, 1 flat, 2 slope, 3 hills
    uint32_t mod_seed = 0;                  // handed to a mod that reads KYUBU_PREVIEW_SEED; 0: the mod's own
    WorldView wv;
    int instance = -1;                      // the instance framed
    std::vector<std::string> report;
    Gpu gpu_world, gpu_plants;
    bool world_dirty = true;
    // the walk camera
    bool walking = false;
    float walk_x = 0, walk_y = 0, walk_feet = 0, walk_yaw = 0, walk_pitch = 10;
    float walk_speed = 12;                  // blocks a second (the player runs about 12)

    // the view
    Camera cam;
    int orbit_button = -1;
    bool orbit_first = false;
    bool clicking = false;
    ImVec2 click_at;

    std::string status;
    Pending pending = Pending::None;
};

const sg::Structure& shown_structure(const App& a) { return a.piece_mode ? a.edit_s : a.s; }

void release(Gpu& g) {
    if (g.vb) g.vb->Release();
    g = Gpu();
}

void upload(Gpu& g, const Mesh& m) {
    release(g);
    if (m.empty()) return;
    const UINT bytes = UINT(m.tris.size() * sizeof(MeshVertex));
    if (g_dev->CreateVertexBuffer(bytes, D3DUSAGE_WRITEONLY, D3DFVF_XYZ | D3DFVF_DIFFUSE, D3DPOOL_MANAGED, &g.vb, nullptr) < 0) {
        g.vb = nullptr;
        return;
    }
    void* dst = nullptr;
    if (g.vb->Lock(0, bytes, &dst, 0) < 0) {
        release(g);
        return;
    }
    std::memcpy(dst, m.tris.data(), bytes);
    g.vb->Unlock();
    g.tris = UINT(m.triangle_count());
}

void release_all(App& a) {
    release(a.gpu_solid);
    release(a.gpu_marks);
    release(a.gpu_glass);
    release(a.gpu_world);
    release(a.gpu_plants);
}

// The camera the view draws with: the walk camera while walking.
Camera view_cam(const App& a) {
    if (!a.walking) return a.cam;
    return walk_camera({a.walk_x, a.walk_y, a.walk_feet + kEyeHeight}, a.walk_yaw, a.walk_pitch);
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Loading and generating

void sync_scene(App& a);

void frame_view(App& a) {
    Box b = a.piece_mode || !a.cells.ground.empty() ? a.cells.region : a.layout.bounds;
    if (b.empty()) b = a.cells.region;
    Vec3 c;
    float r;
    box_sphere(b, &c, &r);
    a.cam.frame(c, r);
    a.cam.far_z = std::max(3000.0f, a.cam.distance + 4 * r);
}

void frame_focus(App& a) {
    if (a.opt.focus < 0 || size_t(a.opt.focus) >= a.layout.pieces.size()) return;
    Vec3 c;
    float r;
    box_sphere(sg::placed_box(a.layout.pieces[size_t(a.opt.focus)]), &c, &r);
    a.cam.target = c;
    a.cam.distance = std::clamp(r * 3.5f, kanimator::kMinDistance, kanimator::kMaxDistance);
}

void reset_cut(App& a) {
    const Box& b = a.layout.bounds;
    if (b.empty()) return;
    const Vec3i mid{(b.min.x + b.max.x) / 2, (b.min.y + b.max.y) / 2, (b.min.z + b.max.z) / 2};
    // a quarter of the box towards +x +y, all heights: the rooms of that quarter open
    const int v[6] = {mid.x, mid.y, b.min.z - 64, b.max.x + 64, b.max.y + 64, b.max.z + 64};
    std::copy(v, v + 6, a.cut);
}

void build_terrain(App& a) {
    if (!a.terrain_mode || !a.loaded) return;
    a.run.source.folder = a.terrain_ground == 0 ? std::string(a.terrain_folder) : std::string();
    if (a.terrain_ground > 0) a.run.source.ground = Ground(a.terrain_ground - 1);
    std::string err;
    if (a.run.source.folder.empty() && a.terrain_ground == 0) err = "give a folder of .kzone captures, or pick a made-up ground";
    else if (!run_terrain(a.s, a.path, &a.run, &err)) a.run.instances.clear();
    a.terrain_error = err;
    if (!err.empty()) {
        a.run.world = World();
        a.report.clear();
    } else {
        a.report = terrain_report(a.run, a.s);
        if (a.instance >= int(a.run.instances.size()) || a.instance < 0) a.instance = a.run.instances.empty() ? -1 : 0;
        a.wv.area = a.instance >= 0 ? instance_view(a.run.instances[size_t(a.instance)]) : a.run.view;
        log_line("terrain: " + (a.report.empty() ? std::string() : a.report.front()));
    }
    a.world_dirty = true;
    a.scene_dirty = true;
}

void frame_terrain(App& a) {
    sg::Area area = a.wv.area;
    if (a.instance >= 0 && size_t(a.instance) < a.run.instances.size()) {
        const sg::Box& b = a.run.instances[size_t(a.instance)].layout.bounds;
        if (!b.empty()) area = {int64_t(b.min.x) - 24, int64_t(b.min.y) - 24, int64_t(b.max.x) + 24, int64_t(b.max.y) + 24};
    }
    Vec3 c;
    float r;
    box_sphere(view_box(a.run.world, area), &c, &r);
    a.cam.frame(c, r);
    a.cam.far_z = std::max(3000.0f, a.cam.distance + 4 * r);
}

void regenerate(App& a) {
    a.log.lines.clear();
    a.attempts = 0;
    a.layout = sg::generate(a.s, a.seed, 0, 0, ground_fn(a.ground), nullptr, &a.log, &a.attempts);
    build_terrain(a);
    a.depth.clear();
    a.problems = sg::validate_layout(a.s, a.layout, &a.depth);
    a.summary = layout_summary(a.s, a.layout);
    if (a.opt.focus >= int(a.layout.pieces.size())) a.opt.focus = -1;
    if (!a.layout.bounds.empty()) a.slice_z = std::clamp(a.slice_z, a.layout.bounds.min.z, a.layout.bounds.max.z);
    a.cells_dirty = true;
}

void check_edit(App& a) {
    a.edit_s.pieces[size_t(a.piece)].connectors = a.edit;
    std::string text;
    const std::string folder = piece_folder(a.path, a.dirs, a.s.pieces[size_t(a.piece)].name);
    std::vector<uint8_t> cub;
    if (folder.empty() || !read_text(folder + "/" + a.s.pieces[size_t(a.piece)].name + ".piece.toml", &text) ||
        !read_file(folder + "/" + a.s.pieces[size_t(a.piece)].name + ".cub", &cub)) {
        a.edit_check = "cannot read the piece's files";
        return;
    }
    std::string err;
    a.edit_check.clear();
    if (!check_sidecar(a.s, a.s.pieces[size_t(a.piece)], cub, replace_connectors(text, a.edit), &err)) a.edit_check = err;
    a.cells_dirty = true;
}

void enter_piece(App& a, int piece) {
    if (piece < 0 || size_t(piece) >= a.s.pieces.size()) return;
    const bool was = a.piece_mode;
    a.piece_mode = true;
    a.piece = piece;
    a.edit_s = a.s;
    a.edit = a.s.pieces[size_t(piece)].connectors;
    a.edit_dirty = false;
    a.sel = a.edit.empty() ? -1 : 0;
    a.add_on_click = false;
    check_edit(a);
    a.cells = stamp(a.edit_s, piece_layout(a.edit_s, uint32_t(piece)), sg::GroundFn(), 0);
    a.cells_dirty = false;
    a.scene_dirty = true;
    frame_view(a);
    (void)was;
    a.status = "Piece view: " + a.s.pieces[size_t(piece)].name + ". Click a connector to select it; Add on click puts one on a wall.";
}

void exit_piece(App& a) {
    a.piece_mode = false;
    a.piece = -1;
    a.edit.clear();
    a.edit_dirty = false;
    a.cells_dirty = true;
    frame_view(a);
    a.status = "Layout view";
}

void load(App& a, const std::string& path, bool keep_view) {
    // first: another file than the one last loaded. A reload, also one after a load error, keeps the seed, the camera and the view.
    const bool first = a.opened != path;
    a.path = path;
    sg::Structure s;
    std::string err;
    if (!sg::load_structure(path, &s, &err)) {
        a.loaded = false;
        a.load_error = err;
        // the folders to watch, from the file alone when it parses
        std::string text;
        sg::StructureDef def;
        std::string perr;
        if (read_text(path, &text) && sg::parse_structure(path, text, &def, &perr)) a.dirs = def.piece_dirs;
        a.stamps = watch_stamps(path, a.dirs);
        a.status = "Load error";
        log_line("load error: " + err);
        release_all(a);
        return;
    }
    a.s = std::move(s);
    a.loaded = true;
    a.opened = path;
    a.load_error.clear();
    a.dirs = a.s.def.piece_dirs;
    a.stamps = watch_stamps(path, a.dirs);
    if (first) {
        a.opt.focus = -1;
        a.slice_on = false;
    }
    regenerate(a);
    if (first) {
        a.slice_z = a.layout.bounds.empty() ? 0 : a.layout.bounds.max.z;
        reset_cut(a);
    }
    if (a.piece_mode) {
        // the piece view stays on the same piece; edits not saved are kept
        const int p = a.s.find_piece(a.edit_s.pieces.empty() || a.piece < 0 ? std::string() : a.edit_s.pieces[size_t(a.piece)].name);
        if (p < 0) {
            exit_piece(a);
        } else {
            const std::vector<sg::Connector> kept = a.edit;
            const bool dirty = a.edit_dirty;
            enter_piece(a, p);
            if (dirty) {
                a.edit = kept;
                a.edit_dirty = true;
                check_edit(a);
            }
        }
    }
    if (!keep_view || first) {
        sync_scene(a);   // the cells, so the view frames what is drawn
        frame_view(a);
    }
    a.status = first ? "Opened " + file_name(path) : "Reloaded " + file_name(path) + " (a file changed)";
    log_line(std::string(first ? "opened " : "reloaded ") + path + ": seed " + std::to_string(a.seed) + ", " +
             std::to_string(a.layout.pieces.size()) + " pieces");
}

void poll_files(App& a) {
    if (a.path.empty()) return;
    const double now = ImGui::GetTime();
    if (now < a.next_poll) return;
    a.next_poll = now + kPollSeconds;
    if (watch_stamps(a.path, a.dirs) == a.stamps) return;
    ++a.reloads;
    load(a, a.path, true);
}

// ---------------------------------------------------------------------------------------------------------------------------------
// The piece view's edits

int face_axis(Dir d) { return int(d) == 0 || int(d) == 2 ? 0 : int(d) == 1 || int(d) == 3 ? 1 : 2; }
bool face_pos(Dir d) { return d == Dir::XPos || d == Dir::YPos || d == Dir::ZPos; }
void face_axes(Dir d, int* u, int* v) {
    const int ax = face_axis(d);
    *u = ax == 0 ? 1 : 0;
    *v = ax == 2 ? 1 : 2;
}
int& at(Vec3i& v, int axis) { return axis == 0 ? v.x : axis == 1 ? v.y : v.z; }

// Keeps a connector on the piece's surface: on the outer layer of its facing, one cell thick, inside the model.
void seat(sg::Connector& c, Vec3i size) {
    const int ax = face_axis(c.facing);
    Vec3i lo = c.cells.min, ext = c.cells.size();
    for (int k = 0; k < 3; ++k) {
        at(ext, k) = std::clamp(at(ext, k), 1, at(size, k));
        at(lo, k) = std::clamp(at(lo, k), 0, at(size, k) - at(ext, k));
    }
    at(ext, ax) = 1;
    at(lo, ax) = face_pos(c.facing) ? at(size, ax) - 1 : 0;
    c.cells = {lo, lo + ext};
}

// A new facing: the extents across the old face go across the new one (w along its first axis, h along its second).
void turn_to(sg::Connector& c, Dir d, Vec3i size) {
    int u0, v0, u1, v1;
    face_axes(c.facing, &u0, &v0);
    face_axes(d, &u1, &v1);
    Vec3i ext = c.cells.size(), lo = c.cells.min;
    const int w = at(ext, u0), h = at(ext, v0), lu = at(lo, u0), lv = at(lo, v0);
    Vec3i nlo = lo, next{1, 1, 1};
    at(next, u1) = w;
    at(next, v1) = h;
    at(nlo, u1) = lu;
    at(nlo, v1) = lv;
    c.facing = d;
    c.cells = {nlo, nlo + next};
    seat(c, size);
}

void edited(App& a) {
    a.edit_dirty = true;
    check_edit(a);
}

void save_piece(App& a) {
    if (!a.piece_mode) return;
    const std::string& name = a.s.pieces[size_t(a.piece)].name;
    const std::string folder = piece_folder(a.path, a.dirs, name);
    std::string text;
    std::vector<uint8_t> cub;
    if (folder.empty() || !read_text(folder + "/" + name + ".piece.toml", &text) || !read_file(folder + "/" + name + ".cub", &cub)) {
        a.status = "Cannot read the files of piece '" + name + "'";
        return;
    }
    const std::string out = replace_connectors(text, a.edit);
    std::string err;
    if (!check_sidecar(a.s, a.s.pieces[size_t(a.piece)], cub, out, &err)) {
        a.status = "Not saved: " + err;
        return;
    }
    if (!write_replacing(folder + "/" + name + ".piece.toml", out, err)) {
        a.status = "Not saved: " + err;
        return;
    }
    a.edit_dirty = false;
    load(a, a.path, true);
    a.status = "Saved " + name + ".piece.toml (" + std::to_string(a.edit.size()) + " connectors)";
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Drawing

D3DMATRIX to_d3d(const Mat4& m) {
    Mat4 t = kanimator::transposed(m);
    D3DMATRIX d;
    std::memcpy(&d, t.m, sizeof d);
    return d;
}

void sync_terrain(App& a) {
    if (!a.world_dirty) return;
    a.world_dirty = false;
    WorldView v = a.wv;
    v.slice_z = a.slice_on ? a.slice_z : INT32_MAX;
    upload(a.gpu_world, mesh_world(a.run.world, v));
    upload(a.gpu_plants, mesh_plants(a.run.world, v));
}

void sync_scene(App& a) {
    if (!a.loaded) return;
    if (a.terrain_mode) {
        sync_terrain(a);
        return;
    }
    a.opt.slice_z = a.slice_on ? a.slice_z : INT32_MAX;
    a.opt.cut = a.cut_on;
    a.opt.cut_box = {{a.cut[0], a.cut[1], a.cut[2]}, {a.cut[3], a.cut[4], a.cut[5]}};
    a.opt.piece_view = a.piece_mode;
    a.opt.selected_connector = a.sel;
    if (a.cells_dirty) {
        if (a.piece_mode) a.cells = stamp(a.edit_s, piece_layout(a.edit_s, uint32_t(a.piece)), sg::GroundFn(), 0);
        else a.cells = stamp(a.s, a.layout, a.opt.terrain ? ground_fn(a.ground) : sg::GroundFn());
        a.cells_dirty = false;
        a.scene_dirty = true;
    }
    if (!a.scene_dirty) return;
    a.scene_dirty = false;
    SceneOptions o = a.opt;
    if (a.piece_mode) {
        o.terrain = false;
        o.focus = -1;
    }
    const sg::Layout l = a.piece_mode ? piece_layout(a.edit_s, uint32_t(a.piece)) : a.layout;
    a.scene = build_scene(shown_structure(a), l, a.cells, o, a.have_models ? &a.models : nullptr);
    upload(a.gpu_solid, a.scene.solid);
    upload(a.gpu_marks, a.scene.marks);
    upload(a.gpu_glass, a.scene.glass);
}

void draw_buffer(const Gpu& g) {
    if (!g.vb) return;
    g_dev->SetStreamSource(0, g.vb, 0, sizeof(MeshVertex));
    constexpr UINT kBatch = 300000;   // under every device's MaxPrimitiveCount
    for (UINT first = 0; first < g.tris; first += kBatch) g_dev->DrawPrimitive(D3DPT_TRIANGLELIST, first * 3, std::min(kBatch, g.tris - first));
}

void draw_view(App& a, const Viewport& vp) {
    D3DVIEWPORT9 dv;
    dv.X = DWORD(std::max(vp.x, 0.0f));
    dv.Y = DWORD(std::max(vp.y, 0.0f));
    dv.Width = DWORD(std::max(vp.w, 1.0f));
    dv.Height = DWORD(std::max(vp.h, 1.0f));
    dv.MinZ = 0;
    dv.MaxZ = 1;
    g_dev->SetViewport(&dv);
    g_dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, D3DCOLOR_RGBA(38, 40, 46, 255), 1.0f, 0);
    if (a.loaded) {
        g_dev->SetRenderState(D3DRS_ZENABLE, TRUE);
        g_dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
        g_dev->SetRenderState(D3DRS_LIGHTING, FALSE);
        g_dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        g_dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        g_dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        g_dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
        g_dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
        g_dev->SetTexture(0, nullptr);
        g_dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        g_dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
        g_dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        g_dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
        g_dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        g_dev->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE);
        D3DMATRIX world = to_d3d(Mat4{});
        const Camera cam = view_cam(a);
        D3DMATRIX view = to_d3d(kanimator::view_matrix(cam));
        D3DMATRIX proj = to_d3d(kanimator::projection_matrix(cam, vp.h > 0 ? vp.w / vp.h : 1.0f));
        g_dev->SetTransform(D3DTS_WORLD, &world);
        g_dev->SetTransform(D3DTS_VIEW, &view);
        g_dev->SetTransform(D3DTS_PROJECTION, &proj);
        if (a.terrain_mode) {
            draw_buffer(a.gpu_world);
            draw_buffer(a.gpu_plants);
            g_dev->SetStreamSource(0, nullptr, 0, 0);
            goto drawn;
        }
        draw_buffer(a.gpu_solid);
        draw_buffer(a.gpu_marks);
        // the terrain: blended, tested against the depth, not written to it
        g_dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        g_dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        g_dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        g_dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        draw_buffer(a.gpu_glass);
        g_dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
        g_dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        g_dev->SetStreamSource(0, nullptr, 0, 0);
    }
drawn:
    D3DVIEWPORT9 full = dv;
    full.X = 0;
    full.Y = 0;
    full.Width = DWORD(ImGui::GetIO().DisplaySize.x);
    full.Height = DWORD(ImGui::GetIO().DisplaySize.y);
    g_dev->SetViewport(&full);
}

// Labels, the load error and the hint over the view, drawn by ImGui.
void draw_overlay(App& a, const Viewport& vp) {
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    dl->PushClipRect(ImVec2(vp.x, vp.y), ImVec2(vp.x + vp.w, vp.y + vp.h), true);
    if (!a.loaded) {
        const std::string head = a.path.empty() ? "File > Open (Ctrl+O) a .structure.toml" : "Cannot load " + a.path;
        dl->AddText(ImVec2(vp.x + 16, vp.y + 16), a.path.empty() ? 0xFFC0C0C0 : 0xFF6060FF, head.c_str());
        if (!a.load_error.empty())
            dl->AddText(nullptr, 0, ImVec2(vp.x + 16, vp.y + 40), 0xFF8080FF, a.load_error.c_str(), nullptr, vp.w - 32);
        if (!a.path.empty())
            dl->AddText(ImVec2(vp.x + 16, vp.y + vp.h - 28), 0xFFA0A0A0, "Fix the file: the view comes back when it loads.");
    } else if (a.terrain_mode) {
        if (!a.terrain_error.empty())
            dl->AddText(nullptr, 0, ImVec2(vp.x + 16, vp.y + 16), 0xFF6060FF, a.terrain_error.c_str(), nullptr, vp.w - 32);
        if (a.walking) {
            char buf[160];
            const DrawOrigin o = draw_origin(a.run.world);
            std::snprintf(buf, sizeof buf, "walking at %.0f %.0f %.0f (feet), yaw %.0f: WASD move, Shift run, right drag look, Esc stops",
                          double(o.x) + a.walk_x, double(o.y) + a.walk_y, a.walk_feet, a.walk_yaw);
            dl->AddText(ImVec2(vp.x + 13, vp.y + 11), IM_COL32(0, 0, 0, 220), buf);
            dl->AddText(ImVec2(vp.x + 12, vp.y + 10), 0xFFFFFFFF, buf);
        }
    } else {
        const Viewport local{0, 0, vp.w, vp.h};
        for (const Label& l : a.scene.labels) {
            float px, py;
            if (!kanimator::project(a.cam, local, l.at, px, py)) continue;
            if (px < 0 || py < 0 || px > vp.w || py > vp.h) continue;
            const ImVec2 sz = ImGui::CalcTextSize(l.text.c_str());
            const ImVec2 p(vp.x + px - sz.x * 0.5f, vp.y + py - sz.y);
            const ImU32 col = IM_COL32((l.rgb >> 16) & 0xFF, (l.rgb >> 8) & 0xFF, l.rgb & 0xFF, 255);
            dl->AddText(ImVec2(p.x + 1, p.y + 1), IM_COL32(0, 0, 0, 220), l.text.c_str());
            dl->AddText(p, col, l.text.c_str());
        }
        if (!a.piece_mode && (a.layout.failed || !a.problems.empty()))
            dl->AddText(ImVec2(vp.x + 12, vp.y + 10), 0xFF5050FF, a.layout.failed ? "FAILED layout (not built in the game)" : "INVALID layout");
    }
    dl->PopClipRect();
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Panels

const char* const kDirNames[] = {"+x", "+y", "-x", "-y", "+z", "-z"};

void legend_swatch(uint32_t rgb) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float h = ImGui::GetTextLineHeight();
    ImGui::GetWindowDrawList()->AddRectFilled(p, ImVec2(p.x + h, p.y + h), IM_COL32((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF, 255));
    ImGui::Dummy(ImVec2(h, h));
    ImGui::SameLine();
}

void start_walk(App& a, float x, float y) {
    a.walking = true;
    a.walk_x = x;
    a.walk_y = y;
    a.walk_feet = walk_floor(a.run.world, x, y, std::nanf(""));
    a.walk_yaw = a.cam.yaw_deg;
    a.walk_pitch = 10;
}

// A generator that fixes its own plan can offer others to look at: it reads this variable when run here.
void set_mod_seed(App& a, uint32_t seed) {
    a.mod_seed = seed;
    SetEnvironmentVariableA("KYUBU_PREVIEW_SEED", std::to_string(seed).c_str());
    // the mod reads it once, as it starts: load it again
    a.run.host.reset();
    a.run.host_error.clear();
    build_terrain(a);
}

void draw_terrain_panel(App& a) {
    ImGui::SeparatorText("Ground");
    if (ImGui::Checkbox("real terrain (the mod's own code)", &a.terrain_mode)) {
        a.walking = false;
        a.scene_dirty = a.cells_dirty = true;
        if (a.terrain_mode) {
            build_terrain(a);
            frame_terrain(a);
        }
    }
    if (!a.terrain_mode) return;
    ImGui::SetNextItemWidth(200);
    if (ImGui::Combo("##ground", &a.terrain_ground, "captures (folder)\0made-up flat\0made-up slope\0made-up hills\0")) {
        build_terrain(a);
        frame_terrain(a);
    }
    if (a.terrain_ground == 0) {
        ImGui::SetNextItemWidth(-1);
        if (ImGui::InputTextWithHint("##folder", "folder of .kzone files (Enter)", a.terrain_folder, sizeof a.terrain_folder,
                                     ImGuiInputTextFlags_EnterReturnsTrue)) {
            build_terrain(a);
            frame_terrain(a);
        }
    }
    uint32_t seed = a.mod_seed;
    ImGui::SetNextItemWidth(120);
    if (ImGui::InputScalar("mod seed (0: own)", ImGuiDataType_U32, &seed, nullptr, nullptr, "%u", ImGuiInputTextFlags_EnterReturnsTrue))
        set_mod_seed(a, seed);
    if (ImGui::Button("Next seed (N)")) set_mod_seed(a, a.mod_seed + 1);
    ImGui::SameLine();
    if (ImGui::Button("Previous (Shift+N)") && a.mod_seed) set_mod_seed(a, a.mod_seed - 1);
    if (ImGui::Button("Rebuild")) build_terrain(a);
    ImGui::SameLine();
    ImGui::TextDisabled("%.0f ms", a.run.ms);
    if (a.run.host) ImGui::TextDisabled("mod %s running", a.run.host->mod_id().c_str());
    if (!a.run.host_error.empty()) ImGui::TextColored(ImVec4(1, 0.6f, 0.3f, 1), "%s", a.run.host_error.c_str());
    if (!a.terrain_error.empty()) ImGui::TextColored(ImVec4(1, 0.45f, 0.4f, 1), "%s", a.terrain_error.c_str());
    bool changed = false;
    changed |= ImGui::Checkbox("shaped (off: as the game made it)", &a.wv.shaped);
    changed |= ImGui::Checkbox("tint changed blocks", &a.wv.mark_changed);
    ImGui::SameLine();
    changed |= ImGui::Checkbox("plants", &a.wv.plants);
    if (ImGui::Checkbox("slice (PgUp, PgDn)", &a.slice_on)) changed = true;
    if (a.slice_on) {
        ImGui::SetNextItemWidth(220);
        if (ImGui::DragInt("top z", &a.slice_z, 0.25f)) changed = true;
    }
    if (changed) a.world_dirty = true;
    ImGui::SeparatorText("Instances");
    for (size_t i = 0; i < a.run.instances.size(); ++i) {
        const Instance& in = a.run.instances[i];
        char line[160];
        std::snprintf(line, sizeof line, "%d %d %d%s, %u zone(s)##i%u", in.anchor.x, in.anchor.y, in.z, in.layout.failed ? " FAILED" : "",
                      unsigned(in.zones.size()), unsigned(i));
        if (ImGui::Selectable(line, int(i) == a.instance)) {
            a.instance = int(i);
            a.walking = false;
            if (!in.layout.failed) a.wv.area = instance_view(in);
            a.world_dirty = true;
            frame_terrain(a);
        }
    }
    if (a.run.instances.empty()) ImGui::TextDisabled("none in these zones");
    ImGui::SeparatorText("Walk");
    if (!a.walking) {
        if (ImGui::Button("Walk from the view's centre (W)")) start_walk(a, a.cam.target.x, a.cam.target.y);
    } else if (ImGui::Button("Stop walking (Esc)")) {
        a.walking = false;
    }
    ImGui::SetNextItemWidth(160);
    ImGui::SliderFloat("speed", &a.walk_speed, 2, 60, "%.0f blocks/s");
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("Blocks in their zone's colours. Plants: small boxes in their colour, red when floating or buried. Report in "
                       "the right panel's Terrain tab.");
    ImGui::PopStyleColor();
}

void draw_layout_panel(App& a) {
    draw_terrain_panel(a);
    if (a.terrain_mode) return;
    ImGui::SeparatorText("Seed");
    ImGui::SetNextItemWidth(160);
    if (ImGui::InputScalar("##seed", ImGuiDataType_U64, &a.seed, nullptr, nullptr, "%llu", ImGuiInputTextFlags_EnterReturnsTrue))
        regenerate(a);
    ImGui::SameLine();
    if (ImGui::Button("Next seed (N)")) {
        ++a.seed;
        regenerate(a);
    }
    if (ImGui::Button("Previous")) {
        --a.seed;
        regenerate(a);
    }
    ImGui::SameLine();
    if (ImGui::Button("Regenerate (R)")) regenerate(a);
    int g = int(a.ground);
    ImGui::SetNextItemWidth(160);
    if (ImGui::Combo("terrain stand-in", &g, "flat\0slope\0hills\0")) {
        a.ground = Ground(g);
        regenerate(a);
    }
    ImGui::TextDisabled("rule: %s", sg::terrain_rule_name(a.s.def.terrain.rule));
    ImGui::TextDisabled("anchor column (0, 0); seed = world seed");

    ImGui::SeparatorText("Layout");
    if (a.layout.failed) ImGui::TextColored(ImVec4(1, 0.35f, 0.35f, 1), "failed after %u attempts", a.attempts);
    else if (!a.problems.empty()) ImGui::TextColored(ImVec4(1, 0.5f, 0.3f, 1), "invalid (%u attempts)", a.attempts);
    else ImGui::TextColored(ImVec4(0.45f, 0.9f, 0.5f, 1), "valid, attempt %u", a.attempts);
    for (const std::string& l : a.summary) ImGui::TextWrapped("%s", l.c_str());
    for (const std::string& p : a.problems) ImGui::TextColored(ImVec4(1, 0.45f, 0.4f, 1), "%s", p.c_str());

    ImGui::SeparatorText("View");
    bool changed = false;
    changed |= ImGui::Checkbox("terrain", &a.opt.terrain);
    if (changed) a.cells_dirty = true;
    ImGui::SameLine();
    changed |= ImGui::Checkbox("connectors", &a.opt.connectors);
    ImGui::SameLine();
    changed |= ImGui::Checkbox("props", &a.opt.props);
    changed |= ImGui::Checkbox("carves and fills", &a.opt.carves);
    ImGui::SameLine();
    changed |= ImGui::Checkbox("piece names", &a.opt.piece_labels);
    if (ImGui::Checkbox("colour by tag (T)", &a.opt.colour_by_tag)) changed = true;
    if (a.opt.colour_by_tag) {
        std::vector<std::string> tags;
        for (const sg::PlacedPiece& p : a.layout.pieces) {
            const sg::Piece& piece = a.s.pieces[p.piece];
            const std::string t = piece.tags.empty() ? std::string() : piece.tags[0];
            if (std::find(tags.begin(), tags.end(), t) == tags.end()) tags.push_back(t);
        }
        for (const std::string& t : tags) {
            legend_swatch(tag_colour(t));
            ImGui::TextUnformatted(t.empty() ? "(no tag)" : t.c_str());
        }
    }
    const Box& b = a.layout.bounds;
    if (ImGui::Checkbox("slice (PgUp, PgDn)", &a.slice_on)) changed = true;
    if (a.slice_on && !b.empty()) {
        ImGui::SetNextItemWidth(220);
        if (ImGui::SliderInt("top z", &a.slice_z, b.min.z, b.max.z)) changed = true;
    }
    if (ImGui::Checkbox("cut box (hides what is inside)", &a.cut_on)) changed = true;
    if (a.cut_on) {
        ImGui::SetNextItemWidth(220);
        if (ImGui::DragInt3("min", a.cut, 0.25f)) changed = true;
        ImGui::SetNextItemWidth(220);
        if (ImGui::DragInt3("max", a.cut + 3, 0.25f)) changed = true;
        if (ImGui::Button("Reset the cut")) {
            reset_cut(a);
            changed = true;
        }
    }
    if (changed) a.scene_dirty = true;
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("Connectors: green matched, grey capped, red open. Props: orange object, yellow light, red spawn, blue none.");
    if (a.have_models) ImGui::TextWrapped("Prop models from %s (%u)", a.models.folder.c_str(), unsigned(a.models.paths.size()));
    ImGui::TextWrapped("Keys: N next seed, Shift+N previous, R regenerate, T tags, PgUp/PgDn slice, F frame. Right drag turns, "
                       "middle drag moves, wheel zooms.");
    ImGui::PopStyleColor();
}

void draw_piece_panel(App& a) {
    const sg::Piece& p = a.edit_s.pieces[size_t(a.piece)];
    ImGui::SeparatorText("Piece view");
    ImGui::Text("%s  %d x %d x %d", p.name.c_str(), p.size.x, p.size.y, p.size.z);
    if (ImGui::Button("Back to the layout (Esc)")) {
        if (a.edit_dirty) a.ask_discard = true;
        else exit_piece(a);
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!a.edit_dirty);
    if (ImGui::Button("Save (Ctrl+S)")) save_piece(a);
    ImGui::SameLine();
    if (ImGui::Button("Revert")) enter_piece(a, a.piece);
    ImGui::EndDisabled();
    if (!a.edit_check.empty()) ImGui::TextColored(ImVec4(1, 0.45f, 0.4f, 1), "%s", a.edit_check.c_str());
    else ImGui::TextColored(ImVec4(0.45f, 0.9f, 0.5f, 1), a.edit_dirty ? "edits not saved; the sidecar would load" : "saved");

    ImGui::SeparatorText("Add");
    const std::vector<std::string>& kinds = a.s.def.kinds;
    a.add_kind = std::clamp(a.add_kind, 0, std::max(0, int(kinds.size()) - 1));
    ImGui::Checkbox("add on click", &a.add_on_click);
    ImGui::SetNextItemWidth(140);
    if (!kinds.empty() && ImGui::BeginCombo("kind##add", kinds[size_t(a.add_kind)].c_str())) {
        for (size_t k = 0; k < kinds.size(); ++k)
            if (ImGui::Selectable(kinds[k].c_str(), int(k) == a.add_kind)) a.add_kind = int(k);
        ImGui::EndCombo();
    }
    ImGui::SetNextItemWidth(140);
    ImGui::InputInt("across", &a.add_w);
    ImGui::SetNextItemWidth(140);
    ImGui::InputInt("up", &a.add_h);
    a.add_w = std::clamp(a.add_w, 1, 256);
    a.add_h = std::clamp(a.add_h, 1, 256);
    ImGui::TextDisabled("click a wall face of the piece");

    ImGui::SeparatorText("Connectors");
    for (size_t i = 0; i < a.edit.size(); ++i) {
        const sg::Connector& c = a.edit[i];
        char line[200];
        std::snprintf(line, sizeof line, "%s  %s  %s##c%u", c.name.empty() ? ("#" + std::to_string(i + 1)).c_str() : c.name.c_str(),
                      c.kind.c_str(), sg::dir_name(c.facing), unsigned(i));
        if (ImGui::Selectable(line, int(i) == a.sel)) {
            a.sel = int(i);
            a.scene_dirty = true;
        }
    }
    if (a.sel >= 0 && size_t(a.sel) < a.edit.size()) {
        sg::Connector& c = a.edit[size_t(a.sel)];
        ImGui::SeparatorText("Selected");
        char name[96];
        std::snprintf(name, sizeof name, "%s", c.name.c_str());
        ImGui::SetNextItemWidth(180);
        if (ImGui::InputText("name", name, sizeof name)) {
            c.name = name;
            edited(a);
        }
        ImGui::SetNextItemWidth(180);
        if (ImGui::BeginCombo("kind", c.kind.c_str())) {
            for (const std::string& k : kinds)
                if (ImGui::Selectable(k.c_str(), k == c.kind)) {
                    c.kind = k;
                    edited(a);
                }
            ImGui::EndCombo();
        }
        int f = int(c.facing);
        ImGui::SetNextItemWidth(180);
        if (ImGui::Combo("facing (turn)", &f, kDirNames, 6)) {
            turn_to(c, Dir(f), p.size);
            edited(a);
        }
        int lo[3] = {c.cells.min.x, c.cells.min.y, c.cells.min.z};
        Vec3i ext = c.cells.size();
        int sz[3] = {ext.x, ext.y, ext.z};
        ImGui::SetNextItemWidth(180);
        const bool mv = ImGui::InputInt3("at", lo);
        ImGui::SetNextItemWidth(180);
        const bool rs = ImGui::InputInt3("size", sz);
        if (mv || rs) {
            c.cells = {{lo[0], lo[1], lo[2]}, {lo[0] + sz[0], lo[1] + sz[1], lo[2] + sz[2]}};
            seat(c, p.size);
            edited(a);
        }
        ImGui::TextDisabled("arrow keys move it across its face");
        if (ImGui::Button("Delete (Del)")) {
            a.edit.erase(a.edit.begin() + a.sel);
            a.sel = std::min(a.sel, int(a.edit.size()) - 1);
            edited(a);
        }
    }
}

void draw_left(App& a, float top, float height) {
    ImGui::SetNextWindowPos(ImVec2(0, top));
    ImGui::SetNextWindowSize(ImVec2(kLeftW, height));
    ImGui::Begin("##left", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                        ImGuiWindowFlags_NoBringToFrontOnFocus);
    if (!a.path.empty()) ImGui::TextWrapped("%s", file_name(a.path).c_str());
    if (a.loaded) {
        if (a.piece_mode) draw_piece_panel(a);
        else draw_layout_panel(a);
    } else {
        ImGui::TextDisabled(a.path.empty() ? "no structure open" : "not loaded (see the view)");
    }
    ImGui::End();
}

void draw_right(App& a, float x, float top, float height) {
    ImGui::SetNextWindowPos(ImVec2(x, top));
    ImGui::SetNextWindowSize(ImVec2(kRightW, height));
    ImGui::Begin("##right", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                         ImGuiWindowFlags_NoBringToFrontOnFocus);
    if (a.loaded && ImGui::BeginTabBar("tabs")) {
        if (ImGui::BeginTabItem("Placed")) {
            ImGui::TextDisabled("index, piece, depth, turn, position");
            ImGui::TextDisabled("click (here or in the view) to focus; F frames it");
            for (size_t i = 0; i < a.layout.pieces.size(); ++i) {
                const sg::PlacedPiece& p = a.layout.pieces[i];
                const sg::Piece& piece = a.s.pieces[p.piece];
                char line[200];
                std::snprintf(line, sizeof line, "%2u %-11s d%d r%u %d,%d,%d##p%u", unsigned(i), piece.name.c_str(),
                              i < a.depth.size() ? a.depth[i] : -1, unsigned(p.rot), p.pos.x, p.pos.y, p.pos.z, unsigned(i));
                if (ImGui::Selectable(line, int(i) == a.opt.focus)) {
                    a.opt.focus = int(i) == a.opt.focus ? -1 : int(i);
                    a.scene_dirty = true;
                    frame_focus(a);
                }
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Grower's log")) {
            ImGui::BeginChild("log", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
            for (const std::string& l : a.log.lines) {
                const bool bad = l.rfind("invalid", 0) == 0 || l.find("left open") != std::string::npos || l.rfind("failed", 0) == 0;
                const bool head = l.rfind("attempt", 0) == 0;
                if (bad) ImGui::TextColored(ImVec4(1, 0.45f, 0.4f, 1), "%s", l.c_str());
                else if (head) ImGui::TextColored(ImVec4(0.6f, 0.8f, 1, 1), "%s", l.c_str());
                else ImGui::TextUnformatted(l.c_str());
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        if (a.terrain_mode && ImGui::BeginTabItem("Terrain")) {
            ImGui::BeginChild("report", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
            for (const std::string& l : a.report) {
                if (l.rfind("refused", 0) == 0) ImGui::TextColored(ImVec4(1, 0.6f, 0.3f, 1), "%s", l.c_str());
                else if (l.rfind("mod log", 0) == 0) ImGui::TextDisabled("%s", l.c_str());
                else ImGui::TextUnformatted(l.c_str());
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Piece set")) {
            ImGui::TextDisabled("Edit opens the piece view");
            for (size_t i = 0; i < a.s.pieces.size(); ++i) {
                const sg::Piece& p = a.s.pieces[i];
                ImGui::PushID(int(i));
                if (ImGui::SmallButton("Edit")) {
                    if (a.piece_mode && a.edit_dirty) a.status = "Save or revert the piece first";
                    else enter_piece(a, int(i));
                }
                ImGui::SameLine();
                std::string tags;
                for (const std::string& t : p.tags) tags += (tags.empty() ? "" : ",") + t;
                ImGui::Text("%-12s %2dx%2dx%2d w%u %s", p.name.c_str(), p.size.x, p.size.y, p.size.z, a.s.weight[i], tags.c_str());
                ImGui::PopID();
            }
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

void draw_status(App& a, float y, float w) {
    ImGui::SetNextWindowPos(ImVec2(0, y));
    ImGui::SetNextWindowSize(ImVec2(w, kStatusH));
    ImGui::Begin("##status", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::TextUnformatted(a.status.c_str());
    if (a.reloads) {
        ImGui::SameLine(w - 140);
        ImGui::TextDisabled("reloads: %d", a.reloads);
    }
    ImGui::End();
}

void draw_menus(App& a) {
    if (!ImGui::BeginMainMenuBar()) return;
    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("Open...", "Ctrl+O")) a.pending = Pending::Open;
        if (ImGui::MenuItem("Reload", nullptr, false, !a.path.empty())) load(a, a.path, true);
        if (ImGui::MenuItem("Save picture...", nullptr, false, a.loaded)) a.pending = Pending::SavePicture;
        ImGui::Separator();
        if (ImGui::MenuItem("Quit")) g_close_requested = true;
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View")) {
        const auto preset = [&](const char* name, float yaw, float pitch) {
            if (ImGui::MenuItem(name)) {
                a.cam.yaw_deg = yaw;
                a.cam.pitch_deg = pitch;
            }
        };
        preset("Top", 0, 89);
        preset("Front (+y)", 0, 10);
        preset("Back (-y)", 180, 10);
        preset("Right (+x)", 90, 10);
        preset("Left (-x)", -90, 10);
        preset("Corner", 35, 35);
        ImGui::Separator();
        if (ImGui::MenuItem("Frame all", "F")) frame_view(a);
        ImGui::EndMenu();
    }
    ImGui::EndMainMenuBar();
}

void draw_modals(App& a) {
    if (a.ask_discard) {
        ImGui::OpenPopup("Unsaved connectors");
        a.ask_discard = false;
    }
    if (ImGui::BeginPopupModal("Unsaved connectors", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("The connectors of this piece have changes that are not saved.");
        if (ImGui::Button("Save")) {
            save_piece(a);
            if (!a.edit_dirty) exit_piece(a);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Discard")) {
            exit_piece(a);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Input in the view

bool alt_held() { return (GetKeyState(VK_MENU) & 0x8000) != 0; }

// `at`: the pointer in the window's pixels, as ray_through_pixel takes them.
void click_in_view(App& a, const Viewport& vp, ImVec2 at) {
    const Ray r = kanimator::ray_through_pixel(a.cam, vp, at.x, at.y);
    SceneOptions o = a.opt;
    o.slice_z = a.slice_on && !a.piece_mode ? a.slice_z : INT32_MAX;
    o.cut = a.cut_on && !a.piece_mode;
    o.cut_box = {{a.cut[0], a.cut[1], a.cut[2]}, {a.cut[3], a.cut[4], a.cut[5]}};
    const Pick pk = pick_cell(a.cells, o, r.origin, r.dir);
    if (a.piece_mode) {
        if (!pk.hit) return;
        const sg::Piece& p = a.edit_s.pieces[size_t(a.piece)];
        if (a.add_on_click) {
            const std::vector<std::string>& kinds = a.s.def.kinds;
            if (kinds.empty()) return;
            sg::Connector c;
            std::string err;
            if (!connector_on_face(p, pk.cell, pk.face, a.add_w, a.add_h, kinds[size_t(a.add_kind)], &c, &err)) {
                a.status = err;
                return;
            }
            a.edit.push_back(c);
            a.sel = int(a.edit.size()) - 1;
            edited(a);
            a.status = std::string("Added a ") + c.kind + " connector facing " + sg::dir_name(c.facing) + " (not saved)";
            return;
        }
        for (size_t i = 0; i < a.edit.size(); ++i)
            if (a.edit[i].cells.contains(pk.cell)) {
                a.sel = int(i);
                a.scene_dirty = true;
                return;
            }
        a.status = "No connector there; turn on Add on click to put one";
        return;
    }
    if (pk.hit && pk.kind == CellKind::Piece && pk.owner >= 0) {
        a.opt.focus = pk.owner;
        a.scene_dirty = true;
        const sg::PlacedPiece& p = a.layout.pieces[size_t(pk.owner)];
        a.status = "Piece " + std::to_string(pk.owner) + ": " + a.s.pieces[p.piece].name + " at (" + std::to_string(p.pos.x) + ", " +
                   std::to_string(p.pos.y) + ", " + std::to_string(p.pos.z) + "), turn " + std::to_string(p.rot) + ", depth " +
                   std::to_string(size_t(pk.owner) < a.depth.size() ? a.depth[size_t(pk.owner)] : -1);
    } else {
        a.opt.focus = -1;
        a.scene_dirty = true;
    }
}

void handle_view(App& a, const Viewport& vp) {
    ImGuiIO& io = ImGui::GetIO();
    const bool inside = io.MousePos.x >= vp.x && io.MousePos.y >= vp.y && io.MousePos.x < vp.x + vp.w && io.MousePos.y < vp.y + vp.h;
    const bool free_pointer = inside && !io.WantCaptureMouse;
    if (a.orbit_button < 0 && free_pointer && !a.clicking) {
        if (ImGui::IsMouseClicked(1)) a.orbit_button = 1;
        else if (ImGui::IsMouseClicked(2)) a.orbit_button = 2;
        else if (ImGui::IsMouseClicked(0) && alt_held()) a.orbit_button = 0;
        a.orbit_first = a.orbit_button >= 0;
    }
    if (a.orbit_button >= 0) {
        if (a.orbit_first) {
            a.orbit_first = false;
        } else if (ImGui::IsMouseDown(a.orbit_button)) {
            const bool pan = a.orbit_button == 2 || (a.orbit_button == 1 && io.KeyShift);
            if (a.walking) {
                a.walk_yaw += io.MouseDelta.x * 0.3f;
                a.walk_pitch = std::clamp(a.walk_pitch + io.MouseDelta.y * 0.3f, -85.0f, 85.0f);
            } else if (pan) {
                a.cam.pan(io.MouseDelta.x, io.MouseDelta.y, vp.h);
            } else {
                a.cam.orbit(io.MouseDelta.x, io.MouseDelta.y);
            }
        } else {
            a.orbit_button = -1;
        }
    }
    if (free_pointer && io.MouseWheel != 0 && !a.walking) a.cam.zoom(io.MouseWheel);
    if (a.terrain_mode) return;   // no picking on terrain
    // a left click (no drag) picks
    if (a.orbit_button < 0 && free_pointer && !a.clicking && ImGui::IsMouseClicked(0) && a.loaded) {
        a.clicking = true;
        a.click_at = io.MousePos;
    }
    if (a.clicking && !ImGui::IsMouseDown(0)) {
        a.clicking = false;
        const float dx = io.MousePos.x - a.click_at.x, dy = io.MousePos.y - a.click_at.y;
        if (dx * dx + dy * dy <= kClickSlopPx * kClickSlopPx)
            click_in_view(a, vp, a.click_at);
    }
}

void move_selected(App& a, int du, int dv) {
    if (!a.piece_mode || a.sel < 0 || size_t(a.sel) >= a.edit.size()) return;
    sg::Connector& c = a.edit[size_t(a.sel)];
    int u, v;
    face_axes(c.facing, &u, &v);
    Vec3i lo = c.cells.min;
    const Vec3i ext = c.cells.size();
    at(lo, u) += du;
    at(lo, v) += dv;
    c.cells = {lo, lo + ext};
    seat(c, a.edit_s.pieces[size_t(a.piece)].size);
    edited(a);
}

void handle_keys(App& a) {
    ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput || ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) return;
    if (io.KeyCtrl) {
        if (ImGui::IsKeyPressed(ImGuiKey_O, false)) a.pending = Pending::Open;
        if (ImGui::IsKeyPressed(ImGuiKey_S, false) && a.piece_mode && a.edit_dirty) save_piece(a);
        return;
    }
    if (!a.loaded) return;
    if (a.terrain_mode && !a.piece_mode) {
        if (a.walking) {
            if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) a.walking = false;
            const float yaw = a.walk_yaw * 3.14159265f / 180.0f;
            const float fx = -std::sin(yaw), fy = -std::cos(yaw);   // ahead, on the ground
            float mx = 0, my = 0;
            if (ImGui::IsKeyDown(ImGuiKey_W)) mx += fx, my += fy;
            if (ImGui::IsKeyDown(ImGuiKey_S)) mx -= fx, my -= fy;
            if (ImGui::IsKeyDown(ImGuiKey_A)) mx += fy, my -= fx;
            if (ImGui::IsKeyDown(ImGuiKey_D)) mx -= fy, my += fx;
            const float len = std::sqrt(mx * mx + my * my);
            if (len > 0) {
                const float step = a.walk_speed * (io.KeyShift ? 3.0f : 1.0f) * std::min(io.DeltaTime, 0.1f) / len;
                const float nx = a.walk_x + mx * step, ny = a.walk_y + my * step;
                const float feet = walk_floor(a.run.world, nx, ny, a.walk_feet);
                // a wall more than a step high stops the walker
                CapturedBlock b;
                const DrawOrigin o = draw_origin(a.run.world);
                const bool blocked = a.run.world.block(int32_t(std::floor(nx)) + o.x, int32_t(std::floor(ny)) + o.y,
                                                       int32_t(std::floor(a.walk_feet + 1.6f)), &b) &&
                                     solid_kind(b);
                if (!blocked) {
                    a.walk_x = nx;
                    a.walk_y = ny;
                    a.walk_feet = feet;
                }
            }
        } else if (ImGui::IsKeyPressed(ImGuiKey_W, false)) {
            start_walk(a, a.cam.target.x, a.cam.target.y);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_F, false) && !a.walking) frame_terrain(a);
        if (ImGui::IsKeyPressed(ImGuiKey_R, false)) build_terrain(a);
        if (ImGui::IsKeyPressed(ImGuiKey_PageDown) || ImGui::IsKeyPressed(ImGuiKey_PageUp)) {
            if (!a.slice_on) {
                a.slice_on = true;
                a.slice_z = int(a.walking ? a.walk_feet + 4 : a.cam.target.z);
            }
            a.slice_z += ImGui::IsKeyPressed(ImGuiKey_PageUp) ? 1 : -1;
            a.world_dirty = true;
        }
        return;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_F, false)) {
        if (!a.piece_mode && a.opt.focus >= 0) frame_focus(a);
        else frame_view(a);
    }
    if (a.piece_mode) {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            if (a.add_on_click) a.add_on_click = false;
            else if (a.edit_dirty) a.ask_discard = true;
            else exit_piece(a);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) && a.sel >= 0 && size_t(a.sel) < a.edit.size()) {
            a.edit.erase(a.edit.begin() + a.sel);
            a.sel = std::min(a.sel, int(a.edit.size()) - 1);
            edited(a);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) move_selected(a, -1, 0);
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) move_selected(a, 1, 0);
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) move_selected(a, 0, -1);
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) move_selected(a, 0, 1);
        return;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_N, false)) {
        if (a.terrain_mode) {
            if (!io.KeyShift) set_mod_seed(a, a.mod_seed + 1);
            else if (a.mod_seed) set_mod_seed(a, a.mod_seed - 1);
            return;
        }
        io.KeyShift ? --a.seed : ++a.seed;
        regenerate(a);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_R, false)) regenerate(a);
    if (ImGui::IsKeyPressed(ImGuiKey_T, false)) {
        a.opt.colour_by_tag = !a.opt.colour_by_tag;
        a.scene_dirty = true;
    }
    const Box& b = a.layout.bounds;
    if (!b.empty() && (ImGui::IsKeyPressed(ImGuiKey_PageDown) || ImGui::IsKeyPressed(ImGuiKey_PageUp))) {
        if (!a.slice_on) {
            a.slice_on = true;
            a.slice_z = b.max.z;
        }
        a.slice_z = std::clamp(a.slice_z + (ImGui::IsKeyPressed(ImGuiKey_PageUp) ? 1 : -1), b.min.z, b.max.z);
        a.scene_dirty = true;
    }
}

void save_picture(App& a, HWND hwnd, const Viewport& vp) {
    const std::string out = pick_path(hwnd, true);
    if (out.empty()) return;
    const std::string header = a.piece_mode ? a.s.def.id + " - piece " + a.s.pieces[size_t(a.piece)].name
                                            : a.s.def.id + " - seed " + std::to_string(a.seed) + " - ground " + ground_name(a.ground);
    const int w = std::max(64, int(vp.w)), h = std::max(64, int(vp.h));
    Scene terrain_scene;
    if (a.terrain_mode) {
        WorldView v = a.wv;
        v.slice_z = a.slice_on ? a.slice_z : INT32_MAX;
        terrain_scene.solid = mesh_world(a.run.world, v);
        terrain_scene.marks = mesh_plants(a.run.world, v);
    }
    const anim_capture::Image im = render_scene(a.terrain_mode ? terrain_scene : a.scene, view_cam(a), w, h,
                                                a.terrain_mode ? header + " - " + a.run.world.source : header);
    const std::vector<uint8_t> png = anim_capture::encode_png(im);
    std::string err;
    if (png.empty() || !write_replacing(out, std::string(png.begin(), png.end()), err)) a.status = "Picture not saved: " + err;
    else a.status = "Saved " + out;
}

void set_title(HWND hwnd, const App& a) {
    std::string t = "Kyubu Structures";
    if (!a.path.empty()) t += " - " + file_name(a.path);
    if (a.piece_mode) t += " - piece " + a.s.pieces[size_t(a.piece)].name + (a.edit_dirty ? " *" : "");
    static std::string last;
    if (t == last) return;
    last = t;
    SetWindowTextW(hwnd, wide(t).c_str());
}

}  // namespace

int run_app(const AppOptions& options) {
    App a;
    a.seed = options.seed;
    a.ground = options.ground;
    a.cam.yaw_deg = 35;
    a.cam.pitch_deg = 35;

    ImGui_ImplWin32_EnableDpiAwareness();
    WNDCLASSEXW wc = {sizeof(wc), CS_CLASSDC, wnd_proc, 0, 0, GetModuleHandleW(nullptr), nullptr, LoadCursorW(nullptr, IDC_ARROW),
                      nullptr, nullptr, L"KyubuStructures", nullptr};
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowW(wc.lpszClassName, L"Kyubu Structures", WS_OVERLAPPEDWINDOW, 80, 60, 1500, 900, nullptr, nullptr,
                              wc.hInstance, nullptr);
    if (!hwnd || !create_device(hwnd)) {
        destroy_device();
        MessageBoxW(nullptr, L"kyubu-structures could not create its window or its Direct3D 9 device.", L"Kyubu Structures",
                    MB_OK | MB_ICONERROR);
        if (hwnd) DestroyWindow(hwnd);
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return 1;
    }
    ShowWindow(hwnd, SW_SHOWDEFAULT);
    UpdateWindow(hwnd);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::StyleColorsDark();
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX9_Init(g_dev);

    if (!options.models_dir.empty()) {
        std::string err;
        a.have_models = a.models.scan(options.models_dir, &err);
        if (!a.have_models) a.status = err;
    }
    if (options.has_terrain) {
        a.terrain_mode = true;
        a.run.source = options.terrain;
        a.terrain_ground = options.terrain.folder.empty() ? 1 + int(options.terrain.ground) : 0;
        std::snprintf(a.terrain_folder, sizeof a.terrain_folder, "%s", options.terrain.folder.c_str());
    }
    if (!options.path.empty()) load(a, options.path, false);
    if (a.terrain_mode && a.loaded) frame_terrain(a);
    else a.status = "File > Open (Ctrl+O) a .structure.toml";

    Viewport vp;
    bool done = false;
    while (!done) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) done = true;
        }
        if (done) break;
        if (g_close_requested) {   // before the device-lost wait, so a minimized window still closes
            g_close_requested = false;
            if (a.piece_mode && a.edit_dirty) a.ask_discard = true;
            else break;
        }
        if (g_device_lost) {
            const HRESULT hr = g_dev->TestCooperativeLevel();
            if (hr == D3DERR_DEVICELOST) { Sleep(10); continue; }
            if (hr == D3DERR_DEVICENOTRESET) reset_device();
            g_device_lost = false;
        }
        if (g_resize_w != 0 && g_resize_h != 0) {
            g_pp.BackBufferWidth = g_resize_w;
            g_pp.BackBufferHeight = g_resize_h;
            g_resize_w = g_resize_h = 0;
            reset_device();
        }
        if (a.pending != Pending::None) {   // dialogs run outside a frame
            const Pending p = a.pending;
            a.pending = Pending::None;
            if (p == Pending::Open) {
                const std::string path = pick_path(hwnd, false);
                if (!path.empty()) {
                    if (a.piece_mode) exit_piece(a);
                    load(a, path, false);
                }
            } else if (p == Pending::SavePicture) {
                save_picture(a, hwnd, vp);
            }
            continue;
        }

        poll_files(a);
        sync_scene(a);
        set_title(hwnd, a);

        ImGui_ImplDX9_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        const ImVec2 display = ImGui::GetIO().DisplaySize;
        const float top = ImGui::GetFrameHeight();
        vp.x = kLeftW;
        vp.y = top;
        vp.w = std::max(display.x - kLeftW - kRightW, 1.0f);
        vp.h = std::max(display.y - top - kStatusH, 1.0f);

        draw_menus(a);
        draw_left(a, top, vp.h);
        draw_right(a, display.x - kRightW, top, vp.h);
        draw_status(a, display.y - kStatusH, display.x);
        draw_modals(a);
        handle_view(a, vp);
        handle_keys(a);
        sync_scene(a);   // the changes of this frame show in it
        draw_overlay(a, vp);
        ImGui::EndFrame();

        g_dev->SetRenderState(D3DRS_ZENABLE, FALSE);
        g_dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        g_dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
        g_dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, D3DCOLOR_RGBA(30, 31, 36, 255), 1.0f, 0);
        if (g_dev->BeginScene() >= 0) {
            draw_view(a, vp);
            ImGui::Render();
            ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());
            g_dev->EndScene();
        }
        if (g_dev->Present(nullptr, nullptr, nullptr, nullptr) == D3DERR_DEVICELOST) g_device_lost = true;
    }

    release_all(a);
    ImGui_ImplDX9_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    destroy_device();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return 0;
}

}  // namespace kstructures
