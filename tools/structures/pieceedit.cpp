// kyubu-structures, the piece view's connector editing and the files it watches (pieceedit.h).
#include "pieceedit.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace kstructures {

namespace fs = std::filesystem;
using sg::Dir;
using sg::Vec3i;

namespace {

fs::path to_path(const std::string& u) { return fs::path(std::u8string(u.begin(), u.end())); }
std::string from_path(const fs::path& p) {
    const std::u8string u = p.u8string();
    return std::string(u.begin(), u.end());
}

std::string quoted(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out + "\"";
}

std::string ints(Vec3i v) {
    return "[" + std::to_string(v.x) + ", " + std::to_string(v.y) + ", " + std::to_string(v.z) + "]";
}

std::string_view trim(std::string_view s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

bool is_header(std::string_view line) {
    const std::string_view t = trim(line);
    return !t.empty() && t[0] == '[';
}

bool is_connector_header(std::string_view line) {
    std::string t(trim(line));
    t.erase(std::remove(t.begin(), t.end(), ' '), t.end());
    const size_t hash = t.find('#');
    if (hash != std::string::npos) t.erase(hash);
    return t == "[[connector]]";
}

bool is_comment_or_blank(std::string_view line) {
    const std::string_view t = trim(line);
    return t.empty() || t[0] == '#';
}

}  // namespace

std::string connector_toml(const sg::Connector& c, const std::string& eol) {
    std::string out = "[[connector]]" + eol;
    if (!c.name.empty()) out += "name = " + quoted(c.name) + eol;
    out += "kind = " + quoted(c.kind) + eol;
    out += std::string("facing = \"") + sg::dir_name(c.facing) + "\"" + eol;
    out += "at = " + ints(c.cells.min) + eol;
    const Vec3i size = c.cells.size();
    if (!(size == Vec3i{1, 1, 1})) out += "size = " + ints(size) + eol;
    if (!c.tags.empty()) {
        out += "tags = [";
        for (size_t i = 0; i < c.tags.size(); ++i) out += (i ? ", " : "") + quoted(c.tags[i]);
        out += "]" + eol;
    }
    return out;
}

std::string replace_connectors(std::string_view text, const std::vector<sg::Connector>& conns) {
    std::vector<std::string_view> lines;   // each with its line ending
    for (size_t a = 0; a < text.size();) {
        size_t b = text.find('\n', a);
        b = b == std::string_view::npos ? text.size() : b + 1;
        lines.push_back(text.substr(a, b - a));
        a = b;
    }
    const std::string eol = !lines.empty() && lines[0].size() >= 2 && lines[0].substr(lines[0].size() - 2) == "\r\n" ? "\r\n" : "\n";
    std::vector<bool> keep(lines.size(), true);
    for (size_t i = 0; i < lines.size(); ++i) {
        if (!is_connector_header(lines[i])) continue;
        size_t j = i + 1;
        while (j < lines.size() && !is_header(lines[j])) ++j;
        // comments and blank lines just above the next table are that table's
        size_t end = j;
        if (j < lines.size())
            while (end > i + 1 && is_comment_or_blank(lines[end - 1])) --end;
        // and the blank lines just above the removed table
        size_t start = i;
        while (start > 0 && keep[start - 1] && trim(lines[start - 1]).empty()) --start;
        for (size_t k = start; k < end; ++k) keep[k] = false;
        i = j - 1;
    }
    std::string out;
    for (size_t i = 0; i < lines.size(); ++i)
        if (keep[i]) out += lines[i];
    // the kept text, its trailing blank lines dropped, then a blank line before each table
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' ' || out.back() == '\t')) out.pop_back();
    if (!out.empty()) out += eol;
    for (const sg::Connector& c : conns) {
        if (!out.empty()) out += eol;
        out += connector_toml(c, eol);
    }
    return out;
}

bool connector_on_face(const sg::Piece& p, Vec3i cell, Dir face, int w, int h, const std::string& kind, sg::Connector* out,
                       std::string* err) {
    const int axis = int(face) == 0 || int(face) == 2 ? 0 : int(face) == 1 || int(face) == 3 ? 1 : 2;
    const bool pos = face == Dir::XPos || face == Dir::YPos || face == Dir::ZPos;
    const int c[3] = {cell.x, cell.y, cell.z}, size[3] = {p.size.x, p.size.y, p.size.z};
    if (c[axis] != (pos ? size[axis] - 1 : 0)) {
        if (err)
            *err = std::string("the ") + sg::dir_name(face) + " face of that cell is not on the piece's " + sg::dir_name(face) +
                   " side: a connector lies on the outer layer";
        return false;
    }
    int ext[3] = {1, 1, 1};
    const int u = axis == 0 ? 1 : 0, v = axis == 2 ? 1 : 2;   // the face's two axes: w along u, h along v
    ext[u] = std::clamp(w, 1, size[u]);
    ext[v] = std::clamp(h, 1, size[v]);
    int at[3];
    for (int a = 0; a < 3; ++a) at[a] = std::clamp(c[a], 0, size[a] - ext[a]);
    sg::Connector cn;
    cn.kind = kind;
    cn.facing = face;
    cn.cells = {{at[0], at[1], at[2]}, {at[0] + ext[0], at[1] + ext[1], at[2] + ext[2]}};
    *out = cn;
    return true;
}

bool check_sidecar(const sg::Structure& s, const sg::Piece& piece, const std::vector<uint8_t>& cub, std::string_view text,
                   std::string* err) {
    const sg::PieceContext ctx{&s.def.kinds, &s.def.markers};
    sg::Piece p;
    return sg::parse_piece(piece.name, cub, text, ctx, &p, err);
}

bool read_file(const std::string& path, std::vector<uint8_t>* out) {
    std::ifstream f(to_path(path), std::ios::binary);
    if (!f) return false;
    out->assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}

bool read_text(const std::string& path, std::string* out) {
    std::ifstream f(to_path(path), std::ios::binary);
    if (!f) return false;
    out->assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}

namespace {

std::string base_of(const std::string& path) {
    const size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? std::string() : path.substr(0, slash + 1);
}

void stamp_of(const fs::path& p, std::vector<FileStamp>* out) {
    std::error_code ec;
    FileStamp st;
    st.path = from_path(p);
    const auto t = fs::last_write_time(p, ec);
    if (!ec) st.time = int64_t(t.time_since_epoch().count());
    const auto n = fs::file_size(p, ec);
    if (!ec) st.size = uint64_t(n);
    out->push_back(st);
}

}  // namespace

std::vector<FileStamp> watch_stamps(const std::string& structure_path, const std::vector<std::string>& dirs) {
    std::vector<FileStamp> out;
    stamp_of(to_path(structure_path), &out);
    const std::string base = base_of(structure_path);
    for (const std::string& d : dirs) {
        std::error_code ec;
        std::vector<fs::path> files;
        for (const fs::directory_entry& e : fs::directory_iterator(to_path(base + d), ec)) {
            if (!e.is_regular_file(ec)) continue;
            const std::string name = from_path(e.path().filename());
            const auto ends = [&](const char* tail) {
                const std::string t(tail);
                return name.size() > t.size() && name.compare(name.size() - t.size(), t.size(), t) == 0;
            };
            if (ends(".cub") || ends(".piece.toml")) files.push_back(e.path());
        }
        std::sort(files.begin(), files.end());
        for (const fs::path& p : files) stamp_of(p, &out);
    }
    return out;
}

std::string piece_folder(const std::string& structure_path, const std::vector<std::string>& dirs, const std::string& name) {
    const std::string base = base_of(structure_path);
    for (const std::string& d : dirs) {
        std::error_code ec;
        const std::string folder = base + d;
        if (fs::is_regular_file(to_path(folder + "/" + name + ".cub"), ec)) return folder;
    }
    return std::string();
}

}  // namespace kstructures
