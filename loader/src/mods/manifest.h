#pragma once
#include "common.h"
#include "semver.h"

#include <map>

namespace kyubu {

struct Dependency {
    std::string id;
    VersionReq req;
    bool optional = false;
};

// One [[creature_kind]] table (docs/mods.md): a creature type of the mod's own.
struct CreatureKindDecl {
    std::string id;       // the kind's own id; "<mod id>:<id>" outside the mod
    std::string name;     // the name plate, 15 bytes at most
    std::string body;     // the name of a body this mod defines (body_define)
    int32_t like = -1;    // a vanilla cube::EntityType value whose traits it takes, -1 for none
    float size[3] = {0, 0, 0};   // the hit box, blocks
    float scale = 0;             // the body's blocks a voxel
    std::string clip;            // the body's clip before the mod plays one; empty for "idle", or the first
};

struct Manifest {
    std::string id;
    std::string name;
    Version version;
    VersionReq api_req;
    uint32_t sides = 0;                 // KyubuSide bit mask
    std::vector<std::string> authors;
    std::string description;
    std::vector<Dependency> dependencies;
    std::vector<Dependency> incompatible;
    std::vector<std::string> replaces;   // ids this mod was published as before (docs/mods.md)
    std::vector<std::string> load_after, load_before;
    bool requires_server = false;
    std::map<std::string, std::string> native;    // client/server/common -> relative path
    std::map<std::string, std::string> scripts;   // client/server/common -> relative path
    std::string assets = "assets";
    std::string symbols = "symbols";
    std::string trust = "full";
    bool gate = false;                   // a gate mod: its id and version feed the join gate
    bool manage_mods = false;            // 1.2: may call the mod-management members (API 1.2), full trust also required
    std::vector<CreatureKindDecl> creature_kinds;   // 1.6; a mod with one must be a gate mod

    // Parses mod.toml text. On failure returns nullopt and appends "key: message" errors.
    static std::optional<Manifest> parse(const std::string& text, const std::string& source,
                                         std::vector<std::string>& errors);
};

bool valid_mod_id(const std::string& id);
uint32_t parse_sides(const std::vector<std::string>& names, bool* ok);

}  // namespace kyubu
