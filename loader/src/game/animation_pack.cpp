#include "animation_pack.h"

#include <cmath>
#include <cstring>

namespace kyubu::game::anim {

namespace {

constexpr char kMagic[8] = {'K', 'B', 'C', 'L', 'I', 'P', '1', 0};

uint64_t fnv(const uint8_t* p, size_t n) {
    uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}

class Out {
public:
    explicit Out(std::vector<uint8_t>& v) : v_(v) {}
    void u8(uint8_t x) { v_.push_back(x); }
    void u16(uint16_t x) { raw(&x, sizeof x); }
    void u32(uint32_t x) { raw(&x, sizeof x); }
    void u64(uint64_t x) { raw(&x, sizeof x); }
    void f32(float x) { raw(&x, sizeof x); }
    void f3(const float* x) { raw(x, 3 * sizeof(float)); }
    void raw(const void* p, size_t n) {
        const auto* b = static_cast<const uint8_t*>(p);
        v_.insert(v_.end(), b, b + n);
    }

private:
    std::vector<uint8_t>& v_;
};

class In {
public:
    In(const uint8_t* p, size_t n) : p_(p), end_(p + n) {}
    bool ok() const { return ok_; }
    bool done() const { return ok_ && p_ == end_; }
    const uint8_t* at() const { return p_; }
    bool skip(size_t n) {
        if (!ok_ || size_t(end_ - p_) < n) return ok_ = false;
        p_ += n;
        return true;
    }
    template <class T>
    T get() {
        T x{};
        if (!ok_ || size_t(end_ - p_) < sizeof x) {
            ok_ = false;
            return x;
        }
        std::memcpy(&x, p_, sizeof x);
        p_ += sizeof x;
        return x;
    }
    float f32() {
        const float x = get<float>();
        if (!std::isfinite(x)) ok_ = false;
        return x;
    }
    void f3(float* x) {
        for (int k = 0; k < 3; ++k) x[k] = f32();
    }

private:
    const uint8_t* p_;
    const uint8_t* end_;
    bool ok_ = true;
};

bool has_expr(const Clip& c) {
    for (const Track& t : c.tracks)
        if (t.source == Source::Expr) return true;
    return false;
}

void write_clip(const Clip& c, std::vector<uint8_t>& bytes) {
    Out o(bytes);
    o.u8(c.duration_from_ability ? 1 : 0);
    o.u8(uint8_t(c.end));
    o.f32(c.duration_ms);
    o.f32(c.blend_in_ms);
    o.f32(c.blend_out_ms);
    o.u8(c.borrow.present ? 1 : 0);
    o.u32(c.borrow.mode);
    o.f32(c.borrow.speed);
    o.f32(c.borrow.offset_ms);
    o.u32(uint32_t(c.tracks.size()));
    for (const Track& t : c.tracks) {
        o.u8(uint8_t(t.part));
        o.u8(uint8_t(t.channel));
        o.u8(uint8_t(t.mode));
        o.u8(uint8_t(t.source));
        if (t.source == Source::Keys) {
            o.u32(uint32_t(t.keys.size()));
            for (const Key& k : t.keys) {
                o.f32(k.t);
                o.f3(k.v);
                o.u8(uint8_t(k.ease));
            }
        } else if (t.source == Source::Osc) {
            o.f3(t.osc.centre);
            o.f3(t.osc.amp);
            o.f32(t.osc.freq_hz);
            o.f32(t.osc.phase_deg);
            o.f32(t.osc.decay);
        } else {
            o.f3(t.spring.from);
            o.f3(t.spring.to);
            o.f32(t.spring.at);
            o.f32(t.spring.freq_hz);
            o.f32(t.spring.damping);
        }
    }
    o.u32(uint32_t(c.hides.size()));
    for (const Hide& h : c.hides) {
        o.f32(h.from);
        o.f32(h.to);
        o.u32(h.groups);
    }
    o.u32(uint32_t(c.markers.size()));
    for (const Marker& m : c.markers) {
        o.f32(m.t);
        o.u16(uint16_t(m.name.size()));
        o.raw(m.name.data(), m.name.size());
    }
}

bool read_clip(In& in, Clip* out) {
    Clip c;
    c.duration_from_ability = in.get<uint8_t>() != 0;
    const uint8_t end = in.get<uint8_t>();
    if (end > uint8_t(End::Loop)) return false;
    c.end = End(end);
    c.duration_ms = in.f32();
    c.blend_in_ms = in.f32();
    c.blend_out_ms = in.f32();
    c.borrow.present = in.get<uint8_t>() != 0;
    c.borrow.mode = in.get<uint32_t>();
    c.borrow.speed = in.f32();
    c.borrow.offset_ms = in.f32();
    const uint32_t tracks = in.get<uint32_t>();
    if (!in.ok() || tracks > uint32_t(kMaxTracks)) return false;
    c.tracks.resize(tracks);
    for (Track& t : c.tracks) {
        const uint8_t part = in.get<uint8_t>(), channel = in.get<uint8_t>(), mode = in.get<uint8_t>(), source = in.get<uint8_t>();
        if (!in.ok() || part >= uint8_t(Part::Count) || channel > uint8_t(Channel::Rot) || mode > uint8_t(TrackMode::Set) ||
            source > uint8_t(Source::Spring))
            return false;
        t.part = Part(part), t.channel = Channel(channel), t.mode = TrackMode(mode), t.source = Source(source);
        if (t.source == Source::Keys) {
            const uint32_t keys = in.get<uint32_t>();
            if (!in.ok() || keys > uint32_t(kMaxKeysPerTrack)) return false;
            t.keys.resize(keys);
            for (Key& k : t.keys) {
                k.t = in.f32();
                in.f3(k.v);
                const uint8_t ease = in.get<uint8_t>();
                if (!in.ok() || ease > uint8_t(Ease::Hold)) return false;
                k.ease = Ease(ease);
            }
        } else if (t.source == Source::Osc) {
            in.f3(t.osc.centre);
            in.f3(t.osc.amp);
            t.osc.freq_hz = in.f32();
            t.osc.phase_deg = in.f32();
            t.osc.decay = in.f32();
        } else {
            in.f3(t.spring.from);
            in.f3(t.spring.to);
            t.spring.at = in.f32();
            t.spring.freq_hz = in.f32();
            t.spring.damping = in.f32();
        }
        if (!in.ok()) return false;
    }
    const uint32_t hides = in.get<uint32_t>();
    if (!in.ok() || hides > uint32_t(kMaxHides)) return false;
    c.hides.resize(hides);
    for (Hide& h : c.hides) {
        h.from = in.f32();
        h.to = in.f32();
        h.groups = in.get<uint32_t>();
    }
    const uint32_t markers = in.get<uint32_t>();
    if (!in.ok() || markers > uint32_t(kMaxMarkers)) return false;
    c.markers.resize(markers);
    for (Marker& m : c.markers) {
        m.t = in.f32();
        const uint16_t n = in.get<uint16_t>();
        if (!in.ok() || n > kMaxMarkerName) return false;
        const uint8_t* name = in.at();
        if (!in.skip(n)) return false;
        m.name.assign(reinterpret_cast<const char*>(name), n);
    }
    if (!in.done()) return false;
    *out = std::move(c);
    return true;
}

}  // namespace

uint64_t clip_text_hash(std::string_view text) { return fnv(reinterpret_cast<const uint8_t*>(text.data()), text.size()); }

bool clip_pack_make(const std::vector<std::pair<std::string, std::string>>& clips, std::vector<uint8_t>* out, std::string* error) {
    struct Made {
        const std::string* name;
        uint64_t text_hash;
        std::vector<uint8_t> bytes;
    };
    std::vector<Made> made;
    for (const auto& [name, text] : clips) {
        if (name.empty() || name.size() > 64) {
            if (error) *error = "a clip name must be 1 to 64 characters: '" + name + "'";
            return false;
        }
        const ClipLoad load = parse_clip(text, name + ".anim.toml");
        if (!load.ok) {
            if (error) *error = load.errors.empty() ? name + ": refused" : format_error(load.errors[0]);
            return false;
        }
        if (has_expr(load.clip)) continue;
        Made m{&name, clip_text_hash(text), {}};
        write_clip(load.clip, m.bytes);
        made.push_back(std::move(m));
    }
    out->clear();
    Out o(*out);
    o.raw(kMagic, sizeof kMagic);
    o.u32(uint32_t(made.size()));
    for (const Made& m : made) {
        o.u8(uint8_t(m.name->size()));
        o.raw(m.name->data(), m.name->size());
        o.u64(m.text_hash);
        o.u64(fnv(m.bytes.data(), m.bytes.size()));
        o.u32(uint32_t(m.bytes.size()));
        o.raw(m.bytes.data(), m.bytes.size());
    }
    return true;
}

bool ClipPack::open(const void* data, size_t size) {
    entries_.clear();
    if (!data || size < sizeof kMagic + 4 || std::memcmp(data, kMagic, sizeof kMagic) != 0) return false;
    In in(static_cast<const uint8_t*>(data) + sizeof kMagic, size - sizeof kMagic);
    const uint32_t count = in.get<uint32_t>();
    if (count > 4096) return false;
    std::vector<Entry> entries;
    entries.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        Entry e;
        const uint8_t name = in.get<uint8_t>();
        const uint8_t* at = in.at();
        if (!in.skip(name)) return false;
        e.name = std::string_view(reinterpret_cast<const char*>(at), name);
        e.text_hash = in.get<uint64_t>();
        e.bytes_hash = in.get<uint64_t>();
        e.count = in.get<uint32_t>();
        e.bytes = in.at();
        if (!in.skip(e.count)) return false;
        entries.push_back(e);
    }
    if (!in.done()) return false;
    entries_ = std::move(entries);
    return true;
}

bool ClipPack::get(std::string_view name, uint64_t text_hash, Clip* out) const {
    for (const Entry& e : entries_) {
        if (e.name != name) continue;
        if (e.text_hash != text_hash || fnv(e.bytes, e.count) != e.bytes_hash) return false;
        In in(e.bytes, e.count);
        return read_clip(in, out);
    }
    return false;
}

}  // namespace kyubu::game::anim
