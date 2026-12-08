// Line-wise edits of kyubu/config.toml: one key changes, the comments and everything else stay as written.
#pragma once
#include "common.h"

namespace kyubu {

// What a key of config.toml accepts (a bool, or one of a fixed list of strings) and when a change takes effect.
struct LoaderKey {
    const char* section;           // "loader"
    const char* key;               // "log_level"
    bool boolean;                  // true/false; else one of `choices` (comma separated)
    const char* choices;
    bool client_only;              // refused on Server.exe
    bool applies_now;              // else at the next start
    const char* help;
};
const std::vector<LoaderKey>& loader_keys();
// "log_level" or "loader.log_level"; null when unknown or ambiguous.
const LoaderKey* find_loader_key(const std::string& name);
// The value as it is written in TOML ("true", "\"debug\""), or empty with *err set when the key does not accept it.
std::string loader_key_literal(const LoaderKey& k, const std::string& value, std::string* err);

// `section.key = literal` in `text` (a dotted section such as "mods.ascent" is one header): the line's value changes and its
// trailing comment stays; a missing key is added at the end of its section; a missing section at the end of the text. The
// line ending style of the text is kept.
std::string toml_set_in_section(const std::string& text, const std::string& section, const std::string& key, const std::string& literal);

}  // namespace kyubu
