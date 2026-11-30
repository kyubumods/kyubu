// creature_rule_proto: development only. creature_max_hp_rule has no Lua form (the game asks from several threads), so this
// small native mod is the in-game check of it: a creature whose health factor is 7 has three times the maximum health.
#include "kyubu.hpp"

namespace {

float KYUBU_CALL triple_marked(const KyubuMaxHpQuery* q, float hp, void*) { return q->hp_multiplier == 7.0f ? hp * 3.0f : hp; }

struct CreatureRuleProto {
    explicit CreatureRuleProto(kyubu::Mod& m) {
        const KyubuResult r = m.creature_max_hp_rule(triple_marked, nullptr);
        m.info("ccr: max hp rule %s (%d)", r == KY_OK ? "set" : "FAIL", (int)r);
    }
};

}  // namespace

KYUBU_MOD("creature_rule_proto", KY_SIDE_BOTH, CreatureRuleProto)
