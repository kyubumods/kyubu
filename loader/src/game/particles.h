// The particles primitive: the game's own particle effects, on the World step's output.
#pragma once

namespace kyubu::game {

// Called by the cube::World::update detour on Cube.exe, under the World's lock, after the step of `dt_ms` has run. First steers the
// live particles of effects with their own life or motion (particle_spawn's 1.6 members), then pushes the effects mods asked for
// onto that step's output (`step_out`, may be null), the way the game's own sites do. A no-op when there is nothing to do.
void flush_particles(void* step_out, int dt_ms);

// Tests only: how many effects wait for the next step, how many live particles are followed; and forgets all of both.
unsigned queued_particles_for_test();
unsigned followed_particles_for_test();
void clear_particles_for_test();

}  // namespace kyubu::game
