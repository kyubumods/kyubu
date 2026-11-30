// Structure generation, the layout cache.
//
// A layout is made once per instance and kept, so the zones an instance covers stamp the same layout without laying it again. The
// cache is a small least-recently-used list: past its capacity the oldest entry goes, and the layout is laid again from the seed
// when a zone needs it (the same layout: generation is deterministic). An instance is named by its structure (an index of the
// loader's registry), the world seed and its anchor column. Not locked: the loader holds its own lock around it.
#pragma once
#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <utility>

#include "structgen/layout.h"

namespace kyubu::structgen {

struct LayoutKey {
    uint32_t structure = 0;
    uint64_t world_seed = 0;
    int32_t x = 0, y = 0;
    bool operator==(const LayoutKey&) const = default;
};

class LayoutCache {
public:
    explicit LayoutCache(size_t capacity = 32) : capacity_(capacity ? capacity : 1) {}

    // The layout of `key`, now the most recent; null when it is not kept.
    std::shared_ptr<const Layout> get(const LayoutKey& key);
    // Keeps `layout` for `key` as the most recent (replacing an entry of the same key), then drops the oldest past the capacity.
    void put(const LayoutKey& key, std::shared_ptr<const Layout> layout);
    void clear();

    size_t size() const { return entries_.size(); }
    size_t capacity() const { return capacity_; }
    uint64_t hits() const { return hits_; }
    uint64_t misses() const { return misses_; }

private:
    size_t capacity_;
    std::list<std::pair<LayoutKey, std::shared_ptr<const Layout>>> entries_;   // most recent first
    uint64_t hits_ = 0, misses_ = 0;
};

}  // namespace kyubu::structgen
