// Single place that configures toml++ for the loader (no exceptions).
#pragma once
#define TOML_EXCEPTIONS 0
#define TOML_ENABLE_FORMATTERS 1
#include "toml.hpp"

#include <float.h>
#include <string>
#include <sstream>

namespace kyubu {
inline std::string fmt_toml_error(const toml::parse_error& e) {
    std::ostringstream os;
    os << (e.source().path ? *e.source().path : std::string("<toml>")) << ":" << e.source().begin.line << ":"
       << e.source().begin.column << ": " << e.description();
    return os.str();
}

// toml::parse with floats worked out in double precision. Direct3D 9 leaves the game's main thread with the x87 unit in single
// precision, where toml++ reads "0.8" as 0.800000012 while strtod does not, so a value set from the console failed its
// read-back. Use it for any text with numbers that is read while the game runs.
inline toml::parse_result parse_toml_double(std::string_view text, std::string_view source = {}) {
#if defined(__i386__) || defined(_M_IX86)
    const unsigned before = _controlfp(0, 0);
    _controlfp(_PC_53, _MCW_PC);
    toml::parse_result result = toml::parse(text, source);
    _controlfp(before, _MCW_PC);
    return result;
#else
    return toml::parse(text, source);
#endif
}
}  // namespace kyubu
