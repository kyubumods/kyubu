// The pure part of mod items (loader/src/game/mod_items.h): the key rules, the table and the text of a pet item.
#include "doctest.h"

#include "cubeworld/types.h"
#include "mod_items.h"

using namespace kyubu;
using namespace kyubu::game;

TEST_CASE("mod items: the game's keys are refused, a consumable above 9 and a pet item are not") {
    CHECK(item_key_problem(1, 64, kItemMaterialAny).empty());
    CHECK(item_key_problem(1, 10, 0).empty());
    CHECK(!item_key_problem(1, 9, kItemMaterialAny).empty());   // the game's bomb-and-potion range 0 to 9
    CHECK(!item_key_problem(1, 0, kItemMaterialAny).empty());
    CHECK(item_key_problem(19, 101, 1).empty());
    CHECK(item_key_problem(19, 24, kItemMaterialAny).empty());   // a pet the game names: its name is still the mod's to set
    CHECK(!item_key_problem(3, 64, kItemMaterialAny).empty());   // a weapon
    CHECK(!item_key_problem(0, 64, kItemMaterialAny).empty());
    CHECK(!item_key_problem(1, 256, kItemMaterialAny).empty());
    CHECK(!item_key_problem(1, 64, 256).empty());
    CHECK(!item_key_problem(1, 64, -2).empty());
}

TEST_CASE("mod items: names and model ids") {
    CHECK(item_name_problem("Red Dragon Egg").empty());
    CHECK(!item_name_problem("").empty());
    CHECK(!item_name_problem(nullptr).empty());
    CHECK(!item_name_problem("tab\there").empty());
    CHECK(!item_name_problem("caf\xC3\xA9").empty());
    CHECK(item_name_problem(std::string(kItemNameMax, 'a').c_str()).empty());
    CHECK(!item_name_problem(std::string(kItemNameMax + 1, 'a').c_str()).empty());
    CHECK(item_model_problem("draconix:db-egg-red").empty());
    CHECK(!item_model_problem("two words").empty());
    CHECK(!item_model_problem("").empty());
}

TEST_CASE("mod items: the table finds an exact material before the any-material definition") {
    ModItemTable t;
    ModItem any;
    any.type = 19;
    any.sub_type = 101;
    any.mod = "a";
    any.name = "Dragon";
    ModItem black = any;
    black.material = 1;
    black.name = "Black Dragon";
    CHECK(t.define(any) == KY_OK);
    CHECK(t.define(black) == KY_OK);
    CHECK(t.size() == 2);
    CHECK(t.find(19, 101, 1)->name == "Black Dragon");
    CHECK(t.find(19, 101, 0)->name == "Dragon");
    CHECK(t.find(19, 101, 7)->name == "Dragon");
    CHECK(!t.find(19, 102, 0));
    CHECK(!t.find(1, 101, 0));
}

TEST_CASE("mod items: a key held by one mod is not taken by another; a mod's keys go with it") {
    ModItemTable t;
    ModItem e;
    e.type = 1;
    e.sub_type = 64;
    e.mod = "a";
    e.name = "Egg";
    CHECK(t.define(e) == KY_OK);
    e.name = "Egg 2";
    CHECK(t.define(e) == KY_OK);   // the same mod replaces
    CHECK(t.find(1, 64, 0)->name == "Egg 2");
    CHECK(t.size() == 1);
    e.mod = "b";
    std::string why;
    CHECK(t.define(e, &why) == KY_E_CONFLICT);
    CHECK(why.find("'a'") != std::string::npos);
    t.drop_mod("a");
    CHECK(t.empty());
    CHECK(t.define(e) == KY_OK);
}

TEST_CASE("mod items: a pet item reads the game's prefix, then the mod's name") {
    CHECK(pet_item_text(L"Pet: Egg", "Black Dragon") == L"Pet: Black Dragon");
    CHECK(pet_item_text(L"Haustier: Ei", "Red Dragon") == L"Haustier: Red Dragon");
    CHECK(pet_item_text(L"", "Red Dragon") == L"Pet: Red Dragon");
    CHECK(pet_item_text(L"Egg", "Red Dragon") == L"Pet: Red Dragon");
}

namespace {
struct UseLog {
    int calls = 0;
    int32_t take = 0;
    KyubuItemUse last = {};
};
int32_t KYUBU_CALL record_use(const KyubuItemUse* use, void* user) {
    auto* log = static_cast<UseLog*>(user);
    ++log->calls;
    log->last = *use;
    return log->take;
}
struct Stack {
    int32_t count;
    cube_ItemData item;
};
Stack make_stack(int type, int sub_type, int count, int material = 0) {
    Stack s = {};
    s.count = count;
    s.item.type = (uint8_t)type;
    s.item.sub_type = (uint8_t)sub_type;
    s.item.material = (uint8_t)material;
    s.item.level = 3;
    return s;
}
}  // namespace

TEST_CASE("mod items: a use callback is set on a defined key of the same mod, and a redefinition keeps it") {
    ModItemTable t;
    UseLog log;
    ModItem e;
    e.type = 1;
    e.sub_type = 64;
    e.mod = "a";
    e.name = "Egg";
    std::string why;
    CHECK(t.set_use("a", 1, 64, kItemMaterialAny, record_use, &log, &why) == KY_E_NOT_FOUND);
    CHECK(t.define(e) == KY_OK);
    CHECK(t.set_use("b", 1, 64, kItemMaterialAny, record_use, &log, &why) == KY_E_CONFLICT);
    CHECK(t.set_use("a", 1, 64, 0, record_use, &log, &why) == KY_E_NOT_FOUND);   // exactly the defined material
    CHECK(t.set_use("a", 1, 64, kItemMaterialAny, record_use, &log, &why) == KY_OK);
    CHECK(t.find(1, 64, 0)->on_use == record_use);
    e.name = "Egg 2";
    CHECK(t.define(e) == KY_OK);
    CHECK(t.find(1, 64, 0)->name == "Egg 2");
    CHECK(t.find(1, 64, 0)->on_use == record_use);
    CHECK(t.set_use("a", 1, 64, kItemMaterialAny, nullptr, nullptr, &why) == KY_OK);
    CHECK(t.find(1, 64, 0)->on_use == nullptr);
}

TEST_CASE("mod items: using a stack runs the callback once and takes one item only when asked") {
    game::mod_items().clear();
    UseLog log;
    ModItem e;
    e.type = 1;
    e.sub_type = 64;
    e.mod = "a";
    e.on_use = record_use;
    e.user = &log;
    REQUIRE(game::mod_items().define(e) == KY_OK);

    Stack s = make_stack(1, 64, 3);
    log.take = 1;
    CHECK(mod_item_use(&s, 0));
    CHECK(log.calls == 1);
    CHECK(s.count == 2);
    CHECK(log.last.count == 3);   // the count before the use
    CHECK(log.last.type == 1);
    CHECK(log.last.sub_type == 64);
    CHECK(log.last.level == 3);
    CHECK(s.item.type == 1);

    log.take = 0;
    CHECK(mod_item_use(&s, 0));
    CHECK(log.calls == 2);
    CHECK(s.count == 2);

    // the last item empties the stack the game's way: type, sub_type and count to 0
    s.count = 1;
    s.item.level = 3;
    log.take = 1;
    CHECK(mod_item_use(&s, 0));
    CHECK(s.count == 0);
    CHECK(s.item.type == 0);
    CHECK(s.item.sub_type == 0);

    // the game's stun test: a stunned player uses nothing, the callback does not run, the game's own useItem does not either
    Stack stunned = make_stack(1, 64, 2);
    const int before = log.calls;
    CHECK(mod_item_use(&stunned, 500));
    CHECK(log.calls == before);
    CHECK(stunned.count == 2);

    // not ours: another sub_type, another type, and a key with no callback go to the game
    Stack cookie = make_stack(1, 0, 2);
    CHECK(!mod_item_use(&cookie, 0));
    CHECK(cookie.count == 2);
    Stack other = make_stack(1, 65, 2);
    CHECK(!mod_item_use(&other, 0));
    Stack pet = make_stack(19, 64, 1);
    CHECK(!mod_item_use(&pet, 0));
    CHECK(!mod_item_use(nullptr, 0));
    game::mod_items().clear();
    Stack gone = make_stack(1, 64, 2);
    CHECK(!mod_item_use(&gone, 0));
}
