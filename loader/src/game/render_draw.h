// The render-loop draw hook: mods draw the game's models at the end of the plant pass.
#pragma once
#include <cstdint>
#include <string>

#include "kyubu_api.h"

namespace kyubu::game {

// Puts the mid hook at plantPassEndSite when the `render_draw` primitive is available; says why in the log when it is not. boot() calls it.
void install_render_draw_hook();
// Mid hook that gives an item on the ground a stand-in model when the game has none for its kind. boot() calls it.
void install_ground_item_guard();
void remove_render_draw_hook();

// One frame of the hook: calls the registered callbacks (dropping those whose mod is no longer loaded) with a frame made of
// `view`, `projection` (16 floats each) and `tint` (4 in the game: the fourth is the daylight, which render_model_draw_look scales), and
// `gc` the GameController. `light_positions` and `light_colours` are the frame's point lights (16 vec4, 16 vec3), put back after a look
// draw used a chunk's. The mid hook calls it; tests call it with matrices of their own. A no-op while no callback is registered.
void run_draw_callbacks(uintptr_t gc, const float* view, const float* projection, const float* tint,
                        const float* light_positions = nullptr, const float* light_colours = nullptr);

// The loader's own draws inside run_draw_callbacks (the model props): the model in `slot`, null outside the plant pass's frame or
// when the slot holds none; and render_model_draw_look's draw with the frame being drawn, its arguments taken as checked
// (KY_E_PHASE outside that frame, KY_E_NOT_FOUND for an empty slot, KY_E_UNAVAILABLE without the game's draw calls; `why` says it).
void* frame_model(int32_t slot);
KyubuResult frame_draw_look(int32_t slot, const float world[16], const KyubuModelLook& look, std::string* why = nullptr);

// The callbacks of KY_DRAW_AFTER_WORLD, with the frame the last plant pass kept; once per frame. The device's Clear hook calls it.
void run_after_world_callbacks();

// Tests only: how many callbacks are registered.
unsigned draw_callback_count_for_test();
// Tests only: replaces the game's draw calls (shader setters, Model::draw, ModelLoader::get) with these; null: the game's again.
struct DrawFnsForTest {
    void* (*model_get)(int32_t slot);
    void (*set_opacity)(float);
    void (*set_colour)(const float*);
    void (*set_matrices)(const float* world, const float* view, const float* projection);
    void (*draw)(void* model);
    void (*set_shininess)(float);                                      // may be null
    void (*set_lights)(const float* positions, const float* colours);  // may be null
};
void set_draw_fns_for_test(const DrawFnsForTest* fns);

}  // namespace kyubu::game
