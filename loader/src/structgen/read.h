// Structure generation, reading TOML values with errors that name the key (internal to structgen: piece.cpp and structure.cpp).
//
// Each reader returns false and records a reason in `Errors` when the value is wrong. Only the first error is kept, with the
// prefix that names the file or piece, so a message names its first cause: "piece 'room_a': weight must be ...".
#pragma once
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "structgen/piece.h"
#include "toml_config.h"

namespace kyubu::structgen::detail {

struct Errors {
    std::string prefix;   // "piece 'room_a': ", "cellar.structure.toml: "
    std::string first;
    bool fail(const std::string& what) {
        if (first.empty()) first = prefix + what;
        return false;
    }
};

std::string fmt_vec(Vec3i v);
std::string fmt_rgb(Rgb c);

// `where` is put before the key in the message: "connector #2: ", "growth.".
bool check_keys(const toml::table& t, std::initializer_list<std::string_view> allowed, const std::string& where, Errors& e);
bool read_ints(const toml::node* n, size_t count, std::vector<int64_t>* out);
bool read_rgb(const toml::node* n, const std::string& key, Rgb* out, Errors& e);
bool read_vec(const toml::node* n, const std::string& key, Vec3i* out, Errors& e);
// Absent is an empty list.
bool read_strings(const toml::node* n, const std::string& key, std::vector<std::string>* out, Errors& e);
// Absent leaves `out` as it is. An integer in [lo, hi].
bool read_uint(const toml::node* n, const std::string& key, uint32_t lo, uint32_t hi, uint32_t* out, Errors& e);
bool read_int(const toml::node* n, const std::string& key, int32_t lo, int32_t hi, int32_t* out, Errors& e);
bool read_bool(const toml::node* n, const std::string& key, bool* out, Errors& e);
// A non-empty string. Absent is an error.
bool read_name(const toml::node* n, const std::string& key, std::string* out, Errors& e);
bool read_dir(const toml::node* n, const std::string& key, Dir* out, Errors& e);
// A table of string values, sorted by key (toml++ keeps a table sorted). Absent is an empty list.
bool read_params(const toml::node* n, const std::string& key, std::vector<std::pair<std::string, std::string>>* out, Errors& e);
// One [[marker]] entry (the format of piece.h).
bool read_marker(const toml::table& t, const std::string& where, MarkerRule* m, Errors& e);
// The [[marker]] array of `t`, a colour listed twice refused. Absent is an empty table.
bool read_marker_table(const toml::table& t, std::vector<MarkerRule>* out, Errors& e);

// Calls fn(table, index) for each table of the [[key]] array of `t`; absent calls nothing.
template <class Fn>
bool each_table(const toml::table& t, const std::string& key, const std::string& shown, Errors& e, Fn&& fn) {
    const toml::node* n = t.get(key);
    if (!n) return true;
    const toml::array* a = n->as_array();
    if (!a || !a->is_array_of_tables()) return e.fail(shown + " must be written as [[" + shown + "]] tables");
    size_t i = 0;
    for (const toml::node& x : *a) {
        if (!fn(*x.as_table(), i)) return false;
        ++i;
    }
    return true;
}

}  // namespace kyubu::structgen::detail
