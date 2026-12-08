// Creature calls (creature_calls.h):
//  - creature_stats_get and creature_is_enemy call the game's own functions;
//  - creature_xp_add adds to data.current_xp and runs the game's level-up (through any mod's hook on it);
//  - creature_max_hp_rule: cube::Creature::maxHp is detoured and the rules scale or replace its result. The game calls it on the
//    server tick, the client step and the render, so a rule gets plain values and must not call back;
//  - creature_name_tag_rule: at cube::GameController::lookAtNameSite the call that writes the looked-at creature's kind line takes a
//    std::wstring at [ESP+4]; the hook passes one of its own. The creature is *[ESP+0x38]. The game frees its temporaries by their
//    stack address, never through that argument, and the update runs on the main thread, so one static string is enough.
//    The same site writes a creature kind's name into that line (creature_kinds.h), with or without a rule.
#include "creature_calls.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <mutex>
#include <vector>

#include "api.h"
#include "call.h"
#include "creature_kinds.h"
#include "game.h"
#include "handles.h"
#include "hooks.h"
#include "loader.h"
#include "log.h"
#include "modmanager.h"
#include "symbols.h"
#include "world.h"

namespace kyubu::game {

namespace {

constexpr uint32_t kPetRidingSkill = 1;   // data.skills[PET_RIDING]

template <class Fn>
struct Rule {
    std::string mod;
    KyubuSide side;
    Fn fn;
    void* user;
};

std::mutex g_mu;
std::vector<Rule<KyubuMaxHpRuleFn>> g_max_hp;
std::vector<Rule<KyubuNameTagFn>> g_name_tag;
std::atomic<int> g_max_hp_count{0};   // so that maxHp costs nothing while no rule is set
thread_local int t_in_max_hp = 0;

cw_cube_Creature_maxHp_fn g_max_hp_next = nullptr;
KyubuId g_max_hp_hook = 0, g_name_hook = 0;
bool g_installed = false;

// One rule per mod and side: a second call replaces it where it stands, NULL removes it.
template <class Fn>
void set_rule(std::vector<Rule<Fn>>& rules, const std::string& mod, KyubuSide side, Fn fn, void* user) {
    for (auto it = rules.begin(); it != rules.end(); ++it)
        if (it->mod == mod && it->side == side) {
            if (!fn) rules.erase(it);
            else { it->fn = fn; it->user = user; }
            return;
        }
    if (fn) rules.push_back({mod, side, fn, user});
}

// The checks of a registration, which takes no World.
Mod* rule_mod(KyubuModHandle self, const char* name, Prim prim, KyubuSide* side, KyubuResult* r) {
    clear_refusal();
    Mod* mod = ModManager::get().from_handle(self, side);
    if (!mod || (*side != KY_SIDE_CLIENT && *side != KY_SIDE_SERVER)) { *r = KY_E_INVALID_ARG; return nullptr; }
    if (mod->state == ModState::Faulted) { *r = KY_E_FAULTED; return nullptr; }
    if (!api_side_allowed(name, *side)) {
        *r = note_refusal(mod, *side, name, KY_E_SIDE, std::string(name) + " is not for this side");
        return nullptr;
    }
    std::string why;
    if (!available(prim, &why)) {
        *r = note_refusal(mod, *side, name, KY_E_UNAVAILABLE, std::string(name) + " is unavailable on this build: " + why);
        return nullptr;
    }
    *r = KY_OK;
    return mod;
}

KyubuResult KYUBU_CALL k_creature_max_hp_rule(KyubuModHandle self, KyubuMaxHpRuleFn fn, void* user) {
    KyubuSide side = KY_SIDE_NONE;
    KyubuResult r;
    Mod* mod = rule_mod(self, "creature_max_hp_rule", Prim::creature_max_hp, &side, &r);
    if (!mod) return r;
    std::lock_guard<std::mutex> lock(g_mu);
    set_rule(g_max_hp, mod->id, side, fn, user);
    g_max_hp_count = (int)g_max_hp.size();
    return KY_OK;
}

KyubuResult KYUBU_CALL k_creature_name_tag_rule(KyubuModHandle self, KyubuNameTagFn fn, void* user) {
    KyubuSide side = KY_SIDE_NONE;
    KyubuResult r;
    Mod* mod = rule_mod(self, "creature_name_tag_rule", Prim::creature_name_tag, &side, &r);
    if (!mod) return r;
    std::lock_guard<std::mutex> lock(g_mu);
    set_rule(g_name_tag, mod->id, side, fn, user);
    return KY_OK;
}

KyubuResult KYUBU_CALL k_creature_stats_get(KyubuModHandle self, KyubuCreature c, KyubuCreatureStats* out) {
    GameCall g(self, Prim::creature_stats, "creature_stats_get");
    if (!g) return g.result();
    if (!out || out->size < sizeof(KyubuCreatureStats))
        return g.refuse(KY_E_INVALID_ARG, out ? fmt("out->size is %u, below %u", out->size, (unsigned)sizeof(KyubuCreatureStats)) : "out is NULL");
    cube_Creature* cr = g.creature(c);
    if (!cr) return g.result();
    const auto damage = (cw_creature_damage_fn)verified_symbol(CW_SYM_creature_damage);
    const auto armor = (cw_cube_Creature_armor_fn)verified_symbol(CW_SYM_cube_Creature_armor);
    const auto resistance = (cw_cube_Creature_resistance_fn)verified_symbol(CW_SYM_cube_Creature_resistance);
    if (!damage || !armor || !resistance) return g.refuse(KY_E_INTERNAL, "a stat function did not resolve");
    out->damage = damage(cr);
    out->armor = armor(cr, nullptr);
    out->resistance = resistance(cr, nullptr);
    out->riding_speed = 0.0f;
    if (L().host.host != KY_HOST_SERVER) {
        const auto speed = (cw_riding_speed_fn)verified_symbol(CW_SYM_riding_speed);
        if (speed) out->riding_speed = speed((int32_t)cr->data.skills[kPetRidingSkill]);
    }
    return KY_OK;
}

KyubuResult KYUBU_CALL k_creature_is_enemy(KyubuModHandle self, KyubuCreature a, KyubuCreature b, int32_t* out) {
    if (out) *out = 0;
    GameCall g(self, Prim::creature_enemy, "creature_is_enemy");
    if (!g) return g.result();
    if (!out) return g.refuse(KY_E_INVALID_ARG, "out is NULL");
    cube_Creature* first = g.creature(a);
    if (!first) return g.result();
    cube_Creature* second = g.creature(b);
    if (!second) return g.result();
    const auto enemies = (cw_creatures_are_enemies_fn)verified_symbol(CW_SYM_creatures_are_enemies);
    if (!enemies) return g.refuse(KY_E_INTERNAL, "creatures_are_enemies did not resolve");
    *out = enemies(first, second) ? 1 : 0;
    return KY_OK;
}

KyubuResult KYUBU_CALL k_creature_xp_add(KyubuModHandle self, KyubuCreature c, int32_t amount) {
    GameCall g(self, Prim::creature_xp, "creature_xp_add");
    if (!g) return g.result();
    if (amount < 1) return g.refuse(KY_E_INVALID_ARG, fmt("amount is %d, below 1", (int)amount));
    cube_Creature* cr = g.creature(c);
    if (!cr || !g.owns(cr)) return g.result();
    if (cr->data.current_xp > std::numeric_limits<int32_t>::max() - amount)
        return g.refuse(KY_E_INVALID_ARG, fmt("amount %d overflows the creature's %d experience", (int)amount, (int)cr->data.current_xp));
    if (cr->data.level <= 0) return g.refuse(KY_E_INVALID_ARG, "the creature has no level");
    const auto level_up = (cw_creature_level_up_fn)verified_symbol(CW_SYM_creature_level_up);
    if (!level_up) return g.refuse(KY_E_INTERNAL, "creature_level_up did not resolve");
    cr->data.current_xp += amount;
    level_up(cr, nullptr, g.world());
    return KY_OK;
}

// UTF-8 of a game std::wstring (in place while the capacity is under 8). Surrogate pairs are not used by the game's font.
std::string utf8_of(const std_wstring& s) {
    const wchar_t* p = s.capacity < 8 ? s.bx.buf : s.bx.ptr;
    std::string out;
    for (uint32_t i = 0; p && i < s.size; ++i) {
        const uint32_t u = (uint16_t)p[i];
        if (u < 0x80) out += (char)u;
        else if (u < 0x800) { out += (char)(0xC0 | (u >> 6)); out += (char)(0x80 | (u & 0x3F)); }
        else { out += (char)(0xE0 | (u >> 12)); out += (char)(0x80 | ((u >> 6) & 0x3F)); out += (char)(0x80 | (u & 0x3F)); }
    }
    return out;
}

std::wstring wide_of(const char* s) {
    std::wstring out;
    for (const unsigned char* p = (const unsigned char*)s; *p;) {
        uint32_t u = *p++;
        int more = u >= 0xE0 ? 2 : u >= 0xC0 ? 1 : 0;
        if (more) u &= more == 2 ? 0x0F : 0x1F;
        while (more-- > 0 && (*p & 0xC0) == 0x80) u = (u << 6) | (*p++ & 0x3F);
        out += (wchar_t)u;
    }
    return out;
}

}  // namespace

float max_hp_apply(cube_Creature* c, float hp) {
    if (!c || g_max_hp_count.load(std::memory_order_relaxed) == 0 || t_in_max_hp) return hp;
    std::vector<Rule<KyubuMaxHpRuleFn>> rules;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        rules = g_max_hp;
    }
    KyubuMaxHpQuery q = {};
    q.size = sizeof q;
    q.entity_type = c->data.entity_type;
    q.id = (int64_t)c->id;
    q.level = c->data.level;
    q.hostile_type = c->data.hostile_type;
    q.hp_multiplier = c->data.max_hp_multiplier;
    ++t_in_max_hp;
    // In Cube.exe a mod may set the rule on both sides (the same function pointer): it must still apply once.
    for (size_t i = 0; i < rules.size(); ++i) {
        bool seen = false;
        for (size_t j = 0; j < i; ++j) seen = seen || rules[j].mod == rules[i].mod;
        if (seen) continue;
        const float next = rules[i].fn(&q, hp, rules[i].user);
        if (std::isfinite(next) && next > 0.0f) hp = next;
    }
    --t_in_max_hp;
    return hp;
}

float CW_FASTCALL max_hp_detour(cube_Creature* self, void* edx) {
    const float hp = g_max_hp_next ? g_max_hp_next(self, edx) : 0.0f;
    return max_hp_apply(self, hp);
}

void set_max_hp_next_for_test(cw_cube_Creature_maxHp_fn next) { g_max_hp_next = next; }

void name_tag_on_site(KyubuCpuContext* ctx) {
    std::vector<Rule<KyubuNameTagFn>> rules;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        rules = g_name_tag;
    }
    const std_wstring** argument = reinterpret_cast<const std_wstring**>(ctx->esp + 4);
    const std_wstring* line = *argument;
    cube_Creature* const* holder = *reinterpret_cast<cube_Creature* const* const*>(ctx->esp + 0x38);
    if (!line || !holder || !*holder) return;
    cube_Creature* c = *holder;
    CreatureKind kind;
    const bool of_kind = creature_kind_by_number(c->data.entity_type, &kind);
    if (!of_kind && rules.empty()) return;
    KyubuNameTagQuery q = {};
    q.size = sizeof q;
    q.id = (int64_t)c->id;
    if (available(Prim::handles, nullptr)) q.creature = handle_for(KY_SIDE_CLIENT, c);
    const std::string game = utf8_of(*line);
    std::string text = game;
    // The game's dictionary has no word for a kind, so its line holds the rank alone (" +2") or nothing: the kind's name goes in front.
    if (of_kind && (text.empty() || text[0] == ' ')) text = kind.name + text;
    for (const auto& rule : rules) {
        char out[256] = {};
        if (rule.fn(&q, text.c_str(), out, sizeof out, rule.user)) {
            out[sizeof out - 1] = 0;
            text = out;
        }
    }
    if (text == game) return;
    static std::wstring buffer;
    static std_wstring shown;
    buffer = wide_of(text.c_str());
    shown = std_wstring{};
    // A capacity of 8 or more says the characters are behind the pointer.
    shown.bx.ptr = const_cast<wchar_t*>(buffer.c_str());
    shown.size = (uint32_t)buffer.size();
    shown.capacity = std::max<uint32_t>((uint32_t)buffer.size(), 8);
    if (buffer.size() < 8) buffer.reserve(8), shown.bx.ptr = const_cast<wchar_t*>(buffer.c_str());
    *argument = &shown;
}

void creature_calls_drop_mod(const std::string& mod_id) {
    std::lock_guard<std::mutex> lock(g_mu);
    const auto mine = [&](const auto& r) { return r.mod == mod_id; };
    g_max_hp.erase(std::remove_if(g_max_hp.begin(), g_max_hp.end(), mine), g_max_hp.end());
    g_name_tag.erase(std::remove_if(g_name_tag.begin(), g_name_tag.end(), mine), g_name_tag.end());
    g_max_hp_count = (int)g_max_hp.size();
}

void install_creature_call_hooks() {
    if (g_installed) return;
    std::string why;
    if (available(Prim::creature_max_hp, &why)) {
        const uintptr_t at = verified_symbol(CW_SYM_cube_Creature_maxHp, &why);
        if (!at || Hooks::get().hook_function("kyubu", at, (void*)&max_hp_detour, kLoaderPriority, (void**)&g_max_hp_next,
                                              &g_max_hp_hook, &why) != KY_OK) {
            KERROR("creature calls: cannot detour %s: %s", CW_SYM_cube_Creature_maxHp, why.c_str());
            g_max_hp_hook = 0;
        } else
            KINFO("creature calls: creature_max_hp_rule is installed (%s)", CW_SYM_cube_Creature_maxHp);
    } else
        KINFO("creature calls: creature_max_hp_rule is off: %s", why.c_str());

    if (L().host.host != KY_HOST_SERVER) {
        if (available(Prim::creature_name_tag, &why)) {
            const uintptr_t at = verified_symbol(CW_SYM_cube_GameController_lookAtNameSite, &why);
            if (!at || Hooks::get().hook_mid("kyubu", at, KY_SIDE_CLIENT, name_tag_on_site, &g_name_hook, &why) != KY_OK) {
                KERROR("creature calls: cannot hook %s: %s", CW_SYM_cube_GameController_lookAtNameSite, why.c_str());
                g_name_hook = 0;
            } else
                KINFO("creature calls: creature_name_tag_rule is installed (%s)", CW_SYM_cube_GameController_lookAtNameSite);
        } else
            KINFO("creature calls: creature_name_tag_rule is off: %s", why.c_str());
    }
    g_installed = true;
}

void remove_creature_call_hooks() {
    for (KyubuId* id : {&g_max_hp_hook, &g_name_hook}) {
        if (*id) Hooks::get().remove("kyubu", *id);
        *id = 0;
    }
    g_installed = false;
    std::lock_guard<std::mutex> lock(g_mu);
    g_max_hp.clear();
    g_name_tag.clear();
    g_max_hp_count = 0;
}

void fill_creature_calls(KyubuApi& a) {
    a.creature_stats_get = k_creature_stats_get;
    a.creature_is_enemy = k_creature_is_enemy;
    a.creature_xp_add = k_creature_xp_add;
    a.creature_max_hp_rule = k_creature_max_hp_rule;
    a.creature_name_tag_rule = k_creature_name_tag_rule;
}

}  // namespace kyubu::game
