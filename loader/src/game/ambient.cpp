// The game's surroundings (docs/game-api.md, sound_play, game_option_get, world_time_get, camera_get):
//  - sound_play_game calls the game's own play_sound, which fades a sound with its distance from the camera and applies the sound
//    option;
//  - sound_play makes the two calls play_sound makes on the sound engine (cube::XAudio2Engine: load a sound by name, play the handle)
//    and does the same fade and option itself;
//  - game_option_get and camera_get read the controller;
//  - world_time_get and world_time_set read and write World.time.
// The sounds, options and camera take no World: they work wherever the controller exists (the title screen too), on the main thread,
// where the game calls its sound engine.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <string>

#include "api.h"
#include "call.h"
#include "cubeworld/functions.h"
#include "cubeworld/types.h"
#include "game.h"
#include "game_hooks.h"
#include "guard.h"
#include "loader.h"
#include "log.h"
#include "modmanager.h"
#include "symbols.h"

namespace kyubu::game {

namespace {

constexpr float kGameRange = 100.0f;      // blocks: play_sound's own
constexpr int32_t kDayMs = 86400000;
constexpr double kUnit = 65536.0;
constexpr float kPercent = 0.01f;
constexpr float kRadians = 0.017453292519943295f;

// The checks of a function that takes no World: the mod, the side, the primitive and the main thread.
KyubuResult guard(KyubuModHandle self, Prim prim, const char* fn, Mod** mod_out, KyubuSide* side_out) {
    clear_refusal();
    KyubuSide side = KY_SIDE_NONE;
    Mod* mod = ModManager::get().from_handle(self, &side);
    *mod_out = mod;
    *side_out = side;
    if (!mod || (side != KY_SIDE_CLIENT && side != KY_SIDE_SERVER)) return KY_E_INVALID_ARG;
    if (mod->state == ModState::Faulted) return KY_E_FAULTED;
    if (!api_side_allowed(fn, side))
        return note_refusal(mod, side, fn, KY_E_SIDE, std::string(fn) + " is client-only and was called from the server side");
    std::string why;
    if (!available(prim, &why))
        return note_refusal(mod, side, fn, KY_E_UNAVAILABLE, std::string(prim_name(prim)) + " is unavailable: " + why);
    if (!kyubu::on_main_thread())
        return note_refusal(mod, side, fn, KY_E_UNSAFE, std::string(fn) + " is not on the main thread (use run_on_main_thread)");
    return KY_OK;
}

#define KY_GUARD(prim, fn)                                                                    \
    Mod* mod = nullptr;                                                                       \
    KyubuSide side = KY_SIDE_NONE;                                                            \
    const KyubuResult guarded_result = guard(self, prim, fn, &mod, &side);                    \
    if (guarded_result != KY_OK) return guarded_result;                                       \
    auto refuse = [&](KyubuResult r, const std::string& why) { return note_refusal(mod, side, fn, r, why); }

uintptr_t controller() {
    const uintptr_t global = verified_symbol("cube::game_controller");
    uintptr_t c = 0;
    if (!global || !safe_read(global, &c, 4)) return 0;
    return c;
}

template <typename T>
bool read_member(uintptr_t base, size_t offset, T& out) {
    return base && safe_read(base + offset, &out, sizeof out);
}

struct Sound {
    bool at = false;
    int64_t pos[3] = {};
    float volume = 1.0f, pitch = 1.0f, range = 0.0f;
};

// Why `s` is refused; empty when it is good (then `out` holds it). NULL is the defaults.
std::string sound_problem(const KyubuSound* s, Sound& out) {
    if (!s) return std::string();
    constexpr uint32_t min = offsetof(KyubuSound, range) + sizeof(float);
    if (s->size < min) return fmt("s->size is %u, below %u", s->size, min);
    if (s->flags & ~KY_SOUND_AT) return fmt("flags is 0x%x: unknown bits", s->flags);
    if (!(std::isfinite(s->volume) && s->volume >= 0.0f && s->volume <= KY_SOUND_VOLUME_MAX))
        return fmt("volume is outside 0 to %g", KY_SOUND_VOLUME_MAX);
    if (!(std::isfinite(s->pitch) && s->pitch > 0.0f && s->pitch <= KY_SOUND_PITCH_MAX))
        return fmt("pitch is outside above 0 to %g", KY_SOUND_PITCH_MAX);
    if (!(std::isfinite(s->range) && s->range >= 0.0f && s->range <= KY_SOUND_RANGE_MAX))
        return fmt("range is outside 0 to %g", KY_SOUND_RANGE_MAX);
    out.at = (s->flags & KY_SOUND_AT) != 0;
    memcpy(out.pos, s->pos, sizeof out.pos);
    out.volume = s->volume;
    out.pitch = s->pitch;
    out.range = s->range;
    return std::string();
}

KyubuResult KYUBU_CALL k_sound_play(KyubuModHandle self, const char* name, const KyubuSound* s) {
    KY_GUARD(Prim::sound, "sound_play");
    const size_t len = name ? strnlen(name, KY_SOUND_NAME_MAX + 1) : 0;
    if (len == 0 || len > KY_SOUND_NAME_MAX) return refuse(KY_E_INVALID_ARG, fmt("name must be 1 to %u bytes", KY_SOUND_NAME_MAX));
    Sound sound;
    const std::string why = sound_problem(s, sound);
    if (!why.empty()) return refuse(KY_E_INVALID_ARG, why);

    const uintptr_t ctrl = controller();
    uintptr_t engine = 0;
    int32_t option = 0;
    if (!read_member(ctrl, offsetof(cube_GameController, audio), engine) || !engine ||
        !read_member(ctrl, offsetof(cube_GameController, sound_volume), option))
        return KY_E_PHASE;

    float volume = sound.volume;
    if (sound.at) {
        cube_LongVector3 camera = {};
        if (!read_member(ctrl, offsetof(cube_GameController, camera_position), camera)) return KY_E_PHASE;
        const double d[3] = {(double)(sound.pos[0] - camera.x) / kUnit, (double)(sound.pos[1] - camera.y) / kUnit,
                             (double)(sound.pos[2] - camera.z) / kUnit};
        const float far_at = sound.range > 0.0f ? sound.range : kGameRange;
        const float share = 1.0f - (float)std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) / far_at;
        volume *= std::max(0.0f, share);
    }

    const auto load = (cw_cube_XAudio2Engine_loadSound_fn)verified_symbol(CW_SYM_cube_XAudio2Engine_loadSound);
    const auto play = (cw_cube_XAudio2Engine_play_fn)verified_symbol(CW_SYM_cube_XAudio2Engine_play);
    if (!load || !play) return refuse(KY_E_INTERNAL, "a sound function did not resolve");

    // The name as the game's std::string. The engine takes it by const reference and copies what it keeps, so the long form can
    // point at our buffer.
    char text[KY_SOUND_NAME_MAX + 1] = {};
    memcpy(text, name, len);
    std_string str = {};
    str.size = (uint32_t)len;
    if (len < sizeof str.bx.buf) {
        memcpy(str.bx.buf, text, len);
        str.capacity = sizeof str.bx.buf - 1;
    } else {
        str.bx.ptr = text;
        str.capacity = KY_SOUND_NAME_MAX;
    }
    const int32_t handle = load((void*)engine, nullptr, &str);
    if (handle == 0) return refuse(KY_E_NOT_FOUND, std::string("the game loads no sound named ") + text);
    play((void*)engine, nullptr, handle, (float)option * volume * kPercent, 0.0f, sound.pitch, 0);
    return KY_OK;
}

KyubuResult KYUBU_CALL k_sound_play_game(KyubuModHandle self, uint32_t id, const KyubuSound* s) {
    KY_GUARD(Prim::sound, "sound_play_game");
    if (id > KY_SOUND_GAME_ID_MAX) return refuse(KY_E_INVALID_ARG, fmt("id is %u, above %u", id, KY_SOUND_GAME_ID_MAX));
    Sound sound;
    const std::string why = sound_problem(s, sound);
    if (!why.empty()) return refuse(KY_E_INVALID_ARG, why);
    if (sound.range != 0.0f && sound.range != kGameRange)
        return refuse(KY_E_INVALID_ARG, "a game sound keeps the game's 100 blocks: range must be 0");

    const uintptr_t ctrl = controller();
    uintptr_t engine = 0;
    cube_LongVector3 pos = {};
    if (!read_member(ctrl, offsetof(cube_GameController, audio), engine) || !engine ||
        !read_member(ctrl, offsetof(cube_GameController, camera_position), pos))
        return KY_E_PHASE;
    if (sound.at) {   // without a place the sound is at the camera, as the game plays its menu sounds
        pos.x = sound.pos[0];
        pos.y = sound.pos[1];
        pos.z = sound.pos[2];
    }
    const auto play = (cw_play_sound_fn)verified_symbol(CW_SYM_play_sound);
    if (!play) return refuse(KY_E_INTERNAL, "play_sound did not resolve");
    play((cube_GameController*)ctrl, nullptr, (int32_t)id, &pos, sound.volume, sound.pitch);
    return KY_OK;
}

KyubuResult KYUBU_CALL k_game_option_get(KyubuModHandle self, uint32_t option, int32_t* value) {
    if (value) *value = 0;
    KY_GUARD(Prim::game_options, "game_option_get");
    if (!value) return refuse(KY_E_INVALID_ARG, "value is NULL");
    if (option > KY_OPTION_MUSIC_VOLUME) return refuse(KY_E_INVALID_ARG, fmt("option is %u, above %u", option, KY_OPTION_MUSIC_VOLUME));
    const size_t offset = option == KY_OPTION_SOUND_VOLUME ? offsetof(cube_GameController, sound_volume)
                                                           : offsetof(cube_GameController, music_volume);
    int32_t v = 0;
    if (!read_member(controller(), offset, v)) return KY_E_PHASE;
    *value = v;
    return KY_OK;
}

KyubuResult KYUBU_CALL k_camera_get(KyubuModHandle self, KyubuCamera* out) {
    KY_GUARD(Prim::camera, "camera_get");
    if (!out || out->size < sizeof(KyubuCamera))
        return refuse(KY_E_INVALID_ARG, out ? fmt("out->size is %u, below %u", out->size, (unsigned)sizeof(KyubuCamera)) : "out is NULL");
    const uintptr_t ctrl = controller();
    cube_LongVector3 eye = {}, focus = {};
    float rot[3] = {};
    if (!read_member(ctrl, offsetof(cube_GameController, camera_position), eye) ||
        !read_member(ctrl, offsetof(cube_GameController, camera_focus), focus) ||
        !read_member(ctrl, offsetof(cube_GameController, camera_rotation), rot))
        return KY_E_PHASE;
    out->eye[0] = eye.x;
    out->eye[1] = eye.y;
    out->eye[2] = eye.z;
    out->focus[0] = focus.x;
    out->focus[1] = focus.y;
    out->focus[2] = focus.z;
    for (int i = 0; i < 3; ++i) out->rotation[i] = rot[i];
    // (0, 0, 1) turned about x by the pitch, then about y, then about z by the yaw, as update builds the camera's orientation
    const float sx = std::sin(rot[0] * kRadians), cx = std::cos(rot[0] * kRadians);
    const float sy = std::sin(rot[1] * kRadians), cy = std::cos(rot[1] * kRadians);
    const float sz = std::sin(rot[2] * kRadians), cz = std::cos(rot[2] * kRadians);
    const float x = cx * sy, y = -sx, z = cx * cy;
    out->forward[0] = x * cz - y * sz;
    out->forward[1] = x * sz + y * cz;
    out->forward[2] = z;
    return KY_OK;
}

KyubuResult KYUBU_CALL k_world_time_get(KyubuModHandle self, int32_t* ms_of_day) {
    if (ms_of_day) *ms_of_day = 0;
    GameCall g(self, Prim::world_time, "world_time_get");
    if (!g) return g.result();
    if (!ms_of_day) return g.refuse(KY_E_INVALID_ARG, "ms_of_day is NULL");
    *ms_of_day = g.world()->time;
    return KY_OK;
}

KyubuResult KYUBU_CALL k_world_time_set(KyubuModHandle self, int32_t ms_of_day) {
    GameCall g(self, Prim::world_time, "world_time_set");
    if (!g) return g.result();
    if (ms_of_day < 0 || ms_of_day > kDayMs) return g.refuse(KY_E_INVALID_ARG, fmt("ms_of_day is %d, outside 0 to %d", ms_of_day, kDayMs));
    if (g.world()->joined) return g.refuse(KY_E_SIDE, "a joined client's time is the server's: set it there");
    g.world()->time = ms_of_day;
    return KY_OK;
}

}  // namespace

void fill_ambient(KyubuApi& a) {
    a.sound_play = k_sound_play;
    a.sound_play_game = k_sound_play_game;
    a.game_option_get = k_game_option_get;
    a.world_time_get = k_world_time_get;
    a.world_time_set = k_world_time_set;
    a.camera_get = k_camera_get;
}

}  // namespace kyubu::game
