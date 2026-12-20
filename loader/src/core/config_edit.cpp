#include "config_edit.h"

namespace kyubu {

const std::vector<LoaderKey>& loader_keys() {
    static const std::vector<LoaderKey> keys = {
        {"loader", "log_level", false, "debug,info,warn,error", false, true, "how much kyubu/logs/latest.log records"},
        {"loader", "dev_mode", true, "", false, false, "developer mode: debug log, hot reload, dev-only commands"},
        {"loader", "asset_trace", true, "", true, false, "log every asset key the game reads (very verbose)"},
        {"loader", "console_key", false, "grave,f1,f2,f3,f4,f5,f6,f7,f8,f9,f10,f11,f12,insert,home", true, false, "the key that opens the in-game console"},
        {"crash", "on_mod_crash", false, "ask,disable,ignore", false, false, "what to do after a crash in which a mod was implicated"},
        {"server", "guard", true, "", false, false, "Server.exe checks what clients send and drops harmful connections (on by default)"},
        {"server", "allow_shared", true, "", false, false, "Server.exe may start from a folder that is not a server folder, without the question"},
    };
    return keys;
}

const LoaderKey* find_loader_key(const std::string& name) {
    const LoaderKey* found = nullptr;
    for (auto& k : loader_keys()) {
        if (name == std::string(k.section) + "." + k.key) return &k;
        if (name == k.key) {
            if (found) return nullptr;
            found = &k;
        }
    }
    return found;
}

std::string loader_key_literal(const LoaderKey& k, const std::string& value, std::string* err) {
    if (k.boolean) {
        if (value == "true" || value == "false") return value;
        if (err) *err = std::string(k.key) + " takes true or false";
        return {};
    }
    for (auto& c : split(k.choices, ','))
        if (c == value) return "\"" + value + "\"";
    if (err) {
        std::string list;
        for (auto& c : split(k.choices, ',')) list += (list.empty() ? "" : ", ") + c;
        *err = std::string(k.key) + " takes one of: " + list;
    }
    return {};
}

namespace {

std::string eol_of(const std::string& t) { return t.find("\r\n") != std::string::npos ? "\r\n" : "\n"; }

struct Line { size_t begin, end, next; };   // [begin,end) without the line break; next = start of the following line

Line line_at(const std::string& t, size_t pos) {
    size_t nl = t.find('\n', pos);
    Line l;
    l.begin = pos;
    l.next = nl == std::string::npos ? t.size() : nl + 1;
    l.end = nl == std::string::npos ? t.size() : nl;
    if (l.end > l.begin && t[l.end - 1] == '\r') --l.end;
    return l;
}

// The text of a `[header]` line, or empty when the line is not one.
std::string header_of(const std::string& line) {
    size_t i = line.find_first_not_of(" \t");
    if (i == std::string::npos || line[i] != '[' || (i + 1 < line.size() && line[i + 1] == '[')) return {};
    size_t close = line.find(']', i);
    return close == std::string::npos ? std::string() : trim(line.substr(i + 1, close - i - 1));
}

bool is_array_header(const std::string& line) {
    size_t i = line.find_first_not_of(" \t");
    return i != std::string::npos && line.compare(i, 2, "[[") == 0;
}

}  // namespace

std::string toml_set_in_section(const std::string& text, const std::string& section, const std::string& key, const std::string& literal) {
    const std::string eol = eol_of(text);
    std::string current;       // the section the scan is in ("" = top level)
    size_t section_end = std::string::npos;   // where a new key of `section` goes: after its last key line
    bool in_target = false;
    for (size_t pos = 0; pos < text.size();) {
        Line l = line_at(text, pos);
        const std::string line = text.substr(l.begin, l.end - l.begin);
        const std::string h = header_of(line);
        if (!h.empty() || is_array_header(line)) {
            current = h;
            in_target = !h.empty() && h == section;
            if (in_target) section_end = l.next;
        } else if (in_target) {
            const size_t k0 = line.find_first_not_of(" \t");
            if (k0 != std::string::npos && line[k0] != '#') {
                const size_t eq = line.find('=', k0);
                if (eq != std::string::npos && trim(line.substr(k0, eq - k0)) == key) {
                    // value runs to a trailing comment (a '#' outside a string) or the end of the line
                    size_t vs = line.find_first_not_of(" \t", eq + 1);
                    if (vs == std::string::npos) vs = line.size();
                    size_t ve = line.size();
                    bool quoted = false;
                    for (size_t i = vs; i < line.size(); ++i) {
                        if (line[i] == '"' && (i == 0 || line[i - 1] != '\\')) quoted = !quoted;
                        else if (line[i] == '#' && !quoted) { ve = i; break; }
                    }
                    size_t trimmed = ve;
                    while (trimmed > vs && (line[trimmed - 1] == ' ' || line[trimmed - 1] == '\t')) --trimmed;
                    const std::string gap = line.substr(trimmed, ve - trimmed);   // spaces before the comment
                    return text.substr(0, l.begin + vs) + literal + gap + line.substr(ve) + text.substr(l.end);
                }
                if (!line.empty()) section_end = l.next;
            }
        }
        pos = l.next;
    }
    if (section_end != std::string::npos) {   // the section is there, the key is not: add it after the section's last key
        std::string head = text.substr(0, section_end), tail = text.substr(section_end);
        if (!head.empty() && head.back() != '\n') head += eol;
        return head + key + " = " + literal + eol + tail;
    }
    std::string out = text;
    if (!out.empty() && out.back() != '\n') out += eol;
    if (!out.empty()) out += eol;
    return out + "[" + section + "]" + eol + key + " = " + literal + eol;
}

}  // namespace kyubu
