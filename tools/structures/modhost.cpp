// kyubu-structures, a mod's own code in the preview (modhost.h).
#include "modhost.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <map>
#include <utility>

namespace kstructures {

namespace fs = std::filesystem;

namespace {

constexpr size_t kSlots = (sizeof(KyubuApi) - offsetof(KyubuApi, log)) / sizeof(void*);
constexpr size_t slot_of(size_t offset) { return (offset - offsetof(KyubuApi, log)) / sizeof(void*); }

struct Sub {
    std::string event;
    KyubuEventFn fn = nullptr;
    void* user = nullptr;
    KyubuId id = 0;
};

}  // namespace

struct ModHost::State {
    HMODULE dll = nullptr;
    std::string path, id;
    KyubuApi api = {};
    int handle_tag = 0;                       // the mod's handle points here
    std::vector<std::string> log;
    uint32_t calls[kSlots] = {};
    std::map<std::string, sg::Generator> gens;
    std::vector<Sub> subs;
    KyubuId next_id = 1;
    // while a layout or a zone is being built
    sg::Builder* builder = nullptr;
    uint32_t attempt = 0;
    World* world = nullptr;
    int32_t zone_x = 0, zone_y = 0;
    bool in_zone = false;
    bool started = false;
};

namespace {

using State = ModHost::State;
State* g = nullptr;   // the host whose mod is running

// ---- the refusing table: one stub per slot, so the preview can say which calls a mod made that it refuses

template <size_t I>
uintptr_t KYUBU_CALL refuse_stub() {
    if (g && I < kSlots) ++g->calls[I];
    return uintptr_t(intptr_t(KY_E_UNAVAILABLE));
}
template <size_t I>
uintptr_t KYUBU_CALL zero_stub() {   // the calls without a result code: void, a count, a pointer
    if (g && I < kSlots) ++g->calls[I];
    return 0;
}
template <size_t... I>
void fill_refusing(void** slots, std::index_sequence<I...>) {
    ((slots[I] = reinterpret_cast<void*>(&refuse_stub<I>)), ...);
}
template <size_t... I>
constexpr std::array<void*, sizeof...(I)> zero_table(std::index_sequence<I...>) {
    return {reinterpret_cast<void*>(&zero_stub<I>)...};
}

// The names the preview knows, for its list of refused calls.
std::map<size_t, const char*>& slot_names() {
    static std::map<size_t, const char*> names;
    return names;
}
#define KS_NAME(member) slot_names()[slot_of(offsetof(KyubuApi, member))] = #member

void count(size_t offset) {
    if (g) ++g->calls[slot_of(offset)];
}
#define KS_COUNT(member) count(offsetof(KyubuApi, member))

// ---- core

void KYUBU_CALL k_log(KyubuModHandle, KyubuLogLevel level, const char* message) {
    if (!g) return;
    static const char* const kLevel[] = {"debug", "info", "warn", "error"};
    const int l = int(level);
    g->log.push_back(std::string("[") + (l >= 0 && l < 4 ? kLevel[l] : "log") + "] " + (message ? message : ""));
}
KyubuPhase KYUBU_CALL k_phase() { return KY_PHASE_GAMEREADY; }
KyubuSide KYUBU_CALL k_current_side() { return KY_SIDE_SERVER; }
void* KYUBU_CALL k_buffer_alloc(uint32_t size) { return std::malloc(size ? size : 1); }
void KYUBU_CALL k_buffer_free(void* p) { std::free(p); }

KyubuResult KYUBU_CALL k_subscribe(KyubuModHandle, const char* event, KyubuSide, int32_t, KyubuEventFn fn, void* user, KyubuId* out_id) {
    KS_COUNT(subscribe);
    if (!g || !event || !fn) return KY_E_INVALID_ARG;
    Sub s;
    s.event = event;
    s.fn = fn;
    s.user = user;
    s.id = g->next_id++;
    g->subs.push_back(s);
    if (out_id) *out_id = s.id;
    return KY_OK;
}
KyubuResult KYUBU_CALL k_unsubscribe(KyubuModHandle, KyubuId id) {
    if (!g) return KY_E_INVALID_ARG;
    const auto it = std::find_if(g->subs.begin(), g->subs.end(), [&](const Sub& s) { return s.id == id; });
    if (it == g->subs.end()) return KY_E_NOT_FOUND;
    g->subs.erase(it);
    return KY_OK;
}

// ---- structures: the loader's builder calls, on structgen's Builder

sg::Builder* builder_of(KyubuStructureBuilder* b) {
    auto* p = reinterpret_cast<sg::Builder*>(b);
    return g && p && p == g->builder ? p : nullptr;
}

KyubuResult KYUBU_CALL k_structure_register(KyubuModHandle self, const char* id, KyubuStructureGenerator generator, void* user) {
    KS_COUNT(structure_register);
    if (!g || !id) return KY_E_INVALID_ARG;
    const std::string full = g->id + ":" + id;
    if (!generator) {
        g->gens.erase(full);
        return KY_OK;
    }
    State* st = g;
    g->gens[full] = [st, self, generator, user](sg::Builder& b) {
        sg::Builder* prev = st->builder;
        st->builder = &b;
        generator(self, reinterpret_cast<KyubuStructureBuilder*>(&b), user);
        st->builder = prev;
        ++st->attempt;
    };
    g->log.push_back("[host] " + full + " is laid by the mod's generator");
    return KY_OK;
}

KyubuResult KYUBU_CALL k_builder_attempt(KyubuModHandle, KyubuStructureBuilder* b, KyubuStructureAttempt* out) {
    sg::Builder* p = builder_of(b);
    if (!p) return KY_E_PHASE;
    if (!out || out->size < sizeof(KyubuStructureAttempt)) return KY_E_INVALID_ARG;
    out->anchor[0] = p->anchor().x;
    out->anchor[1] = p->anchor().y;
    out->anchor[2] = p->anchor().z;
    out->attempt = g->attempt;
    return KY_OK;
}

KyubuResult KYUBU_CALL k_builder_random(KyubuModHandle, KyubuStructureBuilder* b, uint32_t bound, uint32_t* out) {
    sg::Builder* p = builder_of(b);
    if (!p) return KY_E_PHASE;
    if (!out) return KY_E_INVALID_ARG;
    *out = bound ? uint32_t(p->rng().below(bound)) : uint32_t(p->rng().next());
    return KY_OK;
}

KyubuResult KYUBU_CALL k_builder_piece(KyubuModHandle, KyubuStructureBuilder* b, const char* name, int32_t* index) {
    sg::Builder* p = builder_of(b);
    if (!p) return KY_E_PHASE;
    if (!name || !index) return KY_E_INVALID_ARG;
    const int i = p->piece(name);
    if (i < 0) return KY_E_NOT_FOUND;
    *index = i;
    return KY_OK;
}

KyubuResult KYUBU_CALL k_builder_connector(KyubuModHandle, KyubuStructureBuilder* b, uint32_t piece, const char* name, int32_t* index) {
    sg::Builder* p = builder_of(b);
    if (!p) return KY_E_PHASE;
    if (!name || !index) return KY_E_INVALID_ARG;
    if (piece >= p->structure().pieces.size()) return KY_E_NOT_FOUND;
    const int i = p->connector(piece, name);
    if (i < 0) return KY_E_NOT_FOUND;
    *index = i;
    return KY_OK;
}

KyubuResult KYUBU_CALL k_builder_place(KyubuModHandle, KyubuStructureBuilder* b, uint32_t piece, int32_t x, int32_t y, int32_t z,
                                       int32_t rotation, int32_t* placed) {
    sg::Builder* p = builder_of(b);
    if (!p) return KY_E_PHASE;
    if (piece >= p->structure().pieces.size()) return KY_E_NOT_FOUND;
    const int i = p->place(piece, {x, y, z}, rotation);
    if (i < 0) return KY_E_NOT_FOUND;
    if (placed) *placed = i;
    return KY_OK;
}

bool placed_conn_ok(const sg::Builder& p, uint32_t at, uint32_t conn) {
    const auto& pieces = p.layout().pieces;
    return at < pieces.size() && conn < p.structure().pieces[pieces[at].piece].connectors.size();
}

KyubuResult KYUBU_CALL k_builder_attach(KyubuModHandle, KyubuStructureBuilder* b, uint32_t at, uint32_t at_conn, uint32_t piece,
                                        uint32_t conn, int32_t rotation, int32_t* placed) {
    sg::Builder* p = builder_of(b);
    if (!p) return KY_E_PHASE;
    if (!placed_conn_ok(*p, at, at_conn) || piece >= p->structure().pieces.size() ||
        conn >= p->structure().pieces[piece].connectors.size())
        return KY_E_NOT_FOUND;
    const int i = p->attach(at, at_conn, piece, conn, rotation);
    if (i < 0) return KY_E_REFUSED;
    if (placed) *placed = i;
    return KY_OK;
}

KyubuResult KYUBU_CALL k_builder_cap(KyubuModHandle, KyubuStructureBuilder* b, uint32_t at, uint32_t at_conn, int32_t* placed) {
    sg::Builder* p = builder_of(b);
    if (!p) return KY_E_PHASE;
    if (!placed_conn_ok(*p, at, at_conn)) return KY_E_NOT_FOUND;
    const int i = p->cap(at, at_conn);
    if (i < 0) return KY_E_REFUSED;
    if (placed) *placed = i;
    return KY_OK;
}

KyubuResult KYUBU_CALL k_builder_fits(KyubuModHandle, KyubuStructureBuilder* b, uint32_t piece, int32_t x, int32_t y, int32_t z,
                                      int32_t rotation, uint32_t* flags) {
    sg::Builder* p = builder_of(b);
    if (!p) return KY_E_PHASE;
    if (!flags) return KY_E_INVALID_ARG;
    if (piece >= p->structure().pieces.size()) return KY_E_NOT_FOUND;
    sg::PlacedPiece pp;
    pp.piece = piece;
    pp.pos = {x, y, z};
    pp.rot = uint8_t(((rotation % 4) + 4) % 4);
    pp.size = p->structure().pieces[piece].size;
    *flags = (p->fits(pp) ? KY_FITS_FREE : 0u) | (p->in_limits(pp) ? KY_FITS_LIMITS : 0u);
    return KY_OK;
}

KyubuResult KYUBU_CALL k_builder_open(KyubuModHandle, KyubuStructureBuilder* b, uint32_t* pairs, uint32_t max, uint32_t* n) {
    sg::Builder* p = builder_of(b);
    if (!p) return KY_E_PHASE;
    if (!n || (!pairs && max)) return KY_E_INVALID_ARG;
    const auto open = p->open_connectors();
    for (uint32_t i = 0; i < open.size() && i < max; ++i) {
        pairs[2 * i] = open[i].first;
        pairs[2 * i + 1] = open[i].second;
    }
    *n = uint32_t(open.size());
    return KY_OK;
}

KyubuResult KYUBU_CALL k_builder_fill(KyubuModHandle, KyubuStructureBuilder* b, int32_t x0, int32_t y0, int32_t z0, int32_t x1,
                                      int32_t y1, int32_t z1, const KyubuBlock* block) {
    sg::Builder* p = builder_of(b);
    if (!p) return KY_E_PHASE;
    if (!block || x1 < x0 || y1 < y0 || z1 < z0) return KY_E_INVALID_ARG;
    p->fill({{x0, y0, z0}, {x1, y1, z1}}, sg::Block{block->color[0], block->color[1], block->color[2], block->type});
    return KY_OK;
}

KyubuResult KYUBU_CALL k_builder_prop(KyubuModHandle, KyubuStructureBuilder* b, const KyubuStructureProp* prop) {
    sg::Builder* p = builder_of(b);
    if (!p) return KY_E_PHASE;
    if (!prop || prop->size < sizeof(KyubuStructureProp) || !prop->kind || !*prop->kind || prop->box[0] < 1 || prop->box[1] < 1 ||
        prop->box[2] < 1 || prop->facing < 0 || prop->facing > 5 || (!prop->params && prop->param_count))
        return KY_E_INVALID_ARG;
    sg::Prop pr;
    pr.kind = prop->kind;
    pr.pos = {prop->pos[0], prop->pos[1], prop->pos[2]};
    pr.size = {prop->box[0], prop->box[1], prop->box[2]};
    pr.facing = sg::Dir(prop->facing);
    for (uint32_t i = 0; i < prop->param_count; ++i) {
        const char* k = prop->params[2 * i];
        const char* v = prop->params[2 * i + 1];
        if (!k || !v) return KY_E_INVALID_ARG;
        pr.params.emplace_back(k, v);
    }
    p->add_prop(std::move(pr));
    return KY_OK;
}

KyubuResult KYUBU_CALL k_builder_fail(KyubuModHandle, KyubuStructureBuilder* b, const char* reason) {
    sg::Builder* p = builder_of(b);
    if (!p) return KY_E_PHASE;
    p->fail(reason ? reason : "the generator gave up");
    return KY_OK;
}

// ---- worldgen, on the zone being built

bool zone_ready() { return g && g->world && g->in_zone; }
bool in_zone(int64_t x, int64_t y) {
    const int64_t x0 = int64_t(g->zone_x) * sg::kCaptureSide, y0 = int64_t(g->zone_y) * sg::kCaptureSide;
    return x >= x0 && x < x0 + sg::kCaptureSide && y >= y0 && y < y0 + sg::kCaptureSide;
}
bool put(int64_t x, int64_t y, int64_t z, const KyubuBlock& b) {
    if (!in_zone(x, y) || z < KY_WORLDGEN_Z_MIN || z > KY_WORLDGEN_Z_MAX) return false;
    ZoneCapture* zc = g->world->zone_of(int32_t(x), int32_t(y));
    return zc && sg::capture_set(*zc, int32_t(x), int32_t(y), int32_t(z), CapturedBlock{b.color[0], b.color[1], b.color[2], b.type});
}

KyubuResult KYUBU_CALL k_block_get(KyubuModHandle, int32_t x, int32_t y, int32_t z, KyubuBlock* out) {
    KS_COUNT(worldgen_block_get);
    if (!zone_ready()) return KY_E_PHASE;
    if (!out) return KY_E_INVALID_ARG;
    if (!in_zone(x, y)) return KY_E_NOT_FOUND;
    CapturedBlock b;
    if (!g->world->block(x, y, z, &b)) return KY_E_NOT_FOUND;
    *out = KyubuBlock{{b.r, b.g, b.b}, b.type};
    return KY_OK;
}

KyubuResult KYUBU_CALL k_block_set(KyubuModHandle, int32_t x, int32_t y, int32_t z, const KyubuBlock* block) {
    KS_COUNT(worldgen_block_set);
    if (!zone_ready()) return KY_E_PHASE;
    if (!block) return KY_E_INVALID_ARG;
    return put(x, y, z, *block) ? KY_OK : KY_E_REFUSED;
}

KyubuResult KYUBU_CALL k_fill(KyubuModHandle, int32_t x0, int32_t y0, int32_t z0, int32_t x1, int32_t y1, int32_t z1, const KyubuBlock* block,
                              uint32_t* written, uint32_t* clipped) {
    KS_COUNT(worldgen_fill);
    if (!zone_ready()) return KY_E_PHASE;
    if (!block || x1 < x0 || y1 < y0 || z1 < z0) return KY_E_INVALID_ARG;
    const uint64_t cells = uint64_t(int64_t(x1) - x0) * uint64_t(int64_t(y1) - y0) * uint64_t(int64_t(z1) - z0);
    if (cells > (uint64_t(1) << 24)) return KY_E_INVALID_ARG;
    uint32_t w = 0;
    for (int64_t x = x0; x < x1; ++x)
        for (int64_t y = y0; y < y1; ++y)
            for (int64_t z = z0; z < z1; ++z) w += put(x, y, z, *block) ? 1 : 0;
    if (written) *written = w;
    if (clipped) *clipped = uint32_t(cells - w);
    return KY_OK;
}

KyubuResult KYUBU_CALL k_ground_height(KyubuModHandle, int32_t x, int32_t y, uint32_t flags, int32_t* z) {
    KS_COUNT(worldgen_ground_height);
    if (!zone_ready()) return KY_E_PHASE;
    if (!z) return KY_E_INVALID_ARG;
    if (flags & ~(KY_GROUND_TERRAIN | KY_GROUND_BELOW | KY_GROUND_NO_TREES)) return KY_E_INVALID_ARG;
    if ((flags & KY_GROUND_TERRAIN) && flags != KY_GROUND_TERRAIN) return KY_E_INVALID_ARG;
    if (flags & KY_GROUND_TERRAIN) {
        float h = 0;
        if (!g->world->terrain(x, y, &h)) return KY_E_NOT_FOUND;
        *z = int32_t(std::floor(h)) + 1;
        return KY_OK;
    }
    if (!in_zone(x, y)) return KY_E_NOT_FOUND;
    const ZoneCapture* zc = g->world->zone_of(x, y);
    if (!zc || zc->columns.size() != size_t(sg::kCaptureColumns)) return KY_E_NOT_FOUND;
    // the loader's rule (worldgen_terrain.cpp): from *z down with KY_GROUND_BELOW, past trees with KY_GROUND_NO_TREES
    const sg::CapturedColumn& c = zc->columns[size_t((y & 255) * 256 + (x & 255))];
    const int64_t from = (flags & KY_GROUND_BELOW) ? *z : int64_t(INT32_MAX);
    int64_t top = int64_t(c.base_z) - 1;
    for (int64_t i = std::min<int64_t>(int64_t(c.blocks.size()) - 1, from - c.base_z); i >= 0; --i) {
        const CapturedBlock& b = c.blocks[size_t(i)];
        const uint8_t kind = b.type & kKindMask;
        if (solid_kind(b) && !((flags & KY_GROUND_NO_TREES) && (kind == kKindTree || kind == kKindLeaves))) {
            top = c.base_z + i;
            break;
        }
    }
    *z = int32_t(std::min(top, from));
    return KY_OK;
}

KyubuResult KYUBU_CALL k_builder_ground(KyubuModHandle, KyubuStructureBuilder* b, int32_t x, int32_t y, int32_t* z) {
    KS_COUNT(structure_builder_ground);
    sg::Builder* p = builder_of(b);
    if (!p) return KY_E_PHASE;
    if (!z) return KY_E_INVALID_ARG;
    return p->ground(x, y, z) ? KY_OK : KY_E_UNAVAILABLE;
}

KyubuResult KYUBU_CALL k_plants_remove(KyubuModHandle, const int32_t min[3], const int32_t max[3], uint32_t* removed) {
    KS_COUNT(worldgen_plants_remove);
    if (!zone_ready()) return KY_E_PHASE;
    if (removed) *removed = 0;
    if (!min || !max) return KY_E_INVALID_ARG;
    const auto it = g->world->zones.find({g->zone_x, g->zone_y});
    if (it == g->world->zones.end()) return KY_E_NOT_FOUND;
    auto& plants = it->second.plants;
    const auto before = plants.size();
    std::erase_if(plants, [&](const sg::CapturedPlant& pl) {
        for (int a = 0; a < 3; ++a)
            if (pl.pos[a] < int64_t(min[a]) * 65536 || pl.pos[a] >= (int64_t(max[a]) + 1) * 65536) return false;
        return true;
    });
    if (removed) *removed = uint32_t(before - plants.size());
    return KY_OK;
}

KyubuResult KYUBU_CALL k_site(KyubuModHandle, KyubuWorldgenSite* out) {
    KS_COUNT(worldgen_site);
    if (!zone_ready()) return KY_E_PHASE;
    if (!out || out->size < sizeof(KyubuWorldgenSite)) return KY_E_INVALID_ARG;
    const auto it = g->world->zones.find({g->zone_x, g->zone_y});
    if (it == g->world->zones.end()) return KY_E_NOT_FOUND;
    const sg::CapturedSite& s = it->second.site;
    out->flags = s.flags;
    out->cell_kind = s.cell_kind;
    out->cell_style = s.cell_style;
    out->record_kind = s.record_kind;
    out->cell_power = s.cell_power;
    out->cell_level = s.cell_level;
    out->structure = nullptr;
    return KY_OK;
}

#define KS_SET(member, fn)                                    \
    do {                                                      \
        api.member = fn;                                      \
        KS_NAME(member);                                      \
    } while (0)

void make_table(KyubuApi& api) {
    std::memset(&api, 0, sizeof api);
    fill_refusing(reinterpret_cast<void**>(&api.log), std::make_index_sequence<kSlots>());
    // the calls with no result code answer 0 or NULL
    static const auto zeros = zero_table(std::make_index_sequence<kSlots>());
    const auto zero = [&](size_t offset) {
        reinterpret_cast<void**>(&api.log)[slot_of(offset)] = zeros[slot_of(offset)];
    };
#define KS_ZERO(member)                    \
    do {                                   \
        zero(offsetof(KyubuApi, member));  \
        KS_NAME(member);                   \
    } while (0)
    KS_ZERO(rva_to_addr);
    KS_ZERO(addr_to_rva);
    KS_ZERO(game_alloc);
    KS_ZERO(game_free);
    KS_ZERO(event_cancel);
    KS_ZERO(imgui_context);
    KS_ZERO(ui_begin);
    KS_ZERO(ui_end);
    KS_ZERO(ui_text);
    KS_ZERO(ui_button);
    KS_ZERO(ui_checkbox);
    KS_ZERO(ui_slider_float);
    KS_ZERO(ui_input_text);
    KS_ZERO(ui_same_line);
    KS_ZERO(ui_separator);
    KS_ZERO(ui_want_input);
    KS_ZERO(mods_count);
    KS_ZERO(mods_option_count);
    KS_ZERO(mods_queue_count);
#undef KS_ZERO
    api.size = sizeof api;
    api.version = KYUBU_API_VERSION;
    KS_SET(log, k_log);
    KS_SET(phase, k_phase);
    KS_SET(current_side, k_current_side);
    KS_SET(buffer_alloc, k_buffer_alloc);
    KS_SET(buffer_free, k_buffer_free);
    KS_SET(subscribe, k_subscribe);
    KS_SET(unsubscribe, k_unsubscribe);
    KS_SET(structure_register, k_structure_register);
    KS_SET(structure_builder_attempt, k_builder_attempt);
    KS_SET(structure_builder_random, k_builder_random);
    KS_SET(structure_builder_piece, k_builder_piece);
    KS_SET(structure_builder_connector, k_builder_connector);
    KS_SET(structure_builder_place, k_builder_place);
    KS_SET(structure_builder_attach, k_builder_attach);
    KS_SET(structure_builder_cap, k_builder_cap);
    KS_SET(structure_builder_fits, k_builder_fits);
    KS_SET(structure_builder_open, k_builder_open);
    KS_SET(structure_builder_fill, k_builder_fill);
    KS_SET(structure_builder_prop, k_builder_prop);
    KS_SET(structure_builder_fail, k_builder_fail);
    KS_SET(worldgen_block_get, k_block_get);
    KS_SET(worldgen_block_set, k_block_set);
    KS_SET(worldgen_fill, k_fill);
    KS_SET(worldgen_ground_height, k_ground_height);
    KS_SET(structure_builder_ground, k_builder_ground);
    KS_SET(worldgen_plants_remove, k_plants_remove);
    KS_SET(worldgen_site, k_site);
    KS_NAME(resolve_symbol);
    KS_NAME(channel_register);
    KS_NAME(register_command);
    KS_NAME(structure_find);
    KS_NAME(structure_layout);
    KS_NAME(worldgen_stamp);
    KS_NAME(worldgen_object_add);
    KS_NAME(worldgen_light_add);
    KS_NAME(worldgen_spawn_add);
}

std::wstring wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}

using QueryFn = int(KYUBU_CALL*)(KyubuModQuery*);
using InitFn = int(KYUBU_CALL*)(const KyubuApi*, KyubuModHandle, KyubuSide);
using ShutdownFn = void(KYUBU_CALL*)(KyubuSide);

}  // namespace

ModHost::ModHost() : st_(std::make_unique<State>()) {}

ModHost::~ModHost() {
    if (!st_->dll) return;
    State* prev = g;
    g = st_.get();
    if (st_->started)
        if (auto shut = reinterpret_cast<ShutdownFn>(reinterpret_cast<void*>(GetProcAddress(st_->dll, "kyubu_mod_shutdown")))) shut(KY_SIDE_SERVER);
    g = prev == st_.get() ? nullptr : prev;
    st_->gens.clear();
    st_->subs.clear();
    FreeLibrary(st_->dll);
}

bool ModHost::load(const std::string& dll, std::string* err) {
    State& s = *st_;
    if (s.dll) {
        if (err) *err = "a mod is loaded already";
        return false;
    }
    s.path = dll;
    // the mod's own folder first for the DLLs it needs
    const std::wstring wdll = wide(dll);
    s.dll = LoadLibraryExW(wdll.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!s.dll) {
        if (err) *err = "cannot load " + dll + " (error " + std::to_string(GetLastError()) + ")";
        return false;
    }
    auto query = reinterpret_cast<QueryFn>(reinterpret_cast<void*>(GetProcAddress(s.dll, "kyubu_mod_query")));
    auto init = reinterpret_cast<InitFn>(reinterpret_cast<void*>(GetProcAddress(s.dll, "kyubu_mod_init")));
    if (!query || !init) {
        if (err) *err = dll + " is not a Kyubu mod (no kyubu_mod_query or kyubu_mod_init)";
        FreeLibrary(s.dll);
        s.dll = nullptr;
        return false;
    }
    KyubuModQuery q = {};
    q.size = sizeof q;
    if (query(&q) != 0) {
        if (err) *err = dll + ": kyubu_mod_query failed";
        return false;
    }
    s.id.assign(q.id, strnlen(q.id, sizeof q.id));
    if (!(q.sides & KY_SIDE_SERVER)) {
        if (err) *err = s.id + " has no server-side code: the preview starts mods as the server";
        return false;
    }
    make_table(s.api);
    State* prev = g;
    g = &s;
    const int r = init(&s.api, reinterpret_cast<KyubuModHandle>(&s.handle_tag), KY_SIDE_SERVER);
    (void)prev;
    g = &s;
    if (r != 0) {
        if (err) *err = s.id + ": kyubu_mod_init returned " + std::to_string(r);
        return false;
    }
    s.started = true;
    s.log.push_back("[host] started " + s.id + " (" + dll + ") on the server side");
    return true;
}

bool ModHost::loaded() const { return st_->started; }
const std::string& ModHost::mod_id() const { return st_->id; }
const std::string& ModHost::path() const { return st_->path; }

const sg::Generator* ModHost::generator(const std::string& full_id) const {
    const auto it = st_->gens.find(full_id);
    return it == st_->gens.end() ? nullptr : &it->second;
}

void ModHost::new_layout() {
    g = st_.get();
    st_->attempt = 0;
}

void ModHost::built(World& w, const KyubuStructureBuiltData& d) {
    State& s = *st_;
    g = &s;
    s.world = &w;
    s.zone_x = d.zone_x;
    s.zone_y = d.zone_y;
    s.in_zone = true;
    KyubuStructureBuiltData data = d;
    KyubuEvent e = {};
    e.size = sizeof e;
    e.name = "structure.built";
    e.side = KY_SIDE_SERVER;
    e.data = &data;
    e.data_size = sizeof data;
    const std::vector<Sub> subs = s.subs;   // a handler may subscribe or unsubscribe
    for (const Sub& sub : subs)
        if (sub.event == "structure.built") sub.fn(&e, sub.user);
    s.in_zone = false;
    s.world = nullptr;
}

const std::vector<std::string>& ModHost::log() const { return st_->log; }

std::vector<std::string> ModHost::refused() const {
    std::vector<std::string> out;
    // the served slots are counted too; list only those the table refuses or answers with 0
    static const char* const kServed[] = {"subscribe", "structure_register", "worldgen_block_get", "worldgen_block_set", "worldgen_fill",
                                          "worldgen_ground_height", "worldgen_site", "structure_builder_ground",
                                          "worldgen_plants_remove"};
    for (size_t i = 0; i < kSlots; ++i) {
        if (!st_->calls[i]) continue;
        const auto it = slot_names().find(i);
        const char* name = it == slot_names().end() ? nullptr : it->second;
        if (name && std::find_if(std::begin(kServed), std::end(kServed), [&](const char* s) { return std::strcmp(s, name) == 0; }) != std::end(kServed))
            continue;
        out.push_back((name ? std::string(name) : "slot " + std::to_string(i)) + " (" + std::to_string(st_->calls[i]) + "x)");
    }
    return out;
}

void ModHost::clear_log() { st_->log.clear(); }

std::string mod_dll_for(const std::string& structure_path) {
    std::error_code ec;
    fs::path p = fs::absolute(fs::path(std::u8string(structure_path.begin(), structure_path.end())), ec).lexically_normal();
    // <mod>/assets/structures/<file>
    const fs::path mod = p.parent_path().parent_path().parent_path();
    if (p.parent_path().filename() != "structures" || p.parent_path().parent_path().filename() != "assets") return {};
    const fs::path dll = mod / "bin" / (mod.filename().u8string() + u8".dll");
    if (!fs::is_regular_file(dll, ec)) return {};
    const std::u8string s = dll.u8string();
    return std::string(s.begin(), s.end());
}

}  // namespace kstructures
