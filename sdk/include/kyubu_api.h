/*
 * kyubu_api.h - Kyubu mod loader public C ABI, version 1.2
 *
 * Rules of the ABI :
 *  - Plain C, 32-bit x86, cdecl for every function pointer in the table.
 *  - Within major version 1 the KyubuApi table only grows by appending members.
 *    Always check api->size before using a member added after 1.0. Only added
 *    after 1.1: the members of the mod-management section, API 1.2. *  - No C++ types and no loader-owned heap memory cross the boundary. Strings are
 *    UTF-8 and NUL terminated; output buffers are owned by the caller.
 *  - Every function returns a KyubuResult (0 = success, negative = error) unless noted.
 */
#ifndef KYUBU_API_H
#define KYUBU_API_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define KYUBU_API_VERSION_MAJOR 1
#define KYUBU_API_VERSION_MINOR 10
#define KYUBU_API_VERSION ((KYUBU_API_VERSION_MAJOR << 16) | KYUBU_API_VERSION_MINOR)

#if defined(_MSC_VER)
#define KYUBU_CALL __cdecl
#define KYUBU_EXPORT __declspec(dllexport)
#else
#define KYUBU_CALL __attribute__((__cdecl__))
#define KYUBU_EXPORT __attribute__((__dllexport__))
#endif

/* ------------------------------------------------------------------ results */
typedef int32_t KyubuResult;
enum {
    KY_OK = 0,
    KY_E_INVALID_ARG = -1,   /* bad argument (null pointer, malformed name, ...) */
    KY_E_PHASE = -2,         /* call not allowed in the current lifecycle phase */
    KY_E_SIDE = -3,          /* call not allowed from the current logical side */
    KY_E_NOT_FOUND = -4,     /* named thing does not exist */
    KY_E_UNAVAILABLE = -5,   /* feature/symbol not available on this game build */
    KY_E_CONFLICT = -6,      /* overlaps something owned by another mod */
    KY_E_UNSAFE = -7,        /* refused because it cannot be done safely */
    KY_E_ACCESS = -8,        /* invalid memory address */
    KY_E_NAMESPACE = -9,     /* identifier outside the caller's namespace */
    KY_E_DUPLICATE = -10,    /* identifier already registered */
    KY_E_TOO_LARGE = -11,    /* payload exceeds a limit */
    KY_E_VERSION = -12,      /* version requirement not met */
    KY_E_INTERNAL = -13,     /* loader bug; see log */
    KY_E_BUFFER = -14,       /* output buffer too small; required size returned */
    KY_E_NO_REMOTE = -15,    /* remote does not support channels */
    KY_E_FAULTED = -16,      /* mod has been disabled after a fault */
    KY_E_DEV_ONLY = -17,     /* requires dev mode */
    KY_E_TRUST = -18,        /* not permitted at this trust level */
    KY_E_GONE = -19,         /* 1.1: the creature a handle named no longer exists */
    KY_E_REFUSED = -20,      /* 1.1: the game state refuses the request (an ability on cooldown, not enough mp, a busy creature) */
    KY_E_DENIED = -21        /* 1.2: the caller does not have the permission (the mod-management members: full trust and manage_mods = true in mod.toml) */
};

/* ------------------------------------------------------------------ basic types */
typedef struct KyubuMod_* KyubuModHandle;   /* identifies the calling mod */
typedef uint32_t KyubuId;                   /* handle for hooks, subscriptions, ... (0 = none) */
typedef uint64_t KyubuCreature;             /* 1.1, game API: a creature handle the loader issued (0 = none) */

typedef enum KyubuSide {
    KY_SIDE_NONE = 0,
    KY_SIDE_CLIENT = 1,
    KY_SIDE_SERVER = 2,
    KY_SIDE_BOTH = 3            /* only valid where documented (subscriptions, channels) */
} KyubuSide;

typedef enum KyubuPhase {
    KY_PHASE_BOOT = 0,
    KY_PHASE_PREINIT = 1,
    KY_PHASE_REGISTER = 2,
    KY_PHASE_POSTREGISTER = 3,
    KY_PHASE_GAMEREADY = 4,
    KY_PHASE_SHUTDOWN = 5
} KyubuPhase;

typedef enum KyubuHost {
    KY_HOST_UNKNOWN = 0,
    KY_HOST_CLIENT = 1,         /* Cube.exe */
    KY_HOST_SERVER = 2          /* Server.exe */
} KyubuHost;

typedef enum KyubuHostMode {
    KY_MODE_MENU_OR_SINGLEPLAYER = 0,   /* Cube.exe: both logical sides */
    KY_MODE_REMOTE_CLIENT = 1,          /* Cube.exe connected to a server: client side only */
    KY_MODE_DEDICATED = 2               /* Server.exe: server side only */
} KyubuHostMode;

typedef enum KyubuLogLevel {
    KY_LOG_DEBUG = 0, KY_LOG_INFO = 1, KY_LOG_WARN = 2, KY_LOG_ERROR = 3
} KyubuLogLevel;

typedef struct KyubuHostInfo {
    uint32_t size;              /* = sizeof(KyubuHostInfo) */
    KyubuHost host;
    KyubuHostMode mode;
    char build_id[32];          /* e.g. "cube-0x51D2CE9C" */
    uintptr_t image_base;       /* runtime base of the host executable */
    uint32_t image_size;
    int dev_mode;
    int safe_mode;
} KyubuHostInfo;

/* ------------------------------------------------------------------ events */
typedef struct KyubuEvent {
    uint32_t size;              /* = sizeof(KyubuEvent) */
    const char* name;           /* e.g. "frame.begin" */
    KyubuSide side;
    void* data;                 /* event-specific struct, see below; may be NULL */
    uint32_t data_size;
    int cancellable;
    int cancelled;              /* set via api->event_cancel */
    int network_thread;         /* 1 when delivered on the network thread */
} KyubuEvent;

typedef void (KYUBU_CALL* KyubuEventFn)(KyubuEvent* ev, void* user);

/* Event payloads (data member) */
typedef struct { uint32_t frame; double dt; } KyubuFrameData;                         /* frame.begin/end, sim.tick */
typedef struct { void* device; uint32_t width, height; } KyubuRenderData;             /* render.* (IDirect3DDevice9*) */
typedef struct { uint32_t vk; int down; int repeat; } KyubuKeyData;                   /* input.key */
typedef struct { uint32_t codepoint; } KyubuCharData;                                 /* input.char */
typedef struct { int button; int down; int x, y; } KyubuMouseButtonData;              /* input.mouse_button (0 L,1 R,2 M) */
typedef struct { int x, y, dx, dy; } KyubuMouseMoveData;                              /* input.mouse_move */
typedef struct { int delta; } KyubuMouseWheelData;                                    /* input.mouse_wheel */
typedef struct { const char* db; const char* key; } KyubuAssetRequestData;            /* asset.request */
typedef struct { const char* path; } KyubuDbOpenData;                                 /* asset.db_open */
typedef struct { uintptr_t socket; const uint8_t* data; uint32_t len;                  /* net.recv_raw / net.send_raw */
                 uint8_t* mutable_data; uint32_t* mutable_len; } KyubuNetData;         /* send_raw: may edit/drop (len=0) */
typedef struct { uintptr_t socket; const char* address; uint16_t port; } KyubuNetConnData; /* net.connect / net.disconnect */
typedef struct { const char* world; } KyubuWorldData;                                 /* lifecycle.world_enter/exit/created (created: 1.6) */
typedef struct { const char* mod; const char* key; } KyubuConfigChangedData;          /* 1.1: config.changed */
typedef struct { int visible; } KyubuTitleUpdateData;                                 /* 1.6: ui.title_update */
typedef struct { uintptr_t node; const char* world; } KyubuWorldCard;                 /* 1.6: one card of the world list */
typedef struct { uint32_t count; const KyubuWorldCard* cards; } KyubuWorldListData;   /* 1.6: ui.world_list_built */
typedef struct { int active; } KyubuWindowFocusData;                                  /* 1.6: window.focus */

/* ------------------------------------------------------------------ hooks */
/* CPU context passed to mid-function hooks. Edits are applied on return. */
typedef struct KyubuCpuContext {
    uint32_t edi, esi, ebp, esp_unused, ebx, edx, ecx, eax;   /* pushad order */
    uint32_t eflags;
    uint32_t esp;               /* value of ESP at the hook site (read-only) */
    uint32_t eip;               /* address of the hook site (read-only) */
    /* 1.1: XMM0-XMM7 at the site (the game's float code is SSE), read as four floats or four 32-bit integers, with
       lane 0 first. Edits are applied on return, like the general registers. Appended after eip, so a mod built against
       1.0 never reads it; a mod that uses it requires kyubu = "^1.1". */
    union { float f32[4]; uint32_t u32[4]; } xmm[8];
} KyubuCpuContext;

typedef void (KYUBU_CALL* KyubuMidHookFn)(KyubuCpuContext* ctx, void* user);

/* ------------------------------------------------------------------ assets */
/* Provider callback: return KY_OK and fill *out (allocated with api->buffer_alloc) to serve
 * the key, or KY_E_NOT_FOUND to decline. */
typedef KyubuResult (KYUBU_CALL* KyubuAssetProviderFn)(const char* db, const char* key,
                                                       void** out, uint32_t* out_len, void* user);

/* ------------------------------------------------------------------ channels */
typedef void (KYUBU_CALL* KyubuChannelFn)(uint32_t connection, const uint8_t* data, uint32_t len, void* user);
#define KY_CONN_SERVER 0u            /* target for client->server sends */
#define KY_CONN_ALL_CLIENTS 0xFFFFFFFFu
#define KY_CONN_LOCAL_CLIENT 1u      /* the in-process client in single-player */
#define KY_CHANNEL_MAX_PAYLOAD 65536u

/* ------------------------------------------------------------------ console / misc */
typedef void (KYUBU_CALL* KyubuPrintFn)(void* ctx, const char* text);
typedef void (KYUBU_CALL* KyubuCommandFn)(const char* args, KyubuPrintFn print, void* print_ctx, void* user);
typedef void (KYUBU_CALL* KyubuTaskFn)(void* user);

/* ------------------------------------------------------------------ game API (docs/game-api.md) */
/* 1.1: a creature's verified state, as creature_get reads it. The caller sets `size`; the loader fills what fits,
   and later versions append fields. */
typedef struct KyubuCreatureInfo {
    uint32_t size;          /* sizeof(KyubuCreatureInfo), set by the caller; the loader fills what fits */
    uint32_t entity_type;   /* cube::EntityType */
    int64_t  id;            /* the game's id; signed, as the game compares ids */
    int64_t  pos[3];        /* world units: 65,536 per block; x east, y north, z up */
    float    body_yaw;      /* degrees counter-clockwise from north (+y) */
    float    hp;
    int32_t  level;
    uint8_t  hostile_type;  /* cube::HostileType */
    uint8_t  reserved[3];   /* 0 */
    uint32_t flags;         /* 1.3: KyubuCreatureFlags set by creature_set_flags (0 for none) */
    uint32_t reserved2;     /* 0 */
    /* 1.6, appended: filled when `size` reaches them, zero when the build lacks the mapping. */
    float    max_hp;        /* the game's maximum health of the creature */
    float    hp_multiplier; /* the factor of max_hp that creature_hp_multiplier_set writes */
    int32_t  xp;            /* the experience held towards the next level */
    int32_t  reserved3;     /* 0 */
    int64_t  owner_id;      /* the game id of the creature's owner (a pet's player), 0 for none */
    int64_t  pet_id;        /* the game id of the creature's pet, 0 for none */
} KyubuCreatureInfo;

/* 1.6: which creatures creature_list returns. The caller sets `size`. */
typedef struct KyubuCreatureQuery {
    uint32_t size;          /* sizeof(KyubuCreatureQuery) */
    uint32_t hostile_mask;  /* bit n set: creatures of hostile_type n; 0: every type */
    int64_t  pos[3];        /* the centre, world units; read only when radius is above 0 */
    float    radius;        /* blocks; 0: anywhere in the World */
    uint32_t reserved;      /* 0 */
} KyubuCreatureQuery;

/* 1.6: one entry of a threat map (creature_threat_list, creature_threats_on). */
typedef struct KyubuThreat {
    int64_t  id;            /* the game id of the other creature */
    float    value;         /* the threat */
    uint32_t reserved;      /* 0 */
} KyubuThreat;

/* 1.6: the numbers the game fights with (creature_stats_get). The caller sets `size`. */
typedef struct KyubuCreatureStats {
    uint32_t size;          /* sizeof(KyubuCreatureStats) */
    float    damage;        /* the damage stat: level, multiplier and held weapons */
    float    armor;         /* taken off a physical hit */
    float    resistance;    /* taken off a magic hit */
    float    riding_speed;  /* the speed factor of the Pet Riding skill points, 0 with none; always 0 on Server.exe */
} KyubuCreatureStats;

/* 1.6: what a creature_max_hp_rule is told about the creature. Plain values: the rule runs inside the game's maxHp, on whatever thread
   asks (the render and HUD included), so it must be quick and must not call the Kyubu API. */
typedef struct KyubuMaxHpQuery {
    uint32_t size;
    uint32_t entity_type;     /* cube::EntityType */
    int64_t  id;              /* the game id */
    int32_t  level;
    uint32_t hostile_type;    /* cube::HostileType */
    float    hp_multiplier;
    uint32_t reserved;        /* 0 */
} KyubuMaxHpQuery;
/* Returns the maximum health to use: `max_hp` to leave it. A result that is not finite or not above 0 is ignored. */
typedef float (KYUBU_CALL* KyubuMaxHpRuleFn)(const KyubuMaxHpQuery* query, float max_hp, void* user);

/* 1.6: the name tag a creature_name_tag_rule is asked about: the kind line ("Dog", "Dog +2") of the creature looked at. */
typedef struct KyubuNameTagQuery {
    uint32_t size;
    uint32_t reserved;        /* 0 */
    KyubuCreature creature;   /* a client handle, good for the call; 0 when handles are unavailable */
    int64_t  id;              /* the game id */
} KyubuNameTagQuery;
/* `text` is the line as the game, or an earlier mod's rule, made it (UTF-8). Write the new line, NUL-terminated, into `out` of `cap`
   bytes and return non-zero; return 0 to leave it. Runs on the main thread, every frame the tag is shown. */
typedef int (KYUBU_CALL* KyubuNameTagFn)(const KyubuNameTagQuery* query, const char* text, char* out, uint32_t cap, void* user);

/* 1.3: the bits of a creature's `flags` (creature_set_flags, creature_get). */
typedef enum KyubuCreatureFlags {
    KY_CREATURE_UNSTOPPABLE = 1,  /* a hit gives no push, no velocity reset, no stun and no slow; threat and damage are untouched */
    KY_CREATURE_INVULNERABLE = 2, /* a hit does no damage (no hp loss, no damage number); the hit still counts */
    KY_CREATURE_ROOTED = 4,       /* Does not walk, is not knocked back, does not act; its AI stays */
    /* Each needs its own mapping (game_available: creature_flying, creature_disarmed, creature_unseen). */
    KY_CREATURE_FLYING = 8,       /* no gravity and no fall: the vertical velocity is the one the mod writes (the game's collision still holds) */
    KY_CREATURE_DISARMED = 16,    /* the local player's attack, skill and teleport input starts nothing, and ability_start refuses */
    KY_CREATURE_UNSEEN = 32,      /* hostile creatures drop it from their threat maps and never pick it as a first target (the side that runs the monsters) */
    /* 1.6 (game_available: creature_no_despawn). */
    KY_CREATURE_NO_DESPAWN = 64   /* the game does not delete it for being far from every player */
} KyubuCreatureFlags;

/* The movement and combat state of a creature, as creature_state_get reads it
   and creature_state_set writes the parts `fields` names. The caller sets `size`. */
typedef struct KyubuCreatureState {
    uint32_t size;          /* sizeof(KyubuCreatureState), set by the caller */
    uint32_t fields;        /* creature_state_set: the KyubuStateFields to write; creature_state_get sets all it read */
    int64_t  pos[3];        /* world units: 65,536 per block; x east, y north, z up */
    float    velocity[3];   /* blocks per second */
    float    knock[3];      /* the knockback (cube::CreatureData.extra_vel), blocks per second, added to the move and faded */
    uint32_t mode;          /* the activity (cube::CreatureData.current_mode), 0 for none */
    int32_t  mode_ms;       /* ms since the mode started (mode_start_time) */
    int32_t  stun_ms;       /* the stun left; at or below 0 is none */
    int32_t  slowed_ms;     /* the slow left */
    float    charge;        /* the charged mp (charged_mp) */
    float    aim[3];        /* where the aim ray meets the world, blocks from pos (ray_hit) */
    float    box[3];        /* 10.7, read only: the hitbox (cube::AppearanceData.scale), blocks, centred on pos; its feet are
                               pos z - box[2] / 2. Filled when `size` reaches it; creature_state_set never writes it */
    /* 1.6, appended. Filled when `size` reaches them (zero when the build lacks the mapping); written only when `fields` names them, and
       none of them is part of KY_STATE_ALL, so a mod that writes back all it read leaves them alone. */
    uint32_t reserved;      /* 0 */
    float    hp;
    float    accel[3];      /* the push the creature moves with (cube::CreatureData.accel), as the game holds it */
    float    mp;            /* the mana, as the game holds it */
    int32_t  roll_ms;       /* the dodge roll's time left; 0 is none */
    float    riding_stamina; /* the riding stamina (the drops under a pet), as the game holds it */
    uint32_t contact;       /* read only: KyubuContactFlags, as the game's last movement step left them */
    uint32_t moves;         /* read only: KyubuMoveFlags */
    float    hit_flash;     /* 0 to 1: the white blink of a hit; the game fades it to 0 */
    float    stealth;       /* 0 to 1: the game's stealth; the game raises or drains it every step, so write it every step to hold it */
    float    body_roll;     /* the body's lean, degrees */
    uint32_t reserved4;     /* 0 */
} KyubuCreatureState;

/* 1.6: the bits of KyubuCreatureState.contact. */
typedef enum KyubuContactFlags { KY_CONTACT_GROUND = 1, KY_CONTACT_WATER = 2, KY_CONTACT_WALL = 4 } KyubuContactFlags;
/* 1.6: the bits of KyubuCreatureState.moves. */
typedef enum KyubuMoveFlags { KY_MOVE_CLIMBING = 1, KY_MOVE_GLIDING = 2 } KyubuMoveFlags;

typedef enum KyubuStateFields {
    KY_STATE_POS = 1, KY_STATE_VELOCITY = 2, KY_STATE_KNOCK = 4, KY_STATE_MODE = 8, KY_STATE_MODE_MS = 16,
    KY_STATE_STUN = 32, KY_STATE_SLOWED = 64, KY_STATE_CHARGE = 128, KY_STATE_AIM = 256,
    KY_STATE_ALL = 511,
    /* 1.6 */
    KY_STATE_HP = 512, KY_STATE_ACCEL = 1024, KY_STATE_MP = 2048, KY_STATE_ROLL_MS = 4096, KY_STATE_RIDING_STAMINA = 8192,
    KY_STATE_HIT_FLASH = 16384, KY_STATE_STEALTH = 32768, KY_STATE_BODY_ROLL = 65536,
    KY_STATE_APPENDED = 130560
} KyubuStateFields;

/* One projectile packet a joined client sent (packet 9), as Server.exe received
   it. `data` is the game's cube::Projectile, byte for byte: the shooter's id (int64 at 0), the start (three int64 world units at
   0x18), the velocity (three floats, blocks per second, at 0x3C), the damage the client computed (float at 0x48), the kind (int32
   at 0x60) and the rest, as the mapping's cube::Projectile names them. The caller sets `size`. */
#define KY_SHOT_DATA_SIZE 0x70u
typedef struct KyubuShot {
    uint32_t size;          /* sizeof(KyubuShot), set by the caller */
    uint32_t connection;    /* the connection it came on (the channel id: the player's creature id + 1); 0 when not known */
    uint8_t  data[KY_SHOT_DATA_SIZE];
} KyubuShot;

/* 1.4: creature bodies (docs/game-api.md, "Creature bodies"). A body is a rig of model
   pieces posed by clips; attached to a creature it is drawn in place of the creature's own parts. */
typedef uint32_t KyubuBody;   /* a body definition the loader issued (0 = none) */
typedef struct KyubuBodyPiece {
    const char* node;         /* the rig node that carries the model */
    uint32_t    model_slot;   /* the model slot it is drawn with (Mod::model_slot); ignored where piece_models names the model */
} KyubuBodyPiece;
typedef struct KyubuBodyClip {
    const char* name;         /* 1 to 64 of a-z, 0-9, '_', '-', '.' */
    const char* text;         /* the text of an .anim.toml */
} KyubuBodyClip;
typedef struct KyubuBodyDesc {
    uint32_t size;            /* sizeof(KyubuBodyDesc) */
    const char* name;
    const char* rig_text;     /* the text of a .rig.toml (the Animator's format) */
    uint32_t piece_count;
    const KyubuBodyPiece* pieces;
    uint32_t clip_count;
    const KyubuBodyClip* clips;
    /* appended: optional, the bytes of a `kanim pack` of these clips (0 and NULL for none). A clip whose text matches is not parsed;
       the texts stay required, and a loader without this field reads them. */
    const void* clip_pack;
    uint32_t clip_pack_size;
    /* appended (1.6): optional, piece_count model ids ("my_mod:head"), one for each of `pieces`; where one is not NULL it names the
       piece's model and model_slot is ignored. The rig and clips are parsed at once, and the slot is looked up when the body is put
       on. With an id for every piece the call needs no loaded model, so a mod can make it as it loads, on Server.exe too: what a
       creature kind's body needs. */
    const char* const* piece_models;
} KyubuBodyDesc;
#define KY_BODY_LOOP 1u       /* creature_body_play: loop the clip; without it the clip holds its last pose */
typedef struct KyubuBodyState {
    uint32_t size;            /* sizeof(KyubuBodyState), set by the caller */
    int32_t  clip;            /* index of the playing clip, -1 for none */
    float    time_ms;         /* the playing clip's time */
    float    fade_left_ms;    /* what is left of the cross-fade, 0 for none */
    uint32_t flags;          /* KY_BODY_LOOP when looping */
    uint32_t reserved;       /* 0 */
} KyubuBodyState;
typedef struct KyubuBodyMarker {
    int32_t clip;             /* index of the clip the marker belongs to */
    char    name[32];         /* the marker's name */
} KyubuBodyMarker;

/* 1.1: a node of the UI's scene tree, as ui_node_find, ui_node_get and ui_node_child read it (docs/game-api.md). The caller
   sets `size`; the loader fills what fits, and later versions append fields. */
typedef struct KyubuUiNode {
    uint32_t  size;         /* sizeof(KyubuUiNode), set by the caller; the loader fills what fits */
    uint32_t  children;     /* the number of children */
    uint32_t  depth;        /* 0 for the root of the tree */
    uint32_t  reserved;     /* 0 */
    uintptr_t node;         /* the node's address (a plasma::Node*): its identity, to compare with the node a hooked draw call is
                               given. Valid only while the node exists: pass it back to ui_node_get to find out */
    uintptr_t parent;       /* the parent's address; 0 for the root */
    float     colour[4];    /* RGBA: the row of the node's display colour table that the game multiplies into every shape of the
                               node; 1, 1, 1, 1 when the node has none */
    char      name[64];     /* UTF-8, cut and terminated; "" for a node with no name (names repeat) */
    uint32_t  flags;        /* 1.6: KY_UI_NODE_* */
} KyubuUiNode;
#define KY_UI_NODE_VISIBLE 1u       /* the node's own visible switch is on (a hidden parent still hides it) */
#define KY_UI_NODE_WIDGET 2u        /* the node carries a widget: it has a corner, a size and a cursor, and can take a click */
#define KY_UI_NODE_TEXT 4u          /* the node's shape is a text */
#define KY_UI_NODE_MESH 8u          /* the node's shape is a mesh, which ui_node_stretch can lengthen */

/* 1.1: what creature_spawn builds. The caller sets `size`; later versions append fields. */
#define KY_SPAWN_STILL 0u           /* KyubuSpawn.behavior: none, the creature stands still */
#define KY_SPAWN_MONSTER 1u         /* the zone default of a monster: it fights, looks at the player and wanders (the
                                       game's own combat, look-at-player and random-walk behaviours) */
#define KY_SPAWN_FRIENDLY 2u        /* it looks at the player, wanders and fights the creatures hostile to it when they
                                       come close (combat, look-at-player and random-walk; the hostile type says who) */
#define KY_SPAWN_COMPANION 3u       /* it follows `owner` and fights what its owner fights (the pet and summon shape);
                                       `owner` is required and the creature keeps its id. Hostile type 3 is a named
                                       summon, 2 a nameless creature; 5 (the game's pet) is removed by the game */
#define KY_SPAWN_GUARD 4u           /* it fights and walks the waypoints of `path` in turn; `path` is required */
#define KY_SPAWN_DEFAULT 5u         /* what the game gives a creature nobody chose a behaviour for: the zone default
                                       (KY_SPAWN_MONSTER), and nothing for a target (hostile type 6) */
#define KY_SPAWN_PATH_MAX 64u       /* the most waypoints a spawn takes */
#define KY_SPAWN_QUEST_NONE 0u      /* 1.5: KyubuSpawn.quest: the creature ends no quest */
#define KY_SPAWN_QUEST_DUNGEON 1u   /* 1.5: it is the target of a dungeon quest, as a vanilla dungeon's guards are: its death by a player's
                                       hit completes the dungeon quest of the area holding `quest_zone` (the game's own quest, with its
                                       rewards), while the area has one. Cube.exe only (primitive spawn_quest) */
typedef struct KyubuSpawn {
    uint32_t size;          /* sizeof(KyubuSpawn), set by the caller */
    uint32_t entity_type;   /* a cube::EntityType value (game_enum lists them) */
    uint8_t  hostile_type;  /* a cube::HostileType value other than 0 (a player): 1 hostile, 2 friendly, 3 named
                               friendly, 5 pet, 6 target */
    uint8_t  behavior;      /* one of the KY_SPAWN_ kinds above */
    uint16_t reserved;      /* 0 */
    int32_t  level;         /* 1 or more */
    int64_t  pos[3];        /* world units: 65,536 per block; x east, y north, z up */
    float    body_yaw;      /* facing, degrees counter-clockwise from north (+y) */
    uint32_t path_count;    /* KY_SPAWN_GUARD: the number of waypoints in `path`, 1 to KY_SPAWN_PATH_MAX; else ignored */
    KyubuCreature owner;    /* KY_SPAWN_COMPANION: a handle of the spawning side's creature; else ignored */
    const int64_t (*path)[3];   /* KY_SPAWN_GUARD: path_count waypoints, world units, x east, y north, z up */
    /* 1.5: read only when `size` covers them; a 1.1 caller's 64-byte struct leaves them out */
    uint32_t quest;         /* KY_SPAWN_QUEST_NONE or KY_SPAWN_QUEST_DUNGEON */
    int32_t  quest_zone[2]; /* KY_SPAWN_QUEST_DUNGEON: the zone (x, y; 256 blocks a side) of the dungeon, e.g. a claimed site's zone */
    /* 1.7: read only when `size` covers both */
    const char* kind;       /* a creature kind ("<mod id>:<kind id>", [[creature_kind]] in mod.toml), or NULL for a type of the game's.
                               With a kind, entity_type must be 0: the creature gets the kind's type number, box and name.
                               KY_E_NOT_FOUND when no such kind is registered, or this world has no number for it */
    uint32_t reserved2;     /* 0 */
} KyubuSpawn;

/* 1.5: an item kind a mod names and draws itself (item_define). `type` and `sub_type` are the game's cube::ItemData fields; `material`
   is the item's material, or KY_ITEM_MATERIAL_ANY (-1) for every material (an exact material wins over ANY). `name` is printable ASCII,
   at most 40 characters, or NULL to keep the game's; for a pet item (type 19) it is what follows "Pet: ". `model` is a "kyubu:models"
   id of the caller's namespace ("<mod id>:<name>", added with registry_add), or NULL to keep the game's model: it is looked up on each
   draw, so the numbers a world's id map changes are followed. */
#define KY_ITEM_MATERIAL_ANY (-1)
typedef struct KyubuItemDef {
    uint32_t    size;         /* sizeof(KyubuItemDef) */
    int32_t     type;
    int32_t     sub_type;
    int32_t     material;
    const char* name;
    const char* model;
} KyubuItemDef;

/* 1.5: what a use callback is told (item_on_use). `count` is the stack's size before the use. */
typedef struct KyubuItemUse {
    uint32_t size;        /* sizeof(KyubuItemUse) */
    int32_t  type;
    int32_t  sub_type;
    int32_t  material;
    int32_t  level;       /* the stored level of the item (a consumable's level is part of its stack key) */
    int32_t  count;       /* the items in the stack, before this use */
} KyubuItemUse;
/* Returns nonzero to take one item from the stack (the stack is cleared when it was the last), 0 to leave it. */
typedef int32_t (KYUBU_CALL* KyubuItemUseFn)(const KyubuItemUse* use, void* user);

/* 1.5: what a ride rule is asked (pet_ride_rule): may the local player ride a pet of this race? */
typedef struct KyubuRideQuery {
    uint32_t      size;      /* sizeof(KyubuRideQuery) */
    int32_t       race;      /* the pet's entity type (the rule was registered for it) */
    KyubuCreature pet;       /* the local player's companion of that race, as a handle good for the call; 0 when there is none */
    int64_t       pet_id;    /* the pet's game id (the local player's companion id at the riding step; the creature under the crosshair at the prompt) */
} KyubuRideQuery;
/* Returns nonzero to let the local player ride the pet, 0 for the game's own answer (which is no for a type the game does not list). */
typedef int32_t (KYUBU_CALL* KyubuRideRuleFn)(const KyubuRideQuery* query, void* user);

/* 1.1: an item for creature_give_item (the game's cube::ItemData without its upgrades, which are left empty). */
#define KY_ITEM_TYPE_MAX 0x19u        /* the highest cube::ItemData.type the API gives out */
#define KY_ITEM_TYPE_COINS 0x0Cu      /* coins: `material` 10 copper, 12 silver, 11 gold; `level` is the amount */
typedef struct KyubuItem {
    uint32_t size;        /* sizeof(KyubuItem), set by the caller */
    uint8_t  type;        /* cube::ItemData.type, 1 to KY_ITEM_TYPE_MAX (3 is a weapon) */
    uint8_t  sub_type;    /* cube::ItemData.sub_type: the kind within the type */
    uint8_t  rarity;      /* 0 to 4 */
    uint8_t  material;    /* cube::ItemData.material */
    uint32_t modifier;    /* cube::ItemData.modifier: the seed of the item's stat roll */
    int32_t  level;       /* 1 to 32767: the stored level (the game shows its power). For coins and the stackable types it is
                             the quantity, and the game stores level 1 */
} KyubuItem;

/* ------------------------------------------------------------------ 1.6: progression, items and the server (docs/events.md) */

/* character.created, character.saving, character.select, character.loaded (client, Cube.exe; the saved characters of characters.db).
   `creature` is the address of the game's cube::Creature, good for the call: at the character list there is no World and so no handle. */
#define KY_CHARACTER_PLAYER 1u      /* flags: `creature` is the controller's player (not a creature of the character list) */
#define KY_CHARACTER_NEW 2u         /* flags: the first save of a character that was just created */
typedef struct KyubuCharacterData {
    uint32_t size;
    uint32_t flags;         /* KY_CHARACTER_* */
    int32_t slot;           /* the characters.db slot */
    uintptr_t creature;
    int32_t level;          /* writable in character.loaded only, 1 or more */
    int32_t xp;             /* writable in character.loaded only, 0 or more */
} KyubuCharacterData;

/* sim.xp_reward: experience the game is about to give. */
#define KY_XP_KILL 1u           /* a kill: `amount` is its experience. Raised where the hit is computed */
#define KY_XP_REWARD_ITEM 2u    /* the reward of a completed mission: `amount` is the quantity of the reward item (1 to 32767), whose
                                   units are paid out as experience when it is taken. Raised where the World is simulated */
#define KY_XP_REWARD_PAID 3u    /* Cube.exe: the reward item is taken: `amount` is the experience added (the game's: 10 a unit) */
typedef struct KyubuXpRewardData {
    uint32_t size;
    uint32_t source;        /* KY_XP_* */
    int32_t amount;         /* writable, 0 or more (1 to 32767 for KY_XP_REWARD_ITEM) */
    int32_t quantity;       /* KY_XP_REWARD_PAID: the units of the item; else 0 */
    int32_t level;          /* the victim's level (kill), the mission's (reward item); 0 when unknown */
    int32_t power;          /* the "+N" of the victim or mission */
    uint32_t appearance_flags; /* KY_XP_KILL: the victim's appearance flags */
    int32_t giant;          /* KY_XP_KILL: 1 for the kinds the game treats as bosses */
    KyubuCreature victim;   /* KY_XP_KILL: the creature killed, else 0 */
    int64_t victim_id;
} KyubuXpRewardData;

/* item.generate: the game is about to make a random item. Raised on the thread that generates (zone threads too). */
#define KY_ITEM_FROM_OTHER 0u       /* a store, a command or any other caller */
#define KY_ITEM_FROM_KILL 1u        /* a drop of a killed creature */
#define KY_ITEM_FROM_SPAWN 2u       /* the loot a creature is built with */
#define KY_ITEM_FROM_REWARD 3u      /* the reward of a completed mission */
#define KY_ITEM_FROM_AREA 4u        /* placed in a zone by its area's level */
typedef struct KyubuItemGenerateData {
    uint32_t size;
    uint32_t source;        /* KY_ITEM_FROM_* */
    int32_t level;          /* the level asked for; writable, 1 to 32767 */
    int32_t rarity;         /* writable, 0 to 4 */
    int32_t category;       /* -1: any */
} KyubuItemGenerateData;

/* worldgen.creature_level: the level range of a creature kind, as a zone or site generator asks for it. */
typedef struct KyubuCreatureLevelData {
    uint32_t size;
    uint32_t entity_type;
    int32_t min_level;      /* writable: 1 <= min_level <= max_level */
    int32_t max_level;      /* writable */
} KyubuCreatureLevelData;

/* worldgen.area_level: the level of one area or dungeon of a region being generated. */
typedef struct KyubuAreaLevelData {
    uint32_t size;
    int32_t index;          /* the region's counter for this mission or dungeon (0, 2, 4, ...) */
    int32_t dungeon;        /* 1: a dungeon */
    int32_t level;          /* writable, 1 or more */
} KyubuAreaLevelData;

/* item.use (client, cancellable): the player is about to use an item from the bags. A cancelled one is not used up. */
typedef struct KyubuItemUseEventData {
    uint32_t size;
    uintptr_t player;       /* the address of the player's cube::Creature */
    int32_t player_level;
    KyubuItem item;
} KyubuItemUseEventData;

/* item_use_rule and item_equip_rule: the item asked about, and what a rule may answer. */
#define KY_RULE_DEFAULT (-1)    /* the game's own test */
#define KY_RULE_NO 0
#define KY_RULE_YES 1
#define KY_RULE_YES_IF_CLASS 2  /* item_equip_rule: yes if the creature's class may use the item (the game's class test alone) */
typedef struct KyubuItemRuleQuery {
    uint32_t size;
    uintptr_t creature;     /* the address of the cube::Creature */
    int32_t creature_level;
    KyubuItem item;
} KyubuItemRuleQuery;
typedef int32_t (KYUBU_CALL* KyubuItemRuleFn)(const KyubuItemRuleQuery* query, void* user);

/* net.player_update (server, Server.exe; on the connection's thread): a client sent its character's data. */
typedef struct KyubuPlayerUpdateData {
    uint32_t size;
    uintptr_t connection;   /* the socket, as net.connect gives it (net_disconnect); 0 when unknown */
    int32_t level;          /* writable: the level the server keeps. In every update's copy, sent or not */
    uintptr_t data;         /* the address of the update's copy of the cube::CreatureData */
} KyubuPlayerUpdateData;

/* 1.1: one of the game's own particle effects, for particle_spawn: `count` small cubes (a spray, a puff, a splash) that fly out of `pos`
   and fall. It is the game's cube::ParticleData (mapping/types/world.toml); vanilla uses it for hits, bombs and a few spells. The caller
   sets `size`; later versions append fields. The members after `spreading` (1.6) change the particles after the game made them; all
   zero (or a `size` that ends before them) leaves the game's own life, size and motion. */
#define KY_PARTICLE_SOLID 0u            /* KyubuParticle.type: the types cuwo names; the game's own sites use 1 (bomb) and 2 */
#define KY_PARTICLE_BOMB 1u
#define KY_PARTICLE_NO_SPREAD 2u
#define KY_PARTICLE_NO_ACCELERATION 3u  /* such particles do not move at all */
#define KY_PARTICLE_NO_GRAVITY 4u
#define KY_PARTICLE_COUNT_MAX 1000u     /* the most particles one call may make (the game's own sites make 3 to 20) */
#define KY_PARTICLE_COLLIDE 1u          /* 1.6: KyubuParticle.flags: stops at solid blocks and rests where it lands (the game's own rule) */
#define KY_PARTICLE_SEEK 2u             /* 1.6: KyubuParticle.flags: flies to `target` at `seek_speed` and ends there */
#define KY_PARTICLE_LIFE_MAX 60000u     /* 1.6: the longest life_ms */
typedef struct KyubuParticle {
    uint32_t size;          /* sizeof(KyubuParticle), set by the caller */
    uint32_t type;          /* KY_PARTICLE_* */
    int64_t  pos[3];        /* where the effect starts, world units: 65,536 per block; x east, y north, z up */
    float    accel[3];      /* the velocity the particles start with, blocks per second (gravity then pulls them) */
    float    color[4];      /* red, green, blue and alpha, each 0 to 1 */
    float    scale;         /* the size of one particle, blocks: the game's sites use 0.1 to 0.5. Above 0 and at most 16 */
    uint32_t count;         /* how many particles, 1 to KY_PARTICLE_COUNT_MAX */
    float    spreading;     /* how far the particles scatter, blocks per second: the sites use 3 and 8. 0 to 64 */
    /* 1.6, appended: applied to the live particles once a World step, from the step after the game made them. */
    uint32_t flags;          /* KY_PARTICLE_COLLIDE | KY_PARTICLE_SEEK */
    uint32_t life_ms;        /* each particle's whole life; 0: the game's 4000. At most KY_PARTICLE_LIFE_MAX */
    uint32_t life_jitter_ms; /* each particle's life is cut by 0 to this much, at random. At most life_ms (4000 when life_ms is 0) */
    float    scale_end;      /* the size goes from `scale` to this in a straight line over the life. 0: stays `scale`. At most 16 */
    float    drag;           /* the share of its speed a particle loses: the speed is multiplied by e^(-drag * seconds). 0 to 64 */
    float    rise;           /* an upward acceleration, blocks per second squared (gravity is 30 downwards). -256 to 256 */
    int64_t  target[3];      /* KY_PARTICLE_SEEK: where they fly to, world units */
    float    seek_speed;     /* KY_PARTICLE_SEEK: blocks per second, above 0 and at most 256 */
    float    seek_reach;     /* KY_PARTICLE_SEEK: a particle this near the target (blocks) ends. 0 to 256 */
    float    seek_shrink;    /* KY_PARTICLE_SEEK with scale_end: when above 0, the size follows the way left instead of the age:
                                `scale` from this far out, scale_end at the target, never growing back. Blocks, 0 to 256 */
} KyubuParticle;

/* 1.6: render.lighting (client, once a frame): the game's sky and light colours for the frame. Writable: the four colours
   (red, green, blue, alpha, each 0 to 1) and time_ms, which draws the rest of this frame (the sun and the stars) as at that time of
   day; the World's time is put back after the draw. 1.7: daylight, writable too. */
typedef struct KyubuLightingData {
    uint32_t size;          /* sizeof(KyubuLightingData) */
    int32_t time_ms;        /* the World's time of day, 0 to 86399999 */
    int64_t pos[3];         /* the camera's place, world units */
    float sky[3][4];        /* the low sky, the sky overhead, and the fog and horizon band */
    float fog[4];           /* despite its name, the land's ambient light */
    /* 1.7: there only when `size` covers `daylight`; a shorter one means this game's daylight cannot be reached */
    float daylight;         /* 0 (night) to 1 (noon), how bright this frame's land, creatures and clouds are drawn. A written value
                               holds for this frame; one below 0, above 1 or not finite is ignored. time_ms does not change it */
    float haze;             /* how far distance takes land, creatures and plants toward the fog colour (sky[2]), at most: the game's
                               is 0.75. 0 as read: this game's haze cannot be reached. A written value, 0 to 1, holds for this frame;
                               it does not move the fade into the sky at the edge of what is loaded */
    float sun_and_stars;    /* how much of the sun and the stars shows: the game's is 1. 0 as read: this game's cannot be reached. A
                               written value, 0 to 1, holds for this frame */
    uint32_t reserved;
} KyubuLightingData;

/* 1.7: render.cloud (client, cancellable): one of the game's clouds is about to be drawn; raised for each, every frame. A cancelled
   one is not drawn. Nothing is writable. */
typedef struct KyubuCloudData {
    uint32_t size;          /* sizeof(KyubuCloudData) */
    float hidden_distance;  /* blocks: from this far from the camera (a straight line to pos) the fog has given all of this cloud the
                               sky's colour. It still hides what a mod draws behind it */
    int64_t pos[3];         /* the cloud's place, world units */
} KyubuCloudData;

/* 1.6: particle.push (client, cancellable): an effect is about to be spawned, by the game, the loader or a mod. A cancelled one is
   not spawned. Writable: particle's type, pos, accel, color, scale, count and spreading; its other members are 0 and unused. */
typedef struct KyubuParticlePushData {
    uint32_t size;          /* sizeof(KyubuParticlePushData) */
    uint32_t from_game;     /* 1: the call is the executable's own */
    uintptr_t caller;       /* the address the push returns to */
    KyubuParticle particle;
} KyubuParticlePushData;

/* 1.6: creature_copy_set: a creature drawn once more, somewhere else. The game draws it, so it carries the creature's looks and
   items. Nothing of it exists but the picture. The caller sets `size`. */
typedef struct KyubuCreatureCopy {
    uint32_t size;          /* sizeof(KyubuCreatureCopy), set by the caller */
    int32_t mode;           /* -1: the creature's own pose; else the pose of this mode, 0 to 255 (a mod ability's number draws its clip) */
    int64_t pos[3];         /* where the copy stands, world units, as the creature's own position */
    float yaw;              /* degrees, as creature state yaw */
    float color[3];         /* the colour multiplies: 1, 1, 1 as lit, 0, 0, 0 a black shape. 0 to KY_TINT_MAX */
    float opacity;          /* 0 to 1; below 1 the copy hides nothing behind it */
    uint32_t mode_ms;       /* with `mode`: the time in that mode */
} KyubuCreatureCopy;
#define KY_CREATURE_COPY_MAX 64u    /* the copies drawn at once, all mods together */
#define KY_TINT_MAX 8.0f

/* 1.6: the parts of creature_part_transform. A part the creature does not have is KY_E_NOT_FOUND. */
#define KY_PART_ROOT 0u
#define KY_PART_TRUNK 1u
#define KY_PART_BODY 2u
#define KY_PART_HEAD 3u
#define KY_PART_HAIR 4u
#define KY_PART_WEAPON 7u
#define KY_PART_HAND_A 9u
#define KY_PART_HAND_B 10u      /* the player's right hand, drawn mirrored */
#define KY_PART_FOOT_A 15u
#define KY_PART_FOOT_B 16u
#define KY_PART_COUNT 17u
typedef struct KyubuCreaturePart {
    uint32_t size;          /* sizeof(KyubuCreaturePart), set by the caller */
    float matrix[16];       /* the part's matrix of the creature's last draw, in the space render draws in: row-vector form, rows 0 to 2
                               the model's axes (one voxel long), row 3 the place of the model's origin (its minimum corner) */
    int64_t pos[3];         /* row 3 as a world position, world units */
    int32_t model_size[3];  /* the part's model, voxels: for BODY, HEAD, HAND_A, HAND_B and WEAPON; 0 for the other parts */
    float hand_scale;       /* the creature's appearance */
    float weapon_scale;
    float look_pitch;       /* degrees */
} KyubuCreaturePart;

/* 1.6: how sound_play and sound_play_game play a sound. The caller sets `size`. NULL in place of the struct is volume 1, pitch 1 and
   no place. */
#define KY_SOUND_AT 1u                  /* KyubuSound.flags: the sound is at `pos` and gets quieter with the distance from the camera */
#define KY_SOUND_GAME_ID_MAX 100u       /* the highest id sound_play_game takes (mapping/atlas/audio.md, Sound ids) */
#define KY_SOUND_NAME_MAX 127u          /* the longest sound_play name, bytes */
#define KY_SOUND_VOLUME_MAX 16.0f
#define KY_SOUND_PITCH_MAX 2.0f         /* the engine plays nothing faster */
#define KY_SOUND_RANGE_MAX 1000.0f
typedef struct KyubuSound {
    uint32_t size;      /* sizeof(KyubuSound), set by the caller */
    uint32_t flags;     /* KY_SOUND_AT */
    int64_t  pos[3];    /* world units; read with KY_SOUND_AT */
    float    volume;    /* 1 is the sound as the game plays its own, at the player's sound volume option. 0 to KY_SOUND_VOLUME_MAX */
    float    pitch;     /* 1 as recorded; above 0 and at most KY_SOUND_PITCH_MAX */
    float    range;     /* sound_play with KY_SOUND_AT: silent from this many blocks on, linear up to it; 0 is 100, the game's own.
                           At most KY_SOUND_RANGE_MAX. sound_play_game keeps the game's 100 blocks and takes only 0 or 100 */
} KyubuSound;

/* 1.6: the options game_option_get reads, as the player set them: 0 to 100. */
#define KY_OPTION_SOUND_VOLUME 0u
#define KY_OPTION_MUSIC_VOLUME 1u

/* 1.6: where the game's camera is (camera_get). The caller sets `size`. */
typedef struct KyubuCamera {
    uint32_t size;          /* sizeof(KyubuCamera), set by the caller */
    int64_t  eye[3];        /* the camera's place, world units */
    int64_t  focus[3];      /* the point it looks at (it follows the player), world units; equal to `eye` when zoomed all the way in */
    float    forward[3];    /* the unit vector it looks along, from the camera's angles */
    float    rotation[3];   /* the game's camera angles in degrees: x the pitch (90 is level, more looks down), y the roll, z the yaw */
} KyubuCamera;

/* 1.6: where a node of the UI is and how big (ui_node_transform_get and _set). `fields` says which members count. A widget's corner
   and size are in the frame of the nearest parent that carries a widget (the window's pixels when none does). The caller sets
   `size`. */
#define KY_UI_ANCHOR 1u             /* x, y: the node's anchor, in its parent's units */
#define KY_UI_SCALE 2u              /* scale_x, scale_y: 1 is as the game made it */
#define KY_UI_CORNER 4u             /* left, top: the widget's top-left corner (widget nodes only) */
#define KY_UI_SIZE 8u               /* width, height: the widget's size (widget nodes only) */
typedef struct KyubuUiTransform {
    uint32_t size;              /* sizeof(KyubuUiTransform), set by the caller */
    uint32_t fields;            /* KY_UI_ANCHOR ... KY_UI_SIZE */
    float    x, y;
    float    scale_x, scale_y;
    float    left, top;
    float    width, height;
} KyubuUiTransform;

/* 1.6: the look of a text node (ui_text_style_get and _set). The caller sets `size`. */
#define KY_UI_TEXT_PIXEL_SIZE 1u    /* the font's size in pixels */
#define KY_UI_TEXT_OUTLINE 2u       /* the outline's radius in pixels */
#define KY_UI_TEXT_CENTRE 4u        /* whether the text is centred on its anchor's x (else it starts there) */
typedef struct KyubuUiTextStyle {
    uint32_t size;              /* sizeof(KyubuUiTextStyle), set by the caller */
    uint32_t fields;            /* KY_UI_TEXT_* */
    float    pixel_size;
    float    outline;
    int32_t  centre;            /* 0 or 1 */
} KyubuUiTextStyle;

/* 1.6: ui_node_on_click: the player pressed and released the left button on the node, as the game's own buttons answer. */
typedef void (KYUBU_CALL* KyubuUiClickFn)(uintptr_t node, void* user);

/* 1.6: what a mod's own widget (ui_widget_create) is drawing, once a frame while its node is shown. Good for the call. */
typedef struct KyubuUiDraw {
    uint32_t size;
    uint32_t reserved;          /* 0 */
    uintptr_t node;             /* the widget's node */
    void*    device;            /* the game's IDirect3DDevice9* */
    uint32_t screen_width, screen_height;   /* the window's pixels */
    float    transform[6];      /* the node's units to window pixels: X = x*m[0] + y*m[2] + m[4], Y = x*m[1] + y*m[3] + m[5] */
} KyubuUiDraw;
typedef void (KYUBU_CALL* KyubuUiDrawFn)(const KyubuUiDraw* draw, void* user);

/* 1.6: a line of text in the game's own font (ui_text_draw, inside a KyubuUiDrawFn). The caller sets `size`. */
#define KY_UI_CENTRE_X 1u           /* x is the line's middle (else its left end) */
#define KY_UI_CENTRE_Y 2u           /* y is the line's middle (else its baseline) */
typedef struct KyubuUiText {
    uint32_t    size;           /* sizeof(KyubuUiText), set by the caller */
    uint32_t    flags;          /* KY_UI_CENTRE_X, KY_UI_CENTRE_Y */
    const char* text;           /* UTF-8, one line, up to 255 bytes */
    float       x, y;           /* window pixels */
    float       text_size;      /* pixels */
    float       outline;        /* pixels of black outline under the text; 0 for none. The game's menus use 3 or 4 */
    uint32_t    rgba;           /* 0xRRGGBBAA */
} KyubuUiText;

/* 1.6: a row the loader adds to the title menu, above Exit (title_item_add). The caller sets `size`. */
typedef struct KyubuTitleItem {
    uint32_t    size;           /* sizeof(KyubuTitleItem), set by the caller */
    uint32_t    reserved;       /* 0 */
    const char* label;          /* UTF-8, up to 63 bytes; copied */
    void (KYUBU_CALL* on_click)(void* user);
    void*       user;
} KyubuTitleItem;
#define KY_TITLE_ITEMS_MAX 4u       /* rows added at once, all mods together */

/* 1.1: a point light for light_spawn and light_set: it lights the models, the particles and the ground round `pos`, as the game's
   own lamps, projectiles and spell flashes do (it is a cube::Light of the frame's light vector, mapping/types/world.toml). Daylight
   hides it: it shows at night and in dark places. The caller sets `size`; later versions append fields. */
#define KY_LIGHT_MAX 16u                /* the lights alive at once, all mods together: the game lights a terrain region with 16 at most */
#define KY_LIGHT_RADIUS_MAX 256.0f      /* blocks (the render takes any radius) */
#define KY_LIGHT_COLOR_MAX 16.0f
typedef struct KyubuLight {
    uint32_t size;          /* sizeof(KyubuLight), set by the caller */
    uint32_t flags;         /* 0 */
    int64_t  pos[3];        /* the light's place, world units: 65,536 per block; x east, y north, z up */
    float    radius;        /* blocks: how far it reaches. Above 0, at most KY_LIGHT_RADIUS_MAX. A lamp of rarity 4 reaches 42 */
    float    color[3];      /* red, green, blue, 0 to KY_LIGHT_COLOR_MAX: the strength is in it. The game's lamps give 0.45 to 1.05 */
    uint32_t life_ms;       /* it goes by itself this many ms after light_spawn (or the light_set that gave it); 0 lives until
                               light_remove, the world is left or its mod is unloaded */
    uint32_t fade_ms;       /* the last fade_ms of its life dim it to nothing; at most life_ms. 0 with life_ms 0 */
} KyubuLight;

/* One block of the terrain, for world_block: the game's cube::Block (mapping/types/world.toml).
   The kind is type & KY_BLOCK_KIND_MASK: 0 air, 1 solid, 2 water, 3 wet ground, 4 and up the ground kinds (grass, rock, sand, ...). */
#define KY_BLOCK_KIND_MASK 0x1Fu
#define KY_BLOCK_AIR 0u
#define KY_BLOCK_WATER 2u
#define KY_BLOCK_INTERIOR 0x40u        /* type bit: the block is inside a building */
typedef struct KyubuBlock {
    uint8_t color[3];       /* red, green, blue */
    uint8_t type;           /* the kind in bits 0 to 4 (KY_BLOCK_KIND_MASK); bit 5 destructible, bit 6 KY_BLOCK_INTERIOR, bit 7 under water */
} KyubuBlock;
typedef struct KyubuWorldgenCell {   /* one block of worldgen_blocks_get and worldgen_blocks_set */
    int32_t x, y, z;
    KyubuBlock block;
} KyubuWorldgenCell;

/* The payload of sim.world_step, raised once per World step on both exes, after the hits and
   buffs the clients sent and before the zone items and the creatures, on each side whose World it is. The pointers are good until
   the step ends; creature_hit uses them, so a mod passes none. */
typedef struct KyubuWorldStepData {
    void* world;            /* the cube::World being stepped */
    int32_t dt;             /* the step's length in ms */
    void* step_out;         /* the step's output: its hit list carries the damage numbers to the players */
    void* effects;          /* the step's set of changed zones, the last pointer of cube::World::hitCreature and applyHit */
} KyubuWorldStepData;

/* The payload of worldgen.zone, raised once per generated zone on both exes, on the zone thread (not
   the game thread), after the game's terrain, dungeons, houses, plants and creatures and before the zone's saved state and sunlight.
   One side only: the server side where it is active (Server.exe, single-player Cube.exe), else the client side (a joined Cube.exe,
   which generates its zones itself). The pointers are good for the call only. Inside it every game call but the worldgen ones
   returns KY_E_PHASE. */
typedef struct KyubuWorldgenZoneData {
    void* world;            /* the cube::World */
    void* zone;             /* the cube::Zone being generated (not yet in its region slot) */
    int32_t zone_x;         /* zone coordinates: block x, y / 256 */
    int32_t zone_y;
    int32_t seed;           /* the world's seed */
} KyubuWorldgenZoneData;

/* A voxel model for worldgen_stamp. Voxel (x, y, z) of the unturned model is
   voxels[x + size_x * (y + size_y * z)]; x and y horizontal, z up. A voxel whose kind (type & KY_BLOCK_KIND_MASK) is
   KY_BLOCK_AIR is empty: skipped, or written as air with KY_STAMP_AIR. The caller sets `size`. */
typedef struct KyubuVoxelModel {
    uint32_t size;              /* sizeof(KyubuVoxelModel) */
    int32_t size_x, size_y, size_z;   /* 1 to KY_STAMP_MAX_SIDE each */
    const KyubuBlock* voxels;
} KyubuVoxelModel;
#define KY_STAMP_MAX_SIDE 256
#define KY_STAMP_AIR 0x1u       /* empty voxels are written as air (carving), not skipped */
#define KY_STAMP_INTERIOR 0x2u  /* every block written gets KY_BLOCK_INTERIOR, as the game's buildings do */
/* The z range a worldgen write may touch; a write outside it is clipped as one outside the zone is. */
#define KY_WORLDGEN_Z_MIN (-256)
#define KY_WORLDGEN_Z_MAX 1023

/* What worldgen_object_add, worldgen_light_add and worldgen_spawn_add put into the zone being
   generated. Positions are world units (65,536 per block; x east, y north, z up) and must lie in the zone's 256 by 256 columns
   and the z range. The caller sets `size`. */
typedef struct KyubuWorldgenObject {
    uint32_t size;          /* sizeof(KyubuWorldgenObject) */
    int32_t  type;          /* a cube::ZoneObject type: 1 door, 2 big door, 3 window, 7 spike trap, 10 chest, 12 table, 16 stool,
                               19 bed, 24 barrel (0 to 127) */
    int64_t  pos[3];        /* the middle of the object's footprint, at its bottom */
    int32_t  rotation;      /* quarter turns counter-clockwise about z, 0 to 3 (any int, taken mod 4) */
    float    box[3];        /* the object's box in blocks before the turn: a door is 2 x 1 x 3; each 0 to 64 */
    uint8_t  state;         /* 1: a closed door (it collides), an unopened chest; 0: open or used */
    uint8_t  reserved[3];   /* 0 */
} KyubuWorldgenObject;
/* cube::Plant.flags of a light */
#define KY_WG_LIGHT_LIT 0x1u        /* it gives light of `color` */
#define KY_WG_LIGHT_SUPPORT 0x2u    /* it needs a block under it: the zone's saved state removes it when that block is gone */
#define KY_WG_LIGHT_SWAY 0x4u       /* it sways (plants) */
typedef struct KyubuWorldgenLight {
    uint32_t size;          /* sizeof(KyubuWorldgenLight) */
    int32_t  type;          /* a cube::Plant model: 13 lantern, 14 plant torch, 51 to 54 torches (red, green, blue, yellow),
                               56 chandelier; any plant model 0 to 127 (then usually without KY_WG_LIGHT_LIT) */
    int64_t  pos[3];        /* where the model stands */
    float    scale;         /* blocks per voxel of the model: the game's wall torches are 0.0625; above 0, at most 4 */
    float    rotation;      /* degrees counter-clockwise about z */
    float    color[3];      /* the light's red, green, blue, 0 to 4 (the game's yellow torch is 0.8, 0.7, 0.2) */
    uint32_t flags;         /* KY_WG_LIGHT_ bits */
} KyubuWorldgenLight;
typedef struct KyubuWorldgenSpawn {
    uint32_t size;              /* sizeof(KyubuWorldgenSpawn) */
    uint32_t entity_type;       /* a cube::EntityType value (game_enum lists them) */
    int32_t  hostile_type;      /* a cube::HostileType value: 1 hostile, 2 friendly, 6 target (the game's dungeon chests) */
    int32_t  level;             /* 1 or more */
    int64_t  pos[3];            /* where the creature appears */
    float    rotation;          /* facing, degrees counter-clockwise about z */
    float    radius;            /* how near (blocks) a player must come for the creature to be made; 0: the game's 200 */
    uint16_t appearance_flags;  /* ORed into the appearance flags: 0x200 elite, 0x1000 dungeon monster (no elite roll) */
    uint8_t  power_base;        /* the "+N" after the name, 0 to 4 */
    uint8_t  reserved;          /* 0 */
} KyubuWorldgenSpawn;
#define KY_WORLDGEN_SPAWNS_MAX 64   /* the most spawns worldgen_spawn_add adds to one zone */

/* The terrain queries of worldgen.zone. */
#define KY_GROUND_TERRAIN 0x1u   /* worldgen_ground_height: the game's terrain height from the seed, not the zone's blocks */
#define KY_GROUND_BELOW 0x2u     /* worldgen_ground_height: *z is in and out: the search starts at the z given and goes down */
#define KY_GROUND_NO_TREES 0x4u  /* worldgen_ground_height: trunks and leaves (kinds 7 and 8) do not count */
/* worldgen_site's flags: what the game generated in the zone because of its map cell and its scenery record */
#define KY_SITE_DUNGEON 0x1u      /* the map cell is a dungeon (kind 3): the game ran its dungeon generator here */
#define KY_SITE_PALACE 0x2u       /* the map cell is a palace (kind 5): the large dungeon generator */
#define KY_SITE_SETTLEMENT 0x4u   /* the scenery record is a settlement (kind 1): the game ran its house generator for the zone */
#define KY_SITE_RUINS 0x8u        /* the scenery record is ruins (kind 5): the house generator too */
#define KY_SITE_STRUCTURE 0x10u   /* a mod structure claimed the zone's dungeon (placement vanilla_dungeon, 5.7): the game's dungeon
                                     was not built, KY_SITE_DUNGEON is clear, `structure` names the claimer */
typedef struct KyubuWorldgenSite {
    uint32_t size;          /* sizeof(KyubuWorldgenSite), set by the caller */
    uint32_t flags;         /* KY_SITE_ bits; 0 for open land */
    uint8_t  cell_kind;     /* the zone's map cell (cube::RegionCell.kind): 0 none, 1 city quarter, 3 dungeon, 4 portal, 5 palace */
    uint8_t  cell_style;    /* the cell's style: a dungeon's 0 castle, 1 ruins, 2 catacombs, 3 palace, 4 temple, 5 pyramid; a city
                               quarter's district 1 to 4 */
    uint8_t  record_kind;   /* the scenery record of the zone's 8 by 8 square (cube::MissionData.place_category_id): 1 settlement,
                               2 mountain, 3 forest, 4 lake, 5 ruins, 10 portal, 14 castle  */
    uint8_t  cell_power;    /* the cell's "+N" (0 to 4), the dungeon monsters' power_base */
    int32_t  cell_level;    /* the cell's level: the zone's level, a dungeon's monsters' level */
    const char* structure;  /* KY_SITE_STRUCTURE: the claiming structure's "<mod id>:<id>", good while the game runs; else NULL */
} KyubuWorldgenSite;

/* Structures (docs/structures.md). A mod's structures are the <id>.structure.toml files directly in
   the structures/ folder of its assets, with the piece folders they name, loaded at boot. A structure is named "<mod id>:<id>".
   The loader places each in the world from the seed and builds the part of each instance that lies in a zone when the zone is
   generated, before worldgen.zone. */
#define KY_STRUCTURE_ID_MAX 72   /* the longest "<mod id>:<id>" with its NUL */
/* One attempt of a custom generator: good for the generator's call only, on its thread. */
typedef struct KyubuStructureBuilder KyubuStructureBuilder;
/* A custom generator (structure_register): lays one attempt of an instance through the structure_builder_ calls. It runs on the zone
   thread while a zone is generated (or on the caller's thread for structure_layout); it must not call the game. */
typedef void (KYUBU_CALL* KyubuStructureGenerator)(KyubuModHandle self, KyubuStructureBuilder* builder, void* user);
typedef struct KyubuStructureAttempt {
    uint32_t size;          /* sizeof(KyubuStructureAttempt), set by the caller */
    int32_t  anchor[3];     /* the anchor block: its column, its z by the structure's terrain rule */
    uint32_t attempt;       /* 0 first; one more each time a layout failed validation, up to growth.layout_tries - 1 */
} KyubuStructureAttempt;
/* structure_builder_fits's flags */
#define KY_FITS_FREE 0x1u     /* the piece would overlap no placed piece */
#define KY_FITS_LIMITS 0x2u   /* the piece lies within growth.reach and growth.height around the anchor */
typedef struct KyubuStructureProp {
    uint32_t size;          /* sizeof(KyubuStructureProp), set by the caller */
    const char* kind;       /* a prop kind; the structure file's [props.<kind>] says what it becomes */
    int32_t  pos[3];        /* the lowest corner of its cells, world blocks */
    int32_t  box[3];        /* its cells, 1 or more each */
    int32_t  facing;        /* 0 +x, 1 +y, 2 -x, 3 -y, 4 +z, 5 -z */
    const char* const* params;   /* param_count key, value pairs: params[2 i], params[2 i + 1]; may be NULL when the count is 0 */
    uint32_t param_count;
} KyubuStructureProp;
/* structure_find's answer */
#define KY_INSTANCE_UNCHECKED 0x1u   /* the anchor's region is not loaded: the site and terrain checks were not made, anchor[2] is 0 */
typedef struct KyubuStructureInstance {
    uint32_t size;          /* sizeof(KyubuStructureInstance), set by the caller */
    char     id[KY_STRUCTURE_ID_MAX];
    int32_t  anchor[3];     /* the anchor block */
    uint32_t flags;         /* KY_INSTANCE_ bits */
} KyubuStructureInstance;
#define KY_LAYOUT_FAILED 0x1u   /* no valid layout within growth.layout_tries: nothing is built there */
typedef struct KyubuStructureLayout {
    uint32_t size;          /* sizeof(KyubuStructureLayout), set by the caller */
    uint32_t flags;         /* KY_LAYOUT_ bits */
    int32_t  box_min[3];    /* the instance's blocks: box_min <= c < box_max */
    int32_t  box_max[3];
    uint32_t piece_count, prop_count, fill_count;
} KyubuStructureLayout;
typedef struct KyubuStructurePiece {
    uint32_t size;          /* sizeof(KyubuStructurePiece), set by the caller */
    char     name[64];      /* the piece's name (its .cub's stem), cut to 63 bytes */
    int32_t  pos[3];        /* the lowest corner of the turned piece */
    int32_t  rotation;      /* quarter turns counter-clockwise about z, 0 to 3 */
    int32_t  box_min[3];    /* its blocks */
    int32_t  box_max[3];
} KyubuStructurePiece;
/* The payload of structure.built: an instance's part was stamped in a zone. Raised on the zone thread inside the zone's generation,
   after the blocks and props and before worldgen.zone, on worldgen.zone's side; the worldgen calls work in it. */
typedef struct KyubuStructureBuiltData {
    const char* id;         /* "<mod id>:<id>" */
    int32_t  anchor[3];
    int32_t  zone_x, zone_y;
    uint32_t pieces;        /* pieces with blocks in this zone */
    uint32_t props;         /* props of this zone (added or not) */
    uint32_t blocks;        /* blocks written */
    void*    world;         /* as worldgen.zone's */
    void*    zone;
    int32_t  level;         /* 1.7: the level its creature props spawn at: a claimed dungeon's, the same in every zone; else this zone's */
} KyubuStructureBuiltData;

/* One hit for creature_hit. The caller sets `size`. */
#define KY_HIT_MAGIC 1u              /* a spell: the target's resistance is taken off, not its armor */
#define KY_HIT_IGNORE_DEFENSE 2u     /* 1.6: neither armor nor resistance is taken off, and combat.hit_defense is not raised */
#define KY_HIT_STUN_MAX 60000        /* ms */
typedef struct KyubuHit {
    uint32_t size;          /* sizeof(KyubuHit) */
    float damage;           /* before armor; negative heals */
    int32_t stun_ms;        /* exactly this stun, 0 to KY_HIT_STUN_MAX; 0 gives none */
    float knock[3];         /* the hit's direction, x east, y north, z up, blocks per second: the knockback the target takes */
    uint32_t flags;         /* KY_HIT_MAGIC, KY_HIT_IGNORE_DEFENSE */
} KyubuHit;

/* 1.6: the payloads of the combat events (docs/events.md, Combat). Each is raised once for what it reports: on the server side
   where it is active (Server.exe, single-player Cube.exe), else on the client side (a joined Cube.exe), so a handler that must
   see them in single-player subscribes there or with KY_SIDE_BOTH. The handles are of the event's side and good for the call.
   creature_hit is refused (KY_E_UNSAFE) inside these handlers. */

/* combat.hit_defense: the game is about to take the target's armor (resistance for a magic hit) off a hit's damage. */
typedef struct KyubuHitDefenseData {
    uint32_t size;
    uint32_t flags;         /* KY_HIT_MAGIC: `defense` is the target's resistance */
    KyubuCreature target;
    KyubuCreature attacker;
    int64_t target_id;      /* the game ids */
    int64_t attacker_id;
    float damage;           /* before the subtraction (after a mana shield took its part); read only */
    float defense;          /* writable: what is taken off, after the attacker's armor piercing; below 0 or not finite is ignored */
} KyubuHitDefenseData;

/* combat.hit (a hit the game has computed and is about to list and apply) and combat.hit_applied (a hit being applied or
   received). */
typedef struct KyubuCombatHitData {
    uint32_t size;
    uint32_t flags;         /* combat.hit: KY_HIT_MAGIC; combat.hit_applied: 0 */
    KyubuCreature attacker; /* 0: none, or not in this World */
    KyubuCreature target;
    int64_t attacker_id;    /* the game ids; attacker_id 0: none */
    int64_t target_id;
    float damage;           /* what the target loses (negative heals); writable in combat.hit only */
    int32_t stun_ms;        /* writable in combat.hit only, 0 to KY_HIT_STUN_MAX */
} KyubuCombatHitData;

/* 1.1: an ability definition for ability_define. The caller sets `size`; every field below is read, and a zero is a
   value, not a default (duration_ms and max_rank of 0 are refused). The text ids are ids in kyubu:text; they are
   looked up when the HUD draws, and a missing one shows the string id. */
/* Why an ability ended: KyubuAbilityCtx.reason in on_end (-1 in on_start and on_step). */
#define KY_ABILITY_END_NONE (-1)
#define KY_ABILITY_END_DONE 0           /* its duration passed */
#define KY_ABILITY_END_CANCELLED 1      /* its code or the game API ended it, or a callback failed */
#define KY_ABILITY_END_STUNNED 2        /* the creature was stunned */
#define KY_ABILITY_END_DIED 3           /* the creature's hp reached 0 */
#define KY_ABILITY_END_INTERRUPTED 4    /* the game replaced it with another activity (also a stun, where the stun field is unknown) */
#define KY_ABILITY_END_GONE 5           /* the creature was removed or the world was left */
/* What a callback gets, valid during the call. `steps` counts the World steps of this activation, 1 on the first. */
typedef struct KyubuAbilityCtx {
    uint32_t size;          /* sizeof(KyubuAbilityCtx) of the loader */
    KyubuCreature creature; /* the creature that runs it, a handle of the side that calls */
    uint32_t number;        /* the ability's number in kyubu:abilities */
    const char* id;         /* its string id */
    uint32_t elapsed_ms;    /* the creature's mode time: about 0 on the first step */
    uint32_t dt_ms;         /* elapsed_ms less the last step's; on the first step, elapsed_ms */
    uint32_t steps;
    int32_t reason;         /* KY_ABILITY_END_*, in on_end only */
    uint32_t rank;          /* the character's rank in the ability (1 while ranks are not mapped); 1 for a creature that is not the local player */
    int32_t side;           /* KyubuSide the callback runs on */
    /* Appended: the markers of the ability's bound animation clip crossed since the previous step, in the order
       crossed. Set in on_step only (NULL and 0 in on_start and on_end, and when the ability has no clip or the clip has no marker in
       the span). The first step covers the time from the ability's start, so a marker at t = 0 is told once. A mod reads these
       members only when `size` covers them (an older loader's struct ends at `side`). The names are valid during the call. */
    const char* const* markers;
    uint32_t marker_count;
    /* Appended: 1 when the call is one of the watch callbacks (KyubuAbilityDef.watch_*), a
       bystander client's copy of another creature's run; else 0. Read it only when `size` covers it. */
    uint32_t watch;
    /* Appended: how many times this run's mode time has gone back to about 0 as a restart
       (KyubuAbilityDef.restarts); 0 before the first. Read it only when `size` covers it. */
    uint32_t restarts;
} KyubuAbilityCtx;
typedef void (KYUBU_CALL* KyubuAbilityFn)(void* user, const KyubuAbilityCtx* ctx);
/* What ability_get reads. The caller sets `size`. `number` 0 is "in no ability" (then `id` is empty and `elapsed_ms` 0). */
#define KY_ABILITY_ID_MAX 100                 /* the longest ability id (namespace:name) and its terminator */
typedef struct KyubuAbilityInfo {
    uint32_t size;          /* sizeof(KyubuAbilityInfo), set by the caller */
    uint32_t number;        /* the ability's number in kyubu:abilities (vanilla 1 to 110, a mod's from 111), or 0 */
    uint32_t elapsed_ms;    /* the creature's mode time: the milliseconds since the ability started */
    char id[KY_ABILITY_ID_MAX];   /* its string id ("cubeworld:smash", "demo:burst"); empty when the registry has no name for the number */
} KyubuAbilityInfo;
#define KY_ABILITY_DURATION_MAX 60000u        /* ms */
#define KY_ABILITY_COOLDOWN_MAX 3600000u      /* ms */
#define KY_ABILITY_RANK_MAX 255u              /* the tree cannot reach it: it takes 255 skill points on one ability (was 20) */
#define KY_ABILITY_SLOT_NONE 0                /* KyubuAbilityDef.slot: no claim */
#define KY_ABILITY_SLOT_FOURTH 4              /* KyubuAbilityDef.slot: claims the fourth skill-bar slot */
#define KY_ABILITY_SPEC_ANY (-1)              /* KyubuAbilityDef.specialization: either one */
typedef struct KyubuAbilityDef {
    uint32_t size;                 /* sizeof(KyubuAbilityDef), set by the caller */
    const char* name;              /* text id of the display name, or NULL */
    const char* description;       /* text id of the description, or NULL */
    const char* icon;              /* id of the vanilla ability whose icon to show ("cubeworld:smash"), or NULL */
    uint32_t duration_ms;          /* 1 to KY_ABILITY_DURATION_MAX */
    float    mp_cost;              /* a fraction of the character's mp, 0 to 1 */
    uint32_t max_rank;             /* 1 to KY_ABILITY_RANK_MAX */
    const uint32_t* cooldown_ms;   /* max_rank + 1 values, for the ranks 0 to max_rank, each 0 to KY_ABILITY_COOLDOWN_MAX;
                                      NULL: all 0 */
    int32_t  slot;                 /* KY_ABILITY_SLOT_NONE or KY_ABILITY_SLOT_FOURTH */
    int32_t  class_type;           /* with the claim: cube::ClassType 1 to 4; else ignored */
    int32_t  specialization;       /* with the claim: KY_ABILITY_SPEC_ANY, 0 or 1; else ignored */
    KyubuAbilityFn on_start;       /* any of the three may be NULL */
    KyubuAbilityFn on_step;
    KyubuAbilityFn on_end;         /* the reason comes in the context */
    void* user;                    /* first argument of the callbacks */
    /* 1.1, appended (a caller built without it has a smaller `size` and no custom icon): the key of a PNG in the mod's
       assets/icons/ folder (data3.db), such as "burst.png", drawn as the ability's icon on the bar and in the skill tree.
       NULL or empty: none. `icon` is the fallback when the file cannot be loaded. */
    const char* icon_file;
    /* Appended (a caller built without them has a smaller `size` and is not watched): the
       watch callbacks. On a Cube.exe joined to a server, another creature (a remote player, or a monster) whose mode is this
       ability runs them instead of on_start / on_step / on_end, with ctx.watch 1, so that the bystander sees the ability: they may
       draw, light and play sounds, and must not hit, push, write threat or set a mode (the server does that). The run starts
       when the mode becomes the number, its steps follow the mode time the server sends (a step back of up to 100 ms is held,
       with dt 0), and it ends only when the mode leaves the number (done, interrupted, stunned, died, cancelled when a watch
       callback failed, gone). No mp is taken and no cooldown starts; ctx.rank is the creature's skills[9] as sent, from 1 to
       max_rank. All NULL: the ability is not watched. Never called on Server.exe or in single-player. */
    KyubuAbilityFn watch_start;
    KyubuAbilityFn watch_step;
    KyubuAbilityFn watch_end;
    void* watch_user;              /* first argument of the watch callbacks */
    /* Appended (a smaller `size` reads as 0): how many times one run may write its own mode
       time back to about 0 (a charge followed by a release clip played from its start). Where the run is another game's report (a
       watched creature, or a remote player on Server.exe), a step back of more than 100 ms to a mode time of 250 ms or less is then
       a restart, up to this many times: the run goes on (no new admission, no mp, no cooldown, no end), ctx.restarts counts it, the
       step has dt 0, and the markers are told again from the clip's start. Past the count, or with 0, it is a new start as before.
       The creature's own run (single-player, the local player) is unchanged: an `interrupted` end, then a start. 0 to 15. */
    uint32_t restarts;
} KyubuAbilityDef;

/* ------------------------------------------------------------------ mod management (1.2) */
/* ModState of a package in mods\ (KyubuModInfo.state). `failed` and `faulted` differ: failed is decided at boot
   (a bad manifest, an unmet requirement, a missing dependency), faulted is a mod that ran and crashed.
   `new` (5) is a package added to mods\ after a mods_rescan and never loaded; `missing` (6) is a package that was
   there at boot but whose folder or zip is gone since the rescan. */
typedef enum {
    KY_MOD_STATE_LOADED = 0,
    KY_MOD_STATE_DISABLED = 1,
    KY_MOD_STATE_FAILED = 2,
    KY_MOD_STATE_FAULTED = 3,
    KY_MOD_STATE_SKIPPED = 4,
    KY_MOD_STATE_NEW = 5,
    KY_MOD_STATE_MISSING = 6,
} KyubuModState;

#define KY_MOD_DEPS_MAX 16
typedef struct KyubuModDep {
    char id[33];                /* mod id */
    char req[48];               /* the mod.toml requirement text ("^1.2"), "" when there is no requirement */
    uint32_t optional;          /* declared `optional = true` */
} KyubuModDep;

/* What mods_get reads, one package of mods\ whatever its state. The caller sets `size` (a struct built without
   the dependency arrays ends at `path`, so mods_get leaves them alone; `dependency_count` and `dependent_count`
   are always written, the arrays only when `size` covers them). */
typedef struct KyubuModInfo {
    uint32_t size;              /* sizeof(KyubuModInfo), set by the caller */
    uint32_t state;             /* KyubuModState */
    uint32_t is_zip;            /* the package is a .zip file in mods\, not a folder */
    uint64_t package_size;      /* bytes of the zip file, or of every file of the folder */
    char id[33];                /* from mod.toml; of a failed package, the folder or zip name (its id may not parse) */
    char name[96];              /* from mod.toml; empty when the manifest does not parse */
    char version[40];           /* semver text ("1.2.0-beta"); empty when the manifest does not parse */
    char kyubu_req[48];         /* the `kyubu` requirement ("^1.2"); empty when the manifest does not parse */
    char trust[16];             /* "full" or "restricted" */
    char authors[160];          /* all authors joined with ", " */
    char description[256];
    char reason[192];           /* why it is not loaded ("disabled in kyubu/config.toml", a manifest error) */
    char path[260];             /* folder or zip, with backslashes */
    uint32_t dependency_count;  /* declared mods\ IDs it needs */
    uint32_t dependent_count;   /* installed packages that declare it */
    KyubuModDep dependencies[KY_MOD_DEPS_MAX];
    KyubuModDep dependents[KY_MOD_DEPS_MAX];
    /* 1.9, appended: written only when `size` covers both. */
    uint32_t sides;             /* the sides the mod runs on (KY_SIDE_CLIENT | KY_SIDE_SERVER); 0 when the manifest does not parse */
    uint32_t gate;              /* 1: mod.toml has gate = true, so a server running it needs joiners to have it too */
} KyubuModInfo;

/* What mods_option_get reads: one declared option of a package, plus the value in use. The texts clip when an
   entry is longer than its char array. */
typedef struct KyubuOptionInfo {
    char key[33];               /* the option's key */
    char type[8];               /* "bool", "int", "float" or "string" */
    char label[48];             /* settings-form text (at most 40 characters), empty when config.toml gives none */
    char group[64];             /* settings-form group, empty when config.toml gives none */
    char description[256];
    char def[96];               /* the declared default, as TOML text ("0.8", "true", "fire") */
    char value[96];             /* the value in use now, as TOML text (the player's file value or the default) */
    char min[96];               /* lower limit of an int or float option, empty when not declared */
    char max[96];               /* upper limit, empty when not declared */
    char choices[240];          /* for a string option, the choices joined with ", "; empty when none */
    uint32_t restart;           /* the option says it takes effect at the next start */
} KyubuOptionInfo;

/* 1.6: what world_option_get reads: one world option of a loaded mod (config.toml,
   scope = "world"). `option` is as mods_option_get gives an option; its `value` is the loaded world's, the default
   outside a world. A screen shows `option.label` (the key when it is empty) and `option.description`. */
typedef struct KyubuWorldOptionInfo {
    char mod[33];               /* the mod's id */
    KyubuOptionInfo option;
} KyubuWorldOptionInfo;

/* What a queued change is. The loader applies the queue at the next boot, before the mod scan: installs,
   then enables and disables, then deletes, then options, whatever order they were queued in. */
typedef enum {
    KY_MOD_OP_INSTALL = 0,      /* a staged package into mods\; a package of the same id goes to kyubu\backup\ */
    KY_MOD_OP_ENABLE = 1,
    KY_MOD_OP_DISABLE = 2,
    KY_MOD_OP_DELETE = 3,       /* the package into kyubu\backup\, optionally with its settings and data */
    KY_MOD_OP_CONFIG = 4,       /* one option of a mod, written at boot (a mod that stays disabled too) */
} KyubuModOpKind;

/* One queued change: mods_queue takes it, mods_queue_get reads it back. The fields a kind does not use are empty. */
typedef struct KyubuModOp {
    uint32_t kind;              /* KyubuModOpKind */
    char id[33];                /* every kind: the package's id from its mod.toml */
    char version[40];           /* install: the version the staged package must contain ("1.3.0") */
    char from[200];             /* install: the package to move, relative to the game folder with '/'
                                   ("kyubu/staging/emtweaks-1.3.0.zip"). Only kyubu/staging or kyubu/backup. */
    char key[33];               /* config: the option's key */
    char value[96];             /* config: the value as TOML text ("0.6", "true", "fire") */
    uint32_t keep_settings;     /* delete: 1 keeps kyubu\config\<id>.toml and kyubu\data\<id>\ (0 removes them) */
} KyubuModOp;

/* 1.9: one gate mod of this program (join_gate_mod_get). The caller sets `size`. */
typedef struct KyubuGateMod {
    uint32_t size;          /* sizeof(KyubuGateMod), set by the caller */
    char     id[33];
    char     version[40];   /* "1.3.0" */
} KyubuGateMod;

/* ------------------------------------------------------------------ the API table */
/* The render-loop draw hook. render_draw_register's callback runs once a frame on the client, at the end of the
   plant pass (after the terrain and the near plants, before the creatures and the sky): the game's shader is set for the world, so a
   model drawn there takes the frame's lights and fog. `frame` is valid only inside the callback; its matrices are the ones the plants
   were drawn with. The game draws in a space that follows the camera's focus: `origin` is added to a world x and y (z is unmoved), and a
   world matrix handed to render_model_draw is in that space too. */
typedef struct KyubuDrawFrame {
    uint32_t size;              /* sizeof(KyubuDrawFrame) */
    const float* view;          /* 16 floats, the game's view matrix, as KyubuApi's callers read the game's: float[16] */
    const float* projection;    /* 16 floats */
    const float* tint;          /* 4 floats, the frame's colour (day and night), what render_model_draw colours with; the fourth is the daylight */
    float eye[3];               /* the camera's place in the moved space, from the view */
    float forward[3];           /* the unit vector the camera looks along */
    int64_t origin[2];          /* x and y, world units (65536 a block): world position + origin = the draw space, changes every frame */
    uint32_t flags;             /* 1.6: KY_DRAW_FRAME_MAP */
} KyubuDrawFrame;
typedef void (KYUBU_CALL* KyubuDrawFn)(const KyubuDrawFrame* frame, void* user);
#define KY_DRAW_AFTER_PLANTS 0u     /* 1.6: render_draw_register_at: render_draw_register's moment */
#define KY_DRAW_AFTER_WORLD 1u      /* 1.6: all of the world is drawn (creatures, water, sky), before the game clears the depth for the
                                       interface. The game's shader is NOT set up: draw with the device (render_get) and put its state
                                       back; render_model_draw is KY_E_PHASE here */
#define KY_DRAW_FRAME_MAP 1u        /* 1.6: KyubuDrawFrame.flags: this frame is the map screen's. In the game's map screen as tested,
                                       neither stage runs at all, so nothing a mod draws shows on the map */
#define KY_DRAW_CALLBACK_MAX 16u    /* the callbacks registered at once, all mods together */
#define KY_MODEL_SLOT_MAX 0x1000    /* render_model_draw takes slots 0 to this minus 1 of the game's own models */

/* How render_model_draw_look lights a model, so that it matches the terrain round it. A model's vertices carry no block light, so the
   plain render_model_draw shows it in full daylight even in a cave. */
#define KY_MODEL_LOOK_CHUNK_LIGHTS 1u   /* flags: use the point lights of the chunk holding light_block, as that chunk's terrain does */
typedef struct KyubuModelLook {
    uint32_t size;              /* sizeof(KyubuModelLook), set by the caller */
    uint32_t flags;             /* KY_MODEL_LOOK_*, or 0 for the frame's lights (the ten nearest the camera) */
    float opacity;              /* 0 to 1 */
    float block_light;          /* 0 to 1: the block's light (world_block's color[0] / 255 for an open block); scales the sun and ambient */
    float shininess;            /* 0 to 1: above 0 turns on the game's metal shimmer */
    int32_t light_block[2];     /* world block x and y, with KY_MODEL_LOOK_CHUNK_LIGHTS */
} KyubuModelLook;

/* 1.10: one model prop for prop_group_set (docs/game-api.md, "Model props"): one of a mod's own models drawn in the world by the loader,
   from the next frame on, until its group is replaced or ends. The caller sets `size`; later versions append fields. */
#define KY_PROP_XF 1u               /* `xf` (3 x 3, rows the images of the model's x, y and z, in blocks a voxel) replaces yaw and scale */
#define KY_PROP_GLOW 2u             /* drawn in full light, not the light of its blocks */
#define KY_PROP_BLOCK_LIGHT 4u      /* lit as the terrain round it: the loader reads the light of the open blocks over its footprint */
#define KY_PROP_PIVOT 8u            /* `pivot` is given; without it the pivot is the middle of the model's footprint at its bottom */
#define KY_PROP_GROUP_MAX 4096u     /* props in one group */
#define KY_PROP_MAX 16384u          /* props alive in all groups of all mods */
typedef struct KyubuModelProp {
    uint32_t size;          /* sizeof(KyubuModelProp), set by the caller */
    uint32_t flags;         /* KY_PROP_* */
    int64_t  pos[3];        /* where the pivot goes, world units: 65,536 per block; x east, y north, z up */
    const char* model;      /* a kyubu:models id of the calling mod ("<mod id>:<name>", add_model) or the game's ("cubeworld:<name>"); copied */
    float    yaw;           /* radians about z, counter-clockwise seen from above; a quarter turn is k * pi / 2 */
    float    scale;         /* blocks a voxel, above 0 (the game's own furniture is 1/16 to 1/10) */
    float    pivot[3];      /* voxels of the model, with KY_PROP_PIVOT */
    float    xf[9];         /* with KY_PROP_XF: row-major, the model's x axis first */
    float    opacity;       /* 0 to 1 */
    float    shininess;     /* 0 to 1: above 0 turns on the game's metal shimmer */
    uint32_t reserved;      /* 0 */
} KyubuModelProp;
/* 1.10: how a group is culled (prop_group_set). NULL takes the defaults. The caller sets `size`. */
typedef struct KyubuPropGroup {
    uint32_t size;          /* sizeof(KyubuPropGroup) */
    float    cull;          /* blocks from the camera past which none is drawn: 0 for 200, at most 400 */
    float    bounds;        /* blocks: the widest prop's reach from its pivot, for the behind-the-camera test; 0 for 3 */
} KyubuPropGroup;

/* 1.7: one registered creature kind (creature_kind_list). The caller sets `size`. */
typedef struct KyubuCreatureKind {
    uint32_t size;          /* sizeof(KyubuCreatureKind), set by the caller */
    uint32_t number;        /* its creature type in this world, 156 to 255; 0 when this world has none for it */
    char     id[104];       /* "<mod id>:<kind id>" */
    char     name[16];      /* the name plate */
    int32_t  like;          /* the cube::EntityType value whose traits it takes, -1 for none */
    float    box[3];        /* the hit box, blocks */
} KyubuCreatureKind;

typedef struct KyubuApi {
    uint32_t size;              /* sizeof(KyubuApi) as built into the loader */
    uint32_t version;           /* KYUBU_API_VERSION of the loader */

    /* core */
    void        (KYUBU_CALL* log)(KyubuModHandle self, KyubuLogLevel level, const char* message);
    KyubuPhase  (KYUBU_CALL* phase)(void);
    KyubuSide   (KYUBU_CALL* current_side)(void);                  /* side of the running callback */
    KyubuResult (KYUBU_CALL* host_info)(KyubuHostInfo* out);
    KyubuResult (KYUBU_CALL* mod_id)(KyubuModHandle self, char* buf, uint32_t cap);
    KyubuResult (KYUBU_CALL* game_dir)(char* buf, uint32_t cap);
    KyubuResult (KYUBU_CALL* mod_data_dir)(KyubuModHandle self, char* buf, uint32_t cap);
    KyubuResult (KYUBU_CALL* read_package_file)(KyubuModHandle self, const char* path,
                                                void* buf, uint32_t cap, uint32_t* out_len);
    KyubuResult (KYUBU_CALL* is_mod_loaded)(const char* id, char* version_buf, uint32_t cap);
    void*       (KYUBU_CALL* buffer_alloc)(uint32_t size);          /* for provider outputs */
    void        (KYUBU_CALL* buffer_free)(void* p);
    KyubuResult (KYUBU_CALL* run_on_main_thread)(KyubuModHandle self, KyubuTaskFn fn, void* user);

    /* symbols & memory */
    KyubuResult (KYUBU_CALL* resolve_symbol)(const char* name, uintptr_t* out_addr);
    uintptr_t   (KYUBU_CALL* rva_to_addr)(uint32_t rva);
    uint32_t    (KYUBU_CALL* addr_to_rva)(uintptr_t addr);
    KyubuResult (KYUBU_CALL* mem_read)(uintptr_t addr, void* out, uint32_t len);
    KyubuResult (KYUBU_CALL* mem_write)(KyubuModHandle self, uintptr_t addr, const void* data, uint32_t len);
    void*       (KYUBU_CALL* game_alloc)(uint32_t size);            /* game's operator new */
    void        (KYUBU_CALL* game_free)(void* p);                   /* game's operator delete */

    /* hooks & patches */
    KyubuResult (KYUBU_CALL* hook_function)(KyubuModHandle self, uintptr_t target, void* handler,
                                            int32_t priority, void** next_slot, KyubuId* out_id);
    KyubuResult (KYUBU_CALL* hook_symbol)(KyubuModHandle self, const char* symbol, void* handler,
                                          int32_t priority, void** next_slot, KyubuId* out_id);
    KyubuResult (KYUBU_CALL* hook_mid)(KyubuModHandle self, uintptr_t address, KyubuMidHookFn fn,
                                       void* user, KyubuId* out_id);
    KyubuResult (KYUBU_CALL* hook_import)(KyubuModHandle self, const char* dll, const char* function,
                                          void* handler, int32_t priority, void** next_slot, KyubuId* out_id);
    KyubuResult (KYUBU_CALL* hook_vtable)(KyubuModHandle self, void* object, uint32_t index, void* handler,
                                          int32_t priority, void** next_slot, KyubuId* out_id);
    KyubuResult (KYUBU_CALL* patch_bytes)(KyubuModHandle self, uintptr_t address, const void* bytes,
                                          uint32_t len, KyubuId* out_id);
    KyubuResult (KYUBU_CALL* unhook)(KyubuModHandle self, KyubuId id);   /* hooks and patches */

    /* events */
    KyubuResult (KYUBU_CALL* subscribe)(KyubuModHandle self, const char* event, KyubuSide side,
                                        int32_t priority, KyubuEventFn fn, void* user, KyubuId* out_id);
    KyubuResult (KYUBU_CALL* unsubscribe)(KyubuModHandle self, KyubuId id);
    KyubuResult (KYUBU_CALL* emit)(KyubuModHandle self, const char* event, KyubuSide side,
                                   void* data, uint32_t data_size, int cancellable, int* out_cancelled);
    void        (KYUBU_CALL* event_cancel)(KyubuEvent* ev);

    /* assets */
    KyubuResult (KYUBU_CALL* asset_provider)(KyubuModHandle self, const char* db, const char* key_glob,
                                             KyubuAssetProviderFn fn, void* user, KyubuId* out_id);
    KyubuResult (KYUBU_CALL* asset_read)(const char* db, const char* key, void* buf, uint32_t cap,
                                         uint32_t* out_len);          /* resolved through all layers */
    KyubuResult (KYUBU_CALL* asset_served_by)(const char* db, const char* key, char* buf, uint32_t cap);

    /* registries */
    KyubuResult (KYUBU_CALL* registry_create)(KyubuModHandle self, const char* registry,
                                              uint32_t schema_version, int persistent);
    KyubuResult (KYUBU_CALL* registry_add)(KyubuModHandle self, const char* registry, const char* id,
                                           const void* payload, uint32_t payload_len, uint32_t* out_number);
    KyubuResult (KYUBU_CALL* registry_remap)(KyubuModHandle self, const char* registry, const char* id,
                                             const void* payload, uint32_t payload_len);
    KyubuResult (KYUBU_CALL* registry_lookup)(const char* registry, const char* id, uint32_t* out_number);
    KyubuResult (KYUBU_CALL* registry_name)(const char* registry, uint32_t number, char* buf, uint32_t cap);
    KyubuResult (KYUBU_CALL* registry_payload)(const char* registry, const char* id, void* buf,
                                               uint32_t cap, uint32_t* out_len);
    KyubuResult (KYUBU_CALL* registry_count)(const char* registry, uint32_t* out_count);
    KyubuResult (KYUBU_CALL* registry_entry)(const char* registry, uint32_t index, char* id_buf,
                                             uint32_t cap, uint32_t* out_number);
    KyubuResult (KYUBU_CALL* registry_hash)(const char* registry, char* hex_buf, uint32_t cap);

    /* channels & sessions */
    KyubuResult (KYUBU_CALL* channel_register)(KyubuModHandle self, const char* channel, KyubuSide side,
                                               KyubuChannelFn fn, void* user);
    KyubuResult (KYUBU_CALL* channel_send)(KyubuModHandle self, const char* channel, uint32_t connection,
                                           const void* data, uint32_t len);
    KyubuResult (KYUBU_CALL* session_manifest)(char* buf, uint32_t cap, uint32_t* out_len);

    /* mod-to-mod interfaces */
    KyubuResult (KYUBU_CALL* publish_interface)(KyubuModHandle self, const char* name, uint32_t version,
                                                void* iface);
    KyubuResult (KYUBU_CALL* get_interface)(const char* name, uint32_t min_version, void** out_iface,
                                            uint32_t* out_version);

    /* console & overlay UI (client side) */
    KyubuResult (KYUBU_CALL* register_command)(KyubuModHandle self, const char* name, const char* help,
                                               KyubuCommandFn fn, void* user);
    void*       (KYUBU_CALL* imgui_context)(void);   /* ImGuiContext* (Dear ImGui v1.91.5) or NULL */
    int         (KYUBU_CALL* ui_begin)(const char* title, int* open);
    void        (KYUBU_CALL* ui_end)(void);
    void        (KYUBU_CALL* ui_text)(const char* text);
    int         (KYUBU_CALL* ui_button)(const char* label);
    int         (KYUBU_CALL* ui_checkbox)(const char* label, int* value);
    int         (KYUBU_CALL* ui_slider_float)(const char* label, float* value, float min, float max);
    int         (KYUBU_CALL* ui_input_text)(const char* label, char* buf, uint32_t cap);
    void        (KYUBU_CALL* ui_same_line)(void);
    void        (KYUBU_CALL* ui_separator)(void);
    int         (KYUBU_CALL* ui_want_input)(void);   /* overlay currently captures input */

    /* diagnostics */
    KyubuResult (KYUBU_CALL* mod_stats)(const char* mod_id, double* out_ms_per_frame, uint32_t* out_hooks);
    KyubuResult (KYUBU_CALL* mod_state)(const char* mod_id, char* buf, uint32_t cap);

    /* ---- game API ---- (docs/game-api.md; appended from 1.1 on, check api->size first). A new member follows the
       checklist in docs/game-api.md ("Adding a function"): a GAME_API line in loader/src/game/entries.inc, a row in
       kSideRules, a Lua binding and stub, and an entry in the docs. Creatures are passed as KyubuCreature handles. */
    /* 1.1: whether a game-API primitive ("world", "handles", ...) is available on this build. KY_OK, or
       KY_E_UNAVAILABLE with the reason in `why` (may be NULL); KY_E_NOT_FOUND for an unknown primitive, with the
       reason in `why`; KY_E_INVALID_ARG when `primitive` is NULL. Any side, any thread, any phase. */
    KyubuResult (KYUBU_CALL* game_available)(const char* primitive, char* why, uint32_t cap);
    /* 1.1: the index-th value (from 0, in value order) of a verified mapped enum ("cube::EntityType", ...) and its
       name in `buf`. KY_OK; KY_E_NOT_FOUND past the last value, or for an unknown enum (the reason in `buf`);
       KY_E_UNAVAILABLE when the enum is candidate (the reason in `buf`); KY_E_BUFFER when the name does not fit;
       KY_E_INVALID_ARG when `name` is NULL. Any side, any thread, any phase. */
    KyubuResult (KYUBU_CALL* game_enum)(const char* name, uint32_t index, int64_t* value, char* buf, uint32_t cap);
    /* 1.1: a creature's verified state in `out` (set out->size first). Either side, for a handle it was given.
       KY_E_GONE when the creature no longer exists, KY_E_SIDE for a handle of the other side, KY_E_INVALID_ARG when
       `out` is NULL or out->size is below 8; and the guard's (docs/game-api.md, "Result codes"). */
    KyubuResult (KYUBU_CALL* creature_get)(KyubuModHandle self, KyubuCreature c, KyubuCreatureInfo* out);
    /* 1.1: the handle of the client side's own player (cube::World.local_player). Client side only (KY_E_SIDE from
       the server side); KY_E_PHASE before a world is loaded; and the guard's. */
    KyubuResult (KYUBU_CALL* creature_player)(KyubuModHandle self, KyubuCreature* out);
    /* 1.1: builds a creature the way the game builds its run-time ones; its (server-side) handle in `out`. Server
       side only (KY_E_SIDE from the client side); Cube.exe only for now (KY_E_UNAVAILABLE on Server.exe). Inside a
       World step the creature enters the map after the step. KY_E_INVALID_ARG when `spawn` or `out` is NULL, or a
       field is out of range, or `owner` or `path` is missing for a kind that needs it (the log names it; nothing is
       built); KY_E_GONE for an `owner` that no longer exists; KY_E_UNAVAILABLE for a behaviour kind whose primitive
       (`behavior`, and `behavior_companion` or `behavior_path` for those kinds) is; and the guard's. */
    KyubuResult (KYUBU_CALL* creature_spawn)(KyubuModHandle self, const KyubuSpawn* spawn, KyubuCreature* out);
    /* 1.1: a handle, on the calling side, of the creature with the game id `id` (creature_get's `id`), in `out`.
       Either side; it is how the server side reaches the player, which only the client side has a handle of (a
       `KyubuSpawn.owner`, for one). KY_E_NOT_FOUND when this side's World has no such creature (a creature spawned
       during the current World step enters the map after it); KY_E_INVALID_ARG when `out` is NULL; and the guard's. */
    KyubuResult (KYUBU_CALL* creature_find)(KyubuModHandle self, int64_t id, KyubuCreature* out);
    /* 1.1: moves a creature to `pos` (three int64_t: x east, y north, z up, in units, 65,536 to a block) and zeroes its
       velocity. Either side, for a creature the side owns (on the client side, the local player). Nothing checks the
       ground: the target zone may not be loaded, and the creature falls until it is. KY_E_INVALID_ARG when `pos` is
       NULL or a coordinate is beyond 2^47 units; KY_E_GONE, KY_E_SIDE (a creature the other side owns); and the
       guard's. */
    KyubuResult (KYUBU_CALL* creature_teleport)(KyubuModHandle self, KyubuCreature c, const int64_t* pos);
    /* 1.1: puts an item into a creature's bags with the game's own insert (set item->size first). Client side only (the
       local player's bags, in single-player and on a client joined to a server); Cube.exe only for now (KY_E_UNAVAILABLE on Server.exe). Coins go to the coin counter, the
       rest into the first empty slot of a bag; a bag that is full grows. An inventory window that is already open
       shows the item when it is opened again. KY_E_INVALID_ARG when `item` is NULL, item->size is below the
       struct's, or a field is out of range (the log names it; nothing is added); KY_E_GONE, KY_E_SIDE (a creature the
       other side owns); and the guard's. */
    KyubuResult (KYUBU_CALL* creature_give_item)(KyubuModHandle self, KyubuCreature c, const KyubuItem* item);

    /* ---- mod options ---- (docs/config.md; 1.1, check api->size first) */
    /* Read one of the calling mod's options (declared in its config.toml). KY_E_NOT_FOUND for an undeclared key,
       KY_E_INVALID_ARG when the option has another type, KY_E_BUFFER when a string does not fit. */
    KyubuResult (KYUBU_CALL* config_get_bool)(KyubuModHandle self, const char* key, int* out);
    KyubuResult (KYUBU_CALL* config_get_int)(KyubuModHandle self, const char* key, int64_t* out);
    KyubuResult (KYUBU_CALL* config_get_float)(KyubuModHandle self, const char* key, double* out);
    KyubuResult (KYUBU_CALL* config_get_string)(KyubuModHandle self, const char* key, char* buf, uint32_t cap);
    /* Sets one of the calling mod's options from text ("16", "true", "fire"), validated like the player's file,
       and saves it to kyubu/config/<id>.toml. KY_E_INVALID_ARG when the value is not allowed (nothing changes). */
    KyubuResult (KYUBU_CALL* config_set)(KyubuModHandle self, const char* key, const char* value);

    /* ---- abilities ---- (docs/abilities.md; 1.1, check api->size first). Any trust level, either side. */
    /* 1.1: defines the ability `id` (in the caller's namespace) in the registry kyubu:abilities; Register phase only. The
       loader gives it a number from 112 at the freeze. KY_E_INVALID_ARG when `id` or `def` is NULL, def->size is below
       the struct's, or a field is out of range (the log names it; nothing is added); KY_E_PHASE outside Register;
       KY_E_NAMESPACE for an id of another namespace; KY_E_DUPLICATE for an id already defined with other data.
       The same definition again (typically once per side) is KY_OK, and keeps the callbacks of that side. */
    KyubuResult (KYUBU_CALL* ability_define)(KyubuModHandle self, const char* id, const KyubuAbilityDef* def);
    /* 1.1: the number of the ability `id` ("cubeworld:smash", "demo:burst"). KY_E_NOT_FOUND for an id that is not in
       kyubu:abilities; KY_E_PHASE for a mod's ability before the freeze (the loader numbers them there; vanilla ones
       and kyubu:placeholder have their numbers at once). */
    KyubuResult (KYUBU_CALL* ability_number)(const char* id, uint32_t* out_number);
    /* 1.1: the id of the ability with `number`. KY_E_NOT_FOUND for a number nobody has (a mod's number before the
       freeze too), KY_E_BUFFER when the id does not fit (it is cut and terminated). */
    KyubuResult (KYUBU_CALL* ability_name)(uint32_t number, char* buf, uint32_t cap);
    /* 1.1: the ability at `index`, from 0, in number order: its id into id_buf and its number into out_number (either may
       be NULL). out_count (may be NULL) gets the number of abilities, whatever the index. KY_E_PHASE before the freeze,
       KY_E_NOT_FOUND at or past the end, KY_E_BUFFER when the id does not fit. */
    KyubuResult (KYUBU_CALL* ability_list)(uint32_t index, char* id_buf, uint32_t cap, uint32_t* out_number,
                                           uint32_t* out_count);
    /* 1.1: the ability that holds the fourth slot of a class (cube::ClassType 1 to 4) and specialization (0 or 1): its id
       into id_buf and its number into out_number (either may be NULL). It is the specialization's claim, else the
       class's KY_ABILITY_SPEC_ANY claim, else kyubu:placeholder unless [abilities] placeholder is off.
       KY_E_INVALID_ARG for other values, KY_E_PHASE before the freeze, KY_E_NOT_FOUND when nobody holds the slot,
       KY_E_BUFFER when the id does not fit. */
    KyubuResult (KYUBU_CALL* ability_slot_owner)(int32_t class_type, int32_t specialization, char* id_buf, uint32_t cap,
                                                 uint32_t* out_number);
    /* ---- game API ---- (abilities: docs/abilities.md; 1.1, appended after ability_slot_owner so that no earlier offset moves; the
       game API's rules are docs/game-api.md's, and the tools count these members with the first section's) */
    /* 1.1: the ability the creature `c` is in, in `out` (set out->size first): its number, id and the milliseconds since it
       started; number 0 and an empty id when it is in none. Either side, for a handle it was given. KY_E_INVALID_ARG when
       `out` is NULL or out->size is below 8; KY_E_GONE, KY_E_SIDE (a handle of the other side); and the guard's. */
    KyubuResult (KYUBU_CALL* ability_get)(KyubuModHandle self, KyubuCreature c, KyubuAbilityInfo* out);
    /* 1.1: the milliseconds of cooldown the creature `c` has left for the ability `number` (any number, vanilla or a mod's),
       in `out_ms`: 0 when it has none. A cooldown starts at the ability's first World step, so it reads 0 until then.
       Either side. KY_E_INVALID_ARG when `out_ms` is NULL or `number` is above 255; KY_E_GONE, KY_E_SIDE; and the guard's. */
    KyubuResult (KYUBU_CALL* ability_cooldown)(KyubuModHandle self, KyubuCreature c, uint32_t number, uint32_t* out_ms);
    /* 1.1: starts the **mod** ability `number` on the creature `c`, with the checks of a press of key 4 except the key: off
       cooldown, enough mp, an activity that may be interrupted, and the game's canUseAbility. The step runner then runs it:
       on_start, on_step, on_end, its mp taken once. Only for a creature the calling side owns (on the client side, the local
       player). KY_E_INVALID_ARG for a number that is not a defined mod ability (a vanilla one too; the creature is
       unchanged); KY_E_REFUSED when the game state refuses it (the reason is in the log and, in Lua, the second result:
       on cooldown, not enough mp, busy); KY_E_UNAVAILABLE where the fourth slot is not available (an entry that is not
       verified). On Server.exe the slot exists but the game's modeInterruptible and canUseAbility are not checked (no twin): only
       a creature already in a mode is refused. The server also admits a remote player's own start by itself (rank, cooldown, mp); KY_E_GONE, KY_E_SIDE (a creature the other side owns); and the guard's. */
    KyubuResult (KYUBU_CALL* ability_start)(KyubuModHandle self, KyubuCreature c, uint32_t number);
    /* 1.1: ends the creature's current mod ability at the next safe point after the World step, with the reason
       KY_ABILITY_END_CANCELLED (the ability's mode is set to 0 and on_end runs). KY_E_NOT_FOUND when the creature is in no
       mod ability, or only in a watched one (KyubuAbilityDef.watch_*); KY_E_UNAVAILABLE as for ability_start; KY_E_GONE, KY_E_SIDE; and the guard's. */
    KyubuResult (KYUBU_CALL* ability_end)(KyubuModHandle self, KyubuCreature c);
    /* 1.1: the local player's rank in the mod ability `number`, in `out_rank`: the one kept next to the character save, 1 when
       none was set, never above the ability's max_rank. Client side only (KY_E_SIDE from the server side). KY_E_INVALID_ARG
       for a number that is not a defined mod ability (a vanilla one too) or a NULL `out_rank`; KY_E_UNAVAILABLE when the
       ranks are not mapped for this build (the log and Lua's second result name the blocking entry; every rank then reads 1);
       KY_E_REFUSED when no character is selected yet; and the guard's. */
    KyubuResult (KYUBU_CALL* ability_rank_get)(KyubuModHandle self, uint32_t number, uint32_t* out_rank);
    /* 1.1: sets that rank, clamped to 0 up to the ability's max_rank, writes it to the ranks file at once and shows it on
       slot 4 within one frame (rank 0: the slot is empty). `out_rank` (may be NULL) gets the rank stored. Errors as for
       ability_rank_get; KY_E_REFUSED also when the file could not be written (the rank then holds until the game exits). */
    KyubuResult (KYUBU_CALL* ability_rank_set)(KyubuModHandle self, uint32_t number, uint32_t rank, uint32_t* out_rank);
    /* ---- game API ---- (the animation editor's calls: docs/game-api.md; 1.1, appended after ability_rank_set). Client side only (KY_E_SIDE
       from the server side), full trust only (KY_E_TRUST), dev mode only (KY_E_DEV_ONLY). They draw nothing themselves: the pose
       provider reads what they set. */
    /* 1.1: validates the clip `text` as the loader validates a clip file and publishes it as the clip "<caller's id>:<name>" in a
       new registry snapshot, with no file written. A clip of that id that a file gives is replaced for as long as the game runs
       (the file is read again if the game restarts). `name` is the part of the id after the colon: 1 to 64 characters of a-z,
       0-9, '_', '-' and '.'. A bad `text` or `name` is KY_E_INVALID_ARG, nothing changes, and `err` (may be NULL; `err_cap` bytes,
       cut and terminated) holds the errors, one per line, as the loader logs them: "<source>:<line>: <path>: <message>". */
    KyubuResult (KYUBU_CALL* animation_define_from_text)(KyubuModHandle self, const char* name, const char* text, char* err,
                                                         uint32_t err_cap);
    /* 1.1: the preview clock. The local player is drawn in the pose of the clip `clip_id` at `t_ms` (0 or more, finite) milliseconds,
       whatever its real mode, until animation_preview_clear. No ability starts. Calling it again moves the clock. KY_E_NOT_FOUND for a
       clip that is not in the registry, KY_E_INVALID_ARG for a NULL id or a `t_ms` below 0 or not finite. */
    KyubuResult (KYUBU_CALL* animation_preview)(KyubuModHandle self, const char* clip_id, double t_ms);
    /* 1.1: turns the preview clock off: the local player is drawn in the game's pose again. KY_OK when it was off already. */
    KyubuResult (KYUBU_CALL* animation_preview_clear)(KyubuModHandle self);
    /* ---- game API ---- (the animation binding: docs/game-api.md; 1.1, appended after animation_preview_clear). Any trust level, either side. */
    /* 1.1: binds the clip `clip_id` ("demo:slam") to the ability `ability_id`; the ability is drawn with the clip while it runs. One clip
       per ability: binding again replaces the first. The ability must be the caller's own and a mod's (define it first, with ability_define):
       KY_E_NAMESPACE for another mod's, KY_E_INVALID_ARG for a vanilla ability or a NULL argument, KY_E_NOT_FOUND for an ability or a clip that
       does not exist (the reason names the id). Works in any phase after the ability exists. A server side only records the binding, so that
       the registry can give the clip's duration and markers; it draws nothing. On the client side, KY_E_UNAVAILABLE when the pose provider's
       entries (game_available("animation_pose")) are not verified for the game build. */
    KyubuResult (KYUBU_CALL* ability_animation_bind)(KyubuModHandle self, const char* ability_id, const char* clip_id);
    /* ---- game API ---- (the UI scene tree and the render device: docs/game-api.md; 1.1, appended after ability_animation_bind). Client
       side only (KY_E_SIDE from the server side), any trust level, on the main thread (KY_E_UNSAFE from another), and KY_E_UNAVAILABLE
       when the `ui` primitive's entries are not verified for the game build. They read; none of them changes the game. */
    /* 1.1: the `nth` (0 first) node named `name` in a walk of the scene tree from its root, in the order the nodes are drawn in.
       Names repeat (every layer of the title logo has a C), so a caller that wants the one it means counts, or walks down from a
       parent. KY_E_NOT_FOUND when fewer than nth + 1 nodes have that name, KY_E_PHASE before the engine exists, KY_E_INVALID_ARG for a
       NULL name or a `size` of `out` below 8. */
    KyubuResult (KYUBU_CALL* ui_node_find)(KyubuModHandle self, const char* name, uint32_t nth, KyubuUiNode* out);
    /* 1.1: describes the node at `node`, an address that ui_node_find, ui_node_child or a draw hook gave (0: the root). The address is
       accepted only when the tree holds it (its parent links lead to the root and each node on the way is in its parent's child list):
       KY_E_GONE for one it does not, such as a node that was freed. Errors as for ui_node_find. */
    KyubuResult (KYUBU_CALL* ui_node_get)(KyubuModHandle self, uintptr_t node, KyubuUiNode* out);
    /* 1.1: the `index`th (0 first) child of `node` (0: the root), in drawing order. KY_E_NOT_FOUND past the last child (the first 256 of
       a node are reachable); otherwise as for ui_node_get. */
    KyubuResult (KYUBU_CALL* ui_node_child)(KyubuModHandle self, uintptr_t node, uint32_t index, KyubuUiNode* out);
    /* 1.1: the game's Direct3D 9 device (an IDirect3DDevice9*, not reference counted: do not Release it) and the size in pixels that
       the engine draws into, which is the window's client area. The same values as the `render.*` events carry, for a mod that is not
       inside one (a hooked draw call, a task on the main thread). KY_E_PHASE before the device exists, KY_E_INVALID_ARG for a NULL
       `out`. */
    KyubuResult (KYUBU_CALL* render_get)(KyubuModHandle self, KyubuRenderData* out);
    /* ---- game API ---- (the game's particles: docs/game-api.md; 1.1, appended after render_get). Client side only (KY_E_SIDE from the
       server side), any trust level, and KY_E_UNAVAILABLE when the `particles` primitive's entries are not verified for the game build. */
    /* 1.1: starts one of the game's own particle effects at `p->pos`. The effect is put on the output of the next World step, the way the
       game's hits and spells put theirs, so it plays with the game's own particles. It is local: a joined client's effect is not sent to the
       server or the other players. KY_E_INVALID_ARG for a NULL `p`, a `size` below the fields up to `spreading`, a number that is not
       finite, a `count`, `scale`, `spreading`, `type` or colour out of its range (the log names the field); KY_E_REFUSED when too many
       are waiting for the next step (512; a mod that makes more than that in one step asks again after it); and the game API's guard
       (docs/game-api.md, "Result codes"). */
    KyubuResult (KYUBU_CALL* particle_spawn)(KyubuModHandle self, const KyubuParticle* p);
    /* ---- game API ---- (lights: docs/game-api.md; 1.1, appended after particle_spawn). Client side only (KY_E_SIDE from the server
       side), any trust level, and KY_E_UNAVAILABLE when the `lights` primitive's entries are not verified for the game build. A light
       is local: it is drawn by the client that made it and sent to no one. The lights of a mod come before the game's own when the
       game picks which to use (the models take 10, each terrain region 16). */
    /* 1.1: starts a light (KyubuLight) and puts its id (1 or more) in `*out_id`. It shows from the next frame on. KY_E_INVALID_ARG
       for a NULL `l` or `out_id`, a `size` below the fields up to `fade_ms`, flags other than 0, a number that is not finite, or a
       radius, colour or fade out of its range (the log names the field); KY_E_REFUSED when KY_LIGHT_MAX lights are alive; and the
       game API's guard (docs/game-api.md, "Result codes"). */
    KyubuResult (KYUBU_CALL* light_spawn)(KyubuModHandle self, const KyubuLight* l, uint32_t* out_id);
    /* 1.1: gives the light `id` of this mod all the fields of `*l` (move it every frame to make it follow something); its life, when
       `life_ms` is not 0, counts again from now. KY_E_NOT_FOUND when no light of this mod has that id (it ended, or another mod's);
       the checks of light_spawn otherwise. */
    KyubuResult (KYUBU_CALL* light_set)(KyubuModHandle self, uint32_t id, const KyubuLight* l);
    /* 1.1: ends the light `id` of this mod now. KY_E_NOT_FOUND when no light of this mod has that id. */
    KyubuResult (KYUBU_CALL* light_remove)(KyubuModHandle self, uint32_t id);

    /* ---- mod management ---- (1.2, appended after light_remove). Listing and
       hashing what was found in mods\ at boot. None of them load, unload or change anything, and all three work on
       both sides. They return KY_E_DENIED unless the caller has full trust and manage_mods = true in its mod.toml
       (the refusal is logged once per mod and function). */
    /* 1.2: how many packages mods_get describes. 0 when the caller is denied. */
    uint32_t (KYUBU_CALL* mods_count)(KyubuModHandle self);
    /* 1.2: fills `out` with the `index`th package of mods\, one per package found at boot, in discovery order.
       KY_E_NOT_FOUND past the last one, KY_E_INVALID_ARG for a NULL `out` or a `size` below the fields up to
       `path` (dependency_count and dependent_count are always written, the arrays when `size` covers them). */
    KyubuResult (KYUBU_CALL* mods_get)(KyubuModHandle self, uint32_t index, KyubuModInfo* out);
    /* 1.2: SHA-256 of the package of `id` into `out` (32 bytes). A zip hashes its whole file. A folder hashes a
       canonical listing: each file's relative path with `/`, its size and its own SHA-256, in path order, one line
       each (`"<path> <size> <hex>\n"`), the digest of that text. The same rule kcat uses, with a shared test
       vector. Computed on the first request and cached by path, size and modification time. KY_E_NOT_FOUND when no
       package in mods\ has that id, KY_E_INVALID_ARG for a NULL argument. */
    KyubuResult (KYUBU_CALL* mods_package_hash)(KyubuModHandle self, const char* id, uint8_t out[32]);
    /* 1.2: how many options `id` declares in its config.toml. 0 for a package with no config.toml, 0 when the
       caller is denied. The declaration of a package that is not loaded is parsed on request. */
    uint32_t (KYUBU_CALL* mods_option_count)(KyubuModHandle self, const char* id);
    /* 1.2: fills `out` with the `index`th declared option of `id`, in file order: the declaration and the value
       in use. KY_E_NOT_FOUND past the last option, when `id` names no package or declares no options;
       KY_E_INVALID_ARG for a NULL argument; KY_E_INTERNAL when the declaration itself does not parse. */
    KyubuResult (KYUBU_CALL* mods_option_get)(KyubuModHandle self, const char* id, uint32_t index, KyubuOptionInfo* out);
    /* 1.2: checks a value given as text by the same rules as the player's options file (parse_value_text, then
       the declaration's limits). Nothing is saved. KY_E_NOT_FOUND for an unknown `id` or `key`;
       KY_E_INVALID_ARG when the text is not a value of the option (the reason goes to the log, one line). */
    KyubuResult (KYUBU_CALL* mods_option_check)(KyubuModHandle self, const char* id, const char* key, const char* value);
    /* 1.2: sets an option of any package now. For a loaded mod exactly as its own config_set: validated,
       saved, `config.changed` on the next frame. For a package that is not loaded the options file is written
       (created with every default when it does not exist), and the mod stays as it was. */
    KyubuResult (KYUBU_CALL* mods_option_set)(KyubuModHandle self, const char* id, const char* key, const char* value);
    /* 1.2: rereads mods\: a package added since boot is listed by mods_get with the state `new` (or
       `failed`, with the error), a package whose folder or zip is gone with the state `missing`. Nothing is
       loaded, unloaded or changed. KY_E_DENIED unless the caller has full trust and manage_mods = true. */
    KyubuResult (KYUBU_CALL* mods_rescan)(KyubuModHandle self);
    /* 1.2: queues one change and rewrites kyubu\pending.toml in full; no other file changes. A config value
       is checked when queued (KY_E_INVALID_ARG, nothing changes); a `from` outside kyubu\staging or kyubu\backup,
       an id that is not a mod id or a version that is not semver are KY_E_INVALID_ARG too. KY_E_NOT_FOUND for a
       config op naming no installed package and no staged install in the queue; KY_E_TOO_LARGE past 64 ops. */
    KyubuResult (KYUBU_CALL* mods_queue)(KyubuModHandle self, const KyubuModOp* op);
    /* 1.2: empties the queue and deletes kyubu\pending.toml. KY_OK when there was nothing to clear. */
    KyubuResult (KYUBU_CALL* mods_queue_clear)(KyubuModHandle self);
    /* 1.2: how many changes are queued now. 0 when the caller is denied. */
    uint32_t (KYUBU_CALL* mods_queue_count)(KyubuModHandle self);
    /* 1.2: fills `out` with the `index`th queued change, in the order it was queued; KY_E_NOT_FOUND past the
       last one, KY_E_INVALID_ARG for a NULL `out`. */
    KyubuResult (KYUBU_CALL* mods_queue_get)(KyubuModHandle self, uint32_t index, KyubuModOp* out);
    /* 1.2: restarts the game: starts the same Cube.exe with the same arguments and working folder, then asks
       the game to quit by its own quit flag, so Shutdown runs as for a normal exit; the new process waits up to
       10 s for this one to end before it opens the log. Returns KY_OK when the restart is under way (the caller
       is about to be shut down; a second call changes nothing). KY_E_DENIED unless the caller has full trust
       and manage_mods = true; KY_E_SIDE on Server.exe; KY_E_PHASE before GameReady, in a joined game or with a
       world loaded (nothing is started); KY_E_UNAVAILABLE when the game controller is unknown; KY_E_INTERNAL
       when the process cannot be started. */
    KyubuResult (KYUBU_CALL* game_restart)(KyubuModHandle self);

    /* ---- game API ---- (creature flags: docs/game-api.md; 1.3, appended after game_restart) */
    /* 1.3: sets a creature's KyubuCreatureFlags (all of them at once; 0 clears). The creature must be one the calling
       side owns. The flags are the loader's: they end with the
       creature or the world. A mod that applies a status (snare, freeze, launch, pull) must check KY_CREATURE_UNSTOPPABLE
       in creature_get and do nothing. KY_CREATURE_ROOTED (10.3) works on both exes; the other two on Cube.exe only, so on
       Server.exe a call with them is KY_E_UNAVAILABLE. KY_E_INVALID_ARG for a bit that is not defined (nothing changes); KY_E_GONE,
       KY_E_SIDE (a creature the other side owns); and the guard's. */
    KyubuResult (KYUBU_CALL* creature_set_flags)(KyubuModHandle self, KyubuCreature c, uint32_t flags);

    /* ---- game API ---- (creature bodies: docs/game-api.md; 1.4, appended after creature_set_flags; Cube.exe only for now) */
    /* Defines a body from a rig text, one model slot per rig node that has a model, and clips. KY_OK with the id in *out;
       KY_E_INVALID_ARG when refused, the reason in `why` (cut to why_cap; may be NULL): a rig the Animator's check refuses, a
       piece that has no model or whose slot is not loaded, a clip that fails the clip check or writes a pose value that no rig
       node reads. KY_E_UNAVAILABLE on a build without the primitive. Any side; no world is needed. */
    KyubuResult (KYUBU_CALL* body_define)(KyubuModHandle self, const KyubuBodyDesc* desc, KyubuBody* out, char* why, uint32_t why_cap);
    /* The name of piece (kind 0) or clip (kind 1) number `index` of a body in `buf`. KY_E_NOT_FOUND past the last. */
    KyubuResult (KYUBU_CALL* body_name)(KyubuModHandle self, KyubuBody body, uint32_t kind, uint32_t index, char* buf, uint32_t cap);
    /* Attaches a body to a creature with a scale (blocks per voxel), or detaches (body 0). While attached the creature's own parts
       are not drawn and the body's pieces are, in every pass; the body ends with the creature. KY_E_GONE, KY_E_NOT_FOUND (no such
       body), KY_E_INVALID_ARG (scale not above 0). */
    KyubuResult (KYUBU_CALL* creature_body_attach)(KyubuModHandle self, KyubuCreature c, KyubuBody body, float scale);
    /* Plays a clip by name from start_ms; KY_BODY_LOOP in `flags` loops it; fade_ms cross-fades from the clip before (0: at once).
       KY_E_NOT_FOUND for no body attached or no such clip. */
    KyubuResult (KYUBU_CALL* creature_body_play)(KyubuModHandle self, KyubuCreature c, const char* clip, float start_ms, uint32_t flags, float fade_ms);
    /* Sets the offset of a pose value (part 0 to 5: root, body, head, hand_r, hand_l, tail; channel 0 pos, 1 rot), added to the clip's,
       in weight group `group` (0 to 7). v NULL clears every offset. */
    KyubuResult (KYUBU_CALL* creature_body_offset)(KyubuModHandle self, KyubuCreature c, uint32_t part, uint32_t channel, const float* v, uint32_t group);
    /* Sets the weight (0 to 1) of an offset group; every group starts at 1. */
    KyubuResult (KYUBU_CALL* creature_body_weight)(KyubuModHandle self, KyubuCreature c, uint32_t group, float weight);
    /* Reads the playing clip into *state (may be NULL) and the markers passed since the last read into `markers` (cap entries; *n
       gets how many were returned; the rest stay for the next read). The clock runs with the creature's draw. */
    KyubuResult (KYUBU_CALL* creature_body_read)(KyubuModHandle self, KyubuCreature c, KyubuBodyState* state, KyubuBodyMarker* markers, uint32_t cap, uint32_t* n);
    /* The world position in blocks (x east, y north, z up) of the point p (voxels of the piece's model) on a piece, for the playing pose
       (clip NULL) or for a clip alone at t_ms, at the creature's place and yaw. Either side. */
    KyubuResult (KYUBU_CALL* creature_body_point)(KyubuModHandle self, KyubuCreature c, const char* piece, const float* p, const char* clip, float t_ms, float* out);
    /* 1.4, appended last: sets a creature's body yaw (degrees, counter-clockwise from north; the position is creature_teleport's). Either
       side, for a creature the side owns. KY_E_INVALID_ARG when yaw is not finite; KY_E_GONE, KY_E_SIDE; and the guard's. */
    KyubuResult (KYUBU_CALL* creature_set_yaw)(KyubuModHandle self, KyubuCreature c, float yaw);
    /* Appended last: binds the clip `clip_id` to the ability `ability_id` for one creature,
       named by its game id (KyubuCreatureInfo.id): that creature is drawn with it, and its steps' markers come from it, while it runs
       the ability; every other creature keeps the ability's own clip (ability_animation_bind). NULL `clip_id` drops the creature's
       binding. A binding lasts until it is dropped, the creature is destroyed or the world is left. The checks and refusals are
       ability_animation_bind's; KY_E_INVALID_ARG for creature id 0. Any trust level, either side, any thread. */
    KyubuResult (KYUBU_CALL* ability_animation_bind_for)(KyubuModHandle self, const char* ability_id, uint64_t creature_id,
                                                          const char* clip_id);
    /* Appended last: sets the milliseconds of cooldown the creature `c` has left for the
       ability `number` (1 to 255): 0 gives the cooldown back. The game's cooldown map is written when it has an entry for the
       number (the game makes one at the ability's first World step; none is made here). On Server.exe it also sets when the
       server admits a remote player's start of the ability again, so a server module that gives a cooldown back (a fizzled charge,
       as its client does) keeps the next start from being refused. Either side, for a creature the side owns (on Server.exe,
       every creature). KY_E_INVALID_ARG for number 0 or above 255 or ms above KY_ABILITY_COOLDOWN_MAX; KY_E_GONE, KY_E_SIDE;
       and the guard's. */
    KyubuResult (KYUBU_CALL* ability_cooldown_set)(KyubuModHandle self, KyubuCreature c, uint32_t number, uint32_t ms);
    /* Appended last: the block at block x, y, z (x east, y north, z up; one block is 65,536
       units) of the calling side's World, in `out`: the stored block of a loaded zone, the game's solid block under a column, its
       water block above a column at z 0 and below, else air (cube::World::getBlock's rules). KY_E_NOT_FOUND when the point is in
       no loaded zone ("unknown": never read it as air), outside 0 to 2^24 - 1 in x or y included; KY_E_INVALID_ARG when `out` is
       NULL; and the guard's. Either side, on the game thread (a World step, frame.begin, sim.tick). */
    KyubuResult (KYUBU_CALL* world_block)(KyubuModHandle self, int32_t x, int32_t y, int32_t z, KyubuBlock* out);
    /* Appended last: `attacker` (0 for none) hits `target` through the game's own
       cube::World::hitCreature, as a melee hit does: armor (resistance with KY_HIT_MAGIC), dodge, block, mana shield, the hit
       flash, the damage number on the step's output, kills, XP and threat. The stun and knock of `hit` replace the game's own.
       `*landed` (may be NULL) is 1 when the hit went through, 0 when it was void (a dead target), dodged or blocked. Only inside a
       World step (sim.world_step, or later in the same step): else KY_E_PHASE. On a joined client the hit is not applied there
       but sent to the server, like the game's own. KY_E_INVALID_ARG for a bad `hit`; KY_E_GONE; and the guard's. Either side. */
    KyubuResult (KYUBU_CALL* creature_hit)(KyubuModHandle self, KyubuCreature attacker, KyubuCreature target, const KyubuHit* hit,
                                           int* landed);
    /* Appended last: reads a creature's KyubuCreatureState into `out` (out->size set by the
       caller; out->fields gets KY_STATE_ALL). Any creature of the calling side's World. KY_E_INVALID_ARG for a NULL or short `out`;
       KY_E_GONE; and the guard's. Either side, on the game thread. */
    KyubuResult (KYUBU_CALL* creature_state_get)(KyubuModHandle self, KyubuCreature c, KyubuCreatureState* out);
    /* Appended last: writes the parts of `in` that in->fields names, for a creature the side
       owns. A rooted creature (KY_CREATURE_ROOTED) is still held where it is at the next move step, whatever is written here.
       KY_E_INVALID_ARG for a NULL or short `in`, a field bit that is not defined, or a value that is not finite; KY_E_GONE, KY_E_SIDE;
       and the guard's. Either side, on the game thread. */
    KyubuResult (KYUBU_CALL* creature_state_set)(KyubuModHandle self, KyubuCreature c, const KyubuCreatureState* in);
    /* Appended last: moves up to `max` of the projectile packets the joined clients sent
       since the last take into `out` (each out[i].size set by the caller), oldest first; `*count` gets how many. The game's own
       packet is untouched: the server still relays it to the other clients. Packets are kept only from a mod's first call on, at
       most 256 (past that the oldest go). KY_E_INVALID_ARG for a NULL `count`, a NULL `out` with `max` above 0, or a short
       out[i]; and the guard's. Server.exe only, on the game thread. */
    KyubuResult (KYUBU_CALL* shot_take)(KyubuModHandle self, KyubuShot* out, uint32_t max, uint32_t* count);
    /* Appended last: copies one cube::Projectile (`len` KY_SHOT_DATA_SIZE bytes) into the
       server World's projectile list, with the game's own push. The World's projectile step flies it from the next step on, stops
       it on blocks and makes its hits; it is not sent to the clients (send nothing twice: the client's own packet is relayed).
       Only inside a World step (sim.world_step, or later in the same step): else KY_E_PHASE. KY_E_INVALID_ARG for a NULL `data`
       or another `len`; and the guard's. Server.exe only. */
    KyubuResult (KYUBU_CALL* projectile_push)(KyubuModHandle self, const uint8_t* data, uint32_t len);
    /* Appended last: the block calls of worldgen.zone. They work on the zone being generated (the
       zone of the event this thread is in: block x, y from zone_x * 256 and zone_y * 256, 256 columns each way) and on the side
       the event was raised on; outside the event they return KY_E_PHASE, from a handle of the other side KY_E_SIDE. They take no
       lock and touch only that zone. A write is the game's own cube::World::setBlock: a column grows up or down to hold z (rock
       fills the blocks it grows down by), air above a column is not stored, and at z 0 and below an empty block is stored as
       water. Writes outside the zone's columns or outside KY_WORLDGEN_Z_MIN to KY_WORLDGEN_Z_MAX are not made: they are counted,
       and the count is logged once per zone. */
    /* Reads the block at x, y, z of the zone into `out`, with world_block's rules (solid under a column, air or water above).
       KY_E_NOT_FOUND when x, y is outside the zone; KY_E_INVALID_ARG for a NULL `out`; KY_E_PHASE, KY_E_SIDE. */
    KyubuResult (KYUBU_CALL* worldgen_block_get)(KyubuModHandle self, int32_t x, int32_t y, int32_t z, KyubuBlock* out);
    /* Writes one block. KY_E_REFUSED, nothing written, when x, y is outside the zone or z outside the range; KY_E_INVALID_ARG
       for a NULL `block`; KY_E_PHASE, KY_E_SIDE. */
    KyubuResult (KYUBU_CALL* worldgen_block_set)(KyubuModHandle self, int32_t x, int32_t y, int32_t z, const KyubuBlock* block);
    /* Writes `block` to every cell of the box min <= c < max (x, y, z), clipped to the zone and the z range. `*written` and
       `*clipped` (each may be NULL) get how many cells were written and how many were left out. KY_OK also when all were clipped;
       KY_E_INVALID_ARG for a NULL `block`, a box with max < min on an axis, or one of more than 2^24 cells; KY_E_PHASE, KY_E_SIDE. */
    KyubuResult (KYUBU_CALL* worldgen_fill)(KyubuModHandle self, int32_t x0, int32_t y0, int32_t z0, int32_t x1, int32_t y1, int32_t z1,
                                            const KyubuBlock* block, uint32_t* written, uint32_t* clipped);
    /* Stamps `model` turned by `rotation` quarter turns counter-clockwise about z (0 to 3; any int, taken mod 4), with the lowest
       corner of the turned model at x, y, z. flags: KY_STAMP_AIR, KY_STAMP_INTERIOR. `*written` and `*clipped` as worldgen_fill's
       (empty voxels skipped count in neither). KY_E_INVALID_ARG for a NULL or short `model`, a side outside 1 to
       KY_STAMP_MAX_SIDE, NULL voxels or an unknown flag; KY_E_PHASE, KY_E_SIDE. */
    KyubuResult (KYUBU_CALL* worldgen_stamp)(KyubuModHandle self, const KyubuVoxelModel* model, int32_t x, int32_t y, int32_t z,
                                             int32_t rotation, uint32_t flags, uint32_t* written, uint32_t* clipped);
    /* Appended last: what the game puts into a zone besides blocks, added from worldgen.zone (same
       rules: the zone being generated, the event's side, KY_E_PHASE outside it, KY_E_SIDE from the other side's handle). They are
       added before the zone's saved state is applied, so the saved state of an object (an opened chest, an open door) is kept as
       for the game's own. KY_E_REFUSED when the position is outside the zone or the z range. */
    /* Adds an object (the game's cube::ZoneObject: door, chest, furniture, trap) with an empty inventory. `*index` (may be NULL)
       gets its index in the zone's object list. KY_E_INVALID_ARG for a NULL or short `object`, a type outside 0 to 127, a box side
       outside 0 to 64, a state above 2. */
    KyubuResult (KYUBU_CALL* worldgen_object_add)(KyubuModHandle self, const KyubuWorldgenObject* object, uint32_t* index);
    /* Adds a light (the game's cube::Plant, as its wall torches are): a model drawn without collision, lit with KY_WG_LIGHT_LIT.
       KY_E_INVALID_ARG for a NULL or short `light`, a type outside 0 to 127, a scale outside (0, 4], a colour outside 0 to 4, an
       unknown flag. */
    KyubuResult (KYUBU_CALL* worldgen_light_add)(KyubuModHandle self, const KyubuWorldgenLight* light);
    /* Adds a creature spawn (the game's cube::Spawn, dressed and equipped the game's way for its entity type and level). It is
       kept when the game refreshes the zone's population. Only where the event runs on the side that owns creatures (Server.exe,
       single-player Cube.exe): a joined Cube.exe's event gets KY_E_SIDE. `*creature_id` (may be NULL) gets the id the creature
       will have. KY_E_REFUSED also past KY_WORLDGEN_SPAWNS_MAX spawns in the zone, or when the zone's own spawns leave no
       free id; KY_E_INVALID_ARG for a NULL or short `spawn`, a level below 1, a hostile type 0 or above 255, a power_base above 4,
       a negative radius. */
    KyubuResult (KYUBU_CALL* worldgen_spawn_add)(KyubuModHandle self, const KyubuWorldgenSpawn* spawn, int64_t* creature_id);
    /* Appended last: the terrain queries of worldgen.zone (same rules: KY_E_PHASE outside it). */
    /* The ground at block column x, y: `*z` gets the z of the highest solid block (a kind other than air and water), so the block
       at z is solid and the one above it is not. Without flags, from the zone's own blocks as the game left them (trees, houses
       and dungeons included); KY_E_NOT_FOUND outside the zone. With KY_GROUND_TERRAIN, from the game's terrain function
       (cube::World::terrainHeight with no zone): floor(height) + 1, the top of a plain column before trees, cliffs, rivers and
       buildings; any column whose region is loaded (the event's own region always is), else KY_E_NOT_FOUND. It is computed from
       the seed and the loaded regions' records, so a column near a region whose records are not loaded yet may get another
       answer later. KY_E_INVALID_ARG for a NULL `z` or an unknown flag.
       1.7: KY_GROUND_BELOW searches down from the z `*z` holds (the answer is never above it) and KY_GROUND_NO_TREES passes
       trunks and leaves, both for the zone's own blocks; neither goes with KY_GROUND_TERRAIN. */
    KyubuResult (KYUBU_CALL* worldgen_ground_height)(KyubuModHandle self, int32_t x, int32_t y, uint32_t flags, int32_t* z);
    /* What the game put in the zone being generated: its map cell and its scenery record. KY_E_INVALID_ARG for a NULL or short
       `out`. */
    KyubuResult (KYUBU_CALL* worldgen_site)(KyubuModHandle self, KyubuWorldgenSite* out);
    /* ---- structures ---- (appended last; docs/game-api.md, docs/structures.md). Data and the custom
       generators' builder: no game memory, either side. */
    /* Lays the caller's structure `id` (its own, without the "<mod id>:" prefix) with `generator` instead of the grower; NULL gives
       the grower back. The structure file's pieces, rules, terrain and placement stand; the layout is validated as the grower's
       (an invalid attempt is retried, the last marked failed and not built). Layouts already made are dropped. KY_E_NOT_FOUND
       when the caller has no such structure; KY_E_INVALID_ARG for a NULL `id`. */
    KyubuResult (KYUBU_CALL* structure_register)(KyubuModHandle self, const char* id, KyubuStructureGenerator generator, void* user);
    /* The builder calls: only with the builder of the generator call this thread is in (else KY_E_PHASE). Indices: a piece is an
       index of the structure's pieces, a placed piece an index of the layout's, a connector an index of the piece's. */
    /* The attempt: the anchor and its number. KY_E_INVALID_ARG for a NULL or short `out`. */
    KyubuResult (KYUBU_CALL* structure_builder_attempt)(KyubuModHandle self, KyubuStructureBuilder* b, KyubuStructureAttempt* out);
    /* A number in [0, bound) from the attempt's generator (the whole 32 bits for bound 0), the same on every build. */
    KyubuResult (KYUBU_CALL* structure_builder_random)(KyubuModHandle self, KyubuStructureBuilder* b, uint32_t bound, uint32_t* out);
    /* The index of piece `name`; of connector `name` of piece `piece`. KY_E_NOT_FOUND when absent. */
    KyubuResult (KYUBU_CALL* structure_builder_piece)(KyubuModHandle self, KyubuStructureBuilder* b, const char* name, int32_t* index);
    KyubuResult (KYUBU_CALL* structure_builder_connector)(KyubuModHandle self, KyubuStructureBuilder* b, uint32_t piece,
                                                          const char* name, int32_t* index);
    /* Puts piece `piece` turned by `rotation` quarter turns with the lowest corner of the turned piece at x, y, z. `*placed` (may be
       NULL) gets its index in the layout. KY_E_NOT_FOUND for an unknown piece. */
    KyubuResult (KYUBU_CALL* structure_builder_place)(KyubuModHandle self, KyubuStructureBuilder* b, uint32_t piece, int32_t x,
                                                      int32_t y, int32_t z, int32_t rotation, int32_t* placed);
    /* Puts piece `piece` so that its connector `conn` meets connector `at_conn` of placed piece `at` face to face (`rotation` turns
       a vertical pair only). KY_E_REFUSED when the connectors cannot meet (kinds, facings, sizes); KY_E_NOT_FOUND for a wrong
       index. */
    KyubuResult (KYUBU_CALL* structure_builder_attach)(KyubuModHandle self, KyubuStructureBuilder* b, uint32_t at, uint32_t at_conn,
                                                       uint32_t piece, uint32_t conn, int32_t rotation, int32_t* placed);
    /* Closes connector `at_conn` of placed piece `at` with its kind's cap piece (growth.cap). As attach. */
    KyubuResult (KYUBU_CALL* structure_builder_cap)(KyubuModHandle self, KyubuStructureBuilder* b, uint32_t at, uint32_t at_conn,
                                                    int32_t* placed);
    /* Whether piece `piece` placed so would fit: KY_FITS_ bits in `*flags`. Nothing is placed. */
    KyubuResult (KYUBU_CALL* structure_builder_fits)(KyubuModHandle self, KyubuStructureBuilder* b, uint32_t piece, int32_t x,
                                                     int32_t y, int32_t z, int32_t rotation, uint32_t* flags);
    /* The connectors of placed pieces that meet no other: pairs[2 i] the placed piece, pairs[2 i + 1] the connector, at most `max`
       pairs; `*count` gets how many there are. KY_E_INVALID_ARG for a NULL `count`, or NULL `pairs` with `max` above 0. */
    KyubuResult (KYUBU_CALL* structure_builder_open)(KyubuModHandle self, KyubuStructureBuilder* b, uint32_t* pairs, uint32_t max,
                                                     uint32_t* count);
    /* A box of one block, min <= c < max; an air block carves. Stamped before the pieces (terrain.h's order). */
    KyubuResult (KYUBU_CALL* structure_builder_fill)(KyubuModHandle self, KyubuStructureBuilder* b, int32_t x0, int32_t y0, int32_t z0,
                                                     int32_t x1, int32_t y1, int32_t z1, const KyubuBlock* block);
    /* A prop, after the placed pieces' own. KY_E_INVALID_ARG for a NULL or short `prop`, a NULL or empty kind, a box side below 1,
       a facing outside 0 to 5, NULL params with a count above 0. */
    KyubuResult (KYUBU_CALL* structure_builder_prop)(KyubuModHandle self, KyubuStructureBuilder* b, const KyubuStructureProp* prop);
    /* Marks the attempt failed (`reason` may be NULL; it goes to the log). */
    KyubuResult (KYUBU_CALL* structure_builder_fail)(KyubuModHandle self, KyubuStructureBuilder* b, const char* reason);
    /* ---- game API ---- (the structure queries: docs/game-api.md, appended after structure_builder_fail). */
    /* The grid-placed instances of structure `id` ("<mod id>:<id>", or NULL for every structure) whose anchor column lies within
       `radius` blocks of column x, y (each axis), nearest first, at most `max`; `*count` gets how many there are. An anchor whose
       region is not loaded is listed KY_INSTANCE_UNCHECKED: it may be rejected once the region is. On the game thread or inside
       worldgen.zone; radius 0 to 65,536. KY_E_NOT_FOUND for an unknown id; KY_E_INVALID_ARG for a NULL `count`, NULL `out` with
       `max` above 0, a short out[i], a radius outside the range; KY_E_PHASE when no world is loaded. */
    KyubuResult (KYUBU_CALL* structure_find)(KyubuModHandle self, const char* id, int32_t x, int32_t y, int32_t radius,
                                             KyubuStructureInstance* out, uint32_t max, uint32_t* count);
    /* The layout of the instance of structure `id` anchored at column x, y (an anchor structure_find lists), as the zones build it:
       `*out` its box and counts, pieces[0 .. max) its placed pieces; `*count` (may be NULL) gets their number. KY_E_NOT_FOUND for an
       unknown id or a column that holds no instance; KY_E_UNAVAILABLE when the anchor's region is not loaded; KY_E_INVALID_ARG for
       a NULL or short `out`, NULL `pieces` with `max` above 0, a short pieces[i]. On the game thread or inside worldgen.zone. */
    KyubuResult (KYUBU_CALL* structure_layout)(KyubuModHandle self, const char* id, int32_t x, int32_t y, KyubuStructureLayout* out,
                                               KyubuStructurePiece* pieces, uint32_t max, uint32_t* count);
    /* Appended last: the speed the clips of a creature's body run at (0 to 8; 1 as written, the start; 0
       holds the pose): a clip ends and passes its markers at their times / rate, and a clip that is fading out runs at the same
       rate. The rate is the body's: it stays through creature_body_play until it is set again. KY_E_NOT_FOUND for no body
       attached; KY_E_INVALID_ARG for a rate outside 0 to 8; KY_E_GONE; and the guard's. Either side. */
    KyubuResult (KYUBU_CALL* creature_body_rate)(KyubuModHandle self, KyubuCreature c, float rate);
    /* Appended last: removes the plants (the game's cube::Plant: grass, flowers, reeds, torches) of
       the zone being generated whose position lies in the block box min[3] to max[3], both ends included (a plant stands at its
       base: a grass blade on the ground block at z is at z + 1). Plants are not blocks, so a write that cuts the ground leaves
       the grass over it hanging in the air; this takes them away. `*removed` (may be NULL) gets how many went. Only inside
       worldgen.zone (KY_E_PHASE outside it); either side. KY_E_INVALID_ARG for a NULL min or max, or a min above its max. */
    KyubuResult (KYUBU_CALL* worldgen_plants_remove)(KyubuModHandle self, const int32_t min[3], const int32_t max[3], uint32_t* removed);

    /* Appended last: the render-loop draw hook. Client side only (KY_E_SIDE from the server; the sites are
       mapped for Cube.exe only); needs the `render_draw` primitive (KY_E_UNAVAILABLE).
       render_draw_register: `fn(frame, user)` is called once a frame at the end of the plant pass, while a world is entered, for as long as
       the mod is loaded (it goes with its mod; the world being left does not end it). `*out_id` gets the id. KY_E_INVALID_ARG for a NULL
       fn or out_id; KY_E_REFUSED when KY_DRAW_CALLBACK_MAX are registered. A callback that registers or unregisters takes effect next frame.
       render_draw_unregister: KY_E_NOT_FOUND for an id that is not this mod's.
       render_model_draw: draws the game's model `model_slot` (0 to KY_MODEL_SLOT_MAX - 1) at `world` (16 floats, the game's row layout, in
       the moved space) with the frame's tint and `opacity` (0 to 1), as the game draws a plant. Only inside a draw callback with the
       `frame` it was given (KY_E_PHASE otherwise). KY_E_INVALID_ARG for a bad slot, a NULL world, a non-finite entry or an opacity out of
       range; KY_E_NOT_FOUND when the slot holds no model. */
    KyubuResult (KYUBU_CALL* render_draw_register)(KyubuModHandle self, KyubuDrawFn fn, void* user, KyubuId* out_id);
    KyubuResult (KYUBU_CALL* render_draw_unregister)(KyubuModHandle self, KyubuId id);
    KyubuResult (KYUBU_CALL* render_model_draw)(KyubuModHandle self, const KyubuDrawFrame* frame, int32_t model_slot, const float world[16], float opacity);

    /* Appended (API 1.5; a 1.5 loader built before them has a shorter table, so check the size): worldgen_block_get and
       worldgen_block_set for many blocks in one call, with the same rules and the same phase. worldgen_blocks_get fills each cell's
       `block`; KY_E_NOT_FOUND, with nothing read, when a cell's column is outside the zone. worldgen_blocks_set writes the cells in
       order; those outside the zone or the z range are not made, and `*written` (may be NULL) counts the ones that were. */
    KyubuResult (KYUBU_CALL* worldgen_blocks_get)(KyubuModHandle self, KyubuWorldgenCell* cells, uint32_t count);
    KyubuResult (KYUBU_CALL* worldgen_blocks_set)(KyubuModHandle self, const KyubuWorldgenCell* cells, uint32_t count, uint32_t* written);

    /* Appended (API 1.5; an earlier 1.5 loader has a shorter table, so check the size): render_model_draw with the terrain's lighting
       (KyubuModelLook). The same rules as render_model_draw; KY_E_INVALID_ARG as well for a NULL or short look, an unknown flag, or an
       opacity, block_light or shininess outside 0 to 1. The shader is put back when the callbacks end or a plain render_model_draw follows. */
    KyubuResult (KYUBU_CALL* render_model_draw_look)(KyubuModHandle self, const KyubuDrawFrame* frame, int32_t model_slot, const float world[16], const KyubuModelLook* look);

    /* Appended (API 1.5; an earlier 1.5 loader has a shorter table, so check the size): the least ambient light of a creature's body,
       0 (the start: the game's lighting) to 1. Only the body's draw changes; attaching a body again clears it. Client only. KY_E_NOT_FOUND
       with no body, KY_E_INVALID_ARG for a fill outside 0 to 1. */
    KyubuResult (KYUBU_CALL* creature_body_fill)(KyubuModHandle self, KyubuCreature c, float fill);

    /* Appended (API 1.5; an earlier 1.5 loader has a shorter table, so check the size): item_define gives an item kind the mod's name and
       model (KyubuItemDef). Client only (Cube.exe draws and names items). KY_E_INVALID_ARG for a key the game names itself, for a type
       other than a consumable (1, sub_type 10 and above) or a pet item (19), or for a bad name or model; KY_E_NAMESPACE for a model
       outside the caller's namespace; KY_E_CONFLICT when another mod defined the key; KY_E_UNAVAILABLE when the build lacks the mapping. */
    KyubuResult (KYUBU_CALL* item_define)(KyubuModHandle self, const KyubuItemDef* def);

    /* Appended (API 1.5; an earlier 1.5 loader has a shorter table, so check the size): item_on_use sets (or, with fn NULL, removes) the
       callback of an item kind this mod defined with item_define, with exactly the same type, sub_type and material. Using such an item
       (the quick item key, the bag click, the ring menu) runs `fn` on the game thread instead of the game's eat or drink action, after the
       game's own stun test (a stunned player uses nothing and the callback does not run); the stack loses one item only when `fn` returns
       nonzero. One callback per key; a later call replaces it. Client only. KY_E_INVALID_ARG for a type other than a consumable (1),
       KY_E_NOT_FOUND when this mod defined no such key, KY_E_CONFLICT when another mod did, KY_E_UNAVAILABLE when the build lacks the mapping. */
    KyubuResult (KYUBU_CALL* item_on_use)(KyubuModHandle self, int32_t type, int32_t sub_type, int32_t material, KyubuItemUseFn fn, void* user);

    /* Appended (API 1.5; check the size): world_drop_item drops an item on the ground with the game's own drop (cube::World::dropItem), so it
       rests on the ground at `pos` (three int64, 65,536 to the block; it falls to the solid block below), is saved with its zone, reaches
       joined clients and is picked up with the interact key. The item is a KyubuItem (as creature_give_item takes it). Server side only:
       a joined client has none (KY_E_SIDE). Only inside a World step (sim.world_step, or later in the same step): else KY_E_PHASE.
       KY_E_NOT_FOUND when the zone of `pos` is not loaded, KY_E_INVALID_ARG for a bad item or a NULL `pos`, KY_E_UNAVAILABLE when the
       build lacks the mapping (Server.exe has none yet). */
    KyubuResult (KYUBU_CALL* world_drop_item)(KyubuModHandle self, const KyubuItem* item, const int64_t* pos);

    /* Appended (API 1.5; check the size): creature_pet_item_get reads the pet item of any creature (equipment slot 12) as this side's copy of
       the creature holds it, into `out` (the caller sets out->size = sizeof(KyubuItem)). An empty slot reads as type 0 with everything else
       zero. Both sides; a read, so no owner check. KY_E_INVALID_ARG for a NULL or too small `out`, KY_E_NOT_FOUND for a creature that is
       gone, KY_E_UNAVAILABLE when the build lacks the field mappings. */
    KyubuResult (KYUBU_CALL* creature_pet_item_get)(KyubuModHandle self, KyubuCreature c, KyubuItem* out);

    /* Appended (API 1.5; check the size): creature_combat_target gives in *out the id of the creature the game's combat AI targets for `c`, 0 for
       none: a pet (hostile type 5) with its owner in the World takes what the owner has hit most; any other creature takes the top of its
       threat map. It is worked out from the creature's fields, so it answers while `c` is rooted. Server side only (KY_E_SIDE elsewhere).
       KY_E_INVALID_ARG for a NULL `out`, KY_E_NOT_FOUND for a creature that is gone, KY_E_UNAVAILABLE when the build lacks the mapping. */
    KyubuResult (KYUBU_CALL* creature_combat_target)(KyubuModHandle self, KyubuCreature c, int64_t* out);

    /* Appended (API 1.5; check the size): creature_box_set writes the hit box of a creature (`appearance.scale`, blocks, centred on the position;
       the value creature_state_get returns as `box`) from `box[3]` = {x, y, z}. Each side must be 0.05 to 64. Only the creature's own side may
       write it (the owner check of creature_state_set); the game may reset it at a rebuild, so write it again on creature.pet_built.
       KY_E_INVALID_ARG for a NULL `box` or a side outside the range (NaN included), KY_E_NOT_FOUND for a creature that is gone, KY_E_SIDE for
       a creature of the other side, KY_E_UNAVAILABLE when the build lacks the field mapping. */
    KyubuResult (KYUBU_CALL* creature_box_set)(KyubuModHandle self, KyubuCreature c, const float* box);

    /* Appended (API 1.5; check the size): creature_pet_item_equip does what the game's click on the pet slot does for the local player `c`:
       the item in its pet slot (equipment slot 12), if there is one, goes whole into the bags with the game's own insert (its upgrades and
       the name kept in them survive; a bag with no empty slot grows, so this never reports full), then `item` is written to the slot. The
       game's World step sees the slot change and rebuilds the companion (creature.pet_built). `item` must be type 19 (a pet). Client side
       only (the bags and the slot are the client's own; KY_E_SIDE elsewhere). KY_E_INVALID_ARG for a bad item or one that is not a pet,
       KY_E_NOT_FOUND for a creature that is gone, KY_E_UNAVAILABLE when the build lacks the insert (Server.exe). Nothing is changed on a refusal. */
    KyubuResult (KYUBU_CALL* creature_pet_item_equip)(KyubuModHandle self, KyubuCreature c, const KyubuItem* item);

    /* Appended (API 1.5; check the size): pet_ride_rule sets (or, with fn NULL, removes) this mod's rule for the pets whose entity type is
       `entity_type`. The game's test is_pet_race, which the "[R] Ride" prompt, each riding step and the pet tooltip's "Ridable" line call, is
       detoured: the game's yes stands, and where it says no the rule of the race is asked; a nonzero answer from `fn` makes it yes everywhere.
       The query names the local player's companion of that race (0 when there is none). The game's other conditions stay: the Pet Riding skill
       (at least one point), the local player's own pet, hostile type pet, hp not below 0. One rule per type; a later call by the same mod
       replaces it. Client side only. KY_E_INVALID_ARG for a type outside 19 to 255, KY_E_CONFLICT when another mod holds the type,
       KY_E_UNAVAILABLE when the build lacks the mapping. A mod's rules end with the mod. */
    KyubuResult (KYUBU_CALL* pet_ride_rule)(KyubuModHandle self, int32_t entity_type, KyubuRideRuleFn fn, void* user);

    /* Appended (API 1.5; check the size): the player's stamina, 0 to 1: the HUD's stamina bar (drawn while below 1), which climbing, gliding
       fast, swimming and the dodge spend. It is not the riding stamina (the drops under the pet). creature_stamina_get reads it into `out`;
       creature_stamina_set writes it for a creature the client side owns (a value outside 0 to 1, or NaN, is KY_E_INVALID_ARG). The game's
       step refills it at 0.1 a second unless the creature is gliding or on a wall, so a mod that holds a value writes it every step. It is
       neither saved nor sent to other players. Client side only (KY_E_SIDE elsewhere); KY_E_UNAVAILABLE when the build lacks the mapping. */
    KyubuResult (KYUBU_CALL* creature_stamina_get)(KyubuModHandle self, KyubuCreature c, float* out);
    KyubuResult (KYUBU_CALL* creature_stamina_set)(KyubuModHandle self, KyubuCreature c, float value);

    /* ---- world options (1.6) ----------------------------------------------------------- */
    /* Options a mod declares with scope = "world" (docs/config.md): they belong to a world, not to the player. The mod
       that declares one reads it with config_get_* as any option and needs nothing here. These are for a mod that shows
       them, such as a world-creation screen. Either side; check `size` first.
       world_option_count / world_option_get list the world options of all loaded mods, in load order and, per mod, in the
       order declared. KY_E_NOT_FOUND past the last; KY_E_INVALID_ARG for a NULL out.
       world_option_read gives the value stored for the world named `world` (the default when it stores none) as the text
       world_option_store takes: "true", "16", "fire". KY_E_BUFFER when it does not fit.
       world_option_store stores a value for a world by name, which works before the world is first loaded (a screen's
       choice at creation). It applies at the next load of the world. A world with no save yet starts from the defaults
       and what is stored this way: files left by an earlier world of that name are set aside.
       Both: KY_E_INVALID_ARG for a NULL or a name that is not a world's; KY_E_NOT_FOUND when no loaded mod `mod` has the
       world option `key`. Store: KY_E_INVALID_ARG for a value not allowed, KY_E_UNSAFE when the world's file is not
       valid TOML. */
    uint32_t    (KYUBU_CALL* world_option_count)(KyubuModHandle self);
    KyubuResult (KYUBU_CALL* world_option_get)(KyubuModHandle self, uint32_t index, KyubuWorldOptionInfo* out);
    KyubuResult (KYUBU_CALL* world_option_read)(KyubuModHandle self, const char* world, const char* mod, const char* key, char* buf, uint32_t cap);
    KyubuResult (KYUBU_CALL* world_option_store)(KyubuModHandle self, const char* world, const char* mod, const char* key, const char* value);

    /* ---- game API ---- (1.6: creature lists, threat, names, equipment; appended after world_option_store, check api->size first) */

    /* 1.6: the creatures of the calling side's World that match `query` (NULL: all of them), by ascending game id. Up to `cap` handles go
       to `out` (NULL when cap is 0); *count receives how many match, which may be more than cap. The handles are the calling side's. Both
       sides. KY_E_INVALID_ARG for a NULL count, a NULL out with cap above 0, a short query or a radius that is not a number or below 0. */
    KyubuResult (KYUBU_CALL* creature_list)(KyubuModHandle self, const KyubuCreatureQuery* query, KyubuCreature* out, uint32_t cap,
                                            uint32_t* count);

    /* 1.6: the threat map of `c` as this side holds it: whom `c` is angry at, by ascending id. Up to `cap` entries go to `out`; *count
       receives how many there are. The game may keep entries of 0. A monster's map is run by the side that runs the monster, so a
       joined client's copy says little. Both sides. KY_E_GONE, KY_E_INVALID_ARG, KY_E_INTERNAL when the map cannot be read. */
    KyubuResult (KYUBU_CALL* creature_threat_list)(KyubuModHandle self, KyubuCreature c, KyubuThreat* out, uint32_t cap, uint32_t* count);

    /* 1.6: the reverse: the creatures of the calling side's World whose threat map holds `target`, each entry's id the holder's and value
       the threat it holds, by ascending holder id. `radius` (blocks from `target`) limits the search; 0 searches the whole World. Both
       sides. Errors as creature_threat_list's. */
    KyubuResult (KYUBU_CALL* creature_threats_on)(KyubuModHandle self, KyubuCreature target, float radius, KyubuThreat* out, uint32_t cap,
                                                  uint32_t* count);

    /* 1.6: sets the threat `c` holds for the creature with game id `id`, adding the entry when there is none, through the game's own map.
       The calling side must own `c`. Both sides. KY_E_INVALID_ARG for a value that is not finite; KY_E_GONE, KY_E_SIDE. */
    KyubuResult (KYUBU_CALL* creature_threat_set)(KyubuModHandle self, KyubuCreature c, int64_t id, float value);

    /* 1.6: removes the entry `c` holds for `id`, with the game's own erase. The calling side must own `c`. Both sides.
       KY_E_NOT_FOUND when there is no entry; KY_E_GONE, KY_E_SIDE. */
    KyubuResult (KYUBU_CALL* creature_threat_erase)(KyubuModHandle self, KyubuCreature c, int64_t id);

    /* 1.6: sets the factor of the creature's maximum health (KyubuCreatureInfo.hp_multiplier). It does not change hp. The calling side
       must own `c`; the game may write the field again when it rebuilds the creature. Both sides. KY_E_INVALID_ARG for a factor that is
       not above 0 and at most 1,000,000; KY_E_GONE, KY_E_SIDE. */
    KyubuResult (KYUBU_CALL* creature_hp_multiplier_set)(KyubuModHandle self, KyubuCreature c, float multiplier);

    /* 1.6: the creature's name as this side holds it, NUL-terminated, into `out` of `cap` bytes (17 always fits; a creature without a
       name gives ""). Both sides. KY_E_INVALID_ARG for a NULL out or a cap the name does not fit; KY_E_GONE. */
    KyubuResult (KYUBU_CALL* creature_name_get)(KyubuModHandle self, KyubuCreature c, char* out, uint32_t cap);

    /* 1.6: writes the creature's name, at most 15 bytes. The calling side must own `c`. Both sides. The write is to this side's copy: a
       local player's name is also what the game saves in the character. KY_E_INVALID_ARG for a NULL or longer name; KY_E_GONE, KY_E_SIDE. */
    KyubuResult (KYUBU_CALL* creature_name_set)(KyubuModHandle self, KyubuCreature c, const char* name);

    /* 1.6: the item in equipment slot `slot` (0 to 12; 12 is the pet item) of any creature, as this side's copy holds it, into `out`
       (the caller sets out->size = sizeof(KyubuItem)). An empty slot reads as type 0 with everything else zero. Both sides; a read, so no
       owner check. KY_E_INVALID_ARG for a slot above 12 or a NULL or too small `out`; KY_E_GONE. */
    KyubuResult (KYUBU_CALL* creature_equipment_get)(KyubuModHandle self, KyubuCreature c, uint32_t slot, KyubuItem* out);

    /* 1.6: the damage, armor, resistance and riding speed the game computes for `c`, into `out` (out->size set by the caller). Both
       sides; a read, so no owner check. KY_E_INVALID_ARG for a NULL or short `out`; KY_E_GONE. */
    KyubuResult (KYUBU_CALL* creature_stats_get)(KyubuModHandle self, KyubuCreature c, KyubuCreatureStats* out);

    /* 1.6: writes to *out 1 when the game counts `a` and `b` as enemies (what its combat AI may pick as a target), else 0. Both sides.
       KY_E_INVALID_ARG for a NULL `out`; KY_E_GONE. */
    KyubuResult (KYUBU_CALL* creature_is_enemy)(KyubuModHandle self, KyubuCreature a, KyubuCreature b, int32_t* out);

    /* 1.6: gives `c` `amount` experience and runs the game's level-up (each level taken raises the level and fills the hp). The calling
       side must own `c`. Both sides. KY_E_INVALID_ARG for an amount below 1 or one that overflows; KY_E_GONE, KY_E_SIDE. */
    KyubuResult (KYUBU_CALL* creature_xp_add)(KyubuModHandle self, KyubuCreature c, int32_t amount);

    /* 1.6: sets this mod's rule over the game's maximum health of every creature (one per mod and side; NULL removes it). Rules run in
       the order they were set, each given the last one's result. Both sides; in single-player set it on both for the shown and the run
       health to agree (one rule is enough in Cube.exe: it sees both Worlds' creatures). KY_E_UNAVAILABLE. */
    KyubuResult (KYUBU_CALL* creature_max_hp_rule)(KyubuModHandle self, KyubuMaxHpRuleFn fn, void* user);

    /* 1.6: sets this mod's rule over the kind line of the name tag of the creature looked at (one per mod; NULL removes it). Rules run
       in the order they were set. Client only. KY_E_UNAVAILABLE, KY_E_SIDE. */
    KyubuResult (KYUBU_CALL* creature_name_tag_rule)(KyubuModHandle self, KyubuNameTagFn fn, void* user);

    /* ---- game API ---- (1.6: sound, options, time of day, camera; appended after creature_name_tag_rule, check api->size first) */
    /* 1.6: plays a file of the game's sound archive by name: a mod's own assets/sounds/<name> (16-bit PCM wav, Kyubu serves it from
       data2.db) or one of the game's ("smash1.wav"). The game's engine keeps a loaded sound by name. `s` NULL: volume 1, pitch 1, no
       place. It is local: nothing is sent to other players. Client only, on the main thread. KY_E_NOT_FOUND when the engine loads no
       such file, KY_E_PHASE before the game has a sound engine, KY_E_INVALID_ARG, KY_E_SIDE, KY_E_UNSAFE, KY_E_UNAVAILABLE. */
    KyubuResult (KYUBU_CALL* sound_play)(KyubuModHandle self, const char* name, const KyubuSound* s);
    /* 1.6: plays one of the game's own sounds by id (0 is hit.wav), through the game's own play function. With KY_SOUND_AT it is heard
       from `pos` as the game's sounds are (silent past 100 blocks from the camera), without it at the camera. The same rules and
       results as sound_play. */
    KyubuResult (KYUBU_CALL* sound_play_game)(KyubuModHandle self, uint32_t id, const KyubuSound* s);
    /* 1.6: the value of the player's option KY_OPTION_*, 0 to 100, into *value (for a mod that plays its own audio; sound_play already
       applies the sound volume). Client only, on the main thread. KY_E_INVALID_ARG, KY_E_PHASE, KY_E_SIDE, KY_E_UNSAFE,
       KY_E_UNAVAILABLE. */
    KyubuResult (KYUBU_CALL* game_option_get)(KyubuModHandle self, uint32_t option, int32_t* value);
    /* 1.6: the time of day of the calling side's World in milliseconds from midnight, 0 to 86400000. Both sides. */
    KyubuResult (KYUBU_CALL* world_time_get)(KyubuModHandle self, int32_t* ms_of_day);
    /* 1.6: sets it (0 to 86400000). The day count does not change. The side that runs the World owns its time: a joined client's call
       is KY_E_SIDE (call it on the server; the clients get it with the server's next time packet). KY_E_INVALID_ARG, KY_E_SIDE. */
    KyubuResult (KYUBU_CALL* world_time_set)(KyubuModHandle self, int32_t ms_of_day);
    /* 1.6: where the camera is and looks, into `out` (out->size set by the caller). Client only, on the main thread.
       KY_E_INVALID_ARG, KY_E_PHASE, KY_E_SIDE, KY_E_UNSAFE, KY_E_UNAVAILABLE. */
    KyubuResult (KYUBU_CALL* camera_get)(KyubuModHandle self, KyubuCamera* out);

    /* ---- game API ---- (1.6: the game's own interface; appended after camera_get, check api->size first). Client only, any trust
       level, on the main thread (KY_E_UNSAFE from another). A node is named by its address, from ui_node_find, ui_node_child,
       ui_node_game, ui_node_clone or ui_widget_create; one the interface no longer holds is KY_E_GONE. The game's scene is built
       once, at startup; a copy lives until the game ends, and the loader hides a mod's copies and widgets when the mod is
       unloaded. KY_E_UNAVAILABLE when the entries a function needs are not verified for the game build. A function that changes
       the tree or a node is KY_E_UNSAFE inside a KyubuUiDrawFn. */
    /* 1.6: a node the game itself keeps, by the name Kyubu's mapping gives its cube::GameController field (docs/game-api.md lists
       them), including the templates the game holds outside the scene to copy its panels and buttons from. KY_E_NOT_FOUND for
       another name, KY_E_PHASE before the game made the node. */
    KyubuResult (KYUBU_CALL* ui_node_game)(KyubuModHandle self, const char* key, KyubuUiNode* out);
    /* 1.6: copies `node` and everything under it with the game's own clone, under `parent` (0: the root), drawn after the
       parent's other children, and stores the copy in *out. A copy keeps no click handlers. KY_E_GONE, KY_E_INVALID_ARG. */
    KyubuResult (KYUBU_CALL* ui_node_clone)(KyubuModHandle self, uintptr_t node, uintptr_t parent, uintptr_t* out);
    /* 1.6: moves `node` under `parent` (0: the root) and draws it after the parent's other children (give the parent it already
       has to bring it to the front). KY_E_INVALID_ARG when `parent` is the node or under it, or the node is the root. */
    KyubuResult (KYUBU_CALL* ui_node_set_parent)(KyubuModHandle self, uintptr_t node, uintptr_t parent);
    /* 1.6: shows (1) or hides (0) the node and what is under it. The game itself switches some of its own panels again. */
    KyubuResult (KYUBU_CALL* ui_node_set_visible)(KyubuModHandle self, uintptr_t node, int visible);
    /* 1.6: sets a text (UTF-8, up to 1023 bytes). With `child` NULL, every text of the node and under it; else every text of
       the nodes named `child` at or under the node, and under them. */
    KyubuResult (KYUBU_CALL* ui_node_set_text)(KyubuModHandle self, uintptr_t node, const char* child, const char* utf8);
    /* 1.6: reads the node's place into `out`: `fields` says what the node has. */
    KyubuResult (KYUBU_CALL* ui_node_transform_get)(KyubuModHandle self, uintptr_t node, KyubuUiTransform* out);
    /* 1.6: writes the members `in->fields` names: the size first, then the corner, the scale and the anchor. KY_E_INVALID_ARG
       for no field, a field the node cannot have (a corner or size without a widget) or a value that is not finite. */
    KyubuResult (KYUBU_CALL* ui_node_transform_set)(KyubuModHandle self, uintptr_t node, const KyubuUiTransform* in);
    /* 1.6: lengthens every mesh at and under `node` in its middle by `add_width` and `add_height` of its own units (negative
       shortens), so that its ends and corners keep their shape. The change adds to what was there. A copy has its own meshes.
       KY_E_NOT_FOUND when there is no mesh, KY_E_INVALID_ARG. */
    KyubuResult (KYUBU_CALL* ui_node_stretch)(KyubuModHandle self, uintptr_t node, float add_width, float add_height);
    /* 1.6: the look of the node's own text. KY_E_NOT_FOUND when the node's shape is not a text (look at its children). */
    KyubuResult (KYUBU_CALL* ui_text_style_get)(KyubuModHandle self, uintptr_t node, KyubuUiTextStyle* out);
    KyubuResult (KYUBU_CALL* ui_text_style_set)(KyubuModHandle self, uintptr_t node, const KyubuUiTextStyle* in);
    /* 1.6: where the mouse is in the frame of a widget node: 0, 0 is the widget's corner, so it is over the widget when both are
       from 0 up to its width and height. KY_E_INVALID_ARG for a node without a widget. */
    KyubuResult (KYUBU_CALL* ui_node_cursor)(KyubuModHandle self, uintptr_t node, float* x, float* y);
    /* 1.6: calls `fn` when the player clicks the widget node, with the game's own click handling (press and release on it, only
       while it is shown). *out is the handle for ui_remove. KY_E_CONFLICT when the widget already answers clicks (the game's own
       buttons do; copy one), KY_E_INVALID_ARG for a node without a widget. */
    KyubuResult (KYUBU_CALL* ui_node_on_click)(KyubuModHandle self, uintptr_t node, KyubuUiClickFn fn, void* user, KyubuId* out);
    /* 1.6: makes a node of the caller's own under `parent` (0: the root), drawn after the parent's other children, that calls
       `fn` each time the game draws it. *node is the new node (place and hide it with the ui_node_* calls), *out the handle for
       ui_remove. The widget ends with its node, which the game frees with its parent. */
    KyubuResult (KYUBU_CALL* ui_widget_create)(KyubuModHandle self, uintptr_t parent, KyubuUiDrawFn fn, void* user, uintptr_t* node,
                                               KyubuId* out);
    /* 1.6: draws a line in the game's font. Only inside a KyubuUiDrawFn or a title menu's draw: KY_E_PHASE elsewhere. */
    KyubuResult (KYUBU_CALL* ui_text_draw)(KyubuModHandle self, const KyubuUiText* text);
    /* 1.6: the width in pixels ui_text_draw gives `utf8` at `text_size`. KY_E_PHASE before the game has loaded its font. */
    KyubuResult (KYUBU_CALL* ui_text_width)(KyubuModHandle self, const char* utf8, float text_size, float* width);
    /* 1.6: adds a row to the title menu, above Exit, in the order added; the menu draws, highlights and clicks it as its own.
       *out is the handle for ui_remove. KY_E_TOO_LARGE past KY_TITLE_ITEMS_MAX rows, KY_E_INVALID_ARG. */
    KyubuResult (KYUBU_CALL* title_item_add)(KyubuModHandle self, const KyubuTitleItem* item, KyubuId* out);
    /* 1.6: 1 removes every row of the title menu and its clicks, for a mod that shows its own page there; 0 gives them back. The
       rows stay hidden while any mod asks. */
    KyubuResult (KYUBU_CALL* title_items_hide)(KyubuModHandle self, int hidden);
    /* 1.6: ends a click handler, a widget (its node is hidden) or a title row of the caller's. KY_E_NOT_FOUND for another id. */
    KyubuResult (KYUBU_CALL* ui_remove)(KyubuModHandle self, KyubuId id);
    /* 1.6: render_draw_register at a moment of the frame, KY_DRAW_*; render_draw_unregister ends it. */
    KyubuResult (KYUBU_CALL* render_draw_register_at)(KyubuModHandle self, uint32_t stage, KyubuDrawFn fn, void* user, KyubuId* out_id);
    /* 1.6: creature visuals, client side. They change what is drawn only, and end when the creature is gone, the world is left
       or the mod is unloaded. creature_set_tint multiplies the creature's colour by rgb (0 to KY_TINT_MAX each; the mods' tints
       multiply); NULL ends this mod's. */
    KyubuResult (KYUBU_CALL* creature_set_tint)(KyubuModHandle self, KyubuCreature creature, const float* rgb);
    /* 1.6: draws a model over the creature where the game draws its stun mark. model_slot -1 ends this mod's mark; max_scale
       above 0 caps its size (the game's own unit: hit box width x 0.1). The first mod's mark of a creature is drawn. */
    KyubuResult (KYUBU_CALL* creature_marker_set)(KyubuModHandle self, KyubuCreature creature, int32_t model_slot, float max_scale);
    /* 1.6: 1 draws the creature in the pose of its next draw until 0. The creature itself still moves and acts. */
    KyubuResult (KYUBU_CALL* creature_pose_freeze)(KyubuModHandle self, KyubuCreature creature, int frozen);
    /* 1.6: *id 0 makes a copy and writes its id; an id of this mod's moves it. Drawn every frame the creature is drawn. */
    KyubuResult (KYUBU_CALL* creature_copy_set)(KyubuModHandle self, KyubuCreature creature, const KyubuCreatureCopy* copy, KyubuId* id);
    KyubuResult (KYUBU_CALL* creature_copy_remove)(KyubuModHandle self, KyubuId id);
    /* 1.6: where a part was in the creature's last draw. KY_E_PHASE when it was not drawn lately. */
    KyubuResult (KYUBU_CALL* creature_part_transform)(KyubuModHandle self, KyubuCreature creature, uint32_t part, KyubuCreaturePart* out);
    /* 1.6: progression, items and the server (docs/game-api.md). */
    /* The four levels at which a region's missions and dungeons roll their "+N" (the game's 5, 10, 15, 19), each 0 to 127 and rising;
       NULL puts the game's back. Both sides; one mod at a time (KY_E_CONFLICT). Set it before a world is generated. */
    KyubuResult (KYUBU_CALL* area_plus_levels_set)(KyubuModHandle self, const int32_t* levels);
    /* Whether the player may use a consumable, asked when the game lists the usable ones (quick item, ring menu) and before it uses
       one: KY_RULE_*. Client side; one mod at a time; NULL removes. Runs inside the game's own code: no API calls from it. */
    KyubuResult (KYUBU_CALL* item_use_rule)(KyubuModHandle self, KyubuItemRuleFn rule, void* user);
    /* Whether a creature may equip an item, in place of the game's level and class test: KY_RULE_*. Client side, as item_use_rule. */
    KyubuResult (KYUBU_CALL* item_equip_rule)(KyubuModHandle self, KyubuItemRuleFn rule, void* user);
    /* The formulas a character knows (the items its crafting makes), index 0 to count-1. set writes type, sub_type, rarity, material,
       modifier and level of one formula. Client side. KY_E_NOT_FOUND: no character data, or an index out of range. */
    KyubuResult (KYUBU_CALL* creature_recipe_count)(KyubuModHandle self, KyubuCreature creature, uint32_t* out);
    KyubuResult (KYUBU_CALL* creature_recipe_get)(KyubuModHandle self, KyubuCreature creature, uint32_t index, KyubuItem* out);
    KyubuResult (KYUBU_CALL* creature_recipe_set)(KyubuModHandle self, KyubuCreature creature, uint32_t index, const KyubuItem* item);
    /* Ends a joined player's connection (the socket of net.connect or net.player_update). Server side. KY_E_NOT_FOUND: not a client. */
    KyubuResult (KYUBU_CALL* net_disconnect)(KyubuModHandle self, uintptr_t connection);
    /* Stocks the chest worldgen_object_add just added (its `index`, same event) with `count` (1 to 8) random items of `level`
       (1 to 32767) and `rarity` (0 to 4), made as the game makes a creature's loot, and sets its state to 2: it spills them when
       first opened. Only inside worldgen.zone. Cube.exe only. KY_E_NOT_FOUND: no object of that index; KY_E_INVALID_ARG: it is not
       a chest (type 10), or a number is out of range. */
    KyubuResult (KYUBU_CALL* worldgen_chest_stock)(KyubuModHandle self, uint32_t index, int32_t level, int32_t rarity, uint32_t count);
    /* ---- game API ---- (1.7: creature kinds, docs/game-api.md; appended after worldgen_chest_stock, check api->size first). Either
       side. */
    /* The kind id of a creature, written to buf with its end. KY_E_NOT_FOUND: the creature is of a type of the game's (or of a kind
       no mod registers any more). KY_E_BUFFER: cap is too small. */
    KyubuResult (KYUBU_CALL* creature_kind_of)(KyubuModHandle self, KyubuCreature creature, char* buf, uint32_t cap);
    /* The registered kinds, by id: index 0 and up until KY_E_NOT_FOUND. */
    KyubuResult (KYUBU_CALL* creature_kind_list)(KyubuModHandle self, uint32_t index, KyubuCreatureKind* out);
    /* ---- structures ---- (1.7: appended after creature_kind_list, check api->size first). */
    /* For a custom generator, in its call: the ground at column x, y from the game's terrain function, as KY_GROUND_TERRAIN gives it,
       for a layout that depends on the land round its anchor. Keep to columns of the anchor's region (64 zones, 16,384 blocks a
       side), which is held whenever the instance is laid: a column of a region that is not held gives 0 and the layout is dropped for
       that zone. KY_E_PHASE outside the generator; KY_E_INVALID_ARG for a NULL `z`. */
    KyubuResult (KYUBU_CALL* structure_builder_ground)(KyubuModHandle self, KyubuStructureBuilder* b, int32_t x, int32_t y, int32_t* z);
    /* ---- server ---- (1.8: appended after structure_builder_ground, check api->size first). */
    /* Whether this program's server guard is active (docs/sides-and-networking.md): *out is 1 on a Server.exe that checks what
       clients send with every part installed; 0 when it is turned off ([server] guard = false), when a part could not be
       installed, and on Cube.exe (a joined client cannot see the server's). Either side. KY_E_INVALID_ARG for a NULL out. */
    KyubuResult (KYUBU_CALL* server_guard_active)(KyubuModHandle self, uint32_t* out);
    /* The password of the server the game connects to next (docs/sides-and-networking.md): UTF-8, NULL or "" for none. Call it
       before the game connects. It is held until a connection made with it ends, or it is set again, and it is mixed into the
       version the client sends, so a server with no password, or with another one, refuses the join. Client side. KY_E_SIDE on
       Server.exe; KY_E_UNAVAILABLE: the version the game sends could not be patched, and nothing is held. */
    KyubuResult (KYUBU_CALL* join_password_set)(KyubuModHandle self, const char* password);

    /* ---- server ---- (1.9: the join gate and server folders; appended after join_password_set, check api->size first). */
    /* This program's join gate value (docs/sides-and-networking.md): the 32-bit value of the gate mods that loaded, the same for
       the same ids and versions on Cube.exe and Server.exe, 0 when there are none or the gate could not be put in place. A password
       does not change it. A client can join only a server with the same value. Either side. KY_E_INVALID_ARG for a NULL out. */
    KyubuResult (KYUBU_CALL* join_gate_value)(KyubuModHandle self, uint32_t* out);
    /* The gate mods that loaded, in load order: how many, and one of them (the caller sets out->size). KY_E_NOT_FOUND past the
       last; KY_E_INVALID_ARG for a NULL or short `out`. Either side. */
    uint32_t    (KYUBU_CALL* join_gate_mod_count)(KyubuModHandle self);
    KyubuResult (KYUBU_CALL* join_gate_mod_get)(KyubuModHandle self, uint32_t index, KyubuGateMod* out);
    /* The password this Server.exe asks of a client ([server] password), "" for none. Server.exe only (KY_E_SIDE on Cube.exe).
       Full trust and manage_mods = true (KY_E_DENIED). KY_E_UNSAFE: the file names a password that cannot be read, so the server
       lets nobody in; KY_E_BUFFER: cap is too small. */
    KyubuResult (KYUBU_CALL* server_password_get)(KyubuModHandle self, char* buf, uint32_t cap);

    /* The world options (scope = "world") of any installed package, loaded or not, as mods_option_count and mods_option_get give
       the player's options; `value` is the declared default. Full trust and manage_mods = true. */
    uint32_t    (KYUBU_CALL* mods_world_option_count)(KyubuModHandle self, const char* id);
    KyubuResult (KYUBU_CALL* mods_world_option_get)(KyubuModHandle self, const char* id, uint32_t index, KyubuOptionInfo* out);

    /* Server folders: <game>\servers\<folder>, made by the set-up script (`folder` is the name alone, not a path). All need full
       trust and manage_mods = true. Common errors: KY_E_INVALID_ARG for a name that is not a folder name or a NULL argument,
       KY_E_NOT_FOUND when there is no server folder of that name, KY_E_UNSAFE when a file of the folder cannot be read as what
       it is (nothing is written then), KY_E_INTERNAL when a file cannot be written. */
    /* Makes the folder's mods\ hold these installed packages, copied from the game's mods\ as they are now, and turns each on in
       the folder's config.toml. Other packages that were there go to the folder's kyubu\backup\server-mods\. The caller lists
       required dependencies too. KY_E_NOT_FOUND also for an id that is not installed; KY_E_CONFLICT when the folder's server
       is running or a package cannot be moved (nothing is changed). */
    KyubuResult (KYUBU_CALL* server_folder_mods_set)(KyubuModHandle self, const char* folder, const char* const* ids, uint32_t count);
    /* [server] password in the folder's kyubu\config.toml, NULL or "" for none, at most 128 bytes without control characters.
       The server reads it at its next start. */
    KyubuResult (KYUBU_CALL* server_folder_password_set)(KyubuModHandle self, const char* folder, const char* password);
    /* The folder's world: the seed in server.cfg. Set it before the folder's world options. When the folder has no world of that
       seed yet, its stored world options are kept for the world the server makes. */
    KyubuResult (KYUBU_CALL* server_folder_seed_set)(KyubuModHandle self, const char* folder, int32_t seed);
    /* *seed from server.cfg, *has_world 1 when that world has been made. KY_E_NOT_FOUND also when server.cfg holds no seed. */
    KyubuResult (KYUBU_CALL* server_folder_seed_get)(KyubuModHandle self, const char* folder, int32_t* seed, uint32_t* has_world);
    /* One option of a package for the server in this folder, given as mods_option_set takes it: a world option is stored for the
       folder's world (KY_E_PHASE before it has a seed), any other in the folder's kyubu\config\<mod>.toml. The package is the
       folder's, or the game's when the folder has none yet. KY_E_NOT_FOUND also for an unknown mod or key; KY_E_INVALID_ARG also
       for a value the option does not allow. A running server applies it at its next start. */
    KyubuResult (KYUBU_CALL* server_folder_option_set)(KyubuModHandle self, const char* folder, const char* mod, const char* key,
                                                       const char* value);
    /* The value stored there (the default when none), as server_folder_option_set takes it. KY_E_BUFFER when it does not fit. */
    KyubuResult (KYUBU_CALL* server_folder_option_get)(KyubuModHandle self, const char* folder, const char* mod, const char* key,
                                                       char* buf, uint32_t cap);

    /* ---- game API ---- (model props: docs/game-api.md; 1.10, appended after server_folder_option_get, check api->size first).
       Client side only (KY_E_SIDE from the server side), game thread, a world loaded (KY_E_PHASE), and KY_E_UNAVAILABLE when the
       `model_props` primitive's entries are not verified. The loader draws every mod's props from one draw callback of its own. */
    /* 1.10: replaces this mod's group `key` (any number the mod picks; keys are per mod) with `count` props, copied: `props` may be
       freed on return. A count of 0 ends the group. `group` may be NULL. KY_E_INVALID_ARG for a NULL props with a count above 0, a
       `size` below the fields up to `shininess`, an unknown flag, a number that is not finite, a scale of 0 or below, an opacity
       or shininess outside 0 to 1, a NULL or empty model, or a bad group (the log names the prop and the field); KY_E_NAMESPACE for
       a model of another mod's namespace; KY_E_REFUSED above KY_PROP_GROUP_MAX in the group or KY_PROP_MAX in all. A refused call
       leaves the old group. A model the registry does not hold is kept and not drawn (the log names it once). The group ends with
       its mod, a Lua reload of it and the world. */
    KyubuResult (KYUBU_CALL* prop_group_set)(KyubuModHandle self, uint64_t key, const KyubuModelProp* props, uint32_t count,
                                             const KyubuPropGroup* group);
    /* 1.10: ends this mod's group `key` now. KY_E_NOT_FOUND when this mod has no such group. */
    KyubuResult (KYUBU_CALL* prop_group_remove)(KyubuModHandle self, uint64_t key);

    /* ---- server ---- (1.10: appended after prop_group_remove, check api->size first). */
    /* 1.10: what this server answers a game that asks on its port what it is (docs/game-api.md, "server_info_set"; ServerX's
       name, description, players and mods). Copied; at most 4096 bytes, NULL or "" to answer nothing. The last call wins, whichever
       mod made it. Server only (KY_E_SIDE on Cube.exe); full trust and manage_mods = true (KY_E_DENIED); KY_E_TOO_LARGE. */
    KyubuResult (KYUBU_CALL* server_info_set)(KyubuModHandle self, const char* info);
} KyubuApi;

/* The payload of creature.pet_built, raised on the server side after the game built or rebuilt a companion from a pet
   item (a new pet, or a pet whose item or owner's Pet Taming changed), after the game's own writes, so a mod's writes stand until the next
   rebuild. A level above the owner's is capped by the game, which changes the item and rebuilds once more. The taming feed does not raise it.
   `owner` is 0 when the owner is not in the World. The handles are good for the call. */
typedef struct KyubuPetBuiltData {
    KyubuCreature owner;
    KyubuCreature creature;
    int64_t       owner_id;    /* the game ids */
    int64_t       creature_id;
    KyubuItem     item;        /* the owner's pet item as built (item.size is set) */
} KyubuPetBuiltData;

/* ------------------------------------------------------------------ mod entry points */
typedef struct KyubuModQuery {
    uint32_t size;              /* set by loader: sizeof(KyubuModQuery) */
    uint32_t api_version;       /* set by mod: KYUBU_API_VERSION it was built against */
    char id[33];                /* set by mod: must equal mod.toml id */
    uint32_t sides;             /* set by mod: KyubuSide bit mask of sides it has code for */
} KyubuModQuery;

/* Exported by every native mod DLL:
 *   KYUBU_EXPORT int  KYUBU_CALL kyubu_mod_query(KyubuModQuery* q);
 *   KYUBU_EXPORT int  KYUBU_CALL kyubu_mod_init(const KyubuApi* api, KyubuModHandle self, KyubuSide side);
 *   KYUBU_EXPORT void KYUBU_CALL kyubu_mod_shutdown(KyubuSide side);            (optional)
 * kyubu_mod_init is called once per logical side the mod's entry point applies to.
 */
typedef int  (KYUBU_CALL* KyubuModQueryFn)(KyubuModQuery* q);
typedef int  (KYUBU_CALL* KyubuModInitFn)(const KyubuApi* api, KyubuModHandle self, KyubuSide side);
typedef void (KYUBU_CALL* KyubuModShutdownFn)(KyubuSide side);

#ifdef __cplusplus
}
#endif
#endif /* KYUBU_API_H */
