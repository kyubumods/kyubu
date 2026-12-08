// The creature_body primitive: bodies of model pieces on a rig, drawn in place of a creature's own parts (
// docs/game-api.md, "Creature bodies"). The pure part (definition, clips, pose) is creature_body_core.h.
#pragma once
#include <cstdint>
#include <string>

#include "kyubu_api.h"

namespace kyubu::game {

// Puts the mid hooks on the draw sites, the end of draw_creature and the death burst when the `creature_body` primitive is available.
void install_creature_body_hooks();
void remove_creature_body_hooks();
// The game destroys a creature / the world was left: its body ends.
void creature_body_drop(uint64_t creature_id);
void creature_body_world_exit();
// A world was entered and its id map applied: binds the kinds' bodies to this world's model slots, on the calling thread. The first
// creature drawn after it also draws each of their models once out of sight (the first draw of a model costs far more than the next).
void creature_body_world_enter();
// Whether mod `mod_id` has a body definition called `name` whose model ids are all registered and, when `clip` is not empty, that has
// that clip; why not otherwise.
bool creature_body_usable(const std::string& mod_id, const std::string& name, const std::string& clip, std::string* why);
void creature_body_forget_named();   // tests: no mod has defined a body by name
// Whether a creature wears a body (tests).
bool creature_has_body(uint64_t creature_id);

// The game's calls the draw hooks make.
struct BodyGameCalls {
    void* (*model_at)(uint32_t slot);   // the Model in a slot, or null
    void(__fastcall* colour)(void* shader, void*, const float* colour);
    void(__fastcall* matrices)(void* shader, void*, const float* world, const float* view, const float* proj);
    void(__fastcall* draw)(void* model, void*);
    void(__fastcall* burst)(void* controller, void*, void* model, const float* world, const float* unused_vec3, const float* velocity,
                            float unused_factor, float origin_x, float origin_y, const float* colour, int type);
};
void creature_body_set_game_for_test(const BodyGameCalls* calls);   // tests; null puts the game's back
// What a creature wears (tests).
struct BodyPeek {
    int clip = -1;        // the playing clip, -1 for none (the rest pose of a kind's body without clips)
    bool loop = false;
    float scale = 0;
    bool dead = false;    // burst: no longer drawn
    uint32_t slot = 0;    // of the first piece
};
bool creature_body_peek(uint64_t creature_id, BodyPeek* out);

// The hook bodies, public for the unit tests.
void body_on_draw_site(KyubuCpuContext* ctx);         // creature_draw_site: ESI the creature; hides its parts
void body_on_draw_site_b(KyubuCpuContext* ctx);       // creature_draw_site_b / _c: ECX the creature
void body_on_draw_end(KyubuCpuContext* ctx);          // draw_creature_end_site: EDI the draw record, EBP the frame; draws the pieces
void body_on_death_site(KyubuCpuContext* ctx);        // creature_death_burst_site: ESI the creature, EDI the GameController

}  // namespace kyubu::game
