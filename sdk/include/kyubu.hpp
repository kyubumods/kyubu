// kyubu.hpp - header-only C++20 convenience layer over kyubu_api.h.
// Nothing here crosses the ABI: it only wraps the C function table.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "kyubu_api.h"

namespace kyubu {

class Mod {
public:
    Mod(const KyubuApi* api, KyubuModHandle self, KyubuSide side) : api_(api), self_(self), side_(side) {}

    const KyubuApi* api() const { return api_; }
    KyubuModHandle handle() const { return self_; }
    KyubuSide side() const { return side_; }

    // ---- logging
    template <typename... A>
    void log(KyubuLogLevel l, const char* f, A... a) const {
        char buf[1024];
        std::snprintf(buf, sizeof buf, f, a...);
        api_->log(self_, l, buf);
    }
    template <typename... A> void info(const char* f, A... a) const { log(KY_LOG_INFO, f, a...); }
    template <typename... A> void warn(const char* f, A... a) const { log(KY_LOG_WARN, f, a...); }
    template <typename... A> void error(const char* f, A... a) const { log(KY_LOG_ERROR, f, a...); }

    // ---- events (the std::function is owned by the Mod object and must outlive the subscription)
    KyubuId on(const char* event, std::function<void(KyubuEvent&)> fn, int32_t priority = 0) {
        auto holder = std::make_unique<std::function<void(KyubuEvent&)>>(std::move(fn));
        KyubuId id = 0;
        auto tramp = [](KyubuEvent* ev, void* user) { (*static_cast<std::function<void(KyubuEvent&)>*>(user))(*ev); };
        if (api_->subscribe(self_, event, KY_SIDE_NONE, priority, tramp, holder.get(), &id) == KY_OK)
            handlers_.push_back(std::move(holder));
        return id;
    }
    template <typename T> static T* data(KyubuEvent& ev) { return static_cast<T*>(ev.data); }
    void cancel(KyubuEvent& ev) const { api_->event_cancel(&ev); }

    // ---- symbols & hooks
    uintptr_t symbol(const char* name) const {
        uintptr_t a = 0;
        return api_->resolve_symbol(name, &a) == KY_OK ? a : 0;
    }
    // Typed function hook: Fn is the exact function pointer type of the target (incl. convention).
    template <typename Fn>
    KyubuId hook(const char* symbol_name, Fn handler, Fn* next, int32_t priority = 0) {
        KyubuId id = 0;
        api_->hook_symbol(self_, symbol_name, reinterpret_cast<void*>(handler), priority, reinterpret_cast<void**>(next), &id);
        return id;
    }
    template <typename Fn>
    KyubuId hook(uintptr_t address, Fn handler, Fn* next, int32_t priority = 0) {
        KyubuId id = 0;
        api_->hook_function(self_, address, reinterpret_cast<void*>(handler), priority, reinterpret_cast<void**>(next), &id);
        return id;
    }
    KyubuId patch(uintptr_t address, std::span<const uint8_t> bytes) {
        KyubuId id = 0;
        api_->patch_bytes(self_, address, bytes.data(), (uint32_t)bytes.size(), &id);
        return id;
    }
    void unhook(KyubuId id) { api_->unhook(self_, id); }

    template <typename T>
    bool read(uintptr_t addr, T& out) const { return api_->mem_read(addr, &out, sizeof(T)) == KY_OK; }
    template <typename T>
    bool write(uintptr_t addr, const T& v) { return api_->mem_write(self_, addr, &v, sizeof(T)) == KY_OK; }

    // ---- registries
    KyubuResult add_model(std::string_view id, std::string_view key) {
        std::string i(id), k(key);
        return api_->registry_add(self_, "kyubu:models", i.c_str(), k.data(), (uint32_t)k.size(), nullptr);
    }
    KyubuResult remap_model(std::string_view vanilla_id, std::string_view key) {
        std::string i(vanilla_id), k(key);
        return api_->registry_remap(self_, "kyubu:models", i.c_str(), k.data(), (uint32_t)k.size());
    }
    uint32_t model_slot(const char* id) const {
        uint32_t n = 0xFFFFFFFFu;
        api_->registry_lookup("kyubu:models", id, &n);
        return n;
    }

    // ---- channels
    KyubuResult send(const char* channel, uint32_t connection, std::span<const uint8_t> data) {
        return api_->channel_send(self_, channel, connection, data.data(), (uint32_t)data.size());
    }

    // ---- game API (docs/game-api.md; API 1.1). Whether a primitive ("world", "handles", ...) is available on this
    // build; `why` gets the reason when it is not (or when the loader is older than 1.1).
    bool has_game() const { return has_member(offsetof(KyubuApi, game_available)); }
    bool game_available(const char* primitive, std::string* why = nullptr) const {
        char buf[512] = {};
        if (!has_game()) {
            if (why) *why = "the loader is older than API 1.1";
            return false;
        }
        KyubuResult r = api_->game_available(primitive, buf, sizeof buf);
        if (r != KY_OK && why) *why = buf;
        return r == KY_OK;
    }
    // The values of a verified mapped enum ("cube::EntityType") in value order; empty, with the reason in `why`, for
    // an unknown or candidate enum.
    struct EnumValue {
        int64_t value;
        std::string name;
    };
    std::vector<EnumValue> game_enum(const char* name, std::string* why = nullptr) const {
        std::vector<EnumValue> out;
        if (!has_member(offsetof(KyubuApi, game_enum))) {
            if (why) *why = "the loader is older than API 1.1";
            return out;
        }
        char buf[512] = {};
        int64_t value = 0;
        for (uint32_t i = 0;; ++i) {
            KyubuResult r = api_->game_enum(name, i, &value, buf, sizeof buf);
            if (r == KY_E_NOT_FOUND && i > 0) return out;   // past the last value
            if (r != KY_OK) {
                if (why) *why = buf[0] ? std::string(buf) : "game_enum failed (result " + std::to_string(r) + ")";
                return {};
            }
            out.push_back({value, buf});
        }
    }
    // The creature functions return the C member's result, or KY_E_UNAVAILABLE when the loader is older than 1.1.
    // A creature's verified state; sets out.size.
    KyubuResult creature_get(KyubuCreature c, KyubuCreatureInfo& out) const {
        if (!has_member(offsetof(KyubuApi, creature_get))) return KY_E_UNAVAILABLE;
        out.size = sizeof out;
        return api_->creature_get(self_, c, &out);
    }
    // The client side's own player (client side only).
    KyubuResult creature_player(KyubuCreature& out) const {
        out = 0;
        if (!has_member(offsetof(KyubuApi, creature_player))) return KY_E_UNAVAILABLE;
        return api_->creature_player(self_, &out);
    }
    // A handle, on this side, of the creature with a game id (creature_get's `id`).
    KyubuResult creature_find(int64_t id, KyubuCreature& out) const {
        out = 0;
        if (!has_member(offsetof(KyubuApi, creature_find))) return KY_E_UNAVAILABLE;
        return api_->creature_find(self_, id, &out);
    }
    // Moves a creature this side owns to pos (x, y, z in units, 65,536 to a block) and stops it.
    KyubuResult creature_teleport(KyubuCreature c, const int64_t pos[3]) const {
        if (!has_member(offsetof(KyubuApi, creature_teleport))) return KY_E_UNAVAILABLE;
        return api_->creature_teleport(self_, c, pos);
    }
    // Sets a creature's KyubuCreatureFlags (all at once; 0 clears); a creature this side owns, Cube.exe only for now.
    KyubuResult creature_set_flags(KyubuCreature c, uint32_t flags) const {
        if (!has_member(offsetof(KyubuApi, creature_set_flags))) return KY_E_UNAVAILABLE;
        return api_->creature_set_flags(self_, c, flags);
    }
    // Creature bodies (1.4, docs/game-api.md "Creature bodies"): pieces on a rig drawn in place of a creature's own parts.
    KyubuResult body_define(const KyubuBodyDesc& desc, KyubuBody* out, char* why = nullptr, uint32_t why_cap = 0) const {
        if (!has_member(offsetof(KyubuApi, body_define))) return KY_E_UNAVAILABLE;
        KyubuBodyDesc d = desc;
        d.size = sizeof d;
        return api_->body_define(self_, &d, out, why, why_cap);
    }
    KyubuResult body_name(KyubuBody body, uint32_t kind, uint32_t index, char* buf, uint32_t cap) const {
        if (!has_member(offsetof(KyubuApi, body_name))) return KY_E_UNAVAILABLE;
        return api_->body_name(self_, body, kind, index, buf, cap);
    }
    KyubuResult creature_body_attach(KyubuCreature c, KyubuBody body, float scale) const {
        if (!has_member(offsetof(KyubuApi, creature_body_attach))) return KY_E_UNAVAILABLE;
        return api_->creature_body_attach(self_, c, body, scale);
    }
    KyubuResult creature_body_play(KyubuCreature c, const char* clip, float start_ms = 0, uint32_t flags = 0, float fade_ms = 0) const {
        if (!has_member(offsetof(KyubuApi, creature_body_play))) return KY_E_UNAVAILABLE;
        return api_->creature_body_play(self_, c, clip, start_ms, flags, fade_ms);
    }
    KyubuResult creature_body_offset(KyubuCreature c, uint32_t part, uint32_t channel, const float* v, uint32_t group = 0) const {
        if (!has_member(offsetof(KyubuApi, creature_body_offset))) return KY_E_UNAVAILABLE;
        return api_->creature_body_offset(self_, c, part, channel, v, group);
    }
    KyubuResult creature_body_weight(KyubuCreature c, uint32_t group, float weight) const {
        if (!has_member(offsetof(KyubuApi, creature_body_weight))) return KY_E_UNAVAILABLE;
        return api_->creature_body_weight(self_, c, group, weight);
    }
    KyubuResult creature_body_read(KyubuCreature c, KyubuBodyState* state, KyubuBodyMarker* markers, uint32_t cap, uint32_t* n) const {
        if (!has_member(offsetof(KyubuApi, creature_body_read))) return KY_E_UNAVAILABLE;
        if (state) state->size = sizeof *state;
        return api_->creature_body_read(self_, c, state, markers, cap, n);
    }
    KyubuResult creature_body_point(KyubuCreature c, const char* piece, const float* p, const char* clip, float t_ms, float* out) const {
        if (!has_member(offsetof(KyubuApi, creature_body_point))) return KY_E_UNAVAILABLE;
        return api_->creature_body_point(self_, c, piece, p, clip, t_ms, out);
    }
    // item_define (a name and a model for an item kind of this mod; see KyubuItemDef). `name` and `model` may be NULL.
    KyubuResult item_define(int type, int sub_type, int material, const char* name, const char* model) const {
        if (!has_member(offsetof(KyubuApi, item_define))) return KY_E_UNAVAILABLE;
        KyubuItemDef d{};
        d.size = sizeof d;
        d.type = type;
        d.sub_type = sub_type;
        d.material = material;
        d.name = name;
        d.model = model;
        return api_->item_define(self_, &d);
    }
    // item_on_use (the callback of an item kind this mod defined; `fn` NULL removes it; see KyubuItemUseFn).
    KyubuResult item_on_use(int type, int sub_type, int material, KyubuItemUseFn fn, void* user) const {
        if (!has_member(offsetof(KyubuApi, item_on_use))) return KY_E_UNAVAILABLE;
        return api_->item_on_use(self_, type, sub_type, material, fn, user);
    }
    // world_drop_item (a ground drop at pos, three int64 of 65,536 to the block; only inside a World step, server side).
    KyubuResult world_drop_item(const KyubuItem& item, const int64_t pos[3]) const {
        if (!has_member(offsetof(KyubuApi, world_drop_item))) return KY_E_UNAVAILABLE;
        return api_->world_drop_item(self_, &item, pos);
    }
    // creature_pet_item_get (the creature's pet item, equipment slot 12; type 0 when empty). Sets item.size itself.
    KyubuResult creature_pet_item_get(KyubuCreature c, KyubuItem* item) const {
        if (!has_member(offsetof(KyubuApi, creature_pet_item_get))) return KY_E_UNAVAILABLE;
        if (!item) return KY_E_INVALID_ARG;
        *item = {};
        item->size = sizeof *item;
        return api_->creature_pet_item_get(self_, c, item);
    }
    // creature_pet_item_equip (the local player's pet slot gets `item` (type 19); the item that was there goes whole to the bags; client side).
    KyubuResult creature_pet_item_equip(KyubuCreature c, KyubuItem item) const {
        if (!has_member(offsetof(KyubuApi, creature_pet_item_equip))) return KY_E_UNAVAILABLE;
        item.size = sizeof item;
        return api_->creature_pet_item_equip(self_, c, &item);
    }
    // creature_combat_target (the id the game's combat AI targets for c, 0 for none; server side).
    KyubuResult creature_combat_target(KyubuCreature c, int64_t* id) const {
        if (!has_member(offsetof(KyubuApi, creature_combat_target))) return KY_E_UNAVAILABLE;
        return api_->creature_combat_target(self_, c, id);
    }
    // pet_ride_rule (this mod's rule for pets of an entity type: nonzero from fn lets the local player ride; fn NULL removes it; client side).
    KyubuResult pet_ride_rule(int32_t entity_type, KyubuRideRuleFn fn, void* user) const {
        if (!has_member(offsetof(KyubuApi, pet_ride_rule))) return KY_E_UNAVAILABLE;
        return api_->pet_ride_rule(self_, entity_type, fn, user);
    }
    // creature_stamina_get / _set (the player's stamina bar, 0 to 1, the one climbing and gliding spend; client side).
    KyubuResult creature_stamina_get(KyubuCreature c, float* out) const {
        if (!has_member(offsetof(KyubuApi, creature_stamina_get))) return KY_E_UNAVAILABLE;
        return api_->creature_stamina_get(self_, c, out);
    }
    KyubuResult creature_stamina_set(KyubuCreature c, float value) const {
        if (!has_member(offsetof(KyubuApi, creature_stamina_set))) return KY_E_UNAVAILABLE;
        return api_->creature_stamina_set(self_, c, value);
    }
    // creature_list ... creature_equipment_get (1.6): see kyubu_api.h.
    KyubuResult creature_list(const KyubuCreatureQuery* query, KyubuCreature* out, uint32_t cap, uint32_t* count) const {
        if (!has_member(offsetof(KyubuApi, creature_list))) return KY_E_UNAVAILABLE;
        return api_->creature_list(self_, query, out, cap, count);
    }
    KyubuResult creature_threat_list(KyubuCreature c, KyubuThreat* out, uint32_t cap, uint32_t* count) const {
        if (!has_member(offsetof(KyubuApi, creature_threat_list))) return KY_E_UNAVAILABLE;
        return api_->creature_threat_list(self_, c, out, cap, count);
    }
    KyubuResult creature_threats_on(KyubuCreature target, float radius, KyubuThreat* out, uint32_t cap, uint32_t* count) const {
        if (!has_member(offsetof(KyubuApi, creature_threats_on))) return KY_E_UNAVAILABLE;
        return api_->creature_threats_on(self_, target, radius, out, cap, count);
    }
    KyubuResult creature_threat_set(KyubuCreature c, int64_t id, float value) const {
        if (!has_member(offsetof(KyubuApi, creature_threat_set))) return KY_E_UNAVAILABLE;
        return api_->creature_threat_set(self_, c, id, value);
    }
    KyubuResult creature_threat_erase(KyubuCreature c, int64_t id) const {
        if (!has_member(offsetof(KyubuApi, creature_threat_erase))) return KY_E_UNAVAILABLE;
        return api_->creature_threat_erase(self_, c, id);
    }
    KyubuResult creature_hp_multiplier_set(KyubuCreature c, float multiplier) const {
        if (!has_member(offsetof(KyubuApi, creature_hp_multiplier_set))) return KY_E_UNAVAILABLE;
        return api_->creature_hp_multiplier_set(self_, c, multiplier);
    }
    KyubuResult creature_name_get(KyubuCreature c, char* out, uint32_t cap) const {
        if (!has_member(offsetof(KyubuApi, creature_name_get))) return KY_E_UNAVAILABLE;
        return api_->creature_name_get(self_, c, out, cap);
    }
    KyubuResult creature_name_set(KyubuCreature c, const char* name) const {
        if (!has_member(offsetof(KyubuApi, creature_name_set))) return KY_E_UNAVAILABLE;
        return api_->creature_name_set(self_, c, name);
    }
    KyubuResult creature_equipment_get(KyubuCreature c, uint32_t slot, KyubuItem* out) const {
        if (!has_member(offsetof(KyubuApi, creature_equipment_get))) return KY_E_UNAVAILABLE;
        return api_->creature_equipment_get(self_, c, slot, out);
    }
    KyubuResult creature_stats_get(KyubuCreature c, KyubuCreatureStats* out) const {
        if (!has_member(offsetof(KyubuApi, creature_stats_get))) return KY_E_UNAVAILABLE;
        return api_->creature_stats_get(self_, c, out);
    }
    KyubuResult creature_is_enemy(KyubuCreature a, KyubuCreature b, int32_t* out) const {
        if (!has_member(offsetof(KyubuApi, creature_is_enemy))) return KY_E_UNAVAILABLE;
        return api_->creature_is_enemy(self_, a, b, out);
    }
    KyubuResult creature_xp_add(KyubuCreature c, int32_t amount) const {
        if (!has_member(offsetof(KyubuApi, creature_xp_add))) return KY_E_UNAVAILABLE;
        return api_->creature_xp_add(self_, c, amount);
    }
    KyubuResult creature_max_hp_rule(KyubuMaxHpRuleFn fn, void* user) const {
        if (!has_member(offsetof(KyubuApi, creature_max_hp_rule))) return KY_E_UNAVAILABLE;
        return api_->creature_max_hp_rule(self_, fn, user);
    }
    KyubuResult creature_name_tag_rule(KyubuNameTagFn fn, void* user) const {
        if (!has_member(offsetof(KyubuApi, creature_name_tag_rule))) return KY_E_UNAVAILABLE;
        return api_->creature_name_tag_rule(self_, fn, user);
    }
    // creature_box_set (the hit box in blocks, box[3] = x, y, z; each 0.05 to 64).
    KyubuResult creature_box_set(KyubuCreature c, const float* box) const {
        if (!has_member(offsetof(KyubuApi, creature_box_set))) return KY_E_UNAVAILABLE;
        return api_->creature_box_set(self_, c, box);
    }
    // Creature kinds (1.7, docs/game-api.md "Creature kinds"). creature_spawn takes one in KyubuSpawn.kind.
    KyubuResult creature_kind_of(KyubuCreature c, char* buf, uint32_t cap) const {
        if (!has_member(offsetof(KyubuApi, creature_kind_of))) return KY_E_UNAVAILABLE;
        return api_->creature_kind_of(self_, c, buf, cap);
    }
    KyubuResult creature_kind_list(uint32_t index, KyubuCreatureKind& out) const {
        if (!has_member(offsetof(KyubuApi, creature_kind_list))) return KY_E_UNAVAILABLE;
        out.size = sizeof out;
        return api_->creature_kind_list(self_, index, &out);
    }
    KyubuResult creature_body_fill(KyubuCreature c, float fill) const {
        if (!has_member(offsetof(KyubuApi, creature_body_fill))) return KY_E_UNAVAILABLE;
        return api_->creature_body_fill(self_, c, fill);
    }
    KyubuResult creature_body_rate(KyubuCreature c, float rate) const {
        if (!has_member(offsetof(KyubuApi, creature_body_rate))) return KY_E_UNAVAILABLE;
        return api_->creature_body_rate(self_, c, rate);
    }
    KyubuResult creature_set_yaw(KyubuCreature c, float yaw) const {
        if (!has_member(offsetof(KyubuApi, creature_set_yaw))) return KY_E_UNAVAILABLE;
        return api_->creature_set_yaw(self_, c, yaw);
    }
    // Puts an item into a creature's bags (client side: the local player's); sets item.size.
    KyubuResult creature_give_item(KyubuCreature c, KyubuItem item) const {
        if (!has_member(offsetof(KyubuApi, creature_give_item))) return KY_E_UNAVAILABLE;
        item.size = sizeof item;
        return api_->creature_give_item(self_, c, &item);
    }
    // One of the game's own particle effects (client side; docs/game-api.md, particle_spawn); sets p.size.
    KyubuResult particle_spawn(KyubuParticle p) const {
        if (!has_member(offsetof(KyubuApi, particle_spawn))) return KY_E_UNAVAILABLE;
        p.size = sizeof p;
        return api_->particle_spawn(self_, &p);
    }
    // A file of the sound archive by name, and one of the game's sounds by id (client side; docs/game-api.md, sound_play). The
    // plain forms play it at the camera; the others take a KyubuSound and set its size.
    KyubuResult sound_play(const char* name) const {
        if (!has_member(offsetof(KyubuApi, sound_play))) return KY_E_UNAVAILABLE;
        return api_->sound_play(self_, name, nullptr);
    }
    KyubuResult sound_play(const char* name, KyubuSound s) const {
        if (!has_member(offsetof(KyubuApi, sound_play))) return KY_E_UNAVAILABLE;
        s.size = sizeof s;
        return api_->sound_play(self_, name, &s);
    }
    KyubuResult sound_play_game(uint32_t id) const {
        if (!has_member(offsetof(KyubuApi, sound_play_game))) return KY_E_UNAVAILABLE;
        return api_->sound_play_game(self_, id, nullptr);
    }
    KyubuResult sound_play_game(uint32_t id, KyubuSound s) const {
        if (!has_member(offsetof(KyubuApi, sound_play_game))) return KY_E_UNAVAILABLE;
        s.size = sizeof s;
        return api_->sound_play_game(self_, id, &s);
    }
    KyubuResult game_option_get(uint32_t option, int32_t& value) const {
        if (!has_member(offsetof(KyubuApi, game_option_get))) return KY_E_UNAVAILABLE;
        return api_->game_option_get(self_, option, &value);
    }
    // The time of day, milliseconds from midnight.
    KyubuResult world_time_get(int32_t& ms_of_day) const {
        if (!has_member(offsetof(KyubuApi, world_time_get))) return KY_E_UNAVAILABLE;
        return api_->world_time_get(self_, &ms_of_day);
    }
    KyubuResult world_time_set(int32_t ms_of_day) const {
        if (!has_member(offsetof(KyubuApi, world_time_set))) return KY_E_UNAVAILABLE;
        return api_->world_time_set(self_, ms_of_day);
    }
    // Where the camera is and looks (client side); sets out.size.
    KyubuResult camera_get(KyubuCamera& out) const {
        if (!has_member(offsetof(KyubuApi, camera_get))) return KY_E_UNAVAILABLE;
        out.size = sizeof out;
        return api_->camera_get(self_, &out);
    }
    // 1.6: the game's own interface (kyubu_api.h, ui_node_game and after). Set the `size` of the structs you pass.
    KyubuResult ui_node_game(const char* key, KyubuUiNode* out) const {
        if (!has_member(offsetof(KyubuApi, ui_node_game))) return KY_E_UNAVAILABLE;
        return api_->ui_node_game(self_, key, out);
    }
    KyubuResult ui_node_clone(uintptr_t node, uintptr_t parent, uintptr_t* out) const {
        if (!has_member(offsetof(KyubuApi, ui_node_clone))) return KY_E_UNAVAILABLE;
        return api_->ui_node_clone(self_, node, parent, out);
    }
    KyubuResult ui_node_set_parent(uintptr_t node, uintptr_t parent) const {
        if (!has_member(offsetof(KyubuApi, ui_node_set_parent))) return KY_E_UNAVAILABLE;
        return api_->ui_node_set_parent(self_, node, parent);
    }
    KyubuResult ui_node_set_visible(uintptr_t node, bool visible) const {
        if (!has_member(offsetof(KyubuApi, ui_node_set_visible))) return KY_E_UNAVAILABLE;
        return api_->ui_node_set_visible(self_, node, visible ? 1 : 0);
    }
    KyubuResult ui_node_set_text(uintptr_t node, const char* child, const char* utf8) const {
        if (!has_member(offsetof(KyubuApi, ui_node_set_text))) return KY_E_UNAVAILABLE;
        return api_->ui_node_set_text(self_, node, child, utf8);
    }
    KyubuResult ui_node_transform_get(uintptr_t node, KyubuUiTransform* out) const {
        if (!has_member(offsetof(KyubuApi, ui_node_transform_get))) return KY_E_UNAVAILABLE;
        return api_->ui_node_transform_get(self_, node, out);
    }
    KyubuResult ui_node_transform_set(uintptr_t node, const KyubuUiTransform& in) const {
        if (!has_member(offsetof(KyubuApi, ui_node_transform_set))) return KY_E_UNAVAILABLE;
        return api_->ui_node_transform_set(self_, node, &in);
    }
    KyubuResult ui_node_stretch(uintptr_t node, float add_width, float add_height) const {
        if (!has_member(offsetof(KyubuApi, ui_node_stretch))) return KY_E_UNAVAILABLE;
        return api_->ui_node_stretch(self_, node, add_width, add_height);
    }
    KyubuResult ui_text_style_get(uintptr_t node, KyubuUiTextStyle* out) const {
        if (!has_member(offsetof(KyubuApi, ui_text_style_get))) return KY_E_UNAVAILABLE;
        return api_->ui_text_style_get(self_, node, out);
    }
    KyubuResult ui_text_style_set(uintptr_t node, const KyubuUiTextStyle& in) const {
        if (!has_member(offsetof(KyubuApi, ui_text_style_set))) return KY_E_UNAVAILABLE;
        return api_->ui_text_style_set(self_, node, &in);
    }
    KyubuResult ui_node_cursor(uintptr_t node, float* x, float* y) const {
        if (!has_member(offsetof(KyubuApi, ui_node_cursor))) return KY_E_UNAVAILABLE;
        return api_->ui_node_cursor(self_, node, x, y);
    }
    KyubuResult ui_node_on_click(uintptr_t node, KyubuUiClickFn fn, void* user, KyubuId* out) const {
        if (!has_member(offsetof(KyubuApi, ui_node_on_click))) return KY_E_UNAVAILABLE;
        return api_->ui_node_on_click(self_, node, fn, user, out);
    }
    KyubuResult ui_widget_create(uintptr_t parent, KyubuUiDrawFn fn, void* user, uintptr_t* node, KyubuId* out) const {
        if (!has_member(offsetof(KyubuApi, ui_widget_create))) return KY_E_UNAVAILABLE;
        return api_->ui_widget_create(self_, parent, fn, user, node, out);
    }
    KyubuResult ui_text_draw(const KyubuUiText& text) const {
        if (!has_member(offsetof(KyubuApi, ui_text_draw))) return KY_E_UNAVAILABLE;
        return api_->ui_text_draw(self_, &text);
    }
    KyubuResult ui_text_width(const char* utf8, float text_size, float* width) const {
        if (!has_member(offsetof(KyubuApi, ui_text_width))) return KY_E_UNAVAILABLE;
        return api_->ui_text_width(self_, utf8, text_size, width);
    }
    KyubuResult title_item_add(const KyubuTitleItem& item, KyubuId* out) const {
        if (!has_member(offsetof(KyubuApi, title_item_add))) return KY_E_UNAVAILABLE;
        return api_->title_item_add(self_, &item, out);
    }
    KyubuResult title_items_hide(bool hidden) const {
        if (!has_member(offsetof(KyubuApi, title_items_hide))) return KY_E_UNAVAILABLE;
        return api_->title_items_hide(self_, hidden ? 1 : 0);
    }
    KyubuResult ui_remove(KyubuId id) const {
        if (!has_member(offsetof(KyubuApi, ui_remove))) return KY_E_UNAVAILABLE;
        return api_->ui_remove(self_, id);
    }
    // A point light of the mod (client side; docs/game-api.md, light_spawn); sets l.size.
    KyubuResult light_spawn(KyubuLight l, uint32_t* id) const {
        if (!has_member(offsetof(KyubuApi, light_spawn))) return KY_E_UNAVAILABLE;
        l.size = sizeof l;
        return api_->light_spawn(self_, &l, id);
    }
    KyubuResult light_set(uint32_t id, KyubuLight l) const {
        if (!has_member(offsetof(KyubuApi, light_set))) return KY_E_UNAVAILABLE;
        l.size = sizeof l;
        return api_->light_set(self_, id, &l);
    }
    KyubuResult light_remove(uint32_t id) const {
        if (!has_member(offsetof(KyubuApi, light_remove))) return KY_E_UNAVAILABLE;
        return api_->light_remove(self_, id);
    }
    // Builds a creature the game's way (server side only); sets spawn.size.
    KyubuResult creature_spawn(KyubuSpawn spawn, KyubuCreature& out) {
        out = 0;
        if (!has_member(offsetof(KyubuApi, creature_spawn))) return KY_E_UNAVAILABLE;
        spawn.size = sizeof spawn;
        return api_->creature_spawn(self_, &spawn, &out);
    }

    // ---- abilities (docs/abilities.md; API 1.1). Each returns the C member's result, or KY_E_UNAVAILABLE when the
    // loader is older than the member. Ids come back in a KY_ABILITY_ID_MAX buffer, which holds any id.
    // Register phase only; sets def.size.
    KyubuResult ability_define(const char* id, KyubuAbilityDef def) {
        if (!has_member(offsetof(KyubuApi, ability_define))) return KY_E_UNAVAILABLE;
        def.size = sizeof def;
        return api_->ability_define(self_, id, &def);
    }
    KyubuResult ability_number(const char* id, uint32_t& out) const {
        out = 0;
        if (!has_member(offsetof(KyubuApi, ability_number))) return KY_E_UNAVAILABLE;
        return api_->ability_number(id, &out);
    }
    KyubuResult ability_name(uint32_t number, std::string& out) const {
        out.clear();
        if (!has_member(offsetof(KyubuApi, ability_name))) return KY_E_UNAVAILABLE;
        char buf[KY_ABILITY_ID_MAX] = {};
        KyubuResult r = api_->ability_name(number, buf, sizeof buf);
        if (r == KY_OK) out = buf;
        return r;
    }
    // The ability at `index` in number order; `count` (may be NULL) gets how many there are.
    KyubuResult ability_list(uint32_t index, std::string& id, uint32_t& number, uint32_t* count = nullptr) const {
        id.clear();
        number = 0;
        if (!has_member(offsetof(KyubuApi, ability_list))) return KY_E_UNAVAILABLE;
        char buf[KY_ABILITY_ID_MAX] = {};
        KyubuResult r = api_->ability_list(index, buf, sizeof buf, &number, count);
        if (r == KY_OK) id = buf;
        return r;
    }
    // The ability that holds the fourth slot of a class (cube::ClassType 1 to 4) and specialization (0 or 1).
    KyubuResult ability_slot_owner(int32_t class_type, int32_t specialization, std::string& id, uint32_t& number) const {
        id.clear();
        number = 0;
        if (!has_member(offsetof(KyubuApi, ability_slot_owner))) return KY_E_UNAVAILABLE;
        char buf[KY_ABILITY_ID_MAX] = {};
        KyubuResult r = api_->ability_slot_owner(class_type, specialization, buf, sizeof buf, &number);
        if (r == KY_OK) id = buf;
        return r;
    }
    // The ability a creature is in; sets out.size.
    KyubuResult ability_get(KyubuCreature c, KyubuAbilityInfo& out) const {
        if (!has_member(offsetof(KyubuApi, ability_get))) return KY_E_UNAVAILABLE;
        out.size = sizeof out;
        return api_->ability_get(self_, c, &out);
    }
    // The milliseconds of cooldown the creature has left for the ability `number`.
    KyubuResult ability_cooldown(KyubuCreature c, uint32_t number, uint32_t& out_ms) const {
        out_ms = 0;
        if (!has_member(offsetof(KyubuApi, ability_cooldown))) return KY_E_UNAVAILABLE;
        return api_->ability_cooldown(self_, c, number, &out_ms);
    }
    // Sets the cooldown left (0 gives it back); on Server.exe also when the server admits the ability again.
    KyubuResult ability_cooldown_set(KyubuCreature c, uint32_t number, uint32_t ms) const {
        if (!has_member(offsetof(KyubuApi, ability_cooldown_set))) return KY_E_UNAVAILABLE;
        return api_->ability_cooldown_set(self_, c, number, ms);
    }
    // The block at block x, y, z of this side's World; KY_E_NOT_FOUND for a place in no loaded zone ("unknown").
    KyubuResult world_block(int32_t x, int32_t y, int32_t z, KyubuBlock* out) const {
        if (!has_member(offsetof(KyubuApi, world_block))) return KY_E_UNAVAILABLE;
        return api_->world_block(self_, x, y, z, out);
    }
    KyubuResult creature_hit(KyubuCreature attacker, KyubuCreature target, const KyubuHit* hit, int* landed = nullptr) const {
        if (!has_member(offsetof(KyubuApi, creature_hit))) return KY_E_UNAVAILABLE;
        return api_->creature_hit(self_, attacker, target, hit, landed);
    }
    // A creature's movement and combat state; set writes the parts `in.fields` names (a creature this side owns).
    KyubuResult creature_state_get(KyubuCreature c, KyubuCreatureState* out) const {
        if (!has_member(offsetof(KyubuApi, creature_state_get))) return KY_E_UNAVAILABLE;
        return api_->creature_state_get(self_, c, out);
    }
    KyubuResult creature_state_set(KyubuCreature c, const KyubuCreatureState* in) const {
        if (!has_member(offsetof(KyubuApi, creature_state_set))) return KY_E_UNAVAILABLE;
        return api_->creature_state_set(self_, c, in);
    }
    // Server.exe: the projectile packets joined clients sent since the last take, and a projectile pushed into the World's list.
    KyubuResult shot_take(KyubuShot* out, uint32_t max, uint32_t* count) const {
        if (!has_member(offsetof(KyubuApi, shot_take))) return KY_E_UNAVAILABLE;
        return api_->shot_take(self_, out, max, count);
    }
    KyubuResult projectile_push(const uint8_t* data, uint32_t len) const {
        if (!has_member(offsetof(KyubuApi, projectile_push))) return KY_E_UNAVAILABLE;
        return api_->projectile_push(self_, data, len);
    }
    // The block calls of worldgen.zone (only inside its handler): the zone being generated; writes outside it are not made.
    KyubuResult worldgen_block_get(int32_t x, int32_t y, int32_t z, KyubuBlock* out) const {
        if (!has_member(offsetof(KyubuApi, worldgen_block_get))) return KY_E_UNAVAILABLE;
        return api_->worldgen_block_get(self_, x, y, z, out);
    }
    KyubuResult worldgen_block_set(int32_t x, int32_t y, int32_t z, const KyubuBlock& block) const {
        if (!has_member(offsetof(KyubuApi, worldgen_block_set))) return KY_E_UNAVAILABLE;
        return api_->worldgen_block_set(self_, x, y, z, &block);
    }
    // The same for many blocks in one call (KY_E_UNAVAILABLE from a loader without them).
    KyubuResult worldgen_blocks_get(KyubuWorldgenCell* cells, uint32_t count) const {
        if (!has_member(offsetof(KyubuApi, worldgen_blocks_get))) return KY_E_UNAVAILABLE;
        return api_->worldgen_blocks_get(self_, cells, count);
    }
    KyubuResult worldgen_blocks_set(const KyubuWorldgenCell* cells, uint32_t count, uint32_t* written = nullptr) const {
        if (!has_member(offsetof(KyubuApi, worldgen_blocks_set))) return KY_E_UNAVAILABLE;
        return api_->worldgen_blocks_set(self_, cells, count, written);
    }
    KyubuResult worldgen_fill(int32_t x0, int32_t y0, int32_t z0, int32_t x1, int32_t y1, int32_t z1, const KyubuBlock& block,
                              uint32_t* written = nullptr, uint32_t* clipped = nullptr) const {
        if (!has_member(offsetof(KyubuApi, worldgen_fill))) return KY_E_UNAVAILABLE;
        return api_->worldgen_fill(self_, x0, y0, z0, x1, y1, z1, &block, written, clipped);
    }
    KyubuResult worldgen_stamp(const KyubuVoxelModel& model, int32_t x, int32_t y, int32_t z, int32_t rotation = 0, uint32_t flags = 0,
                               uint32_t* written = nullptr, uint32_t* clipped = nullptr) const {
        if (!has_member(offsetof(KyubuApi, worldgen_stamp))) return KY_E_UNAVAILABLE;
        return api_->worldgen_stamp(self_, &model, x, y, z, rotation, flags, written, clipped);
    }
    // Objects, lights and spawns of the zone being generated (only inside worldgen.zone; spawns only where creatures are owned).
    KyubuResult worldgen_object_add(const KyubuWorldgenObject& object, uint32_t* index = nullptr) const {
        if (!has_member(offsetof(KyubuApi, worldgen_object_add))) return KY_E_UNAVAILABLE;
        return api_->worldgen_object_add(self_, &object, index);
    }
    KyubuResult worldgen_light_add(const KyubuWorldgenLight& light) const {
        if (!has_member(offsetof(KyubuApi, worldgen_light_add))) return KY_E_UNAVAILABLE;
        return api_->worldgen_light_add(self_, &light);
    }
    KyubuResult worldgen_spawn_add(const KyubuWorldgenSpawn& spawn, int64_t* creature_id = nullptr) const {
        if (!has_member(offsetof(KyubuApi, worldgen_spawn_add))) return KY_E_UNAVAILABLE;
        return api_->worldgen_spawn_add(self_, &spawn, creature_id);
    }
    // The ground of a column and the zone's site (only inside worldgen.zone).
    // Removes the plants (grass, flowers) of the zone being generated in the block box min..max, ends included (docs/game-api.md,
    // worldgen_plants_remove); removed may be null.
    KyubuResult worldgen_plants_remove(const int32_t min[3], const int32_t max[3], uint32_t* removed = nullptr) const {
        if (!has_member(offsetof(KyubuApi, worldgen_plants_remove))) return KY_E_UNAVAILABLE;
        return api_->worldgen_plants_remove(self_, min, max, removed);
    }
    // Random loot into a chest worldgen_object_add added in this event (docs/game-api.md, worldgen_chest_stock).
    KyubuResult worldgen_chest_stock(uint32_t index, int32_t level, int32_t rarity, uint32_t count) const {
        if (!has_member(offsetof(KyubuApi, worldgen_chest_stock))) return KY_E_UNAVAILABLE;
        return api_->worldgen_chest_stock(self_, index, level, rarity, count);
    }
    // The render-loop draw hook (client side; docs/game-api.md, render_draw_register). `fn(frame, user)` runs once a frame at the end of
    // the plant pass; draw with render_model_draw inside it.
    KyubuResult render_draw_register(KyubuDrawFn fn, void* user, KyubuId* id) const {
        if (!has_member(offsetof(KyubuApi, render_draw_register))) return KY_E_UNAVAILABLE;
        return api_->render_draw_register(self_, fn, user, id);
    }
    // 1.6: render_draw_register at a moment of the frame, KY_DRAW_*.
    KyubuResult render_draw_register_at(uint32_t stage, KyubuDrawFn fn, void* user, KyubuId* id) const {
        if (!has_member(offsetof(KyubuApi, render_draw_register_at))) return KY_E_UNAVAILABLE;
        return api_->render_draw_register_at(self_, stage, fn, user, id);
    }
    // 1.6: creature visuals (client side; docs/game-api.md, creature_set_tint and after).
    KyubuResult creature_set_tint(KyubuCreature c, const float* rgb) const {
        if (!has_member(offsetof(KyubuApi, creature_set_tint))) return KY_E_UNAVAILABLE;
        return api_->creature_set_tint(self_, c, rgb);
    }
    KyubuResult creature_marker_set(KyubuCreature c, int32_t model_slot, float max_scale = 0.0f) const {
        if (!has_member(offsetof(KyubuApi, creature_marker_set))) return KY_E_UNAVAILABLE;
        return api_->creature_marker_set(self_, c, model_slot, max_scale);
    }
    KyubuResult creature_pose_freeze(KyubuCreature c, bool frozen) const {
        if (!has_member(offsetof(KyubuApi, creature_pose_freeze))) return KY_E_UNAVAILABLE;
        return api_->creature_pose_freeze(self_, c, frozen ? 1 : 0);
    }
    // *id 0 makes a copy; sets copy.size.
    KyubuResult creature_copy_set(KyubuCreature c, KyubuCreatureCopy copy, KyubuId* id) const {
        if (!has_member(offsetof(KyubuApi, creature_copy_set))) return KY_E_UNAVAILABLE;
        copy.size = sizeof copy;
        return api_->creature_copy_set(self_, c, &copy, id);
    }
    KyubuResult creature_copy_remove(KyubuId id) const {
        if (!has_member(offsetof(KyubuApi, creature_copy_remove))) return KY_E_UNAVAILABLE;
        return api_->creature_copy_remove(self_, id);
    }
    // Sets out.size.
    KyubuResult area_plus_levels_set(const int32_t* levels) const {
        if (!has_member(offsetof(KyubuApi, area_plus_levels_set))) return KY_E_UNAVAILABLE;
        return api_->area_plus_levels_set(self_, levels);
    }
    KyubuResult item_use_rule(KyubuItemRuleFn rule, void* user = nullptr) const {
        if (!has_member(offsetof(KyubuApi, item_use_rule))) return KY_E_UNAVAILABLE;
        return api_->item_use_rule(self_, rule, user);
    }
    KyubuResult item_equip_rule(KyubuItemRuleFn rule, void* user = nullptr) const {
        if (!has_member(offsetof(KyubuApi, item_equip_rule))) return KY_E_UNAVAILABLE;
        return api_->item_equip_rule(self_, rule, user);
    }
    KyubuResult creature_recipe_count(KyubuCreature c, uint32_t& out) const {
        if (!has_member(offsetof(KyubuApi, creature_recipe_count))) return KY_E_UNAVAILABLE;
        return api_->creature_recipe_count(self_, c, &out);
    }
    KyubuResult creature_recipe_get(KyubuCreature c, uint32_t index, KyubuItem& out) const {
        if (!has_member(offsetof(KyubuApi, creature_recipe_get))) return KY_E_UNAVAILABLE;
        out.size = sizeof out;
        return api_->creature_recipe_get(self_, c, index, &out);
    }
    KyubuResult creature_recipe_set(KyubuCreature c, uint32_t index, const KyubuItem& item) const {
        if (!has_member(offsetof(KyubuApi, creature_recipe_set))) return KY_E_UNAVAILABLE;
        return api_->creature_recipe_set(self_, c, index, &item);
    }
    KyubuResult net_disconnect(uintptr_t connection) const {
        if (!has_member(offsetof(KyubuApi, net_disconnect))) return KY_E_UNAVAILABLE;
        return api_->net_disconnect(self_, connection);
    }
    // 1.8: false on a loader without the call, as on a server without the guard.
    bool server_guard_active() const {
        uint32_t on = 0;
        return has_member(offsetof(KyubuApi, server_guard_active)) && api_->server_guard_active(self_, &on) == KY_OK && on;
    }
    // 1.8: the password of the server the game connects to next ("" for none).
    KyubuResult join_password_set(const char* password) const {
        if (!has_member(offsetof(KyubuApi, join_password_set))) return KY_E_UNAVAILABLE;
        return api_->join_password_set(self_, password);
    }

    // 1.9: the join gate and server folders (docs/mods.md, "Server folders"). Check has_server_folders() for the latter.
    bool has_server_folders() const { return has_member(offsetof(KyubuApi, server_folder_option_get)); }
    KyubuResult join_gate_value(uint32_t& out) const {
        if (!has_member(offsetof(KyubuApi, join_gate_value))) return KY_E_UNAVAILABLE;
        return api_->join_gate_value(self_, &out);
    }
    uint32_t join_gate_mod_count() const {
        return has_member(offsetof(KyubuApi, join_gate_mod_count)) ? api_->join_gate_mod_count(self_) : 0u;
    }
    KyubuResult join_gate_mod_get(uint32_t index, KyubuGateMod& out) const {
        if (!has_member(offsetof(KyubuApi, join_gate_mod_get))) return KY_E_UNAVAILABLE;
        out.size = sizeof out;
        return api_->join_gate_mod_get(self_, index, &out);
    }
    KyubuResult server_password_get(char* buf, uint32_t cap) const {
        if (!has_member(offsetof(KyubuApi, server_password_get))) return KY_E_UNAVAILABLE;
        return api_->server_password_get(self_, buf, cap);
    }
    uint32_t mods_world_option_count(const char* id) const {
        return has_server_folders() ? api_->mods_world_option_count(self_, id) : 0u;
    }
    KyubuResult mods_world_option_get(const char* id, uint32_t index, KyubuOptionInfo& out) const {
        return has_server_folders() ? api_->mods_world_option_get(self_, id, index, &out) : KY_E_UNAVAILABLE;
    }
    KyubuResult server_folder_mods_set(const char* folder, const char* const* ids, uint32_t count) const {
        return has_server_folders() ? api_->server_folder_mods_set(self_, folder, ids, count) : KY_E_UNAVAILABLE;
    }
    KyubuResult server_folder_password_set(const char* folder, const char* password) const {
        return has_server_folders() ? api_->server_folder_password_set(self_, folder, password) : KY_E_UNAVAILABLE;
    }
    KyubuResult server_folder_seed_set(const char* folder, int32_t seed) const {
        return has_server_folders() ? api_->server_folder_seed_set(self_, folder, seed) : KY_E_UNAVAILABLE;
    }
    KyubuResult server_folder_seed_get(const char* folder, int32_t& seed, uint32_t& has_world) const {
        return has_server_folders() ? api_->server_folder_seed_get(self_, folder, &seed, &has_world) : KY_E_UNAVAILABLE;
    }
    KyubuResult server_folder_option_set(const char* folder, const char* mod, const char* key, const char* value) const {
        return has_server_folders() ? api_->server_folder_option_set(self_, folder, mod, key, value) : KY_E_UNAVAILABLE;
    }
    KyubuResult server_folder_option_get(const char* folder, const char* mod, const char* key, char* buf, uint32_t cap) const {
        return has_server_folders() ? api_->server_folder_option_get(self_, folder, mod, key, buf, cap) : KY_E_UNAVAILABLE;
    }

    // 1.10: model props (docs/game-api.md, "Model props"), client side. Sets each prop's size; an empty span ends the group.
    KyubuResult prop_group_set(uint64_t key, std::span<KyubuModelProp> props, const KyubuPropGroup* group = nullptr) const {
        if (!has_member(offsetof(KyubuApi, prop_group_remove))) return KY_E_UNAVAILABLE;
        for (KyubuModelProp& p : props) p.size = sizeof p;
        return api_->prop_group_set(self_, key, props.data(), uint32_t(props.size()), group);
    }
    KyubuResult prop_group_remove(uint64_t key) const {
        if (!has_member(offsetof(KyubuApi, prop_group_remove))) return KY_E_UNAVAILABLE;
        return api_->prop_group_remove(self_, key);
    }
    // 1.10: what this server answers a game that asks on its port what it is, server side.
    KyubuResult server_info_set(const char* info) const {
        if (!has_member(offsetof(KyubuApi, server_info_set))) return KY_E_UNAVAILABLE;
        return api_->server_info_set(self_, info);
    }
    KyubuResult creature_part_transform(KyubuCreature c, uint32_t part, KyubuCreaturePart& out) const {
        if (!has_member(offsetof(KyubuApi, creature_part_transform))) return KY_E_UNAVAILABLE;
        out.size = sizeof out;
        return api_->creature_part_transform(self_, c, part, &out);
    }
    KyubuResult render_draw_unregister(KyubuId id) const {
        if (!has_member(offsetof(KyubuApi, render_draw_unregister))) return KY_E_UNAVAILABLE;
        return api_->render_draw_unregister(self_, id);
    }
    KyubuResult render_model_draw(const KyubuDrawFrame* frame, int32_t model_slot, const float world[16], float opacity = 1.0f) const {
        if (!has_member(offsetof(KyubuApi, render_model_draw))) return KY_E_UNAVAILABLE;
        return api_->render_model_draw(self_, frame, model_slot, world, opacity);
    }
    // render_model_draw with the terrain's block light, chunk lights and optional metal shimmer (docs/game-api.md, render_model_draw_look).
    KyubuResult render_model_draw_look(const KyubuDrawFrame* frame, int32_t model_slot, const float world[16], const KyubuModelLook& look) const {
        if (!has_member(offsetof(KyubuApi, render_model_draw_look))) return KY_E_UNAVAILABLE;
        return api_->render_model_draw_look(self_, frame, model_slot, world, &look);
    }
    KyubuResult worldgen_ground_height(int32_t x, int32_t y, int32_t* z, uint32_t flags = 0) const {
        if (!has_member(offsetof(KyubuApi, worldgen_ground_height))) return KY_E_UNAVAILABLE;
        return api_->worldgen_ground_height(self_, x, y, flags, z);
    }
    KyubuResult worldgen_site(KyubuWorldgenSite* out) const {
        if (!has_member(offsetof(KyubuApi, worldgen_site))) return KY_E_UNAVAILABLE;
        return api_->worldgen_site(self_, out);
    }
    KyubuResult structure_register(const char* id, KyubuStructureGenerator generator, void* user = nullptr) const {
        if (!has_member(offsetof(KyubuApi, structure_register))) return KY_E_UNAVAILABLE;
        return api_->structure_register(self_, id, generator, user);
    }
    KyubuResult structure_find(const char* id, int32_t x, int32_t y, int32_t radius, KyubuStructureInstance* out, uint32_t max,
                               uint32_t* count) const {
        if (!has_member(offsetof(KyubuApi, structure_find))) return KY_E_UNAVAILABLE;
        return api_->structure_find(self_, id, x, y, radius, out, max, count);
    }
    KyubuResult structure_layout(const char* id, int32_t x, int32_t y, KyubuStructureLayout* out, KyubuStructurePiece* pieces = nullptr,
                                 uint32_t max = 0, uint32_t* count = nullptr) const {
        if (!has_member(offsetof(KyubuApi, structure_layout))) return KY_E_UNAVAILABLE;
        return api_->structure_layout(self_, id, x, y, out, pieces, max, count);
    }
    // Starts / ends a **mod** ability on a creature this side owns.
    KyubuResult ability_start(KyubuCreature c, uint32_t number) const {
        if (!has_member(offsetof(KyubuApi, ability_start))) return KY_E_UNAVAILABLE;
        return api_->ability_start(self_, c, number);
    }
    KyubuResult ability_end(KyubuCreature c) const {
        if (!has_member(offsetof(KyubuApi, ability_end))) return KY_E_UNAVAILABLE;
        return api_->ability_end(self_, c);
    }
    // The local player's rank in a mod ability (client side only), and setting it (clamped to the ability's max_rank).
    KyubuResult ability_rank_get(uint32_t number, uint32_t& out_rank) const {
        out_rank = 0;
        if (!has_member(offsetof(KyubuApi, ability_rank_get))) return KY_E_UNAVAILABLE;
        return api_->ability_rank_get(self_, number, &out_rank);
    }
    KyubuResult ability_rank_set(uint32_t number, uint32_t rank, uint32_t& out_rank) {
        out_rank = 0;
        if (!has_member(offsetof(KyubuApi, ability_rank_set))) return KY_E_UNAVAILABLE;
        return api_->ability_rank_set(self_, number, rank, &out_rank);
    }

    // ---- the animation editor's calls (client side, full trust, dev mode; docs/game-api.md). `err` gets the errors of a bad clip. ----
    KyubuResult animation_define_from_text(const char* name, const char* text, char* err = nullptr, uint32_t err_cap = 0) const {
        if (!has_member(offsetof(KyubuApi, animation_define_from_text))) return KY_E_UNAVAILABLE;
        return api_->animation_define_from_text(self_, name, text, err, err_cap);
    }
    KyubuResult animation_preview(const char* clip_id, double t_ms) const {
        if (!has_member(offsetof(KyubuApi, animation_preview))) return KY_E_UNAVAILABLE;
        return api_->animation_preview(self_, clip_id, t_ms);
    }
    KyubuResult animation_preview_clear() const {
        if (!has_member(offsetof(KyubuApi, animation_preview_clear))) return KY_E_UNAVAILABLE;
        return api_->animation_preview_clear(self_);
    }

    // ---- the animation binding (any trust level, either side; docs/game-api.md) ----
    KyubuResult ability_animation_bind(const char* ability_id, const char* clip_id) const {
        if (!has_member(offsetof(KyubuApi, ability_animation_bind))) return KY_E_UNAVAILABLE;
        return api_->ability_animation_bind(self_, ability_id, clip_id);
    }
    // One creature's clip (its game id); clip_id NULL drops it.
    KyubuResult ability_animation_bind_for(const char* ability_id, uint64_t creature_id, const char* clip_id) const {
        if (!has_member(offsetof(KyubuApi, ability_animation_bind_for))) return KY_E_UNAVAILABLE;
        return api_->ability_animation_bind_for(self_, ability_id, creature_id, clip_id);
    }

    // ---- the UI scene tree and the render device (client side, main thread; docs/game-api.md) ----
    KyubuResult ui_node_find(const char* name, uint32_t nth, KyubuUiNode* out) const {
        if (!has_member(offsetof(KyubuApi, ui_node_find))) return KY_E_UNAVAILABLE;
        return api_->ui_node_find(self_, name, nth, out);
    }
    KyubuResult ui_node_get(uintptr_t node, KyubuUiNode* out) const {
        if (!has_member(offsetof(KyubuApi, ui_node_get))) return KY_E_UNAVAILABLE;
        return api_->ui_node_get(self_, node, out);
    }
    KyubuResult ui_node_child(uintptr_t node, uint32_t index, KyubuUiNode* out) const {
        if (!has_member(offsetof(KyubuApi, ui_node_child))) return KY_E_UNAVAILABLE;
        return api_->ui_node_child(self_, node, index, out);
    }
    KyubuResult render_get(KyubuRenderData* out) const {
        if (!has_member(offsetof(KyubuApi, render_get))) return KY_E_UNAVAILABLE;
        return api_->render_get(self_, out);
    }

    // ---- mod management (docs/mods.md, "Managing mods"; API 1.2). Needs full trust and manage_mods = true in
    // mod.toml: a denied call returns KY_E_DENIED (mods_count and mods_queue_count return 0). Each returns the C
    // member's result, or KY_E_UNAVAILABLE when the loader is older than 1.2.
    bool has_mod_management() const { return has_member(offsetof(KyubuApi, game_restart)); }
    uint32_t mods_count() const {
        return has_member(offsetof(KyubuApi, mods_count)) ? api_->mods_count(self_) : 0;
    }
    // The `index`th package of mods\; sets out.size.
    KyubuResult mods_get(uint32_t index, KyubuModInfo& out) const {
        if (!has_member(offsetof(KyubuApi, mods_get))) return KY_E_UNAVAILABLE;
        out.size = sizeof out;
        return api_->mods_get(self_, index, &out);
    }
    // SHA-256 of the package of `id` (the rule of docs/mods.md).
    KyubuResult mods_package_hash(const char* id, uint8_t (&out)[32]) const {
        if (!has_member(offsetof(KyubuApi, mods_package_hash))) return KY_E_UNAVAILABLE;
        return api_->mods_package_hash(self_, id, out);
    }
    uint32_t mods_option_count(const char* id) const {
        return has_member(offsetof(KyubuApi, mods_option_count)) ? api_->mods_option_count(self_, id) : 0;
    }
    KyubuResult mods_option_get(const char* id, uint32_t index, KyubuOptionInfo& out) const {
        if (!has_member(offsetof(KyubuApi, mods_option_get))) return KY_E_UNAVAILABLE;
        return api_->mods_option_get(self_, id, index, &out);
    }
    // Checks a value given as text without saving it; mods_option_set saves it (now, no restart).
    KyubuResult mods_option_check(const char* id, const char* key, const char* value) const {
        if (!has_member(offsetof(KyubuApi, mods_option_check))) return KY_E_UNAVAILABLE;
        return api_->mods_option_check(self_, id, key, value);
    }
    KyubuResult mods_option_set(const char* id, const char* key, const char* value) {
        if (!has_member(offsetof(KyubuApi, mods_option_set))) return KY_E_UNAVAILABLE;
        return api_->mods_option_set(self_, id, key, value);
    }
    // Rereads mods\ so that packages added or removed by hand show in mods_get as `new` or `missing`.
    KyubuResult mods_rescan() {
        if (!has_member(offsetof(KyubuApi, mods_rescan))) return KY_E_UNAVAILABLE;
        return api_->mods_rescan(self_);
    }
    // The queue that the loader applies at the next start (kyubu\pending.toml).
    KyubuResult mods_queue(const KyubuModOp& op) {
        if (!has_member(offsetof(KyubuApi, mods_queue))) return KY_E_UNAVAILABLE;
        return api_->mods_queue(self_, &op);
    }
    KyubuResult mods_queue_clear() {
        if (!has_member(offsetof(KyubuApi, mods_queue_clear))) return KY_E_UNAVAILABLE;
        return api_->mods_queue_clear(self_);
    }
    uint32_t mods_queue_count() const {
        return has_member(offsetof(KyubuApi, mods_queue_count)) ? api_->mods_queue_count(self_) : 0;
    }
    KyubuResult mods_queue_get(uint32_t index, KyubuModOp& out) const {
        if (!has_member(offsetof(KyubuApi, mods_queue_get))) return KY_E_UNAVAILABLE;
        return api_->mods_queue_get(self_, index, &out);
    }
    // Starts the game again and ends this process the normal way (client, start menu only).
    KyubuResult game_restart() {
        if (!has_member(offsetof(KyubuApi, game_restart))) return KY_E_UNAVAILABLE;
        return api_->game_restart(self_);
    }

    // ---- options (docs/config.md; API 1.1). The getters return `fallback` when the option is missing, has
    // another type, or the loader is older than 1.1.
    bool has_config() const { return api_->size >= offsetof(KyubuApi, config_set) + sizeof(void*); }
    bool config_bool(const char* key, bool fallback = false) const {
        int v = 0;
        return has_config() && api_->config_get_bool(self_, key, &v) == KY_OK ? v != 0 : fallback;
    }
    int64_t config_int(const char* key, int64_t fallback = 0) const {
        int64_t v = 0;
        return has_config() && api_->config_get_int(self_, key, &v) == KY_OK ? v : fallback;
    }
    double config_float(const char* key, double fallback = 0) const {
        double v = 0;
        return has_config() && api_->config_get_float(self_, key, &v) == KY_OK ? v : fallback;
    }
    std::string config_string(const char* key, std::string fallback = {}) const {
        char buf[1024];
        return has_config() && api_->config_get_string(self_, key, buf, sizeof buf) == KY_OK ? std::string(buf) : fallback;
    }
    // Validated like the player's file, then saved to kyubu/config/<id>.toml.
    KyubuResult config_set(const char* key, const char* value) {
        return has_config() ? api_->config_set(self_, key, value) : KY_E_UNAVAILABLE;
    }
    KyubuResult config_set(const char* key, bool value) { return config_set(key, value ? "true" : "false"); }
    KyubuResult config_set(const char* key, int64_t value) { return config_set(key, std::to_string(value).c_str()); }
    KyubuResult config_set(const char* key, int value) { return config_set(key, (int64_t)value); }
    KyubuResult config_set(const char* key, double value) {
        char buf[40];
        std::snprintf(buf, sizeof buf, "%.17g", value);
        return config_set(key, buf);
    }

private:
    // Whether the loader's table reaches the member at `offset` (members after 1.0's end are appended).
    bool has_member(size_t offset) const { return api_->size >= offset + sizeof(void*); }

    const KyubuApi* api_;
    KyubuModHandle self_;
    KyubuSide side_;
    std::vector<std::unique_ptr<std::function<void(KyubuEvent&)>>> handlers_;
};

}  // namespace kyubu

// Declares the three entry points and forwards init/shutdown to a user class:
//   struct MyMod { MyMod(kyubu::Mod& m); ~MyMod(); };
//   KYUBU_MOD("my_mod", KY_SIDE_CLIENT | KY_SIDE_SERVER, MyMod)
#define KYUBU_MOD(ID, SIDES, TYPE)                                                                         \
    static kyubu::Mod* g_kyubu_mods[3];                                                                    \
    static TYPE* g_kyubu_inst[3];                                                                          \
    extern "C" KYUBU_EXPORT int KYUBU_CALL kyubu_mod_query(KyubuModQuery* q) {                           \
        q->api_version = KYUBU_API_VERSION;                                                                \
        std::strncpy(q->id, ID, sizeof q->id - 1);                                                         \
        q->sides = (SIDES);                                                                                \
        return 0;                                                                                          \
    }                                                                                                      \
    extern "C" KYUBU_EXPORT int KYUBU_CALL kyubu_mod_init(const KyubuApi* api, KyubuModHandle h, KyubuSide s) { \
        g_kyubu_mods[s] = new kyubu::Mod(api, h, s);                                                       \
        g_kyubu_inst[s] = new TYPE(*g_kyubu_mods[s]);                                                      \
        return 0;                                                                                          \
    }                                                                                                      \
    extern "C" KYUBU_EXPORT void KYUBU_CALL kyubu_mod_shutdown(KyubuSide s) {                            \
        delete g_kyubu_inst[s];                                                                            \
        g_kyubu_inst[s] = nullptr;                                                                         \
    }
