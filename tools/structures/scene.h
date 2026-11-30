// kyubu-structures, what the view draws (docs/dev-tools.md, "kyubu-structures").
// Pure: no windows.h, no ImGui, no Direct3D. The window and the offline picture (`--shot`) draw the same meshes.
//
// A layout is stamped into a box of cells as the loader will stamp it (terrain.h, "Stamping order"): the terrain stand-in first
// (every column filled from the bottom of the box up to its ground height), then the layout's fills in order (an air fill carves),
// then each placed piece's whole box, its air cells included. The cells are meshed with only the faces that border a cell not
// drawn, so a slice or a cut box opens the rooms. Pieces and solid fills are opaque; the terrain is a translucent mesh of its own.
// Connectors, props, labels and outlines are a third mesh of small boxes (no lines), so both renderers draw them alike.
//
// Frame: world block coordinates, x and y horizontal, z up; cell (x, y, z) spans [x, x + 1] on each axis.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "camera.h"
#include "cubmesh.h"
#include "structgen/grow.h"
#include "structgen/layout.h"
#include "structgen/structure.h"
#include "structgen/terrain.h"

namespace kstructures {

namespace sg = kyubu::structgen;
using kanimator::Mesh;
using kanimator::Vec3;

// ---- the terrain stand-ins: the ground height of a column, in the tool only

enum class Ground : uint8_t { Flat, Slope, Hills };
const char* ground_name(Ground g);            // "flat", "slope", "hills"
bool ground_from_name(const std::string& name, Ground* out);
constexpr int32_t kGroundBase = 40;           // the flat ground's height, and the others' height at the anchor column (0, 0)
// Flat: kGroundBase everywhere. Slope: one block up for every 3 columns towards +x. Hills: integer value noise, up to 16 blocks
// above or below kGroundBase, the same on every build.
sg::GroundFn ground_fn(Ground g);

// ---- stamping

enum class CellKind : uint8_t { Empty = 0, Piece = 1, Fill = 2, Terrain = 3 };

struct Cells {
    sg::Box region;                 // the cells held; empty when there is nothing
    std::vector<uint32_t> rgb;      // 0x00RRGGBB per cell, x fastest, then y, then z
    std::vector<uint8_t> kind;      // CellKind
    std::vector<int16_t> owner;     // the layout's piece index of a Piece cell, the fill's index of a Fill cell, else -1
    std::vector<int32_t> ground;    // per column of the region (x fastest), the stand-in's height; empty without terrain

    bool inside(sg::Vec3i c) const { return region.contains(c); }
    size_t index(sg::Vec3i c) const;
    CellKind kind_at(sg::Vec3i c) const { return inside(c) ? CellKind(kind[index(c)]) : CellKind::Empty; }
};

// The region is the layout's bounds widened by `margin` columns each side (when there is terrain); its z runs from 3 below the
// lowest of the layout and the ground to 1 above the highest. `ground` empty: no terrain. A region of more than kMaxCells cells
// is narrowed to the layout's bounds, and the terrain dropped when it still does not fit.
constexpr size_t kMaxCells = 24u * 1024u * 1024u;
Cells stamp(const sg::Structure& s, const sg::Layout& l, const sg::GroundFn& ground, int32_t margin = 8);

// ---- what is drawn

struct SceneOptions {
    int32_t slice_z = INT32_MAX;   // cells, props and connectors above this z are hidden
    bool cut = false;              // cells inside `cut_box` are hidden (a cutaway)
    sg::Box cut_box;
    bool colour_by_tag = false;    // a piece's cells take its first tag's colour (tag_colour)
    bool terrain = true;
    bool connectors = true;
    bool props = true;
    bool carves = true;            // outlines of the fills: air ones orange, solid ones brown
    bool piece_labels = false;
    int focus = -1;                // a layout piece outlined in yellow
    // The piece view: connectors are coloured by selection (selected yellow, others cyan) instead of by match.
    bool piece_view = false;
    int selected_connector = -1;
};

struct Label {
    Vec3 at;
    std::string text;
    uint32_t rgb = 0xFFFFFF;
};

enum class ConnState : uint8_t { Matched, Capped, Open };
const char* conn_state_name(ConnState c);
// Per placed piece, per connector of its piece: met by a piece that is not a cap (matched), met by a cap or itself on a cap
// (capped), or met by nothing or by more than one (open; such a layout is invalid).
std::vector<std::vector<ConnState>> connector_states(const sg::Structure& s, const sg::Layout& l);

// The models of props, from the `--models` folder (every `.cub` under it, by file name without `.cub`). A prop is drawn as the
// model named by its `model` parameter, else its `object` parameter, else its kind; as a stand-in box when none is found.
struct PropModels {
    std::string folder;
    std::map<std::string, std::string> paths;   // name -> file
    std::map<std::string, Mesh> meshes;         // read on first use; an empty mesh when the file could not be read
    // Lists the folder's models. False with `err` when the folder cannot be read.
    bool scan(const std::string& dir, std::string* err);
    // The mesh of a model centred on its middle, or null.
    const Mesh* find(const std::string& name);
};

struct Scene {
    Mesh solid;                 // pieces and solid fills
    Mesh glass;                 // the terrain, translucent (alpha in the vertices)
    Mesh marks;                 // connectors, props, outlines
    std::vector<Label> labels;
    sg::Box shown;              // the box of what is drawn (pieces, fills and terrain of the region)
};

// The colour of a tag in "colour by tag", the same for a tag in every structure. 0xRRGGBB.
uint32_t tag_colour(const std::string& tag);

Scene build_scene(const sg::Structure& s, const sg::Layout& l, const Cells& cells, const SceneOptions& o, PropModels* models = nullptr);

// ---- the piece view: one piece alone, at the origin, unturned

sg::Layout piece_layout(const sg::Structure& s, uint32_t piece);

// ---- picking

struct Pick {
    bool hit = false;
    sg::Vec3i cell;
    sg::Dir face = sg::Dir::ZPos;   // the face the ray entered by (it points out of the cell, toward the ray's origin)
    CellKind kind = CellKind::Empty;
    int owner = -1;
};
// The first drawn cell (piece, fill, or terrain when `terrain`) along the ray, honouring the slice and the cut box.
Pick pick_cell(const Cells& cells, const SceneOptions& o, Vec3 origin, Vec3 dir, bool terrain = false);

// ---- framing

// The centre and radius of a box of cells, for Camera::frame.
void box_sphere(const sg::Box& b, Vec3* centre, float* radius);

// Text of the counts: pieces per tag, connectors per state. One line each.
std::vector<std::string> layout_summary(const sg::Structure& s, const sg::Layout& l);

}  // namespace kstructures
