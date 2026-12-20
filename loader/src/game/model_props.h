// The model_props primitive: groups of mods' models the loader draws in the world (docs/game-api.md, "Model props").
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "kyubu_api.h"

namespace kyubu {
struct Mod;
}

namespace kyubu::game {

void fill_model_props(KyubuApi& a);   // prop_group_set, prop_group_remove

// Whether any group holds a prop: run_draw_callbacks draws the frame for them even with no callback registered.
bool model_props_any();
// Draws every loaded mod's props with the frame being drawn (inside run_draw_callbacks, before the mods' callbacks); drops the
// groups of mods that are no longer loaded; reads a few props' block light; logs the cost once a session.
void draw_model_props(const KyubuDrawFrame& f);

// Ends every group (the world was left), or one mod's (its Lua side is reloaded).
void model_props_world_exit();
void model_props_drop_mod(const std::string& mod_id);

// A structure's model props (structure_props.cpp, on the zone thread or the game thread): replaces the group of `owner` under
// `key` in the structures' own key space, with no checks of the caller. Each prop's `model` must point into `models`' strings
// for the call only (the loader copies). An empty list ends the group.
void model_props_set_structure(Mod* owner, uint64_t key, const std::vector<KyubuModelProp>& props);

// The prop's world matrix in the game's row layout, in the frame's moved space (`origin`, as KyubuDrawFrame.origin), for a model of
// `size` voxels: its pivot (KY_PROP_PIVOT's, or the middle of its footprint at its bottom) on `pos`, turned by yaw and scaled by
// scale (or by xf with KY_PROP_XF). Pure; tests call it.
void prop_matrix(const KyubuModelProp& p, const int32_t size[3], const int64_t origin[2], float out[16]);

// Tests only: the props alive in all groups; the light the loader has read for prop `index` of this mod's group `key` (-1: none).
unsigned model_prop_count_for_test();
float model_prop_light_for_test(const std::string& mod_id, uint64_t key, uint32_t index);
// Tests only: forgets that the cost line was logged.
void model_props_reset_log_for_test();

}  // namespace kyubu::game
