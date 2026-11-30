#include "structgen/read.h"

#include <algorithm>

namespace kyubu::structgen::detail {

std::string fmt_vec(Vec3i v) {
    return "[" + std::to_string(v.x) + ", " + std::to_string(v.y) + ", " + std::to_string(v.z) + "]";
}
std::string fmt_rgb(Rgb c) { return std::to_string(c.r) + "," + std::to_string(c.g) + "," + std::to_string(c.b); }

bool check_keys(const toml::table& t, std::initializer_list<std::string_view> allowed, const std::string& where, Errors& e) {
    for (auto&& [k, v] : t) {
        (void)v;
        if (std::find(allowed.begin(), allowed.end(), k.str()) == allowed.end())
            return e.fail(where + "unknown key '" + std::string(k.str()) + "'");
    }
    return true;
}

bool read_ints(const toml::node* n, size_t count, std::vector<int64_t>* out) {
    const toml::array* a = n ? n->as_array() : nullptr;
    if (!a || a->size() != count) return false;
    out->clear();
    for (const toml::node& x : *a) {
        auto v = x.value<int64_t>();
        if (!x.is_integer() || !v) return false;
        out->push_back(*v);
    }
    return true;
}

bool read_rgb(const toml::node* n, const std::string& key, Rgb* out, Errors& e) {
    std::vector<int64_t> v;
    if (!read_ints(n, 3, &v)) return e.fail(key + " must be an array of three integers");
    for (int64_t c : v)
        if (c < 0 || c > 255) return e.fail(key + " has a channel outside 0 to 255");
    *out = {uint8_t(v[0]), uint8_t(v[1]), uint8_t(v[2])};
    return true;
}

bool read_vec(const toml::node* n, const std::string& key, Vec3i* out, Errors& e) {
    std::vector<int64_t> v;
    if (!read_ints(n, 3, &v)) return e.fail(key + " must be an array of three integers");
    for (int64_t c : v)
        if (c < -1000000 || c > 1000000) return e.fail(key + " is out of range");
    *out = {int32_t(v[0]), int32_t(v[1]), int32_t(v[2])};
    return true;
}

bool read_strings(const toml::node* n, const std::string& key, std::vector<std::string>* out, Errors& e) {
    out->clear();
    if (!n) return true;
    const toml::array* a = n->as_array();
    if (!a) return e.fail(key + " must be an array of strings");
    for (const toml::node& x : *a) {
        const auto* s = x.as_string();
        if (!s || s->get().empty()) return e.fail(key + " must be an array of non-empty strings");
        out->push_back(s->get());
    }
    return true;
}

bool read_uint(const toml::node* n, const std::string& key, uint32_t lo, uint32_t hi, uint32_t* out, Errors& e) {
    if (!n) return true;
    auto v = n->value<int64_t>();
    if (!n->is_integer() || !v || *v < int64_t(lo) || *v > int64_t(hi))
        return e.fail(key + " must be an integer from " + std::to_string(lo) + " to " + std::to_string(hi));
    *out = uint32_t(*v);
    return true;
}

bool read_int(const toml::node* n, const std::string& key, int32_t lo, int32_t hi, int32_t* out, Errors& e) {
    if (!n) return true;
    auto v = n->value<int64_t>();
    if (!n->is_integer() || !v || *v < lo || *v > hi)
        return e.fail(key + " must be an integer from " + std::to_string(lo) + " to " + std::to_string(hi));
    *out = int32_t(*v);
    return true;
}

bool read_bool(const toml::node* n, const std::string& key, bool* out, Errors& e) {
    if (!n) return true;
    if (!n->is_boolean()) return e.fail(key + " must be true or false");
    *out = n->as_boolean()->get();
    return true;
}

bool read_name(const toml::node* n, const std::string& key, std::string* out, Errors& e) {
    if (!n) return e.fail(key + " is missing");
    const auto* s = n->as_string();
    if (!s || s->get().empty()) return e.fail(key + " must be a non-empty string");
    *out = s->get();
    return true;
}

bool read_dir(const toml::node* n, const std::string& key, Dir* out, Errors& e) {
    const auto* s = n ? n->as_string() : nullptr;
    if (!s || !dir_from_name(s->get(), out)) return e.fail(key + " must be one of \"+x\" \"+y\" \"-x\" \"-y\" \"+z\" \"-z\"");
    return true;
}

bool read_params(const toml::node* n, const std::string& key, std::vector<std::pair<std::string, std::string>>* out, Errors& e) {
    out->clear();
    if (!n) return true;
    const toml::table* t = n->as_table();
    if (!t) return e.fail(key + " must be a table of strings");
    for (auto&& [k, v] : *t) {
        const auto* s = v.as_string();
        if (!s) return e.fail(key + "." + std::string(k.str()) + " must be a string");
        out->emplace_back(std::string(k.str()), s->get());
    }
    return true;
}

bool read_marker(const toml::table& t, const std::string& where, MarkerRule* m, Errors& e) {
    if (!check_keys(t, {"color", "prop", "block", "facing", "leaves", "params"}, where, e)) return false;
    if (!t.contains("color")) return e.fail(where + "color is missing");
    if (!read_rgb(t.get("color"), where + "color", &m->color, e)) return false;
    if (m->color.empty()) return e.fail(where + "color 0,0,0 is the empty voxel and cannot be a marker");
    const bool has_prop = t.contains("prop"), has_block = t.contains("block");
    if (has_prop == has_block) return e.fail(where + "needs exactly one of 'prop' and 'block'");
    if (has_block) {
        if (!read_rgb(t.get("block"), where + "block", &m->block, e)) return false;
        if (m->block.empty()) return e.fail(where + "block 0,0,0 is the empty voxel; use a prop with no 'leaves' for air");
        if (t.contains("facing") || t.contains("leaves") || t.contains("params"))
            return e.fail(where + "a plain block takes no 'facing', 'leaves' or 'params'");
        return true;
    }
    const auto* s = t.get("prop")->as_string();
    if (!s || s->get().empty()) return e.fail(where + "prop must be a non-empty string");
    m->prop = s->get();
    if (t.contains("facing") && !read_dir(t.get("facing"), where + "facing", &m->facing, e)) return false;
    if (t.contains("leaves") && !read_rgb(t.get("leaves"), where + "leaves", &m->leaves, e)) return false;
    return read_params(t.get("params"), where + "params", &m->params, e);
}

bool read_marker_table(const toml::table& t, std::vector<MarkerRule>* out, Errors& e) {
    out->clear();
    return each_table(t, "marker", "marker", e, [&](const toml::table& mt, size_t i) {
        MarkerRule m;
        const std::string where = "marker #" + std::to_string(i + 1) + ": ";
        if (!read_marker(mt, where, &m, e)) return false;
        for (const MarkerRule& o : *out)
            if (o.color == m.color) return e.fail(where + "colour " + fmt_rgb(m.color) + " is listed twice");
        out->push_back(std::move(m));
        return true;
    });
}

}  // namespace kyubu::structgen::detail
