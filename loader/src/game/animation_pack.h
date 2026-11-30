// A clip pack: clips already parsed, kept beside their .anim.toml files so a body does not read hundreds of kilobytes of TOML.
//
// `kanim pack` writes one. Each clip in it carries the hash of the text it was made from, so a clip whose text has changed since is
// simply not found and the caller parses the text as before: a pack can be out of date, never wrong. Each clip's bytes carry a
// checksum too, and a damaged clip is not found either. A clip with an `expr` track is left out (its program stays text).
// No file access, no game.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "animation_eval.h"
#include "animation_load.h"

namespace kyubu::game::anim {

// The hash a pack stores for a clip's text (FNV-1a, 64 bits).
uint64_t clip_text_hash(std::string_view text);

// A pack of the clips given as (name, text). Every text must be a valid clip: false with the first error in `error` when one is not.
bool clip_pack_make(const std::vector<std::pair<std::string, std::string>>& clips, std::vector<uint8_t>* out, std::string* error);

class ClipPack {
public:
    // Reads the table of a pack. The memory must outlive this object. False for a foreign, newer or cut-off pack.
    bool open(const void* data, size_t size);
    // The clip `name` made from text with hash `text_hash`. False when it is not there, its text has changed or its bytes are damaged.
    bool get(std::string_view name, uint64_t text_hash, Clip* out) const;
    size_t size() const { return entries_.size(); }

private:
    struct Entry {
        std::string_view name;
        uint64_t text_hash = 0;
        uint64_t bytes_hash = 0;
        const uint8_t* bytes = nullptr;
        size_t count = 0;
    };
    std::vector<Entry> entries_;
};

}  // namespace kyubu::game::anim
