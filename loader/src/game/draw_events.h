// The drawing events (docs/events.md, Drawing): render.lighting (primitive lighting) and particle.push (particle_events).
#pragma once
#include "common.h"

#include "cubeworld/functions.h"
#include "cubeworld/types.h"

namespace kyubu::game {

void install_draw_event_hooks();   // boot; says why in the log when an event is off
void remove_draw_event_hooks();    // tests

// The bodies of the hooks, public for the tests.
void CW_FASTCALL lighting_detour(cube_World* self, void* edx, const cube_LongVector3* position, float* sky0, float* sky1, float* sky2,
                                 float* front, float* back, float* fog);
void CW_FASTCALL render_detour(void* controller, void* edx);
// `caller` is the return address of the push; `from_game` whether it is inside the executable.
void particle_pushed(void* list, const cube_ParticleData* p, uintptr_t caller, bool from_game);

using LightingFn = void(CW_FASTCALL*)(cube_World*, void*, const cube_LongVector3*, float*, float*, float*, float*, float*, float*);
using RenderFn = void(CW_FASTCALL*)(void*, void*);
using PushFn = void(CW_FASTCALL*)(void*, void*, const cube_ParticleData*);
void set_draw_event_nexts_for_test(LightingFn lighting, RenderFn render, PushFn push);

}  // namespace kyubu::game
