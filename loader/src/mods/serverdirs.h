// What a server browser mod writes in a server folder (<game>/servers/<name>, made by the set-up script): its mods, its
// password, its world's seed and its options (API 1.9, server_folder_*). The file formats stay the loader's.
#pragma once
#include "common.h"

namespace kyubu {

inline constexpr size_t kServerPasswordMax = 128;

// One folder name under <game>/servers: no path, nothing Windows would strip or refuse.
bool valid_server_folder_name(const std::string& name);

// All of them: KY_E_INVALID_ARG for a bad name, KY_E_NOT_FOUND when <game>/servers/<name> is not a server folder.
// *err says why, for the log.
KyubuResult server_folder_mods_set(const std::string& name, const std::vector<std::string>& ids, std::string* err);
KyubuResult server_folder_password_set(const std::string& name, const std::string& password, std::string* err);
KyubuResult server_folder_seed_set(const std::string& name, int32_t seed, std::string* err);
KyubuResult server_folder_seed_get(const std::string& name, int32_t* seed, bool* has_world, std::string* err);
KyubuResult server_folder_option_set(const std::string& name, const std::string& mod, const std::string& key,
                                     const std::string& value, std::string* err);
KyubuResult server_folder_option_get(const std::string& name, const std::string& mod, const std::string& key, std::string* out,
                                     std::string* err);

}  // namespace kyubu
