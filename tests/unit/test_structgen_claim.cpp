// Structure generation, placement mode "vanilla_dungeon". On the grower's
// fixture tests/fixtures/structgen/grow_set.structure.toml with its id and placement changed per case, over made-up region cells:
// loading the mode's keys, a site's biome, the pool's odds within 2 % over 10,000 cells, a new structure only taking sites, and every claimed instance found from each zone it overlaps (against a brute force over the cells).
#include "doctest.h"

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "structgen/claim.h"
#include "structgen/rng.h"

using namespace kyubu::structgen;

namespace {

const std::string kDir = KYUBU_SOURCE_DIR "/tests/fixtures/structgen/";
constexpr uint64_t kSeed = 26879;

const Structure& grow_set() {
    static Structure s;
    static bool loaded = false;
    if (!loaded) {
        std::string err;
        REQUIRE_MESSAGE(load_structure(kDir + "grow_set.structure.toml", &s, &err), err);
        loaded = true;
    }
    return s;
}

constexpr uint32_t kAnyBiome = (1u << kBiomeCount) - 1;

// In every biome's pool unless the test narrows it. The default weight is so large that the game's entries almost never win.
Structure claiming(const char* id, uint32_t weight = kMaxPoolWeight, int32_t reach = 48) {
    Structure s = grow_set();
    s.def.id = id;
    s.def.placement = Placement{};
    s.def.placement.mode = PlacementMode::VanillaDungeon;
    s.def.placement.biomes = kAnyBiome;
    s.def.placement.weight = weight;
    s.def.growth.reach = reach;
    return s;
}

DungeonCell dungeon(uint8_t style = 0, int32_t level = 5) { return DungeonCell{kCellDungeon, style, 77, level, 2}; }

// Made-up cells: from a hash of the zone, about half are dungeons (the rest none, city, portal or palace), any style, level 1 to 40.
DungeonCell made_up_cell(int32_t zx, int32_t zy) {
    const uint64_t h = mix64(instance_seed(99, "cells", zx, zy, 0));
    static const uint8_t kinds[8] = {3, 3, 3, 3, 0, 1, 4, 5};
    DungeonCell c;
    c.kind = kinds[h & 7];
    c.style = uint8_t((h >> 8) % 6);
    c.seed = int32_t((h >> 16) & 0xFFFF);
    c.level = int32_t(1 + (h >> 32) % 40);
    c.rarity = uint8_t((h >> 40) % 5);
    c.biome = uint8_t((h >> 48) % kBiomeCount);
    return c;
}

std::string parse_error(const std::string& text) {
    StructureDef d;
    std::string err;
    CHECK_FALSE(parse_structure("t.structure.toml", text, &d, &err));
    return err;
}

const char* kBase = "kinds = [\"door\"]\npieces = [\"p\"]\nstart = \"a\"\n[growth.cap]\ndoor = \"cap\"\n";

}  // namespace

TEST_CASE("structgen claim: the mode's keys load") {
    const std::string b = kBase;
    StructureDef d;
    std::string err;
    REQUIRE_MESSAGE(parse_structure("t.structure.toml",
                                    b + "[placement]\nmode = \"vanilla_dungeon\"\nbiomes = [\"normal\", \"snow\"]\nweight = 3\n"
                                        "level = [3, 12]\n",
                                    &d, &err),
                    err);
    CHECK(d.placement.mode == PlacementMode::VanillaDungeon);
    CHECK(d.placement.biomes == ((1u << kBiomeNormal) | (1u << kBiomeSnow)));
    CHECK(d.placement.weight == 3);
    CHECK(d.placement.has_level);
    CHECK(d.placement.level_min == 3);
    CHECK(d.placement.level_max == 12);

    const std::string v = b + "[placement]\nmode = \"vanilla_dungeon\"\n";
    const std::string p = v + "biomes = [\"normal\"]\n";
    REQUIRE_MESSAGE(parse_structure("t.structure.toml",
                                    v + "biomes = [\"snow\", \"normal\", \"desert\", \"jungle\", \"lava\", \"ocean\"]\n", &d, &err),
                    err);
    CHECK(d.placement.biomes == kAnyBiome);
    CHECK(d.placement.weight == 1);
    CHECK_FALSE(d.placement.has_level);
    REQUIRE_MESSAGE(parse_structure("t.structure.toml", b + "[placement]\nmode = \"grid\"\nspacing = 2\n", &d, &err), err);
    CHECK(d.placement.mode == PlacementMode::Grid);
    CHECK(d.placement.spacing == 2);
    REQUIRE_MESSAGE(parse_structure("t.structure.toml", b + "[growth]\nreach = 383\n[placement]\nmode = \"vanilla_dungeon\"\nbiomes = [\"ocean\"]\n",
                                    &d, &err),
                    err);
    CHECK(d.placement.title.empty());
    REQUIRE_MESSAGE(parse_structure("t.structure.toml", p + "title = \"@ Cellar\"\n", &d, &err), err);
    CHECK(d.placement.title == "@ Cellar");
    REQUIRE_MESSAGE(parse_structure("t.structure.toml", p + "title = \"The Pit\"\n", &d, &err), err);
    CHECK(d.placement.title == "The Pit");
    CHECK(d.placement.area == 0);
    REQUIRE_MESSAGE(parse_structure("t.structure.toml", p + "area = 330\n", &d, &err), err);
    CHECK(d.placement.area == 330);

    const std::string F = "t.structure.toml: ";
    const std::vector<std::pair<std::string, std::string>> cases = {
        {b + "[placement]\nmode = \"dungeon\"\n", F + "placement.mode must be \"grid\" or \"vanilla_dungeon\", not \"dungeon\""},
        {v, F + "placement.biomes is missing (the mode \"vanilla_dungeon\" needs it)"},
        {v + "biomes = []\n", F + "placement.biomes must list at least one biome"},
        {v + "biomes = [\"swamp\"]\n", F + "placement.biomes: 'swamp' is not a biome (snow, normal, desert, jungle, lava, ocean)"},
        {v + "biomes = [\"snow\", \"snow\"]\n", F + "placement.biomes lists 'snow' twice"},
        {p + "share = 0.5\n", F + "placement (mode \"vanilla_dungeon\"): unknown key 'share'"},
        {p + "styles = [\"castle\"]\n", F + "placement (mode \"vanilla_dungeon\"): unknown key 'styles'"},
        {p + "spacing = 2\n", F + "placement (mode \"vanilla_dungeon\"): unknown key 'spacing'"},
        {b + "[placement]\nbiomes = [\"snow\"]\n", F + "placement: unknown key 'biomes'"},
        {p + "level = [9, 2]\n", F + "placement.level must be [low, high] with 0 <= low <= high <= 100000"},
        {b + "[growth]\nreach = 384\n[placement]\nmode = \"vanilla_dungeon\"\nbiomes = [\"normal\"]\n",
         F + "growth.reach must be at most 383 with placement.mode \"vanilla_dungeon\" (the dungeon zone and one zone around it)"},
        {p + "title = \"\"\n", F + "placement.title must be a non-empty string"},
        {p + "title = 3\n", F + "placement.title must be a non-empty string"},
        {p + "title = \"@ of @\"\n", F + "placement.title has more than one '@'"},
        {p + "title = \"a\\tb\"\n", F + "placement.title has a control character"},
        {p + "title = \"" + std::string(65, 'x') + "\"\n", F + "placement.title is longer than 64 bytes"},
        {b + "[placement]\ntitle = \"@ Cellar\"\n", F + "placement: unknown key 'title'"},
        {p + "area = 0\n", F + "placement.area must be an integer from 1 to 542"},
        {p + "area = 543\n", F + "placement.area must be an integer from 1 to 542"},
        {p + "area = 12.5\n", F + "placement.area must be an integer from 1 to 542"},
        {b + "[placement]\narea = 300\n", F + "placement: unknown key 'area'"},
    };
    for (const auto& [text, want] : cases) {
        const std::string got = parse_error(text);
        CHECK_MESSAGE(got == want, "got: " << got << "\nwant: " << want);
    }
    for (const char* weight : {"0", "101", "1.5"}) CHECK(parse_error(p + "weight = " + weight + "\n").find("placement.weight") != std::string::npos);
}

TEST_CASE("structgen claim: a claimed site's area holds its footprint") {
    // The radius at which the quest tag shows, 0.827 r, reaches the footprint; never below the game's 150, at
    // most 640 (the record's centre is that far inside its square)
    Structure s = claiming("claim_a", 1, 320);
    CHECK(claim_area(s) == 453);   // unset: the corner of the reach square, 320 x sqrt(2) = 452.5, rounded up
    s.def.placement.area = 330;
    CHECK(claim_area(s) == 330);
    const float r = claim_area_radius(s, 150.0f);
    CHECK(r == 400.0f);   // ceil(330 / 0.8269)
    const double d = 330.0;   // a block at the footprint's edge: the record's influence there is above the tag's 0.1
    const double q = 1.0 - d * d / (double(r) * double(r));
    CHECK(q * q > 0.1);
    CHECK(claim_area_radius(s, 500.0f) == 500.0f);   // a wider area stays as the game made it
    s.def.placement.area = 10;
    CHECK(claim_area_radius(s, 150.0f) == 150.0f);   // a small structure: the game's radius
    s.def.placement.area = 0;
    s.def.growth.reach = kClaimMaxReach;
    CHECK(claim_area_radius(s, 150.0f) == kClaimAreaMaxRadius);   // 542 / 0.8269 = 656, held at 640
}

TEST_CASE("structgen claim: a site's biome and the game's weight") {
    SiteClimate c;
    CHECK(site_biome(0, c) == kBiomeNormal);
    c.temperature = 0.29f;
    CHECK(site_biome(0, c) == kBiomeSnow);
    c.temperature = 0.3f;
    CHECK(site_biome(3, c) == kBiomeNormal);
    c.temperature = 0.9f;
    CHECK(site_biome(4, c) == kBiomeJungle);   // temple
    CHECK(site_biome(5, c) == kBiomeDesert);   // pyramid
    c.firelands = 0.5f;
    CHECK(site_biome(5, c) == kBiomeDesert);
    c.firelands = 0.6f;
    CHECK(site_biome(5, c) == kBiomeLava);
    c.ocean = true;
    CHECK(site_biome(5, c) == kBiomeOcean);   // ocean before everything
    for (uint8_t style = 0; style < 4; ++style) CHECK(vanilla_weight(style) == 4);
    CHECK(vanilla_weight(4) == 1);
    CHECK(vanilla_weight(5) == 1);
}

TEST_CASE("structgen claim: filters") {
    Structure s = claiming("claim_a");
    CHECK(claim_filters_pass(s, dungeon(0)));
    CHECK(claim_filters_pass(s, dungeon(5)));
    CHECK_FALSE(claim_filters_pass(s, dungeon(6)));   // not a style the game makes
    for (uint8_t kind : {0, 1, 4, 5}) {
        DungeonCell c = dungeon();
        c.kind = kind;
        CHECK_FALSE(claim_filters_pass(s, c));   // the large palace (5) included
    }
    s.def.placement.biomes = (1u << kBiomeNormal) | (1u << kBiomeSnow);
    for (uint8_t biome = 0; biome < kBiomeCount; ++biome) {
        DungeonCell c = dungeon();
        c.biome = biome;
        CHECK(claim_filters_pass(s, c) == (biome == kBiomeNormal || biome == kBiomeSnow));
        c.biome = kBiomeCount;
        CHECK_FALSE(claim_filters_pass(s, c));
    }
    s.def.placement.biomes = kAnyBiome;
    s.def.placement.has_level = true, s.def.placement.level_min = 4, s.def.placement.level_max = 6;
    CHECK_FALSE(claim_filters_pass(s, dungeon(0, 3)));
    CHECK(claim_filters_pass(s, dungeon(0, 4)));
    CHECK(claim_filters_pass(s, dungeon(0, 6)));
    CHECK_FALSE(claim_filters_pass(s, dungeon(0, 7)));
    // A grid structure claims nothing, and a claiming structure has no grid instances.
    Structure g = grow_set();
    CHECK_FALSE(claim_filters_pass(g, dungeon()));
    CHECK(claim_site({&g}, kSeed, 0, 0, dungeon()) == -1);
    CHECK(instances_in_zone(s, kSeed, 0, 0, {}, {}).empty());
}

TEST_CASE("structgen claim: stable claims") {
    const Structure a = claiming("claim_a", 1), b = claiming("claim_b", 1), c = claiming("claim_c", 2);
    int moved_seed = 0, to_c = 0;
    for (int32_t zy = -20; zy < 20; ++zy)
        for (int32_t zx = 32780; zx < 32820; ++zx) {
            const int two = claim_site({&a, &b}, kSeed, zx, zy, dungeon());
            // The registration order does not change which structure takes the site.
            CHECK(claim_site({&b, &a}, kSeed, zx, zy, dungeon()) == (two < 0 ? -1 : 1 - two));
            // The same answer whatever the cell's seed, level, rarity or (for these) biome.
            DungeonCell other = dungeon(1, 30);
            other.seed = 12345, other.rarity = 4, other.biome = kBiomeSnow;
            CHECK(claim_site({&a, &b}, kSeed, zx, zy, other) == two);
            // A third structure only takes sites: every other site keeps its holder.
            const int three = claim_site({&a, &b, &c}, kSeed, zx, zy, dungeon());
            CHECK((three == two || three == 2));
            to_c += three == 2;
            moved_seed += claim_site({&a, &b}, kSeed + 1, zx, zy, dungeon()) != two;
        }
    CHECK(to_c > 200);
    CHECK(moved_seed > 200);
}

TEST_CASE("structgen claim: the pool's odds are met within 2 % over 10,000 cells") {
    constexpr int kCells = 10000;
    // the fraction of the sites each of `list` takes, over cells of `style` in biome `biome`
    const auto odds = [](const std::vector<const Structure*>& list, uint8_t style, uint8_t biome) {
        std::vector<int> got(list.size(), 0);
        for (int i = 0; i < kCells; ++i) {
            DungeonCell cell = dungeon(style);
            cell.biome = biome;
            const int w = claim_site(list, kSeed, i % 100 - 50, i / 100 + 1000, cell);
            if (w >= 0) ++got[size_t(w)];
        }
        std::vector<double> out;
        for (int n : got) out.push_back(double(n) / kCells);
        return out;
    };
    const auto near = [](double got, double want) { return std::fabs(got - want) <= 0.02; };
    Structure a = claiming("claim_a", 1), b = claiming("claim_b", 1);
    // normal and snow: the game's four types and one structure, a fifth each
    CHECK(near(odds({&a}, 0, kBiomeNormal)[0], 1.0 / 5));
    // two structures: a sixth each
    auto two = odds({&a, &b}, 2, kBiomeSnow);
    CHECK(near(two[0], 1.0 / 6));
    CHECK(near(two[1], 1.0 / 6));
    // desert (pyramid) and jungle (temple): the game's one type
    CHECK(near(odds({&a}, 5, kBiomeDesert)[0], 1.0 / 2));
    CHECK(near(odds({&a, &b}, 4, kBiomeJungle)[0], 1.0 / 3));
    // weights: 4 against the game's 4; 1 and 3 beside it
    a.def.placement.weight = 4;
    CHECK(near(odds({&a}, 0, kBiomeOcean)[0], 4.0 / 8));
    a.def.placement.weight = 1, b.def.placement.weight = 3;
    two = odds({&a, &b}, 0, kBiomeNormal);
    CHECK(near(two[0], 1.0 / 8));
    CHECK(near(two[1], 3.0 / 8));
    // another biome: no site, and the structure leaves the others' odds alone
    b.def.placement.biomes = 1u << kBiomeLava;
    two = odds({&a, &b}, 0, kBiomeNormal);
    CHECK(near(two[0], 1.0 / 5));
    CHECK(two[1] == 0.0);
}

TEST_CASE("structgen claim: every claimed instance is found from each zone it overlaps") {
    // reach 48 stays in the dungeon zone, 200 reaches the neighbours, 383 (the most) reaches all eight.
    Structure a = claiming("claim_a", 2, 48), b = claiming("claim_b", 2, 200), c = claiming("claim_c", 4, 383);
    c.def.placement.biomes = (1u << kBiomeSnow) | (1u << kBiomeNormal) | (1u << kBiomeOcean);
    c.def.placement.has_level = true, c.def.placement.level_min = 1, c.def.placement.level_max = 25;
    const std::vector<const Structure*> list = {&a, &b, &c};

    for (const auto [zx0, zy0] : {std::pair<int32_t, int32_t>{0, 0}, {-12, -7}, {32790, 32790}}) {
        CAPTURE(zx0);
        constexpr int32_t kSide = 24;
        // Brute force: every claim of the cells around the zones looked at, each tested against every zone.
        std::vector<Claim> all;
        for (int32_t zy = zy0 - 2; zy < zy0 + kSide + 2; ++zy)
            for (int32_t zx = zx0 - 2; zx < zx0 + kSide + 2; ++zx) {
                const DungeonCell cell = made_up_cell(zx, zy);
                const int i = claim_site(list, kSeed, zx, zy, cell);
                if (i >= 0) {
                    CHECK(cell.kind == kCellDungeon);
                    all.push_back(Claim{zx, zy, i, claim_anchor_x(zx), claim_anchor_y(zy), cell});
                }
            }
        int pairs = 0, spill = 0, nine = 0;
        std::vector<int> zones_of(all.size(), 0);
        for (int32_t zy = zy0; zy < zy0 + kSide; ++zy)
            for (int32_t zx = zx0; zx < zx0 + kSide; ++zx) {
                std::vector<Claim> expected;
                for (size_t k = 0; k < all.size(); ++k)
                    if (instance_area(*list[all[k].structure], all[k].x, all[k].y).overlaps(zone_area(zx, zy))) {
                        expected.push_back(all[k]);
                        ++zones_of[k];
                    }
                const std::vector<Claim> got = claims_in_zone(list, kSeed, zx, zy, made_up_cell);
                CHECK(got == expected);
                for (const Claim& cl : got) spill += cl.zx != zx || cl.zy != zy;
                pairs += int(got.size());
            }
        for (size_t k = 0; k < all.size(); ++k) {
            const Claim& cl = all[k];
            const bool inside = cl.zx >= zx0 + 1 && cl.zx < zx0 + kSide - 1 && cl.zy >= zy0 + 1 && cl.zy < zy0 + kSide - 1;
            if (!inside) continue;
            // An instance away from the edge of the zones looked at is found in 1, 9 or 9 zones by its reach.
            CHECK(zones_of[k] == (cl.structure == 0 ? 1 : 9));
            nine += zones_of[k] == 9;
        }
        MESSAGE(all.size() << " claims, " << pairs << " zone-claim pairs, " << spill << " from a neighbour, " << nine
                           << " spanning 9 zones");
        CHECK(spill > 0);
        CHECK(nine > 0);
    }

    // The claimed instance's anchor is the zone's centre, and its cell comes with it.
    const Structure all = claiming("claim_a");
    const CellFn one = [](int32_t zx, int32_t zy) { return zx == -3 && zy == 4 ? DungeonCell{3, 1, 9, 17, 3} : DungeonCell{}; };   // weight 100: the site is the structure's
    const std::vector<Claim> got = claims_in_zone({&all}, kSeed, -3, 4, one);
    REQUIRE(got.size() == 1);
    CHECK(got[0] == Claim{-3, 4, 0, -3 * 256 + 128, 4 * 256 + 128, DungeonCell{3, 1, 9, 17, 3}});
    CHECK(claims_in_zone({&all}, kSeed, -2, 4, one).empty());   // reach 48 stays in its zone
    CHECK(claims_in_zone({&all}, kSeed, -3, 4, {}).empty());
}
