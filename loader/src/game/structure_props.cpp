// Structures: what a prop becomes in the game. See structure_props.h.
#include "structure_props.h"

#include <cmath>
#include <cstdlib>
#include <cstring>

#include "api.h"
#include "log.h"
#include "registry.h"

namespace kyubu::game {

namespace sg = structgen;

namespace {

constexpr int64_t kUnit = 65536;   // world units per block

struct Named {
    const char* name;
    int32_t value;
};
constexpr Named kObjects[] = {{"door", 1}, {"big_door", 2}, {"window", 3}, {"spike_trap", 7}, {"chest", 10},
                              {"table", 12}, {"stool", 16}, {"bed", 19}, {"barrel", 24}};
constexpr Named kLights[] = {{"torch", 54}, {"red_torch", 51}, {"green_torch", 52}, {"blue_torch", 53}, {"yellow_torch", 54},
                             {"plant_torch", 14}, {"lantern", 13}, {"chandelier", 56}};

bool parse_int(const std::string& s, int64_t lo, int64_t hi, int32_t* out) {
    if (s.empty()) return false;
    char* end = nullptr;
    const long long v = std::strtoll(s.c_str(), &end, 10);
    if (*end || v < lo || v > hi) return false;
    *out = int32_t(v);
    return true;
}

bool parse_floats(const std::string& s, float* out, int n) {
    const char* c = s.c_str();
    for (int i = 0; i < n; ++i) {
        char* end = nullptr;
        const double v = std::strtod(c, &end);
        if (end == c || !std::isfinite(v)) return false;
        out[i] = float(v);
        c = end;
    }
    while (*c == ' ') ++c;
    return *c == 0;
}

bool parse_bool(const std::string& s, bool* out) {
    if (s == "true" || s == "1") return *out = true, true;
    if (s == "false" || s == "0") return *out = false, true;
    return false;
}

bool named_or_number(const std::string& s, const Named* table, size_t n, int32_t* out) {
    for (size_t i = 0; i < n; ++i)
        if (s == table[i].name) return *out = table[i].value, true;
    return parse_int(s, 0, 127, out);
}

int quarter_turns(sg::Dir d) { return d <= sg::Dir::YNeg ? int(d) : 0; }

bool bad(std::string* why, const std::string& text) {
    if (why) *why = text;
    return false;
}

// The middle of the prop's cells, on their bottom, in world units.
void foot(const sg::Prop& p, int64_t pos[3]) {
    pos[0] = int64_t(p.pos.x) * kUnit + int64_t(p.size.x) * kUnit / 2;
    pos[1] = int64_t(p.pos.y) * kUnit + int64_t(p.size.y) * kUnit / 2;
    pos[2] = int64_t(p.pos.z) * kUnit;
}

}  // namespace

const std::string* prop_param(const sg::Prop& p, const sg::PropTable* t, const std::string& key) {
    for (const auto& [k, v] : p.params)
        if (k == key) return &v;
    if (t)
        for (const auto& [k, v] : t->params)
            if (k == key) return &v;
    return nullptr;
}

bool prop_to_object(const sg::Prop& p, const sg::PropTable* t, KyubuWorldgenObject* out, std::string* why) {
    KyubuWorldgenObject o = {};
    o.size = sizeof o;
    const std::string* v = prop_param(p, t, "object");
    if (!v) return bad(why, "no 'object' param");
    if (!named_or_number(*v, kObjects, std::size(kObjects), &o.type)) return bad(why, "object '" + *v + "' is no object name or 0 to 127");
    int32_t state = 1;
    if ((v = prop_param(p, t, "state")) && !parse_int(*v, 0, 2, &state)) return bad(why, "state '" + *v + "' is not 0 to 2");
    o.state = uint8_t(state);
    o.rotation = quarter_turns(p.facing);
    if ((v = prop_param(p, t, "box"))) {
        if (!parse_floats(*v, o.box, 3) || o.box[0] < 0 || o.box[1] < 0 || o.box[2] < 0 || o.box[0] > 64 || o.box[1] > 64 || o.box[2] > 64)
            return bad(why, "box '" + *v + "' is not three numbers 0 to 64");
    } else {
        const bool odd = o.rotation % 2 != 0;   // the prop's cells are turned; the object's box is not
        o.box[0] = float(odd ? p.size.y : p.size.x);
        o.box[1] = float(odd ? p.size.x : p.size.y);
        o.box[2] = float(p.size.z);
    }
    foot(p, o.pos);
    *out = o;
    return true;
}

bool prop_to_light(const sg::Prop& p, const sg::PropTable* t, KyubuWorldgenLight* out, std::string* why) {
    KyubuWorldgenLight l = {};
    l.size = sizeof l;
    l.type = 54;
    l.scale = 0.0625f;
    l.color[0] = 0.8f;
    l.color[1] = 0.7f;
    l.color[2] = 0.2f;
    bool lit = true, support = true;
    const std::string* v;
    if ((v = prop_param(p, t, "light")) && !named_or_number(*v, kLights, std::size(kLights), &l.type))
        return bad(why, "light '" + *v + "' is no light name or 0 to 127");
    if ((v = prop_param(p, t, "color")) &&
        (!parse_floats(*v, l.color, 3) || l.color[0] < 0 || l.color[1] < 0 || l.color[2] < 0 || l.color[0] > 4 || l.color[1] > 4 ||
         l.color[2] > 4))
        return bad(why, "color '" + *v + "' is not three numbers 0 to 4");
    if ((v = prop_param(p, t, "scale")) && (!parse_floats(*v, &l.scale, 1) || !(l.scale > 0 && l.scale <= 4)))
        return bad(why, "scale '" + *v + "' is not above 0 and at most 4");
    if ((v = prop_param(p, t, "lit")) && !parse_bool(*v, &lit)) return bad(why, "lit '" + *v + "' is not true or false");
    if ((v = prop_param(p, t, "support")) && !parse_bool(*v, &support)) return bad(why, "support '" + *v + "' is not true or false");
    l.flags = (lit ? KY_WG_LIGHT_LIT : 0u) | (support ? KY_WG_LIGHT_SUPPORT : 0u);
    l.rotation = float(90 * quarter_turns(p.facing));
    foot(p, l.pos);
    *out = l;
    return true;
}

bool prop_to_spawn(const sg::Prop& p, const sg::PropTable* t, const PropZone& z, KyubuWorldgenSpawn* out, std::string* why) {
    KyubuWorldgenSpawn s = {};
    s.size = sizeof s;
    const std::string* v = prop_param(p, t, "entity");
    int32_t n = 0;
    if (!v) return bad(why, "no 'entity' param");
    if (!parse_int(*v, 0, 0xFFFF, &n)) return bad(why, "entity '" + *v + "' is not a number 0 to 65,535");
    s.entity_type = uint32_t(n);
    s.hostile_type = 1;
    if ((v = prop_param(p, t, "hostile")) && !parse_int(*v, 1, 255, &s.hostile_type)) return bad(why, "hostile '" + *v + "' is not 1 to 255");
    s.level = z.level < 1 ? 1 : z.level;
    if ((v = prop_param(p, t, "level")) && *v != "zone" && !parse_int(*v, 1, 0x7FFFFFFF, &s.level))
        return bad(why, "level '" + *v + "' is not 'zone' or a number from 1");
    n = z.power;
    if ((v = prop_param(p, t, "power")) && !parse_int(*v, 0, 4, &n)) return bad(why, "power '" + *v + "' is not 0 to 4");
    s.power_base = uint8_t(n);
    bool flag = false;
    if ((v = prop_param(p, t, "elite"))) {
        if (!parse_bool(*v, &flag)) return bad(why, "elite '" + *v + "' is not true or false");
        if (flag) s.appearance_flags |= 0x200;
    }
    flag = z.dungeon;
    if ((v = prop_param(p, t, "dungeon")) && !parse_bool(*v, &flag)) return bad(why, "dungeon '" + *v + "' is not true or false");
    if (flag) s.appearance_flags |= 0x1000;
    if ((v = prop_param(p, t, "radius")) && (!parse_floats(*v, &s.radius, 1) || s.radius < 0))
        return bad(why, "radius '" + *v + "' is not a number from 0");
    s.rotation = float(90 * quarter_turns(p.facing));
    foot(p, s.pos);
    *out = s;
    return true;
}

bool prop_to_model(const sg::Prop& p, const sg::PropTable* t, KyubuModelProp* out, std::string* model, std::string* why) {
    KyubuModelProp m = {};
    m.size = sizeof m;
    m.scale = 0.0625f;
    m.opacity = 1.0f;
    const std::string* v = prop_param(p, t, "model");
    if (!v || v->empty()) return bad(why, "no 'model' param");
    *model = *v;
    float yaw = 0.0f;
    if ((v = prop_param(p, t, "scale")) && (!parse_floats(*v, &m.scale, 1) || !(m.scale > 0 && m.scale <= 4)))
        return bad(why, "scale '" + *v + "' is not above 0 and at most 4");
    if ((v = prop_param(p, t, "yaw")) && !parse_floats(*v, &yaw, 1)) return bad(why, "yaw '" + *v + "' is not a number");
    if ((v = prop_param(p, t, "pivot"))) {
        if (!parse_floats(*v, m.pivot, 3)) return bad(why, "pivot '" + *v + "' is not three numbers");
        m.flags |= KY_PROP_PIVOT;
    }
    bool glow = false, lit = true;
    if ((v = prop_param(p, t, "glow")) && !parse_bool(*v, &glow)) return bad(why, "glow '" + *v + "' is not true or false");
    if ((v = prop_param(p, t, "block_light")) && !parse_bool(*v, &lit)) return bad(why, "block_light '" + *v + "' is not true or false");
    if (glow) m.flags |= KY_PROP_GLOW;
    else if (lit) m.flags |= KY_PROP_BLOCK_LIGHT;
    if ((v = prop_param(p, t, "shininess")) && (!parse_floats(*v, &m.shininess, 1) || !(m.shininess >= 0 && m.shininess <= 1)))
        return bad(why, "shininess '" + *v + "' is not 0 to 1");
    m.yaw = yaw + float(quarter_turns(p.facing)) * 1.57079632679f;
    foot(p, m.pos);
    m.model = model->c_str();
    *out = m;
    return true;
}

bool structure_prop_add(KyubuModHandle self, const sg::Structure& st, const sg::Prop& p, const PropZone& z, const std::string& structure,
                        ModelPropBatch* models) {
    const sg::PropTable* t = st.prop_table(p.kind);
    if (!t || t->becomes == sg::PropBecomes::None) return false;
    const KyubuApi* api = api_table();
    std::string why;
    KyubuResult r = KY_OK;
    switch (t->becomes) {
        case sg::PropBecomes::Object: {
            KyubuWorldgenObject o;
            if (!prop_to_object(p, t, &o, &why)) break;
            r = api->worldgen_object_add(self, &o, nullptr);
            break;
        }
        case sg::PropBecomes::Light: {
            KyubuWorldgenLight l;
            if (!prop_to_light(p, t, &l, &why)) break;
            r = api->worldgen_light_add(self, &l);
            break;
        }
        case sg::PropBecomes::Model: {
            if (!models) return false;   // only Cube.exe draws: Server.exe skips it without a message
            KyubuModelProp m;
            std::string id;
            if (!prop_to_model(p, t, &m, &id, &why)) break;
            if (Registries::get().lookup("kyubu:models", id, nullptr) != KY_OK) {
                KWARN("structures: %s: prop '%s' at %d %d %d: model '%s' is not in kyubu:models: not drawn", structure.c_str(),
                      p.kind.c_str(), p.pos.x, p.pos.y, p.pos.z, id.c_str());
                return false;
            }
            models->models.push_back(id);
            m.model = models->models.back().c_str();
            models->props.push_back(m);
            return true;
        }
        case sg::PropBecomes::Spawn: {
            if (z.side != KY_SIDE_SERVER) return false;   // creatures are the server side's
            KyubuWorldgenSpawn s;
            if (!prop_to_spawn(p, t, z, &s, &why)) break;
            r = api->worldgen_spawn_add(self, &s, nullptr);
            break;
        }
        default:
            return false;
    }
    if (!why.empty()) {
        KWARN("structures: %s: prop '%s' at %d %d %d: %s", structure.c_str(), p.kind.c_str(), p.pos.x, p.pos.y, p.pos.z, why.c_str());
        return false;
    }
    if (r != KY_OK) {
        KWARN("structures: %s: prop '%s' at %d %d %d was refused (%d)", structure.c_str(), p.kind.c_str(), p.pos.x, p.pos.y, p.pos.z, int(r));
        return false;
    }
    return true;
}

}  // namespace kyubu::game
