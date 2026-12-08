// kyubu-structures: the structure preview tool (docs/dev-tools.md, "kyubu-structures, the structure preview").
//   kyubu-structures [file.structure.toml] [--models <folder>] [--seed N] [--ground flat|slope|hills]
//   kyubu-structures <file> --check <n> [--seed N] [--ground ...]
//   kyubu-structures <file> --shot <png> [--seed N] [--ground ...] [--piece <name>] [--slice Z] [--cut x0,y0,z0,x1,y1,z1]
//                    [--tags] [--names] [--no-terrain] [--no-carves] [--yaw D] [--pitch D] [--size WxH] [--models <folder>]
//   kyubu-structures <file> --terrain <captures folder|flat|slope|hills> [--mod <dll> | --no-mod] [--report] [--compare]
//                    [--shot <png> [--walk x,y,yaw,pitch] [--raw] [--no-plants] [--changed] [--instance n] [--area x0,y0,x1,y1]]
//                    [--anchor x,y]   one instance at that column of the world, whatever its placement says
//   kyubu-structures --version
// Exit codes: 0 done (every layout valid for --check), 1 an invalid layout in --check, 2 a usage or load error.
#include <windows.h>

#include <shellapi.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

#include "app.h"
#include "capworld.h"
#include "check.h"
#include "preview.h"
#include "scene.h"
#include "shot.h"
#include "structgen/structure.h"
#include "structgen/terrain.h"

#ifndef KYUBU_STRUCTURES_VERSION
#define KYUBU_STRUCTURES_VERSION "0"
#endif

namespace {

using namespace kstructures;

void use_parent_console() {
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (out != nullptr && out != INVALID_HANDLE_VALUE) return;
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        std::freopen("CONOUT$", "w", stdout);
        std::freopen("CONOUT$", "w", stderr);
    }
}

std::string arg_utf8(const wchar_t* w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return std::string();
    std::string out(size_t(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out.data(), n, nullptr, nullptr);
    return out;
}

const char kUsage[] =
    "usage: kyubu-structures [file.structure.toml] [--models <folder>] [--seed N] [--ground flat|slope|hills]\n"
    "       kyubu-structures <file> --check <n> [--seed N] [--ground ...]\n"
    "       kyubu-structures <file> --shot <png> [--seed N] [--ground ...] [--piece <name>] [--slice Z]\n"
    "                        [--cut x0,y0,z0,x1,y1,z1] [--tags] [--names] [--no-terrain] [--no-carves]\n"
    "                        [--yaw D] [--pitch D] [--size WxH] [--models <folder>]\n"
    "       kyubu-structures <file> --terrain <captures folder|flat|slope|hills> [--mod <dll> | --no-mod] [--report]\n"
    "                        [--compare] [--shot <png> [--walk x,y,yaw,pitch] [--raw] [--no-plants] [--changed]\n"
    "                        [--instance n] [--area x0,y0,x1,y1]] [--anchor x,y]\n"
    "       kyubu-structures --version\n";

int usage(const std::string& why) {
    use_parent_console();
    if (!why.empty()) std::fprintf(stderr, "kyubu-structures: %s\n", why.c_str());
    std::fprintf(stderr, "%s", kUsage);
    return kExitError;
}

bool parse_u64(const std::string& s, uint64_t* out) {
    if (s.empty()) return false;
    char* end = nullptr;
    *out = std::strtoull(s.c_str(), &end, 10);
    return end && *end == 0;
}

bool parse_int(const std::string& s, int32_t* out) {
    if (s.empty()) return false;
    char* end = nullptr;
    const long v = std::strtol(s.c_str(), &end, 10);
    *out = int32_t(v);
    return end && *end == 0;
}

bool parse_float(const std::string& s, float* out) {
    if (s.empty()) return false;
    char* end = nullptr;
    *out = std::strtof(s.c_str(), &end);
    return end && *end == 0;
}

struct ShotArgs {
    std::string out;
    std::string piece;
    SceneOptions scene;
    float yaw = 35, pitch = 35;
    int w = 1280, h = 800;
};

int do_shot(const sg::Structure& s, const AppOptions& opt, const ShotArgs& a) {
    sg::Layout l;
    Cells cells;
    SceneOptions so = a.scene;
    std::string header;
    if (!a.piece.empty()) {
        const int p = s.find_piece(a.piece);
        if (p < 0) {
            std::fprintf(stderr, "kyubu-structures: %s has no piece '%s'\n", s.def.file.c_str(), a.piece.c_str());
            return kExitError;
        }
        l = piece_layout(s, uint32_t(p));
        cells = stamp(s, l, sg::GroundFn(), 0);
        so.piece_view = true;
        so.terrain = false;
        header = s.def.id + " - piece " + a.piece + " - " + std::to_string(s.pieces[size_t(p)].connectors.size()) + " connectors";
    } else {
        const sg::GroundFn g = ground_fn(opt.ground);
        uint32_t attempts = 0;
        l = sg::generate(s, opt.seed, 0, 0, g, nullptr, nullptr, &attempts);
        cells = stamp(s, l, so.terrain ? g : sg::GroundFn());
        const bool valid = !l.failed && sg::validate_layout(s, l).empty();
        header = s.def.id + " - seed " + std::to_string(opt.seed) + " - ground " + ground_name(opt.ground) + " - " +
                 sg::terrain_rule_name(s.def.terrain.rule) + " - " + std::to_string(l.pieces.size()) + " pieces - " +
                 (valid ? "valid" : l.failed ? "failed" : "invalid");
    }
    PropModels models;
    PropModels* mp = nullptr;
    if (!opt.models_dir.empty()) {
        std::string err;
        if (!models.scan(opt.models_dir, &err)) {
            std::fprintf(stderr, "kyubu-structures: %s\n", err.c_str());
            return kExitError;
        }
        mp = &models;
    }
    const Scene sc = build_scene(s, l, cells, so, mp);
    // the whole drawn block when there is terrain, so the camera is never under the ground; else the layout
    sg::Box frame = so.piece_view || !cells.ground.empty() ? sc.shown : l.bounds;
    if (frame.empty()) frame = sc.shown;
    const kanimator::Camera cam = shot_camera(frame, a.yaw, a.pitch);
    const anim_capture::Image im = render_scene(sc, cam, a.w, a.h, header);
    const std::vector<uint8_t> png = anim_capture::encode_png(im);
    std::ofstream f(a.out, std::ios::binary);
    if (png.empty() || !f.write(reinterpret_cast<const char*>(png.data()), std::streamsize(png.size()))) {
        std::fprintf(stderr, "kyubu-structures: cannot write %s\n", a.out.c_str());
        return kExitError;
    }
    std::printf("%s: %s\n", a.out.c_str(), header.c_str());
    return 0;
}

struct TerrainArgs {
    bool on = false;
    TerrainSource src;
    bool report = false, compare = false;
    bool walk = false;
    float walk_v[4] = {0, 0, 0, 0};   // x, y, yaw, pitch
    bool raw = false, plants = true, marks = false;
    bool area = false;
    int64_t area_v[4] = {0, 0, 0, 0};
    int32_t instance = -1;   // the instance viewed (its index in the report)
};

// --terrain: the structure built on a world, reported, compared with what the game built, pictured.
int do_terrain(const sg::Structure& s, const AppOptions& opt, const TerrainArgs& t, const ShotArgs* shot) {
    TerrainRun run;
    run.source = t.src;
    std::string err;
    if (!run_terrain(s, opt.path, &run, &err)) {
        std::fprintf(stderr, "kyubu-structures: %s\n", err.c_str());
        return kExitError;
    }
    if (t.instance >= 0) {
        if (size_t(t.instance) >= run.instances.size()) {
            std::fprintf(stderr, "kyubu-structures: --instance %d: there are %u\n", t.instance, unsigned(run.instances.size()));
            return kExitError;
        }
        run.view = instance_view(run.instances[size_t(t.instance)]);
    }
    if (t.area) run.view = {t.area_v[0], t.area_v[1], t.area_v[2] + 1, t.area_v[3] + 1};
    if (t.report || !shot)
        for (const std::string& l : terrain_report(run, s)) std::printf("%s\n", l.c_str());
    int code = 0;
    if (t.compare) {
        if (t.src.folder.empty()) {
            std::fprintf(stderr, "kyubu-structures: --compare needs a captures folder\n");
            return kExitError;
        }
        const auto built = load_built(t.src.folder, &err);
        if (built.empty()) {
            std::fprintf(stderr, "kyubu-structures: %s holds no .built.kzone capture%s\n", t.src.folder.c_str(),
                         err.empty() ? "" : (": " + err).c_str());
            return kExitError;
        }
        // the zones this build reached that the game built too
        std::vector<World::Key> zones;
        for (const Instance& in : run.instances)
            for (const BuiltZone& z : in.zones)
                if (built.count({z.zx, z.zy}) && std::find(zones.begin(), zones.end(), World::Key{z.zx, z.zy}) == zones.end())
                    zones.push_back({z.zx, z.zy});
        std::vector<std::string> lines;
        uint64_t colour = 0;
        const uint64_t n = compare_zones(run.world.zones, built, &lines, 20, &colour, &zones);
        std::printf("compare: %u zone(s) built here and in the game: %llu block(s) differ in shape or type, %llu in colour alone%s\n",
                    unsigned(zones.size()), (unsigned long long)(n - colour), (unsigned long long)colour, n ? " (first ones: here vs game)" : "");
        for (const std::string& l : lines) std::printf("  %s\n", l.c_str());
        if (n - colour) code = 1;
    }
    if (shot) {
        WorldView v;
        v.area = run.view;
        v.shaped = !t.raw;
        v.slice_z = shot->scene.slice_z;
        v.mark_changed = t.marks;
        v.plants = t.plants;
        Scene sc;
        const auto t0 = std::chrono::steady_clock::now();
        sc.solid = mesh_world(run.world, v);
        sc.marks = mesh_plants(run.world, v);
        const double mesh_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        kanimator::Camera cam;
        std::string where;
        if (t.walk) {
            const DrawOrigin o = draw_origin(run.world);   // --walk takes world blocks; the drawing counts from the origin
            const float lx = float(double(t.walk_v[0]) - o.x), ly = float(double(t.walk_v[1]) - o.y);
            const float feet = walk_floor(run.world, lx, ly, std::nanf(""));
            cam = walk_camera({lx, ly, feet + kEyeHeight}, t.walk_v[2], t.walk_v[3]);
            char buf[96];
            std::snprintf(buf, sizeof buf, " - walk %.0f %.0f %.0f, yaw %.0f pitch %.0f", t.walk_v[0], t.walk_v[1], feet, t.walk_v[2],
                          t.walk_v[3]);
            where = buf;
        } else {
            cam = shot_camera(view_box(run.world, run.view), shot->yaw, shot->pitch);
        }
        const std::string header = s.def.id + " - " + run.world.source + (t.raw ? " - raw" : "") + " - " +
                                   "instances " + std::to_string(run.instances.size()) + where;
        const anim_capture::Image im = render_scene(sc, cam, shot->w, shot->h, header);
        const std::vector<uint8_t> png = anim_capture::encode_png(im);
        std::ofstream f(shot->out, std::ios::binary);
        if (png.empty() || !f.write(reinterpret_cast<const char*>(png.data()), std::streamsize(png.size()))) {
            std::fprintf(stderr, "kyubu-structures: cannot write %s\n", shot->out.c_str());
            return kExitError;
        }
        std::printf("%s: %s (meshed in %.0f ms: %u triangles)\n", shot->out.c_str(), header.c_str(), mesh_ms,
                    unsigned(sc.solid.triangle_count() + sc.marks.triangle_count()));
    }
    return code;
}

}  // namespace

int main() {
    int argc = 0;
    wchar_t** wargv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) args.push_back(arg_utf8(wargv[i]));
    LocalFree(wargv);

    AppOptions opt;
    ShotArgs shot;
    TerrainArgs terr;
    uint32_t check = 0;
    bool want_check = false, want_shot = false;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& a = args[i];
        const bool has_next = i + 1 < args.size();
        const std::string next = has_next ? args[i + 1] : std::string();
        if (a == "--version") {
            use_parent_console();
            std::printf("kyubu-structures %s\n", KYUBU_STRUCTURES_VERSION);
            return 0;
        }
        if (a == "--models" && has_next) {
            opt.models_dir = next;
            ++i;
        } else if (a == "--seed" && has_next) {
            if (!parse_u64(next, &opt.seed)) return usage("--seed needs a whole number");
            ++i;
        } else if (a == "--ground" && has_next) {
            if (!ground_from_name(next, &opt.ground)) return usage("--ground is flat, slope or hills");
            ++i;
        } else if (a == "--check" && has_next) {
            uint64_t n = 0;
            if (!parse_u64(next, &n) || n == 0 || n > 1000000) return usage("--check needs a count from 1 to 1000000");
            check = uint32_t(n);
            want_check = true;
            ++i;
        } else if (a == "--shot" && has_next) {
            shot.out = next;
            want_shot = true;
            ++i;
        } else if (a == "--piece" && has_next) {
            shot.piece = next;
            ++i;
        } else if (a == "--slice" && has_next) {
            if (!parse_int(next, &shot.scene.slice_z)) return usage("--slice needs a z");
            ++i;
        } else if (a == "--cut" && has_next) {
            int v[6];
            if (std::sscanf(next.c_str(), "%d,%d,%d,%d,%d,%d", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6)
                return usage("--cut needs x0,y0,z0,x1,y1,z1");
            shot.scene.cut = true;
            shot.scene.cut_box = {{v[0], v[1], v[2]}, {v[3], v[4], v[5]}};
            ++i;
        } else if (a == "--yaw" && has_next) {
            if (!parse_float(next, &shot.yaw)) return usage("--yaw needs degrees");
            ++i;
        } else if (a == "--pitch" && has_next) {
            if (!parse_float(next, &shot.pitch)) return usage("--pitch needs degrees");
            ++i;
        } else if (a == "--size" && has_next) {
            if (std::sscanf(next.c_str(), "%dx%d", &shot.w, &shot.h) != 2 || shot.w < 64 || shot.h < 64 || shot.w > 8192 ||
                shot.h > 8192)
                return usage("--size needs WxH, 64 to 8192 each");
            ++i;
        } else if (a == "--terrain" && has_next) {
            terr.on = true;
            if (!ground_from_name(next, &terr.src.ground)) terr.src.folder = next;
            ++i;
        } else if (a == "--mod" && has_next) {
            terr.src.mod_dll = next;
            ++i;
        } else if (a == "--no-mod") {
            terr.src.use_mod = false;
        } else if (a == "--report") {
            terr.report = true;
        } else if (a == "--compare") {
            terr.compare = true;
        } else if (a == "--walk" && has_next) {
            float* v = terr.walk_v;
            if (std::sscanf(next.c_str(), "%f,%f,%f,%f", &v[0], &v[1], &v[2], &v[3]) != 4) return usage("--walk needs x,y,yaw,pitch");
            terr.walk = true;
            ++i;
        } else if (a == "--raw") {
            terr.raw = true;
        } else if (a == "--no-plants") {
            terr.plants = false;
        } else if (a == "--changed") {
            terr.marks = true;
        } else if (a == "--anchor" && has_next) {
            if (std::sscanf(next.c_str(), "%d,%d", &terr.src.anchor_x, &terr.src.anchor_y) != 2) return usage("--anchor needs x,y");
            terr.src.forced = true;
            ++i;
        } else if (a == "--instance" && has_next) {
            if (!parse_int(next, &terr.instance) || terr.instance < 0) return usage("--instance needs an index from 0");
            ++i;
        } else if (a == "--area" && has_next) {
            long long v[4];
            if (std::sscanf(next.c_str(), "%lld,%lld,%lld,%lld", &v[0], &v[1], &v[2], &v[3]) != 4 || v[2] < v[0] || v[3] < v[1])
                return usage("--area needs x0,y0,x1,y1 (inclusive)");
            for (int k = 0; k < 4; ++k) terr.area_v[k] = v[k];
            terr.area = true;
            ++i;
        } else if (a == "--tags") {
            shot.scene.colour_by_tag = true;
        } else if (a == "--names") {
            shot.scene.piece_labels = true;
        } else if (a == "--no-terrain") {
            shot.scene.terrain = false;
        } else if (a == "--no-carves") {
            shot.scene.carves = false;
        } else if (!a.empty() && a[0] != '-' && opt.path.empty()) {
            opt.path = a;
        } else {
            return usage("unknown argument '" + a + "'");
        }
    }
    if (terr.on) {
        opt.terrain = terr.src;
        opt.has_terrain = true;
    }
    if (!want_check && !want_shot && !(terr.on && (terr.report || terr.compare))) return run_app(opt);

    use_parent_console();
    if (opt.path.empty()) return usage("--check and --shot need a structure file");
    sg::Structure s;
    std::string err;
    if (!sg::load_structure(opt.path, &s, &err)) {
        std::fprintf(stderr, "kyubu-structures: %s\n", err.c_str());
        return kExitError;
    }
    if (terr.on) {
        const int c = do_terrain(s, opt, terr, want_shot ? &shot : nullptr);
        std::fflush(stdout);
        return c;
    }
    int code = 0;
    if (want_check) {
        CheckOptions co;
        co.count = check;
        co.first_seed = opt.seed;
        co.ground = opt.ground;
        const CheckReport r = run_check(s, co);
        std::printf("%s", format_report(r, co).c_str());
        code = check_exit_code(r);
    }
    if (want_shot) {
        const int c = do_shot(s, opt, shot);
        if (c) code = c;
    }
    std::fflush(stdout);
    return code;
}
