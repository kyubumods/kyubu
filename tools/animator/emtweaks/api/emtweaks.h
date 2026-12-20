/* emtweaks.h - the interfaces of the EMTweaks mod, and their documentation: `emtweaks:shockwave`, `emtweaks:particles`,
 * `emtweaks:beam`, `emtweaks:ghost`, `emtweaks:circle`, `emtweaks:swirl`, `emtweaks:pulse`, `emtweaks:flakes`,
 * `emtweaks:chains` and `emtweaks:metal`.
 *
 * Using an interface
 *   Declare `emtweaks` as a dependency in mod.toml, so that it loads first. Ask for the interface once and call it from the
 *   game's main thread on the client side (an ability's on_start and on_step are):
 *
 *       EmShockwaveApi* sw = NULL; uint32_t version = 0;
 *       if (api->get_interface(EM_SHOCKWAVE_INTERFACE, EM_SHOCKWAVE_VERSION, (void**)&sw, &version) == KY_OK) {
 *           EmShockwaveDef d = {0};
 *           d.size = sizeof d;
 *           d.pos[0] = x; d.pos[1] = y; d.pos[2] = z;          // world units, 65,536 to a block
 *           d.facing[2] = 1.0f;                                // the ring lies flat (its normal points up)
 *           d.inner_radius = 1.0f; d.thickness = 0.5f; d.expansion = 0.25f;
 *           d.life_ticks = 40; d.fade_on_tick = 20; d.fade_speed = 0.05f;
 *           d.color[0] = 1.0f; d.color[1] = 0.6f; d.color[2] = 0.1f; d.color[3] = 0.9f;
 *           uint32_t id = sw->spawn(&d);                       // 0 when refused: the log says why
 *       }
 *
 *   The tables are C functions, so a Lua mod needs full trust and the FFI:
 *
 *       local ffi = require("ffi")
 *       pcall(ffi.cdef, [[ ...the structs of this header that you use... ]])
 *       local sw = ffi.cast("EmShockwaveApi*", kyubu.interface("emtweaks:shockwave", 1))
 *       local d = ffi.new("EmShockwaveDef")
 *       d.size = ffi.sizeof(d)
 *
 *   An interface is append-only: a later version only adds members at the end, and `size` tells how many the mod that owns it
 *   has. Every definition starts with `size` too: set it to sizeof of the struct, and zero the fields you do not use (a zero
 *   field means what its comment says).
 *
 * Units
 *   Positions are the game's world units (65,536 to a block; x east, y north, z up), lengths are blocks, colours are 0 to 1,
 *   and a tick is 20 ms of game time (one step of the game's World). Effects age by the frame's game time, at most 100 ms a
 *   frame, so a long stall does not end them all.
 *
 * Drawing
 *   An effect is drawn on the client that made it, in the 3D world: terrain and creatures hide it and the interface is drawn
 *   over it. Another player does not see it. For one that both see, send a message on a channel and call `spawn` on each side.
 *   Nothing is drawn in menus, loading screens or on the map screen. Flakes, solid ghosts and ghosts at full opacity write
 *   the depth. Every other effect only tests it, so see-through effects blend in the order they are drawn: flakes,
 *   shockwaves, ghosts, circles, swirls, pulses, chains, beams. A see-through ghost therefore does not hide a beam behind it.
 *   Within one model of a ghost, circle, swirl, pulse or chain the nearer faces are drawn over the farther ones. Effects are
 *   not saved, and leaving a world does not end them: a mod cancels its own that have no life.
 */
#ifndef EMTWEAKS_H
#define EMTWEAKS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- shockwaves: `emtweaks:shockwave` ---------------------------------------------------------------------------------------
 *
 * A flat ring that expands and fades, with any facing. It is not a billboard: it keeps its orientation in the world as the
 * camera moves. At tick t it spans the radii inner_radius + expansion * t to inner_radius + thickness + expansion * t, and from
 * t >= fade_on_tick its opacity is color[3] * max(0, 1 - fade_speed * (t - fade_on_tick)). It ends at life_ticks, when it has
 * faded out, or when its outer radius reaches 0. At most 256 are alive at once. */
#define EM_SHOCKWAVE_INTERFACE "emtweaks:shockwave"
#define EM_SHOCKWAVE_VERSION 1u

typedef struct EmShockwaveDef {
    uint32_t size;          /* sizeof(EmShockwaveDef), set by the caller */
    uint32_t flags;         /* 0 */
    int64_t  pos[3];        /* the centre, in world units */
    float    facing[3];     /* the direction the ring faces (its normal), any length; all zero means up (0, 0, 1) */
    float    inner_radius;  /* blocks: the radius of the empty circle in the middle, at birth. 0 makes a disc */
    float    thickness;     /* blocks: the width of the ring, outer radius minus inner radius. Below 0.01 it is 0.01 */
    float    expansion;     /* blocks per tick: how fast both radii grow. Negative shrinks the ring (it ends when the
                               outer radius reaches 0). 0 keeps its size */
    uint32_t life_ticks;    /* how many ticks the shockwave lives, 1 to 6000 (0 means 1) */
    uint32_t fade_on_tick;  /* the tick on which the fade starts; 0 fades from the first tick. Ignored when fade_speed is 0 */
    float    fade_speed;    /* the part of the starting alpha lost per tick once fading: 0.05 takes 20 ticks to vanish.
                               0 never fades: the shockwave is cut off at life_ticks */
    float    color[4];      /* red, green, blue and alpha, each 0 to 1 (a value outside it is clamped). The alpha is the
                               opacity at birth */
    /* Optional: a caller whose `size` ends before it gets the mod's default. */
    float    pixel_size;    /* blocks: the ring is drawn as square cells of this size, like the game's cubes. 0 uses the mod's
                               default (its `pixel_size` option, 0.25); a negative value draws a smooth ring. A ring more than
                               96 cells across gets larger cells */
} EmShockwaveDef;

typedef struct EmShockwaveApi {
    uint32_t size;          /* sizeof(EmShockwaveApi) */
    uint32_t version;       /* the interface's own version (EM_SHOCKWAVE_VERSION) */
    /* Starts a shockwave. Returns its id (1 or more), or 0 when it was refused: a bad definition (a size that ends before the
       end of `color`, a value that is not a number), or 256 shockwaves alive. The reason is in the log. */
    uint32_t (*spawn)(const EmShockwaveDef* def);
    /* Ends a shockwave now. Returns 1 when it was alive, else 0. */
    int      (*cancel)(uint32_t id);
    /* How many shockwaves are alive. */
    uint32_t (*count)(void);
    /* Ends every shockwave. */
    void     (*clear)(void);
} EmShockwaveApi;

/* ---- the game's own particles: `emtweaks:particles` ------------------------------------------------------------------------
 *
 * One of the game's particle effects is `count` small cubes that start at a point, fly out and fall (a hit's spray, a bomb's
 * puff). The game draws and moves them itself. This interface starts them (as Kyubu's `particle_spawn` does, client side only)
 * and keeps a table of named presets, so a mod says "hit" and not eight numbers, and a preset can be tuned in one place.
 *
 * How the game moves them: `accel` is each cube's starting velocity, to which a random one is added by `spreading`. Nothing
 * accelerates it afterwards but gravity (30 blocks a second squared; EM_PARTICLE_NO_GRAVITY has none, and
 * EM_PARTICLE_NO_ACCELERATION does not move at all). Every cube lives 4 seconds.
 *
 * Presets live for the session and are not saved. A mod that wants its own defines them at start-up. The built-in ones carry
 * the numbers the game writes where it spawns particles, with white and the velocity (0, 0, 10): "vanilla.hit" (a hit's spray:
 * scale 0.5, 8 cubes, spreading 3), "vanilla.site_60d625" (0.25, 20, 3), "vanilla.site_611024" (0.25, 20, 8) and
 * "vanilla.site_6153ca" (0.1, 5, 3), the last three named after the place in the game's code. All are EM_PARTICLE_BOMB. At most
 * 128 presets, the built-in ones included.
 *
 *     EmParticleApi* pa = NULL; uint32_t version = 0;
 *     if (api->get_interface(EM_PARTICLES_INTERFACE, EM_PARTICLES_VERSION, (void**)&pa, &version) == KY_OK) {
 *         int64_t at[3] = { x, y, z };
 *         pa->spawn_preset("vanilla.hit", at, NULL, 1.0f);
 *     }
 */
#define EM_PARTICLES_INTERFACE "emtweaks:particles"
#define EM_PARTICLES_VERSION 1u

#define EM_PARTICLE_SOLID 0u            /* EmParticleDef.type: the game's five particle types */
#define EM_PARTICLE_BOMB 1u
#define EM_PARTICLE_NO_SPREAD 2u
#define EM_PARTICLE_NO_ACCELERATION 3u  /* does not move */
#define EM_PARTICLE_NO_GRAVITY 4u       /* does not fall */
#define EM_PARTICLE_COUNT_MAX 1000u

typedef struct EmParticleDef {
    uint32_t size;          /* sizeof(EmParticleDef), set by the caller */
    uint32_t type;          /* EM_PARTICLE_*, 0 to 4 */
    int64_t  pos[3];        /* where the effect starts, world units. Ignored by define_preset (a preset has no place) */
    float    accel[3];      /* despite the name, the starting velocity of the cubes, blocks per second (the game's hit uses
                               0, 0, 10) */
    float    color[4];      /* red, green, blue and alpha, each 0 to 1 */
    float    scale;         /* the side of one cube, blocks: above 0, at most 16 (the game's own use 0.1 to 0.5) */
    uint32_t count;         /* how many cubes, 1 to EM_PARTICLE_COUNT_MAX (the game's own use 3 to 20) */
    float    spreading;     /* how far they scatter, blocks per second: 0 to 64 (the game's own use 3 and 8) */
} EmParticleDef;

/* A ring of particles: `points` effects placed round `pos` in the plane whose normal is `facing`, each with `accel` plus a
   vector of length 2 * radius / time^2 towards the centre (time above 0) or away from it (time below 0). The game takes that as
   a starting velocity, so an inward ring flies through the centre and on: nothing gathers there. */
typedef struct EmParticleRingDef {
    uint32_t size;          /* sizeof(EmParticleRingDef), set by the caller */
    uint32_t type;          /* EM_PARTICLE_*: every point has it */
    int64_t  pos[3];        /* the centre, world units */
    float    facing[3];     /* the ring's normal, any length; all zero means up (a ring lying flat) */
    float    radius;        /* blocks, 0.1 to 64: how far from the centre the points are */
    uint32_t points;        /* how many effects the ring is made of, 3 to 64 */
    float    time;          /* 0.05 to 30 in magnitude: above 0 sends the cubes inwards, below 0 outwards; the speed is
                               2 * radius / time^2 */
    float    accel[3];      /* added to every point's `accel` */
    float    color[4];      /* RGBA, 0 to 1 */
    float    scale;         /* the side of one cube, blocks: above 0, at most 16 */
    uint32_t count;         /* cubes at each point, 1 to 1000 */
    float    spreading;     /* the scatter at each point, blocks per second: 0 to 64; 0 keeps the ring tidy */
} EmParticleRingDef;

typedef struct EmParticleApi {
    uint32_t size;          /* sizeof(EmParticleApi) */
    uint32_t version;       /* EM_PARTICLES_VERSION */
    /* Starts the effect of `def`. Returns 1 when it was queued, 0 when it was refused (a field out of its range, no world, the
       server side, 512 effects already waiting for the next step, or a Kyubu without `particle_spawn` for this game build);
       the reason is in the log. */
    int         (*spawn)(const EmParticleDef* def);
    /* Starts the preset `name` at `pos` (world units). `color` (4 floats) replaces the preset's colour when not NULL;
       `scale_mul` multiplies the preset's scale (0 or less means 1). Returns 1 or 0 like spawn. */
    int         (*spawn_preset)(const char* name, const int64_t pos[3], const float* color, float scale_mul);
    /* Saves a preset under `name` (a mod's own prefix and a dot or colon: "my_mod.sparkle"; 1 to 63 characters, no spaces and
       no "="), replacing one of that name. `def->pos` is ignored. The built-in "vanilla.*" presets are read only. Returns 1
       or 0. */
    int         (*define_preset)(const char* name, const EmParticleDef* def);
    /* Copies a preset to `out` (set out->size first; pos is 0). Returns 1 when it exists, else 0. */
    int         (*preset_get)(const char* name, EmParticleDef* out);
    /* How many presets there are, and the name of the one at `index` (NULL out of range; valid until the next define_preset). */
    uint32_t    (*preset_count)(void);
    const char* (*preset_name)(uint32_t index);
    /* Starts a ring of particles (EmParticleRingDef). Returns how many effects were queued: `points`, or 0 when it was refused
       (a bad field, no world, the server side; the reason is in the log). A bad field queues nothing. If Kyubu's queue fills
       part way, the call returns 0 and the points already queued still play. */
    int         (*spawn_ring)(const EmParticleRingDef* def);
} EmParticleApi;

/* ---- rays of light: `emtweaks:beam` -----------------------------------------------------------------------------------------
 *
 * A beam is a see-through ray of light from `pos` along `dir`: a band that goes from `radius_start` to `radius_end`, turned
 * about its own line towards the camera, so it reads as a ray from every side but straight along it. It is made of square cells:
 * rows of `pixel_size` from the start (the nearest whole number of them to `length`), and in each row the cells whose middle
 * lies within the radius there, the one on the line always. The cell on the line has the opacity color[3], the outermost of the
 * row `edge_alpha`, the ones between go evenly from one to the other. The cells keep their places along the line as the camera
 * moves. At tick t the opacities are multiplied by min(1, t / fade_in_ticks) and by the shockwave's fade out. It ends at
 * life_ticks or when it has faded out (the fade in does not end it). It can be moved at each step (`move`), so a ring of rays can
 * drift. At most 64 are alive at once.
 *
 *     EmBeamApi* bm = NULL; uint32_t version = 0;
 *     if (api->get_interface(EM_BEAM_INTERFACE, EM_BEAM_VERSION, (void**)&bm, &version) == KY_OK) {
 *         EmBeamDef d = {0};
 *         d.size = sizeof d;
 *         d.pos[0] = x; d.pos[1] = y; d.pos[2] = z + 8 * 65536;   // 8 blocks up
 *         d.dir[2] = -1.0f; d.length = 8.0f;                      // straight down to the ground
 *         d.radius_start = 0.4f; d.radius_end = 0.8f;
 *         d.color[0] = d.color[1] = d.color[2] = 1.0f; d.color[3] = 0.5f; d.edge_alpha = 0.05f;
 *         d.fade_in_ticks = 25; d.life_ticks = 250; d.fade_on_tick = 200; d.fade_speed = 0.02f;
 *         uint32_t id = bm->spawn(&d);
 *     }
 */
#define EM_BEAM_INTERFACE "emtweaks:beam"
#define EM_BEAM_VERSION 1u

typedef struct EmBeamDef {
    uint32_t size;          /* sizeof(EmBeamDef), set by the caller */
    uint32_t flags;         /* 0 */
    int64_t  pos[3];        /* where the ray starts, world units */
    float    dir[3];        /* the way it goes, any length; all zero means straight down (0, 0, -1) */
    float    length;        /* blocks, 0.01 to 256 */
    float    radius_start;  /* blocks: the half-width at `pos`, 0.01 to 64 */
    float    radius_end;    /* blocks: the half-width at the far end, 0.01 to 64 (a ray can widen towards the ground) */
    float    color[4];      /* red, green, blue and alpha, each 0 to 1. The alpha is the opacity along the ray's middle */
    float    edge_alpha;    /* the opacity at the rim, 0 to 1 */
    float    pixel_size;    /* blocks: the size of a square cell. 0 uses the mod's `pixel_size` option (0.25); a negative value
                               draws a smooth band. A beam of more than 512 rows, 96 cells across or about 4096 cells gets larger
                               cells */
    uint32_t fade_in_ticks; /* ticks to rise from nothing to full opacity, up to 6000; 0 starts at full */
    uint32_t life_ticks;    /* how many ticks the beam lives, 1 to 6000 (0 means 1) */
    uint32_t fade_on_tick;  /* the tick on which the fade out starts; ignored when fade_speed is 0 */
    float    fade_speed;    /* the part of the opacity lost per tick once fading out; 0 never fades (cut off at life_ticks) */
    uint32_t additive;      /* 1 adds its light to what is behind it (a glow), 0 blends over it like the shockwave */
} EmBeamDef;

typedef struct EmBeamApi {
    uint32_t size;          /* sizeof(EmBeamApi) */
    uint32_t version;       /* EM_BEAM_VERSION */
    /* Starts a beam. Returns its id (1 or more), or 0 when it was refused: a bad definition (a size that ends before the end of
       `additive`, a value that is not a number) or 64 beams alive. The reason is in the log. */
    uint32_t (*spawn)(const EmBeamDef* def);
    /* Moves a beam: `pos` (world units) is its new start and `dir` its new way (all zero is down); NULL keeps either. A `length`
       below 0 keeps it. Its age, fade and look are kept. Returns 1 when it was alive, else 0. */
    int      (*move)(uint32_t id, const int64_t pos[3], const float dir[3], float length);
    /* Ends a beam now. Returns 1 when it was alive, else 0. */
    int      (*cancel)(uint32_t id);
    /* How many beams are alive. */
    uint32_t (*count)(void);
    /* Ends every beam. */
    void     (*clear)(void);
} EmBeamApi;

/* ---- see-through models: `emtweaks:ghost` ---------------------------------------------------------------------------------
 *
 * A ghost is a voxel model (the bytes of a .cub file) drawn see-through at any angle: the game draws its own models opaque and
 * turns them by yaw only. Only its outer faces are built, once, at the spawn: those of solid voxels that border the empty space
 * joined to the outside of the model's box, so a hollow sealed inside makes none. Each frame the faces turned towards the camera
 * are drawn, so the far side does not show through the near one, each shaded by the way it faces in the world (1 looking up, 0.5
 * looking down, 0.65 to 0.85 for the sides). It has no life of its own: it lives until `cancel` or `clear`. At most 64 are alive
 * at once (EMTweaks 0.1.2 and older: 16).
 *
 *     EmGhostApi* gh = NULL; uint32_t version = 0;
 *     if (api->get_interface(EM_GHOST_INTERFACE, EM_GHOST_VERSION, (void**)&gh, &version) == KY_OK) {
 *         EmGhostDef d = {0};
 *         d.size = sizeof d;
 *         d.cub = bytes; d.cub_size = n;                   // copied by spawn
 *         d.pos[0] = x; d.pos[1] = y; d.pos[2] = z;        // the middle of the model's box, world units
 *         d.rotation[2] = 90.0f;                           // yaw, pitch, roll in degrees
 *         d.voxel_size = 0.06f; d.alpha = 0.0f;           // starts invisible
 *         uint32_t id = gh->spawn(&d);
 *         ...each step: gh->set(id, NULL, NULL, a);         // a from 0 to 1 over the fade
 *     }
 */
#define EM_GHOST_INTERFACE "emtweaks:ghost"
#define EM_GHOST_VERSION 1u
#define EM_GHOST_SOLID 1u            /* EmGhostDef.flags: the ghost also writes the depth, so at full opacity it stands in the world
                                       like a model of the game's: what is behind it, other ghosts too, is hidden. EMTweaks 0.1.2
                                       and older ignore it */

typedef struct EmGhostDef {
    uint32_t    size;       /* sizeof(EmGhostDef), set by the caller */
    uint32_t    flags;      /* 0, or EM_GHOST_SOLID */
    int64_t     pos[3];     /* the middle of the model's box, world units */
    const char* cub;        /* the model's bytes in the .cub layout (Kyubu's docs/assets.md), each size 1 to 256; copied by spawn,
                               so they can go after it */
    uint32_t    cub_size;   /* how many bytes */
    float       rotation[3];/* degrees: yaw (about up; 0 faces the model's +y north, 90 west, like a creature's yaw), then pitch
                               (about the model's +x; positive lifts its +y), then roll (about the model's +y; positive lowers
                               its +x). The model is turned by roll first, then pitch, then yaw */
    float       voxel_size; /* blocks: the size of one voxel, above 0; more than 4 is taken as 4 */
    float       color[4];   /* multiplies each voxel's colour and the opacity, RGBA 0 to 1; all four zero means 1, 1, 1, 1 */
    float       alpha;      /* the opacity now, 0 to 1 (drawn: color[3] * alpha); `set` changes it */
} EmGhostDef;

typedef struct EmGhostApi {
    uint32_t size;          /* sizeof(EmGhostApi) */
    uint32_t version;       /* EM_GHOST_VERSION */
    /* Starts a ghost. Returns its id (1 or more), or 0 when it was refused: a bad definition (a size that ends before the end of
       `alpha`, a value that is not a number, bytes that are not a model or a model with no voxel) or 64 ghosts alive. The reason
       is in the log. The model is read at the call and its faces are built on a worker thread: the ghost is drawn when they are
       done, and a model of more than 65,536 outer faces drops the ghost then, with the reason in the log. */
    uint32_t (*spawn)(const EmGhostDef* def);
    /* Places a ghost: `pos` (world units), `rotation` (yaw, pitch, roll in degrees) and `alpha` (0 to 1). NULL keeps `pos` or
       `rotation`; an `alpha` below 0 keeps it. Returns 1 when it is alive, else 0. */
    int      (*set)(uint32_t id, const int64_t pos[3], const float rotation[3], float alpha);
    /* Ends a ghost now. Returns 1 when it was alive, else 0. */
    int      (*cancel)(uint32_t id);
    /* How many ghosts are alive. */
    uint32_t (*count)(void);
    /* Ends every ghost. */
    void     (*clear)(void);
} EmGhostApi;

/* ---- magic circles: `emtweaks:circle` ---------------------------------------------------------------------------------------
 *
 * A circle is a ring of fire on the ground with a star and a thin inner ring in it, drawn see-through like a ghost. Its voxel
 * models are built at the spawn from a radius and a voxel size, so a larger circle has more voxels, not larger ones (a ghost
 * scaled up would grow its voxels, its line and its flames with it). The flames stand on the line, tallest in its middle and
 * ragged by `seed`, from ring_color at the ground to flame_color at the top. The star's points lie on the ring's inner edge, the
 * first on the model's +y (north when it lies flat with yaw 0).
 *
 * It moves by itself: the flames rise out of the ground over rise_ticks, the star appears after star_delay_ticks and grows from
 * the centre a little past its size and back over star_in_ticks, the whole turns at `spin` and its flames swell and sink by
 * `pulse`, and it fades in, lives and fades out. A mod that gives it a life only spawns it.
 *
 * It can be summoned (summon_ticks above 0): at first nothing of it shows; points of white-hot light with long trails of sparks
 * (a swirl of EM_SWIRL_SPARKS in the circle's colours) grow in above it and come down onto it, turning on its ring, then it
 * forms. The circle's own times (rise, star, fade in, life) count from the landing, so its whole life is summon_ticks longer.
 *
 * At most 16 circles are alive at once, apart from the ghosts' limit. A circle's models are at most 1024 voxels across
 * (2 * (radius / voxel_size + line_width / 2 + 1) and one) and 65,536 outer faces each.
 *
 *     EmCircleApi* ci = NULL; uint32_t version = 0;
 *     if (api->get_interface(EM_CIRCLE_INTERFACE, EM_CIRCLE_VERSION, (void**)&ci, &version) == KY_OK) {
 *         EmCircleDef d = {0};
 *         d.size = sizeof d;
 *         d.pos[0] = x; d.pos[1] = y; d.pos[2] = z;        // the centre on the ground, world units
 *         d.radius = 4.0f; d.voxel_size = 0.0625f;          // 4 blocks, 16 voxels to a block, at any radius
 *         d.flame_height = 4; d.star_points = 5;           // a pentagram (star_step 0 means 2)
 *         d.ring_color[0] = 0.8f; d.ring_color[1] = 0.1f; d.ring_color[2] = 0.05f;
 *         d.flame_color[0] = 1.0f; d.flame_color[1] = 0.8f; d.flame_color[2] = 0.3f;
 *         d.star_color[0] = 1.0f; d.star_color[1] = 0.6f; d.star_color[2] = 0.1f;
 *         d.rise_ticks = 20; d.star_delay_ticks = 20; d.star_in_ticks = 6;
 *         d.life_ticks = 500; d.fade_out_ticks = 25;
 *         uint32_t id = ci->spawn(&d);
 *     }
 */
#define EM_CIRCLE_INTERFACE "emtweaks:circle"
#define EM_CIRCLE_VERSION 1u

typedef struct EmCircleDef {
    uint32_t size;          /* sizeof(EmCircleDef), set by the caller */
    uint32_t flags;         /* 0 */
    int64_t  pos[3];        /* the centre, on the ground (the bottom of the ring), world units */
    float    rotation[3];   /* degrees, as a ghost's: yaw, pitch, roll. All zero lies flat on the ground; pitch 90 stands it up */
    float    radius;        /* blocks: from the centre to the middle of the ring's line, at least line_width voxels */
    float    voxel_size;    /* blocks: the size of one voxel, above 0, at most 1 */
    uint32_t line_width;    /* voxels: the width of the ring's line, 1 to 16; 0 means 3 */
    uint32_t flame_height;  /* voxels: the tallest flame on the line, 0 to 32; 0 is a flat line one voxel high */
    uint32_t star_points;   /* a star inside the ring with this many points, 3 to 12; 0 draws none */
    uint32_t star_step;     /* each point is joined to the one this many further on: 5 points and 2 make a pentagram, 6 and 2 two
                               triangles, 1 a polygon. 0 means 2 (1 for 3 or 4 points); at most star_points / 2 */
    float    inner_radius;  /* blocks, below radius: a thin ring inside, drawn with the star; 0 draws none */
    float    ring_color[3]; /* red, green, blue, 0 to 1: the line at the ground */
    float    flame_color[3];/* the flames' tips; the voxels between go from ring_color to it */
    float    star_color[3]; /* the star and the inner ring */
    uint32_t seed;          /* the flames' ragged pattern: the same fields and seed build the same circle on every client */
    float    alpha;         /* the opacity at full, 0 to 1; 0 means 1. `set` changes it */
    uint32_t rise_ticks;    /* the flames rise out of the ground over this many ticks; 0 shows them whole at once */
    uint32_t star_delay_ticks; /* ticks before the star (and the inner ring) appears */
    uint32_t star_in_ticks; /* ticks over which the star grows from the centre to its size, a little past it and back; 0 at once */
    float    spin;          /* degrees a second about the circle's own up; positive turns counter-clockwise seen from above */
    float    pulse;         /* 0 to 1: the flames' height swells and sinks by this part of it, pulse_hz times a second */
    float    pulse_hz;      /* 0 to 10 */
    uint32_t fade_in_ticks; /* ticks to rise from nothing to full opacity; 0 starts at full */
    uint32_t life_ticks;    /* ticks it lives, up to 360,000 (2 hours); 0 lives until `end`, `cancel` or `clear` */
    uint32_t fade_out_ticks;/* the last ticks of its life fade it out; ignored when life_ticks is 0 */
    /* Optional: a caller whose `size` ends before the end of summon_color gets no summon. */
    uint32_t summon_ticks;  /* 0: no summon. Else the points come down over this many ticks; landed, they spin fast while the
                               flames rise (over rise_ticks, or 10 ticks when that is 0) and shrink away as the circle forms */
    uint32_t summon_points; /* how many points, 1 to 8; 0 means 2 */
    float    summon_height; /* blocks above the centre where they appear, 0 to 64; 0 means twice the radius of their ring */
    float    summon_radius; /* blocks: the ring they turn on, 0 to 64; 0 means the circle's radius */
    float    summon_spin;   /* degrees a second at the top, the way as spin's, up to 900 either way: 7/3 as fast landing, ten times
                               on the ground. 0 means -300 (clockwise seen from above) */
    float    summon_voxel;  /* blocks: the points' voxels, 0 to 1; 0 means the circle's voxel_size. Their ring is at most 256
                               voxels across and high: a large circle needs a larger summon_voxel */
    float    summon_color[3]; /* the points' cores; all zero means flame_color brought near white. The rest of their colours run
                               from flame_color to ring_color and darker */
    /* Optional: a shorter `size` gets 0. */
    float    summon_tilt;   /* degrees, -80 to 80: the points' tails climb at this slope behind them, so they lean down onto the
                               circle (the swirl's tilt_degrees); 0 lies flat */
    /* Optional: a shorter `size` gets 0. */
    uint32_t summon_vanish; /* 0: the points spin on the ground while the flames rise, as above. 1: they vanish at the landing and
                               their tails go on turning at the landing's speed, eaten from the points' end over 20 ticks */
} EmCircleDef;

typedef struct EmCircleApi {
    uint32_t size;          /* sizeof(EmCircleApi) */
    uint32_t version;       /* EM_CIRCLE_VERSION */
    /* Starts a circle. Returns its id (1 or more), or 0 when it was refused: a bad definition (a size that ends before the end of
       fade_out_ticks, a value that is not a number or out of its range, more voxels across than the limits above) or 16 circles
       alive. The reason is in the log. Without a summon the models are built at the call, and one of more than 65,536 outer faces
       refuses it. With a summon the ring and the star are built on a worker thread while the points come down: one over the limit
       is then logged and only the summon shows. */
    uint32_t (*spawn)(const EmCircleDef* def);
    /* Places a circle: `pos` (world units), `rotation` (yaw, pitch, roll in degrees) and `alpha` (its opacity at full, 0 to 1). NULL
       keeps `pos` or `rotation`; an `alpha` below 0 keeps it. Its age, spin and look are kept. Returns 1 when it is alive, else 0. */
    int      (*set)(uint32_t id, const int64_t pos[3], const float rotation[3], float alpha);
    /* Fades a circle out over `fade_ticks` and ends it (0 ends it now); a life that ends sooner is kept. A circle whose summon has
       not landed ends now. Returns 1 when it was alive, else 0. */
    int      (*end)(uint32_t id, uint32_t fade_ticks);
    /* Ends a circle now. Returns 1 when it was alive, else 0. */
    int      (*cancel)(uint32_t id);
    /* How many circles are alive. */
    uint32_t (*count)(void);
    /* Ends every circle. */
    void     (*clear)(void);
} EmCircleApi;

/* ---- rings of fiery points: `emtweaks:swirl` -------------------------------------------------------------------------------
 *
 * A swirl is a ring of `points` fiery points round an axis through `pos`, each with a tail of sparks behind it, built as one
 * voxel model at the spawn (for its radius, with the voxel size kept) and turned round the axis, drawn see-through like a ghost.
 * Two looks: EM_SWIRL_EMBERS (small points in alternating colours riding a wave, three sparks behind each) and EM_SWIRL_SPARKS
 * (white-hot points, each with a long trail that thins, cools and breaks up). Over travel_ticks its height along the axis and its
 * spin go from one value to another; it can grow in and shrink out. The mod moves it with `set` (to the hands at each step, say).
 * At most 32 are alive at once.
 *
 *     EmSwirlApi* sw = NULL; uint32_t version = 0;
 *     if (api->get_interface(EM_SWIRL_INTERFACE, EM_SWIRL_VERSION, (void**)&sw, &version) == KY_OK) {
 *         EmSwirlDef d = {0};
 *         d.size = sizeof d;
 *         d.pos[0] = x; d.pos[1] = y; d.pos[2] = z;        // between the hands, world units
 *         d.style = EM_SWIRL_EMBERS; d.radius = 0.69f;     // 8 embers of the player's voxels (voxel_size 0 means 0.086)
 *         d.spin = -750.0f;                                // clockwise seen from above
 *         d.grow = 1; d.fade_in_ticks = 22;                // grows in
 *         uint32_t id = sw->spawn(&d);                     // then sw->set(id, hands, NULL, -1, -1) each step, sw->end(id, 6)
 *     }
 */
#define EM_SWIRL_INTERFACE "emtweaks:swirl"
#define EM_SWIRL_VERSION 1u

#define EM_SWIRL_EMBERS 0u          /* EmSwirlDef.style: points of 2 voxels, by turns yellow, orange, amber and red, on a wave */
#define EM_SWIRL_SPARKS 1u          /* points of 3 voxels, white at the core, with long trails */

#define EM_SWIRL_EASE_SMOOTH 0u     /* EmSwirlDef.ease: slow, fast, slow */
#define EM_SWIRL_EASE_LINEAR 1u
#define EM_SWIRL_EASE_IN 2u         /* slow, then faster */
#define EM_SWIRL_EASE_OUT 3u        /* fast, then slower */

typedef struct EmSwirlDef {
    uint32_t size;          /* sizeof(EmSwirlDef), set by the caller */
    uint32_t flags;         /* 0 */
    int64_t  pos[3];        /* the ring's centre, world units; `set` moves it */
    float    axis[3];       /* the axis the ring turns round (its "up"), any length; all zero means up. Down turns the model
                               upside down (the turn seen from above then goes the other way for the same spin) */
    uint32_t style;         /* EM_SWIRL_EMBERS or EM_SWIRL_SPARKS */
    uint32_t points;        /* 1 to 16, evenly round the ring; 0 means 8 embers or 2 sparks */
    float    radius;        /* blocks from the axis to the points, above 0, at most 64 */
    float    voxel_size;    /* blocks, above 0, at most 1; 0 means 0.086 (the player model's own). At most 256 voxels across */
    float    height;        /* blocks along the axis from pos, -256 to 256 */
    float    height_end;    /* the height at the end of travel_ticks */
    float    spin;          /* degrees a second, -3600 to 3600: counter-clockwise seen from the axis's tip when positive. The
                               tails lie behind the points as it turns */
    float    spin_end;      /* the spin at the end of travel_ticks: it goes there straight */
    uint32_t travel_ticks;  /* ticks from the spawn to the end values, which then hold; 0: the start values hold */
    uint32_t ease;          /* EM_SWIRL_EASE_*: how the height goes to its end value */
    float    ramp[6][3];    /* the colours, hot to cold (RGB 0 to 1): the core, yellow, amber, orange, red, dark red; all zero
                               means that fire */
    float    tail_degrees;  /* how far round the ring a tail reaches behind its point, 0 to 180; 0 means 33 (embers) or 75 (sparks) */
    uint32_t seed;          /* where a sparks trail breaks up: the same on every client for the same seed */
    uint32_t additive;      /* 1 adds its light to what is behind it (a glow), 0 blends over it */
    uint32_t grow;          /* 1: the fades grow it in from nothing and shrink it out, at full opacity; 0: they fade its opacity */
    float    alpha;         /* the opacity at full, 0 to 1; 0 means 1. `set` changes it */
    float    scale;         /* its size, 0 to 8 (a flare above 1); 0 means 1. `set` changes it */
    uint32_t fade_in_ticks; /* ticks to grow (or fade) in; 0 starts whole */
    uint32_t life_ticks;    /* ticks it lives, up to 360,000; 0 lives until `end`, `cancel` or `clear` */
    uint32_t fade_out_ticks;/* the last ticks of its life shrink (or fade) it out; ignored when life_ticks is 0 */
    /* Optional: a caller whose `size` ends before it gets no tilt. */
    float    tilt_degrees;  /* -80 to 80: each tail climbs along the axis at this slope as it goes back from its point, so the points
                               lean down as they turn (towards the ground for an axis up); negative lowers the tails. 0 lies flat.
                               The model is at most 256 voxels high */
} EmSwirlDef;

typedef struct EmSwirlApi {
    uint32_t size;          /* sizeof(EmSwirlApi) */
    uint32_t version;       /* EM_SWIRL_VERSION */
    /* Starts a swirl. Returns its id (1 or more), or 0 when it was refused: a bad definition (a size that ends before the end of
       fade_out_ticks, a value that is not a number or out of its range, more than 256 voxels across or high) or 32 swirls alive.
       The reason is in the log. The model is built on a worker thread: the swirl's clock runs at once and it is drawn when the
       model is done; one with too many faces drops the swirl then, and the log says why. */
    uint32_t (*spawn)(const EmSwirlDef* def);
    /* Moves a swirl: `pos` (world units), `axis` (all zero is up), `scale` (0 to 8) and `alpha` (its opacity at full, 0 to 1). NULL
       keeps `pos` or `axis`; a `scale` or an `alpha` below 0 keeps it. Its age and way are kept. Returns 1 when it is alive, else 0. */
    int      (*set)(uint32_t id, const int64_t pos[3], const float axis[3], float scale, float alpha);
    /* Shrinks (or fades) a swirl out over `fade_ticks` and ends it (0 ends it now); a life that ends sooner is kept. Returns 1
       when it was alive, else 0. */
    int      (*end)(uint32_t id, uint32_t fade_ticks);
    /* Ends a swirl now. Returns 1 when it was alive, else 0. */
    int      (*cancel)(uint32_t id);
    /* How many swirls are alive. */
    uint32_t (*count)(void);
    /* Ends every swirl. */
    void     (*clear)(void);
} EmSwirlApi;

/* ---- the pulse: `emtweaks:pulse` -------------------------------------------------------------------------------------------
 *
 * A thin ring of cells running out over the ground from a centre, with a crest of drops riding just behind it, drawn see-through
 * like a ghost. It is built at the spawn as one voxel model for each step of its radius (each step at most 1.19 times the last,
 * the voxel size kept) and each is drawn stretched up to the next, so the cells stay small as it grows. Its opacity is whole for
 * the first half of the steps, then falls to 0.28 at the last, and it is gone when it reaches `radius`. At tick t of
 * travel_ticks its radius is radius_start + (radius - radius_start) * t / travel_ticks (blocks): a mod's hitbox can grow with
 * it, or ask `radius`. At most 16 are alive at once.
 *
 *     EmPulseApi* pu = NULL; uint32_t version = 0;
 *     if (api->get_interface(EM_PULSE_INTERFACE, EM_PULSE_VERSION, (void**)&pu, &version) == KY_OK) {
 *         EmPulseDef d = {0};
 *         d.size = sizeof d;
 *         d.pos[0] = x; d.pos[1] = y; d.pos[2] = z;        // the caster's feet, world units
 *         d.radius = 5.33f;                                // blocks; travel_ticks 0: 9.63 blocks a second
 *         uint32_t id = pu->spawn(&d);                     // pu->radius(id) at each step for the hitbox
 *     }
 */
#define EM_PULSE_INTERFACE "emtweaks:pulse"
#define EM_PULSE_VERSION 1u

typedef struct EmPulseDef {
    uint32_t size;          /* sizeof(EmPulseDef), set by the caller */
    uint32_t flags;         /* 0 */
    int64_t  pos[3];        /* the centre, on the ground, world units */
    float    axis[3];       /* the ring's normal, any length; all zero means up */
    float    radius;        /* blocks the ring runs out to, above radius_start; the model is at most 1024 voxels across */
    float    radius_start;  /* blocks at the spawn, 0 or more; 0 means 2.5 voxels */
    float    voxel_size;    /* blocks, above 0, at most 1; 0 means 0.086 (the player model's own) */
    uint32_t travel_ticks;  /* ticks to reach `radius`, up to 3000; 0 means at 9.63 blocks a second */
    float    lag;           /* blocks the crest of drops rides behind the ring; 0 means 5 voxels; below 0: no drops */
    float    ramp[6][3];    /* the colours (RGB 0 to 1): white, foam, cyan, azure, blue, deep; all zero means water */
    float    alpha;         /* the opacity at full, 0 to 1; 0 means 1 */
    uint32_t additive;      /* 1 adds its light to what is behind it (a glow), 0 blends over it */
    uint32_t seed;          /* where the cells sparkle and the drops fall: the same on every client for the same seed */
} EmPulseDef;

typedef struct EmPulseApi {
    uint32_t size;          /* sizeof(EmPulseApi) */
    uint32_t version;       /* EM_PULSE_VERSION */
    /* Starts a pulse. Returns its id (1 or more), or 0 when it was refused: a bad definition (a size that ends before the end of
       `seed`, a value that is not a number or out of its range, more than 1024 voxels across) or 16 pulses alive. The reason is
       in the log. The models are built on a worker thread: the call is quick, the pulse's clock runs at once and its ring is
       drawn when they are done; a model with too many faces drops the pulse then, and the log says why. */
    uint32_t (*spawn)(const EmPulseDef* def);
    /* The ring's radius now, blocks; -1 when the pulse has ended. */
    float    (*radius)(uint32_t id);
    /* Ends a pulse now. Returns 1 when it was alive, else 0. */
    int      (*cancel)(uint32_t id);
    /* How many pulses are alive. */
    uint32_t (*count)(void);
    /* Ends every pulse. */
    void     (*clear)(void);
} EmPulseApi;

/* ---- the flakes: `emtweaks:flakes` -----------------------------------------------------------------------------------------
 *
 * Small 3D pieces in the caller's colours: each a few voxels joined face to face that flies out from the surface of an
 * ellipsoid, tumbles, falls, can land and rest on a floor, and shrinks away over the last 35 % of its life. A few of them are
 * bits knocked off something that stays whole; many at once are the thing bursting. They are solid and hide what is behind them.
 * The world does not light them, so give darker colours for a dark place. The same definition (seed included) gives the same
 * pieces on every client. At most 32 effects are alive at once.
 *
 *     EmFlakesApi* fl = NULL; uint32_t version = 0;
 *     if (api->get_interface(EM_FLAKES_INTERFACE, EM_FLAKES_VERSION, (void**)&fl, &version) == KY_OK) {
 *         EmFlakesDef d = {0};
 *         d.size = sizeof d;
 *         d.pos[0] = x; d.pos[1] = y; d.pos[2] = z;        // the middle of the thing, world units
 *         d.extent[0] = d.extent[1] = 0.6f; d.extent[2] = 0.8f;
 *         d.count = 6;
 *         d.color_count = 2;
 *         d.colors[0][0] = 0.73f; d.colors[1][0] = 0.47f;  // RGB 0 to 1
 *         fl->spawn(&d);
 *     }
 */
#define EM_FLAKES_INTERFACE "emtweaks:flakes"
#define EM_FLAKES_VERSION 1u
#define EM_FLAKES_MAX_COUNT 128u
#define EM_FLAKES_MAX_COLORS 8u
#define EM_FLAKES_FLOOR 1u      /* EmFlakesDef.flags: the pieces land at floor_z */

typedef struct EmFlakesDef {
    uint32_t size;          /* sizeof(EmFlakesDef), set by the caller */
    uint32_t flags;         /* EM_FLAKES_FLOOR, or 0 */
    int64_t  pos[3];        /* the middle, world units */
    int64_t  floor_z;       /* the height they land at, world units, with EM_FLAKES_FLOOR */
    float    extent[3];     /* blocks, 0 to 64: the half sizes of the ellipsoid they leave from; all zero is a point */
    uint32_t count;         /* how many pieces, 1 to EM_FLAKES_MAX_COUNT */
    float    colors[EM_FLAKES_MAX_COLORS][3];   /* RGB 0 to 1; a piece has a main colour and some voxels of the others */
    uint32_t color_count;   /* 1 to EM_FLAKES_MAX_COLORS */
    float    voxel_size;    /* blocks, above 0, at most 1; 0 means 0.0667 */
    uint32_t cells_min;     /* the fewest voxels in a piece, 1 to 64; 0 means 5 */
    uint32_t cells_max;     /* the most voxels in a piece, at least cells_min, up to 64; 0 means 10 */
    float    speed;         /* blocks a second outward, 0 to 64; 0 means 3.5 */
    float    speed_random;  /* each piece's speed is off by up to this share, up to 1; 0 means 0.55, below 0 none */
    float    lift;          /* blocks a second added upward, up to 64; 0 means 1.5, below 0 none */
    float    gravity;       /* blocks per second squared, up to 128; 0 means 14, below 0 none */
    float    drag;          /* how fast the speed dies, per second, up to 32; 0 means 1.8, below 0 none */
    float    life;          /* seconds, 0.05 to 10, each piece 0.7 to 1.3 times it; 0 means 1.2 */
    float    spin;          /* degrees a second of the tumble, up to 7200; 0 means 420, below 0 none */
    uint32_t seed;          /* which pieces: the same on every client for the same seed */
} EmFlakesDef;

typedef struct EmFlakesApi {
    uint32_t size;          /* sizeof(EmFlakesApi) */
    uint32_t version;       /* EM_FLAKES_VERSION */
    /* Starts the pieces. Returns the effect's id (1 or more), or 0 when it was refused: a bad definition (a size that ends before
       the end of `seed`, a value that is not a number or out of its range) or 32 effects alive. The reason is in the log. */
    uint32_t (*spawn)(const EmFlakesDef* def);
    /* Ends an effect now. Returns 1 when it was alive, else 0. */
    int      (*cancel)(uint32_t id);
    /* How many effects are alive. */
    uint32_t (*count)(void);
    /* Ends every effect. */
    void     (*clear)(void);
} EmFlakesApi;

/* ---- the chains: `emtweaks:chains` -----------------------------------------------------------------------------------------
 *
 * See-through chains round a snared creature, at places picked by `seed`, each from an anchor on the ground up to a point near
 * the creature's middle, leaning in to it. Their links are ovals of wire lying by turns in two planes along the chain, the foot
 * darker. They shoot up out of the ground and snap tight (snap_ticks, past their length by `overshoot`), ease back
 * (settle_ticks) and hold; at the end of their life (or at `end`) they fade in eight steps with drops dripping off them. Built
 * at the spawn and drawn like a ghost. The snare itself (a freeze, a tint) is the calling mod's. At most 32 sets are alive at
 * once.
 *
 * The shape follows the creature: `count` chains (or its radius in voxels / 1.5, from 4 to 8), anchors 1.6 radii out, upper
 * ends half a radius out and at 0.69 of its height (at most 1.55 radii), links 1.08 radii long and two thirds of that wide.
 *
 *     EmChainsApi* ch = NULL; uint32_t version = 0;
 *     if (api->get_interface(EM_CHAINS_INTERFACE, EM_CHAINS_VERSION, (void**)&ch, &version) == KY_OK) {
 *         EmChainsDef d = {0};
 *         d.size = sizeof d;
 *         d.pos[0] = x; d.pos[1] = y; d.pos[2] = z;        // the creature's feet, world units
 *         d.target_radius = 0.77f; d.target_height = 2.9f; // blocks: half its width, its height
 *         d.seed = creature_id;
 *         uint32_t id = ch->spawn(&d);                     // ch->end(id) when the snare ends: the chains fade and go
 *     }
 */
#define EM_CHAINS_INTERFACE "emtweaks:chains"
#define EM_CHAINS_VERSION 1u

typedef struct EmChainsDef {
    uint32_t size;          /* sizeof(EmChainsDef), set by the caller */
    uint32_t flags;         /* 0 */
    int64_t  pos[3];        /* the creature's feet (the ground under its middle), world units; `set` moves it */
    float    target_radius; /* blocks: half the creature's width, 0 to 11; 0 means 6 voxels (0.52 blocks at the default voxel) */
    float    target_height; /* blocks, 0 to 16; 0 means 8 voxels (0.69 blocks at the default voxel) */
    uint32_t count;         /* 1 to 12 chains; 0 means by size */
    float    voxel_size;    /* blocks, above 0, at most 1; 0 means 0.086. The set is at most 1024 voxels across */
    float    yaw;           /* degrees: turns the whole set about the vertical */
    uint32_t seed;          /* where the chains stand and the drops fall: the same on every client for the same seed */
    float    ramp[6][3];    /* the colours (RGB 0 to 1): glint, light links, links, the foot, drop, drop's tail; all zero means
                               blues */
    float    alpha;         /* the opacity at full, 0 to 1; 0 means 0.75 (see-through) */
    uint32_t additive;      /* 1 adds its light to what is behind it (a glow), 0 blends over it */
    uint32_t snap_ticks;    /* ticks to shoot up and snap tight; 0 means 10 (0.2 s) */
    uint32_t settle_ticks;  /* ticks to ease back after the snap; 0 means 18 */
    float    overshoot;     /* how far past their length they snap, up to 1; 0 means 0.12; below 0: none */
    uint32_t life_ticks;    /* ticks from the spawn to the fade's start, up to 360,000; 0: until `end` */
    uint32_t fade_ticks;    /* ticks of the fade (eight steps); 0 means 24 */
} EmChainsDef;

typedef struct EmChainsApi {
    uint32_t size;          /* sizeof(EmChainsApi) */
    uint32_t version;       /* EM_CHAINS_VERSION */
    /* Starts a set of chains. Returns its id (1 or more), or 0 when it was refused (a bad definition: a size that ends before the
       end of fade_ticks, a value that is not a number or out of its range; or 32 sets alive). The reason is in the log. The models
       are built on a worker thread: the call is quick, the set's clock runs at once and the chains are drawn when they are done;
       a set more than 1024 voxels across or with too many faces is dropped then, and the log says why. */
    uint32_t (*spawn)(const EmChainsDef* def);
    /* Moves a set: `pos` (world units; NULL keeps it) and `alpha` (below 0 keeps it). Returns 1 when it is alive, else 0. */
    int      (*set)(uint32_t id, const int64_t pos[3], float alpha);
    /* Starts the fade now (if it has not started) and ends the set after it. Returns 1 when it was alive, else 0. */
    int      (*end)(uint32_t id);
    /* Ends a set now, without the fade. Returns 1 when it was alive, else 0. */
    int      (*cancel)(uint32_t id);
    /* How many sets are alive. */
    uint32_t (*count)(void);
    /* Ends every set. */
    void     (*clear)(void);
} EmChainsApi;

/* ---- metal: `emtweaks:metal` ------------------------------------------------------------------------------------------------
 *
 * The game's metallic shimmer (the one on iron, gold, silver and ice equipment) on chosen world blocks. A block has no material
 * of its own, so the mod draws the marked blocks' faces a second time, right after the game draws their chunk, from the game's
 * own mesh and with the shader's shininess on: light, fog, shade and depth are the game's. The soft bands follow the screen, the
 * camera's tilt and the face's direction, and rest when the camera rests. There are no reflections.
 *
 * A mark is a place: whatever solid block the game shows there shimmers. A dug block stops when the game shows the new mesh, a
 * face that digging exposes starts then, and a different block put at a marked place shimmers too. Nothing is saved or sent:
 * each client's mods mark their own blocks. The map screen shows no shimmer. It costs one extra draw for each visible chunk
 * slice that holds marked blocks, and nothing until a set exists. Limits: 16384 blocks a set, 8 sets and 32768 blocks alive
 * across all mods.
 *
 *     EmMetalApi* metal = NULL; uint32_t version = 0;
 *     if (api->get_interface(EM_METAL_INTERFACE, EM_METAL_VERSION, (void**)&metal, &version) == KY_OK) {
 *         EmMetalBlock blocks[2] = {{x, y, z}, {x + 1, y, z}};   // world blocks
 *         EmMetalDef d = {0};
 *         d.size = sizeof d;
 *         d.blocks = blocks;
 *         d.count = 2;
 *         uint32_t id = metal->add(&d);                          // metal->remove(id) when done
 *     }
 */
#define EM_METAL_INTERFACE "emtweaks:metal"
#define EM_METAL_VERSION 1u
#define EM_METAL_COUNT_MAX 16384u    /* blocks in one set */
#define EM_METAL_LIVE_MAX 8u        /* sets alive, all mods */
#define EM_METAL_TOTAL_MAX 32768u   /* blocks alive, all mods */

typedef struct EmMetalBlock {
    int32_t x, y, z;        /* world blocks */
} EmMetalBlock;

typedef struct EmMetalDef {
    uint32_t size;              /* sizeof(EmMetalDef), set by the caller */
    uint32_t flags;             /* 0 */
    const EmMetalBlock* blocks; /* copied */
    uint32_t count;             /* 1 to EM_METAL_COUNT_MAX */
    float    color[3];          /* RGB tint 0 to 1, in place of the block's colour, keeping the darkening at its corners; all zero
                                   keeps each block's own. Where sets overlap, the newer set's wins */
} EmMetalDef;

typedef struct EmMetalApi {
    uint32_t size;          /* sizeof(EmMetalApi) */
    uint32_t version;       /* EM_METAL_VERSION */
    /* Marks a set of blocks until it is removed. Returns its id (1 or more), or 0 when refused (the reason is in the log). */
    uint32_t (*add)(const EmMetalDef* def);
    /* Ends a set. Returns 1 when it was alive, else 0. */
    int      (*remove)(uint32_t id);
    /* Replaces a set's blocks; the id and the tint stay. Returns 1 when done, 0 for an unknown id or a refused list. */
    int      (*update)(uint32_t id, const EmMetalBlock* blocks, uint32_t count);
    /* How many sets are alive. */
    uint32_t (*count)(void);
    /* Ends every set. */
    void     (*clear)(void);
} EmMetalApi;

#ifdef __cplusplus
}
#endif

#endif /* EMTWEAKS_H */
