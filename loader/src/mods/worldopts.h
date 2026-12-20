// World options (docs/config.md): options a mod declares with scope = "world". The host that
// runs a world keeps them beside its save, in Save/world_<name>.kyubu-options/<mod id>.toml. A mod reads them like any
// option (config_get_*): its own ModConfig holds the loaded world's value, and the default outside a world. A joined
// game asks the server on a reserved channel and keeps nothing.
#pragma once
#include "modconfig.h"

namespace kyubu {

// Names in "kyubu:" are the loader's: Channels::send refuses them from a mod.
inline constexpr const char* kWorldOptionsChannel = "kyubu:world_options";
inline constexpr int kWorldOptionAsks = 30;                  // questions to a server before giving up
inline constexpr uint64_t kWorldOptionAskEveryMs = 1000;

// A file in a world's options folder that says its files are meant for the world about to be made: another program wrote
// them (serverdirs.h), so they are not an earlier world's. Removed when the world is entered.
inline constexpr const char* kKeepOptionsMark = "keep-for-new-world";

bool valid_world_name(const std::string& world);             // names a world of this install, not a path
std::string world_db_path(const std::string& world);         // <game>/Save/world_<name>.db
std::string world_options_dir(const std::string& world);     // <game>/Save/world_<name>.kyubu-options
std::string world_db_path_in(const std::string& game_dir, const std::string& world);        // of another folder's world
std::string world_options_dir_in(const std::string& game_dir, const std::string& world);

// ---- the loaded world (game_hooks.cpp); each change of a value queues config.changed
// A world this host runs. `new_world`: its database did not exist, so files left by an earlier world of this name are
// moved aside (unless a screen has just stored values for it).
void world_options_enter(const std::string& world, bool new_world);
void world_options_join();                                   // a joined game: defaults until the server answers
void world_options_exit();                                   // back to the defaults
void world_options_attached(Mod* m);                         // a mod's config was read (again) inside a world

// ---- joined games
void world_options_poll(uint64_t now_ms);                    // Cube.exe, once a frame: asks until answered
// A message on kWorldOptionsChannel: on the server a question to answer, on the client the answer.
void world_options_message(KyubuSide side, uint32_t from_conn, const std::vector<uint8_t>& data);

// ---- changing and showing
// config_set of a world option: writes the loaded world's file; the value applies at the next load of the world.
KyubuResult world_option_set_loaded(Mod* m, const OptionDecl& d, const OptValue& v, std::string* err);
// The value stored for the loaded world, when this host runs one.
std::optional<OptValue> world_option_stored(Mod* m, const OptionDecl& d);
// One line of `config <mod>`.
std::string world_option_line(Mod* m, const OptionDecl& d);

// ---- for screens (KyubuApi::world_option_*)
// The world option number `index` among the loaded mods (in load order, options as declared); false past the last.
bool world_option_at(uint32_t index, Mod** mod, size_t* decl);
uint32_t world_option_total();
// The value stored for a world by name, as the text config_set takes ("true", "16", "fire").
KyubuResult world_option_read(const std::string& world, const std::string& mod_id, const std::string& key, std::string* out,
                              std::string* err);
// Stores one for a world by name, also before the world is first loaded.
KyubuResult world_option_store(const std::string& world, const std::string& mod_id, const std::string& key,
                               const std::string& value, std::string* err);

void world_options_reset_for_tests();                        // forgets the loaded world and the pending new worlds

}  // namespace kyubu
