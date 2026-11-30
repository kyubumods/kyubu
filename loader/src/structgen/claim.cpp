// Structure generation, placement mode "vanilla_dungeon". The rules are written in claim.h.
#include "structgen/claim.h"

#include <algorithm>
#include <cmath>

#include "structgen/rng.h"

namespace kyubu::structgen {

uint8_t site_biome(uint8_t style, const SiteClimate& climate) {
    if (climate.ocean) return kBiomeOcean;
    if (climate.firelands > kLavaFirelands) return kBiomeLava;
    if (style == 4) return kBiomeJungle;
    if (style == 5) return kBiomeDesert;
    return climate.temperature < kSnowTemperature ? kBiomeSnow : kBiomeNormal;
}

uint32_t vanilla_weight(uint8_t style) { return style >= 4 ? 1 : 4; }

bool claim_filters_pass(const Structure& s, const DungeonCell& cell) {
    const Placement& p = s.def.placement;
    if (p.mode != PlacementMode::VanillaDungeon || cell.kind != kCellDungeon) return false;
    if (cell.style >= kDungeonStyleCount || cell.biome >= kBiomeCount || !(p.biomes & (1u << cell.biome))) return false;
    return !p.has_level || (cell.level >= p.level_min && cell.level <= p.level_max);
}

uint64_t claim_ticket(uint64_t world_seed, std::string_view id, int32_t zx, int32_t zy, uint32_t i) {
    return Rng(instance_seed(world_seed, id, zx, zy, i)).fork(hash_name("pool")).next();
}

int claim_site(const std::vector<const Structure*>& structures, uint64_t world_seed, int32_t zx, int32_t zy, const DungeonCell& cell) {
    int winner = -1;
    uint64_t best = 0;
    for (size_t i = 0; i < structures.size(); ++i) {
        const Structure& s = *structures[i];
        if (!claim_filters_pass(s, cell)) continue;
        for (uint32_t t = 0; t < s.def.placement.weight; ++t) {
            const uint64_t v = claim_ticket(world_seed, s.def.id, zx, zy, t);
            // equal values (as good as never) go to the first name, whatever the order of registration
            if (winner < 0 || v > best || (v == best && s.def.id < structures[winner]->def.id)) best = v, winner = int(i);
        }
    }
    if (winner < 0) return -1;
    for (uint32_t t = 0; t < vanilla_weight(cell.style); ++t)
        if (claim_ticket(world_seed, "", zx, zy, t) >= best) return -1;
    return winner;
}

int32_t claim_area(const Structure& s) {
    if (s.def.placement.area > 0) return s.def.placement.area;
    return int32_t(std::ceil(double(s.def.growth.reach) * std::sqrt(2.0)));
}

float claim_area_radius(const Structure& s, float vanilla) {
    const double want = std::ceil(double(claim_area(s)) / kClaimTagShown);
    const double r = std::min(want, double(kClaimAreaMaxRadius));
    return vanilla >= float(r) ? vanilla : float(r);
}

int32_t claim_anchor_x(int32_t zx) { return zx * kZoneBlocks + kZoneBlocks / 2; }
int32_t claim_anchor_y(int32_t zy) { return zy * kZoneBlocks + kZoneBlocks / 2; }

std::vector<Claim> claims_in_zone(const std::vector<const Structure*>& structures, uint64_t world_seed, int32_t zx, int32_t zy,
                                  const CellFn& cells) {
    std::vector<Claim> out;
    if (!cells) return out;
    const Area zone = zone_area(zx, zy);
    for (int32_t dy = -1; dy <= 1; ++dy)
        for (int32_t dx = -1; dx <= 1; ++dx) {
            const int32_t cx = zx + dx, cy = zy + dy;
            const DungeonCell cell = cells(cx, cy);
            if (cell.kind != kCellDungeon) continue;
            const int i = claim_site(structures, world_seed, cx, cy, cell);
            if (i < 0) continue;
            Claim c{cx, cy, i, claim_anchor_x(cx), claim_anchor_y(cy), cell};
            if (instance_area(*structures[i], c.x, c.y).overlaps(zone)) out.push_back(c);
        }
    return out;
}

}  // namespace kyubu::structgen
