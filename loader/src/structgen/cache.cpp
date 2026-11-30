// Structure generation, the layout cache. See cache.h.
#include "structgen/cache.h"

namespace kyubu::structgen {

std::shared_ptr<const Layout> LayoutCache::get(const LayoutKey& key) {
    for (auto it = entries_.begin(); it != entries_.end(); ++it)
        if (it->first == key) {
            entries_.splice(entries_.begin(), entries_, it);
            ++hits_;
            return entries_.front().second;
        }
    ++misses_;
    return nullptr;
}

void LayoutCache::put(const LayoutKey& key, std::shared_ptr<const Layout> layout) {
    for (auto it = entries_.begin(); it != entries_.end(); ++it)
        if (it->first == key) {
            entries_.erase(it);
            break;
        }
    entries_.emplace_front(key, std::move(layout));
    while (entries_.size() > capacity_) entries_.pop_back();
}

void LayoutCache::clear() {
    entries_.clear();
    hits_ = misses_ = 0;
}

}  // namespace kyubu::structgen
