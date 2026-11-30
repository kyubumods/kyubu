// kyubu-structures, the piece view's connector editing and the files it watches. Pure but for reading files with
// std::filesystem; writing is the window's (app.cpp), through a .tmp file as kyubu-voxedit does.
//
// Saving a sidecar keeps every line of the file but its [[connector]] tables, which are written again at the end in the edited
// order. Comment lines inside a connector table go with it, and so do the blank lines just above it; comment and blank lines just
// above the next table stay with that table.
// The file's own line ending is kept (CRLF when its first line ends so). The new text is loaded with the piece's model and the
// structure's kinds and marker table (structgen::parse_piece) before it is written, so a sidecar that would not load is never saved.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "structgen/piece.h"
#include "structgen/structure.h"

namespace kstructures {

namespace sg = kyubu::structgen;

// One [[connector]] table, lines ended by `eol`, with no blank line after it.
std::string connector_toml(const sg::Connector& c, const std::string& eol = "\n");

// The sidecar's text with its [[connector]] tables replaced by `conns`.
std::string replace_connectors(std::string_view text, const std::vector<sg::Connector>& conns);

// A connector on the face `face` of cell `cell` of the piece's model, `w` by `h` cells across the face (for a +x or -x face, w runs
// along y and h along z; for +y or -y, x and z; for +z or -z, x and y), its lowest cell at the cell clicked, moved in so it fits.
// False with `err` when the face is not on the model's outer layer on that side (a connector must lie on the surface).
bool connector_on_face(const sg::Piece& p, sg::Vec3i cell, sg::Dir face, int w, int h, const std::string& kind, sg::Connector* out,
                       std::string* err);

// The check before a save: the piece loaded from its model bytes and the new sidecar text, with the structure's kinds and marker
// table. False with the loader's reason.
bool check_sidecar(const sg::Structure& s, const sg::Piece& piece, const std::vector<uint8_t>& cub, std::string_view text,
                   std::string* err);

// ---- files

bool read_file(const std::string& path, std::vector<uint8_t>* out);
bool read_text(const std::string& path, std::string* out);

// The time and size of every file a structure is loaded from: the structure file and each `.cub` and `.piece.toml` of its piece
// folders (`dirs` as the file names them, relative to its folder). Two calls give equal lists when nothing changed.
struct FileStamp {
    std::string path;
    int64_t time = 0;
    uint64_t size = 0;
    bool operator==(const FileStamp&) const = default;
};
std::vector<FileStamp> watch_stamps(const std::string& structure_path, const std::vector<std::string>& dirs);

// The folder of a piece's files: `<dir>/<name>.cub` and `<dir>/<name>.piece.toml`, found in the structure's piece folders. Empty
// when none holds it.
std::string piece_folder(const std::string& structure_path, const std::vector<std::string>& dirs, const std::string& name);

}  // namespace kstructures
