// Creature kinds (creature_kinds.h; mapping/atlas/primitives.md, Creature kinds).
#include "creature_kinds.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <map>
#include <mutex>

#include "call.h"
#include "creature_body.h"
#include "game.h"
#include "hooks.h"
#include "loader.h"
#include "log.h"
#include "modmanager.h"
#include "registry.h"
#include "riding.h"
#include "symbols.h"

namespace kyubu::game {

namespace {

constexpr uint32_t kKindCount = kKindLast - kKindFirst + 1;
// The bits of cube::AppearanceData.flags that the combat formulas read: hand attacks (0x08), a bite (0x10) and unarmored (0x20).
// The game's appearance switch sets them by type; cube::Creature::armor, resistance and the unarmed damage read them.
constexpr uint16_t kCombatFlags = 0x38;

std::mutex g_mu;
std::map<std::string, CreatureKind> g_kinds;       // by id
const CreatureKind* g_by_number[kKindCount] = {};   // into g_kinds
std::atomic<bool> g_any{false};                     // some type number is a kind's

cw_is_giant_creature_fn g_giant_next = nullptr;
cw_rider_offset_fn g_rider_next = nullptr;
// std::wstring creatureKey(race): MSVC returns the string through the first argument and in EAX
typedef std_wstring*(CW_FASTCALL* KeyFn)(cube_World*, void*, std_wstring*, int32_t);
KeyFn g_key_next = nullptr;
cw_operator_new_fn g_alloc = nullptr;
std::vector<KyubuId> g_hooks;

const CreatureKind* at_number(uint32_t n) { return n >= kKindFirst && n <= kKindLast ? g_by_number[n - kKindFirst] : nullptr; }

// Under g_mu.
void index_numbers() {
    std::fill(std::begin(g_by_number), std::end(g_by_number), nullptr);
    bool any = false;
    for (auto& [id, k] : g_kinds)
        if (k.number >= kKindFirst && k.number <= kKindLast) {
            g_by_number[k.number - kKindFirst] = &k;
            any = true;
        }
    g_any = any;
}

bool CW_FASTCALL giant_detour(cube_Creature* c) { return creature_kind_is_giant(g_giant_next, c); }

cube_FloatVector3* CW_CDECL rider_detour(cube_FloatVector3* out, int32_t race) {
    return creature_kind_rider_offset(g_rider_next, out, race);
}

std_wstring* CW_FASTCALL key_detour(cube_World* w, void* edx, std_wstring* out, int32_t race) {
    if (std_wstring* mine = creature_kind_key(g_alloc, out, race)) return mine;
    return g_key_next(w, edx, out, race);
}

// Why `mod`'s kinds cannot load; empty when they can.
std::string problem_of(Mod* mod) {
    for (const CreatureKindDecl& d : mod->manifest.creature_kinds) {
        const std::string id = mod->id + ":" + d.id;
        uint32_t n = 0;
        if (Registries::get().lookup(kKindRegistry, id, &n) != KY_OK || !n) return "creature kind " + id + ": no free creature type number";
        std::string why;
        if (!creature_body_usable(mod->id, d.body, d.clip, &why)) return "creature kind " + id + ": " + why;
    }
    return "";
}

void refuse(Mod* mod, const std::string& why) {
    ModManager::get().refuse(mod, why);
    Registries::get().remove_owner(kKindRegistry, mod->id);
    riding_drop_mod(mod->id);
    std::lock_guard<std::mutex> lock(g_mu);
    for (auto it = g_kinds.begin(); it != g_kinds.end();) it = it->second.mod == mod->id ? g_kinds.erase(it) : std::next(it);
    index_numbers();
}

}  // namespace

void creature_kinds_declare() {
    for (Mod* m : ModManager::get().ordered()) {
        if (!m->active()) continue;
        for (const CreatureKindDecl& d : m->manifest.creature_kinds) {
            CreatureKind k;
            k.id = m->id + ":" + d.id;
            k.mod = m->id;
            k.name = d.name;
            k.body = d.body;
            k.like = d.like;
            std::copy(d.size, d.size + 3, k.size);
            k.scale = d.scale;
            k.clip = d.clip;
            if (Registries::get().add_defined(m->id, kKindRegistry, k.id, nullptr, 0) != KY_OK) continue;
            std::lock_guard<std::mutex> lock(g_mu);
            g_kinds[k.id] = k;
        }
    }
}

bool creature_kinds_resolve() {
    creature_kinds_renumbered();
    bool refused = false;
    for (Mod* m : ModManager::get().ordered()) {
        if (!m->active() || m->manifest.creature_kinds.empty()) continue;
        const std::string why = problem_of(m);
        if (why.empty()) continue;
        refuse(m, why);
        refused = true;
    }
    // and what needs a refused mod
    for (bool again = refused; again;) {
        again = false;
        for (Mod* m : ModManager::get().ordered()) {
            if (!m->active()) continue;
            for (const Dependency& d : m->manifest.dependencies) {
                Mod* other = ModManager::get().find(d.id);
                if (d.optional || !other || other->state != ModState::Failed) continue;
                refuse(m, "requires " + d.id + ", which was not loaded");
                again = true;
                break;
            }
        }
    }
    for (const CreatureKind& k : creature_kind_all())
        KINFO("creature kind %s: type %u, '%s'%s", k.id.c_str(), k.number, k.name.c_str(),
              k.like >= 0 ? fmt(", like %s", enum_value_name("cube::EntityType", k.like)).c_str() : "");
    if (!creature_kind_all().empty()) install_creature_kind_hooks();
    return refused;
}

void creature_kinds_renumbered() {
    std::lock_guard<std::mutex> lock(g_mu);
    for (auto& [id, k] : g_kinds) {
        uint32_t n = 0;
        if (Registries::get().lookup(kKindRegistry, id, &n) != KY_OK) n = 0;
        k.number = n;
    }
    index_numbers();
}

void creature_kinds_reset_numbers() {
    Registries::get().reset_numbers(kKindRegistry);
    creature_kinds_renumbered();
}

bool creature_kind_find(const std::string& id, CreatureKind* out) {
    std::lock_guard<std::mutex> lock(g_mu);
    auto it = g_kinds.find(id);
    if (it == g_kinds.end()) return false;
    if (out) *out = it->second;
    return true;
}

bool creature_kind_by_number(uint32_t number, CreatureKind* out) {
    if (!g_any) return false;
    std::lock_guard<std::mutex> lock(g_mu);
    const CreatureKind* k = at_number(number);
    if (!k) return false;
    if (out) *out = *k;
    return true;
}

std::vector<CreatureKind> creature_kind_all() {
    std::lock_guard<std::mutex> lock(g_mu);
    std::vector<CreatureKind> v;
    for (auto& [id, k] : g_kinds) v.push_back(k);
    return v;
}

int32_t creature_kind_like(int32_t race) {
    if (!g_any || race < (int32_t)kKindFirst || race > (int32_t)kKindLast) return -1;
    std::lock_guard<std::mutex> lock(g_mu);
    const CreatureKind* k = at_number((uint32_t)race);
    return k ? k->like : -1;
}

std::vector<uint8_t> creature_kinds_table() {
    std::string s;
    for (const CreatureKind& k : creature_kind_all())
        if (k.number) s += k.id + "=" + std::to_string(k.number) + "\n";
    return std::vector<uint8_t>(s.begin(), s.end());
}

void creature_kinds_apply_table(const std::vector<uint8_t>& table) {
    std::map<std::string, uint32_t> numbers;
    const std::string s(table.begin(), table.end());
    for (size_t at = 0; at < s.size();) {
        size_t end = s.find('\n', at);
        if (end == std::string::npos) end = s.size();
        const std::string line = s.substr(at, end - at);
        at = end + 1;
        const size_t eq = line.find('=');
        if (eq == std::string::npos || eq + 1 == line.size() || line.size() - eq - 1 > 3 ||
            line.find_first_not_of("0123456789", eq + 1) != std::string::npos)
            continue;
        numbers[line.substr(0, eq)] = (uint32_t)std::stoul(line.substr(eq + 1));
    }
    Registries::get().assign_numbers(kKindRegistry, numbers);
    creature_kinds_renumbered();
    for (const CreatureKind& k : creature_kind_all()) KINFO("creature kind %s: type %u on this server", k.id.c_str(), k.number);
}

void creature_kind_fit(cw_creature_appearance_for_type_fn look, cube_Creature* c) {
    CreatureKind k;
    if (!c || !creature_kind_by_number(c->data.entity_type, &k)) return;
    c->data.appearance.scale.x = k.size[0];
    c->data.appearance.scale.y = k.size[1];
    c->data.appearance.scale.z = k.size[2];
    if (k.like >= 0 && look) {   // the look of the `like` type, built aside: only its combat flags are taken
        uint32_t type = (uint32_t)k.like;
        cube_AppearanceData as = c->data.appearance;
        look(&type, &as, nullptr);
        c->data.appearance.flags |= (uint16_t)(as.flags & kCombatFlags);
    }
}

bool creature_kind_is_giant(cw_is_giant_creature_fn next, cube_Creature* c) {
    const int32_t like = c ? creature_kind_like((int32_t)c->data.entity_type) : -1;
    if (like < 0) return next(c);
    // the game's test takes a creature: a blank one of the vanilla race asks it the same question
    static thread_local std::vector<uint8_t> blank(sizeof(cube_Creature), 0);
    cube_Creature* as = reinterpret_cast<cube_Creature*>(blank.data());
    as->data.entity_type = (uint32_t)like;
    return next(as);
}

cube_FloatVector3* creature_kind_rider_offset(cw_rider_offset_fn next, cube_FloatVector3* out, int32_t race) {
    const int32_t like = creature_kind_like(race);
    return next(out, like >= 0 ? like : race);
}

std_wstring* creature_kind_key(cw_operator_new_fn alloc, std_wstring* out, int32_t race) {
    CreatureKind k;
    if (!out || race < (int32_t)kKindFirst || !creature_kind_by_number((uint32_t)race, &k)) return nullptr;
    const uint32_t n = (uint32_t)k.name.size();
    wchar_t* to = out->bx.buf;
    uint32_t cap = 7;   // the characters the string holds inside itself
    if (n > cap) {
        if (!alloc) return nullptr;
        to = static_cast<wchar_t*>(alloc((n + 1) * sizeof(wchar_t)));   // the game frees it with its own delete
        cap = n;
        out->bx.ptr = to;
    }
    for (uint32_t i = 0; i < n; ++i) to[i] = (wchar_t)(unsigned char)k.name[i];
    to[n] = 0;
    out->size = n;
    out->capacity = cap;
    return out;
}

void install_creature_kind_hooks() {
    if (!g_hooks.empty()) return;
    std::string why;
    if (!available(Prim::creature_kinds, &why)) {
        KERROR("creature kinds: no spawns and no traits: %s", why.c_str());
        return;
    }
    auto detour = [&](const char* name, void* fn, void** next) {
        const uintptr_t at = verified_symbol(name, &why);
        KyubuId id = 0;
        if (!at || Hooks::get().hook_function("kyubu", at, fn, kLoaderPriority, next, &id, &why) != KY_OK) {
            KERROR("creature kinds: cannot detour %s: %s", name, why.c_str());
            return;
        }
        g_hooks.push_back(id);
    };
    detour(CW_SYM_is_giant_creature, (void*)&giant_detour, (void**)&g_giant_next);
    riding_ensure_detour();   // is_pet_race: one detour for the kinds' `like` and the mods' ride rules
    if (L().host.host == KY_HOST_CLIENT) {
        g_alloc = reinterpret_cast<cw_operator_new_fn>(verified_symbol(CW_SYM_operator_new, &why));
        detour(CW_SYM_rider_offset, (void*)&rider_detour, (void**)&g_rider_next);
        detour(CW_SYM_cube_World_creatureKey, (void*)&key_detour, (void**)&g_key_next);
    }
    KINFO("creature kinds: traits installed");
}

void remove_creature_kind_hooks() {
    for (KyubuId id : g_hooks) Hooks::get().remove("kyubu", id);
    g_hooks.clear();
}

void creature_kinds_clear() {
    std::lock_guard<std::mutex> lock(g_mu);
    for (auto& [id, k] : g_kinds) Registries::get().remove_owner(kKindRegistry, k.mod);
    g_kinds.clear();
    index_numbers();
}

void creature_kind_add_for_test(const CreatureKind& k) {
    std::lock_guard<std::mutex> lock(g_mu);
    g_kinds[k.id] = k;
    index_numbers();
}

namespace {

KyubuResult KYUBU_CALL k_kind_of(KyubuModHandle self, KyubuCreature c, char* buf, uint32_t cap) {
    if (buf && cap) buf[0] = 0;
    GameCall g(self, Prim::creature_kinds, "creature_kind_of");
    if (!g) return g.result();
    if (!buf || !cap) return g.refuse(KY_E_INVALID_ARG, "buf is NULL or cap is 0");
    if (!g.need(Prim::handles)) return g.result();
    const cube_Creature* cr = g.creature(c);
    if (!cr) return g.result();
    CreatureKind k;
    if (!creature_kind_by_number(cr->data.entity_type, &k)) return KY_E_NOT_FOUND;   // a vanilla creature: not a refusal
    if (k.id.size() + 1 > cap) return g.refuse(KY_E_BUFFER, fmt("the kind id needs %u bytes", (unsigned)k.id.size() + 1));
    std::memcpy(buf, k.id.c_str(), k.id.size() + 1);
    return KY_OK;
}

KyubuResult KYUBU_CALL k_kind_list(KyubuModHandle self, uint32_t index, KyubuCreatureKind* out) {
    clear_refusal();
    KyubuSide side = KY_SIDE_NONE;
    Mod* mod = ModManager::get().from_handle(self, &side);
    if (!mod) return KY_E_INVALID_ARG;
    if (!out || out->size < sizeof(KyubuCreatureKind))
        return note_refusal(mod, side, "creature_kind_list", KY_E_INVALID_ARG, "out is NULL or out->size is too small");
    const std::vector<CreatureKind> all = creature_kind_all();
    if (index >= all.size()) return KY_E_NOT_FOUND;
    const CreatureKind& k = all[index];
    std::memset(reinterpret_cast<uint8_t*>(out) + sizeof out->size, 0, sizeof *out - sizeof out->size);
    out->number = k.number;
    std::strncpy(out->id, k.id.c_str(), sizeof out->id - 1);
    std::strncpy(out->name, k.name.c_str(), sizeof out->name - 1);
    out->like = k.like;
    std::copy(k.size, k.size + 3, out->box);
    return KY_OK;
}

}  // namespace

void fill_creature_kinds(KyubuApi& a) {
    a.creature_kind_of = k_kind_of;
    a.creature_kind_list = k_kind_list;
}

}  // namespace kyubu::game
