// kyubu-structures, a mod's own code in the preview: the mod's DLL loaded into the
// tool and started as the loader starts it (kyubu_mod_query, then kyubu_mod_init on the server side), with a preview API table: the
// full-size KyubuApi in which every call refuses (KY_E_UNAVAILABLE, or 0 and NULL for the few that return no result code) except
// those a structure needs: log, subscribe, buffer_alloc and buffer_free, phase and current_side, structure_register and the
// structure_builder_* calls (on the structgen Builder, as the loader's), and the worldgen block, fill, ground and site calls on the
// zone of capworld.h's World being built. So the preview lays the structure with the mod's generator and runs its structure.built
// handler on the captured terrain: what the game would build.
//
// One host at a time (the API's calls find it through a global). The mod runs in the tool's process: a fault in it ends the tool.
#pragma once
#include <memory>
#include <string>
#include <vector>

#include "capworld.h"

namespace kstructures {

class ModHost {
public:
    ModHost();
    ~ModHost();
    ModHost(const ModHost&) = delete;
    ModHost& operator=(const ModHost&) = delete;

    // Loads and starts the DLL. False with `err` when it does not load, is not a Kyubu mod, or its init fails. A mod that refuses
    // to start for want of a call the preview refuses shows it in log().
    bool load(const std::string& dll, std::string* err);
    bool loaded() const;
    const std::string& mod_id() const;
    const std::string& path() const;

    // The generator the mod registered for structure `full_id` ("<mod id>:<id>"), wrapped for structgen; null when none.
    const sg::Generator* generator(const std::string& full_id) const;
    // Numbers the generator's attempts from 0 again (before each instance's layout, as the loader).
    void new_layout();
    // structure.built for one zone of `w`, with that zone as the zone being made (capworld's BuiltFn).
    void built(World& w, const KyubuStructureBuiltData& d);

    // The mod's log lines and the calls it made that the preview refused, in order.
    const std::vector<std::string>& log() const;
    std::vector<std::string> refused() const;   // "name (n times)"
    void clear_log();

    struct State;

private:
    std::unique_ptr<State> st_;
};

// The mod's DLL beside a structure file: <mod folder>/bin/<mod folder's name>.dll, for a file in <mod folder>/assets/structures/.
// Empty when there is none.
std::string mod_dll_for(const std::string& structure_path);

}  // namespace kstructures
