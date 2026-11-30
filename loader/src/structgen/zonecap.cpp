// Zone captures: the file format (zonecap.h).
#include "structgen/zonecap.h"

#include <cmath>
#include <cstring>

#include "miniz.h"

namespace kyubu::structgen {

namespace {

constexpr char kMagic[4] = {'K', 'Z', 'O', 'N'};
constexpr size_t kHeaderSize = 44;   // magic to the compressed size
constexpr uint32_t kMaxBlocksPerColumn = 1u << 16;
constexpr uint32_t kMaxPlants = 1u << 20;
constexpr uint32_t kMaxRaw = 1u << 30;
constexpr uint8_t kKindMask = 0x1F, kInterior = 0x40, kSolid = 1, kWater = 2, kBuilding = 6;

class Out {
public:
    explicit Out(std::vector<uint8_t>& b) : b_(b) {}
    void raw(const void* p, size_t n) {
        const auto* c = static_cast<const uint8_t*>(p);
        b_.insert(b_.end(), c, c + n);
    }
    void u8(uint8_t v) { b_.push_back(v); }
    void u32(uint32_t v) {
        for (int i = 0; i < 4; ++i) b_.push_back(uint8_t(v >> (8 * i)));
    }
    void i32(int32_t v) { u32(uint32_t(v)); }
    void i64(int64_t v) {
        u32(uint32_t(uint64_t(v)));
        u32(uint32_t(uint64_t(v) >> 32));
    }
    void f32(float v) {
        uint32_t u;
        std::memcpy(&u, &v, 4);
        u32(u);
    }

private:
    std::vector<uint8_t>& b_;
};

class In {
public:
    In(const uint8_t* p, size_t n) : p_(p), n_(n) {}
    bool ok() const { return ok_; }
    bool need(size_t k) {
        if (!ok_ || n_ - at_ < k) ok_ = false;
        return ok_;
    }
    uint8_t u8() { return need(1) ? p_[at_++] : 0; }
    uint32_t u32() {
        if (!need(4)) return 0;
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) v |= uint32_t(p_[at_ + i]) << (8 * i);
        at_ += 4;
        return v;
    }
    int32_t i32() { return int32_t(u32()); }
    int64_t i64() {
        const uint64_t lo = u32(), hi = u32();
        return int64_t(lo | (hi << 32));
    }
    float f32() {
        const uint32_t u = u32();
        float v;
        std::memcpy(&v, &u, 4);
        return v;
    }
    bool raw(void* dst, size_t k) {
        if (!need(k)) return false;
        std::memcpy(dst, p_ + at_, k);
        at_ += k;
        return true;
    }
    size_t left() const { return n_ - at_; }

private:
    const uint8_t* p_;
    size_t n_, at_ = 0;
    bool ok_ = true;
};

bool fail(std::string* err, const char* why) {
    if (err) *err = why;
    return false;
}

bool same_floats(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (std::memcmp(&a[i], &b[i], sizeof(float)) != 0) return false;   // NaN where unknown compares equal to itself
    return true;
}

}  // namespace

bool ZoneCapture::operator==(const ZoneCapture& o) const {
    return seed == o.seed && zone_x == o.zone_x && zone_y == o.zone_y && side == o.side && site == o.site && columns == o.columns &&
           same_floats(terrain, o.terrain) && plants == o.plants;
}

std::vector<uint8_t> capture_encode(const ZoneCapture& c) {
    if (c.columns.size() != size_t(kCaptureColumns) || c.terrain.size() != size_t(kCaptureColumns)) return {};
    std::vector<uint8_t> payload;
    Out p(payload);
    for (const CapturedColumn& col : c.columns) {
        if (col.blocks.size() > kMaxBlocksPerColumn) return {};
        p.i32(col.base_z);
        p.u32(uint32_t(col.blocks.size()));
        static_assert(sizeof(CapturedBlock) == 4, "four bytes a block");
        if (!col.blocks.empty()) p.raw(col.blocks.data(), col.blocks.size() * sizeof(CapturedBlock));
    }
    for (float h : c.terrain) p.f32(h);
    if (c.plants.size() > kMaxPlants) return {};
    p.u32(uint32_t(c.plants.size()));
    for (const CapturedPlant& pl : c.plants) {
        p.i32(pl.type);
        for (int64_t v : pl.pos) p.i64(v);
        p.f32(pl.scale);
        p.f32(pl.rotation);
        for (float v : pl.color) p.f32(v);
        p.u32(pl.flags);
    }
    if (payload.size() > kMaxRaw) return {};

    mz_ulong packed_len = mz_compressBound(mz_ulong(payload.size()));
    std::vector<uint8_t> packed(packed_len);
    if (mz_compress2(packed.data(), &packed_len, payload.data(), mz_ulong(payload.size()), 6) != MZ_OK) return {};
    packed.resize(packed_len);

    std::vector<uint8_t> file;
    file.reserve(kHeaderSize + packed.size());
    Out h(file);
    h.raw(kMagic, 4);
    h.u32(kCaptureVersion);
    h.i32(c.seed);
    h.i32(c.zone_x);
    h.i32(c.zone_y);
    h.u8(c.side);
    h.u8(c.site.cell_kind);
    h.u8(c.site.cell_style);
    h.u8(c.site.record_kind);
    h.u32(c.site.flags);
    h.u8(c.site.cell_power);
    h.u8(0);
    h.u8(0);
    h.u8(0);
    h.i32(c.site.cell_level);
    h.u32(uint32_t(payload.size()));
    h.u32(uint32_t(packed.size()));
    h.raw(packed.data(), packed.size());
    return file;
}

bool capture_decode(const uint8_t* data, size_t len, ZoneCapture* out, std::string* err) {
    if (!data || !out) return fail(err, "no data");
    In h(data, len);
    char magic[4];
    if (!h.raw(magic, 4) || std::memcmp(magic, kMagic, 4) != 0) return fail(err, "not a zone capture");
    const uint32_t version = h.u32();
    if (!h.ok()) return fail(err, "short header");
    if (version != kCaptureVersion) return fail(err, version > kCaptureVersion ? "a newer capture version" : "an unknown capture version");
    ZoneCapture c;
    c.seed = h.i32();
    c.zone_x = h.i32();
    c.zone_y = h.i32();
    c.side = h.u8();
    c.site.cell_kind = h.u8();
    c.site.cell_style = h.u8();
    c.site.record_kind = h.u8();
    c.site.flags = h.u32();
    c.site.cell_power = h.u8();
    h.u8();
    h.u8();
    h.u8();
    c.site.cell_level = h.i32();
    const uint32_t raw_len = h.u32(), packed_len = h.u32();
    if (!h.ok()) return fail(err, "short header");
    if (raw_len > kMaxRaw || packed_len != h.left()) return fail(err, "bad payload size");

    std::vector<uint8_t> payload(raw_len);
    mz_ulong got = raw_len;
    if (mz_uncompress(payload.data(), &got, data + (len - packed_len), packed_len) != MZ_OK || got != raw_len)
        return fail(err, "corrupt payload");

    In p(payload.data(), payload.size());
    c.columns.resize(kCaptureColumns);
    for (CapturedColumn& col : c.columns) {
        col.base_z = p.i32();
        const uint32_t n = p.u32();
        if (!p.ok() || n > kMaxBlocksPerColumn) return fail(err, "bad column");
        col.blocks.resize(n);
        if (n && !p.raw(col.blocks.data(), n * sizeof(CapturedBlock))) return fail(err, "short column");
    }
    c.terrain.resize(kCaptureColumns);
    for (float& t : c.terrain) t = p.f32();
    const uint32_t np = p.u32();
    if (!p.ok() || np > kMaxPlants) return fail(err, "bad plant count");
    c.plants.resize(np);
    for (CapturedPlant& pl : c.plants) {
        pl.type = p.i32();
        for (int64_t& v : pl.pos) v = p.i64();
        pl.scale = p.f32();
        pl.rotation = p.f32();
        for (float& v : pl.color) v = p.f32();
        pl.flags = p.u32();
    }
    if (!p.ok()) return fail(err, "short plants");
    if (p.left() != 0) return fail(err, "trailing bytes");
    *out = std::move(c);
    return true;
}

std::string capture_file_name(int32_t seed, int32_t zone_x, int32_t zone_y) {
    return std::to_string(seed) + "_" + std::to_string(zone_x) + "_" + std::to_string(zone_y) + ".kzone";
}

namespace {

const CapturedColumn* column_at(const ZoneCapture& c, int32_t x, int32_t y) {
    const int64_t lx = int64_t(x) - int64_t(c.zone_x) * kCaptureSide, ly = int64_t(y) - int64_t(c.zone_y) * kCaptureSide;
    if (lx < 0 || ly < 0 || lx >= kCaptureSide || ly >= kCaptureSide || c.columns.size() != size_t(kCaptureColumns)) return nullptr;
    return &c.columns[size_t(ly * kCaptureSide + lx)];
}

CapturedBlock grey(uint8_t v, uint8_t type) { return CapturedBlock{v, v, v, type}; }

}  // namespace

bool capture_block(const ZoneCapture& c, int32_t x, int32_t y, int32_t z, CapturedBlock* out) {
    const CapturedColumn* col = column_at(c, x, y);
    if (!col || !out) return false;
    if (z < col->base_z) {
        *out = grey(200, kSolid);
    } else if (int64_t(z) - col->base_z >= int64_t(col->blocks.size())) {
        *out = grey(255, z <= 0 ? kWater : 0);
    } else {
        const CapturedBlock& b = col->blocks[size_t(z - col->base_z)];
        if ((b.type & kKindMask) == 0 && z <= 0 && !(b.type & kInterior))
            *out = grey(255, kWater);
        else
            *out = b;
    }
    return true;
}

bool capture_top(const ZoneCapture& c, int32_t x, int32_t y, int32_t* z) {
    const CapturedColumn* col = column_at(c, x, y);
    if (!col || !z) return false;
    int32_t top = col->base_z - 1;
    for (size_t i = col->blocks.size(); i-- > 0;) {
        const uint8_t kind = col->blocks[i].type & kKindMask;
        if (kind != 0 && kind != kWater) {
            top = col->base_z + int32_t(i);
            break;
        }
    }
    *z = top;
    return true;
}

bool capture_set(ZoneCapture& c, int32_t x, int32_t y, int32_t z, CapturedBlock b) {
    const CapturedColumn* found = column_at(c, x, y);
    if (!found) return false;
    CapturedColumn& col = const_cast<CapturedColumn&>(*found);
    const int64_t top = int64_t(col.base_z) + int64_t(col.blocks.size());
    if ((b.type & kKindMask) == 0 && z >= top) return true;            // air over the column: nothing to store
    if (z <= 0 && !(b.type & (kKindMask | kInterior))) b = CapturedBlock{255, 255, 255, kWater};
    constexpr uint8_t kUnderwater = 0x80;
    if (z < col.base_z) {                                               // grow down: the block, then rock up to the old bottom
        const int32_t old = col.base_z;
        std::vector<CapturedBlock> grown(size_t(old - z), CapturedBlock{200, 200, 200, kBuilding});
        grown[0] = b;
        col.blocks.insert(col.blocks.begin(), grown.begin(), grown.end());
        col.base_z = z;
        return true;
    }
    const size_t i = size_t(z - col.base_z);
    if (i >= col.blocks.size()) col.blocks.resize(i + 1);              // new cells are air
    CapturedBlock& cell = col.blocks[i];
    if (cell.type & kUnderwater) {
        if ((b.type & kKindMask) == 0) return true;
        cell = b;
        cell.type |= kUnderwater;
    } else {
        cell = b;
    }
    return true;
}

}  // namespace kyubu::structgen
