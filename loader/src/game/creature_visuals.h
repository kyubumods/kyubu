// Creature visuals (docs/game-api.md, creature_set_tint and after): creature_set_tint, creature_marker_set, creature_pose_freeze,
// creature_copy_set / _remove and creature_part_transform. What is drawn only: nothing of the creature's state changes for good.
#pragma once
#include "common.h"

namespace kyubu::game {

void fill_creature_visuals(KyubuApi& a);
void install_creature_visual_hooks();   // boot, after install_animation_pose_hook: a frozen pose is written over a clip's
void remove_creature_visual_hooks();    // tests

void creature_visuals_drop(uint64_t id);   // a creature is destroyed
void creature_visuals_world_exit();

// The bodies of the hooks, public for the tests.
void visual_on_draw_site(KyubuCpuContext* ctx);        // creature_draw_site: ESI the creature; the call's arguments from ESP
void visual_on_draw_site_c(KyubuCpuContext* ctx);      // creature_draw_site_c: ECX the creature (render's pass for a stealthed one)
void visual_on_join_site(KyubuCpuContext* ctx);        // draw_creature_join_site: EDI the draw record
void visual_on_mark_gate(KyubuCpuContext* ctx);        // stun_mark_gate_site: ESI the creature
void visual_on_mark_model(KyubuCpuContext* ctx);       // stun_mark_model_site: EAX the Model*, ESI the creature
void visual_on_mark_scale(KyubuCpuContext* ctx);       // stun_mark_scale_site: XMM0 the size, ESI the creature

// Tests only: replaces the game's draw_creature, setOpacity, z-write state and ModelLoader::get.
struct VisualFnsForTest {
    void (*draw)(void* record, const uint32_t* args);   // args: draw_creature's ten stack arguments
    void (*set_opacity)(void* shader, float opacity);
    void (*set_zwrite)(bool on);
    void* (*model_get)(int32_t slot);
};
void set_visual_fns_for_test(const VisualFnsForTest* fns);

}  // namespace kyubu::game
