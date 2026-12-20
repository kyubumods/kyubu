#include <string>

#include "doctest.h"

#include "lua.hpp"

// The prelude's value packing, as a channel handler gets it: the real prelude.lua with the C primitives stubbed out.
TEST_CASE("channel values: what a mod sends arrives as it was sent") {
    lua_State* L = luaL_newstate();
    luaL_openlibs(L);
    const char* code = R"(
        local make_api = assert(loadfile(...))(setmetatable({
            channel_register = function(_, _, fn) deliver = fn; return true end,
        }, { __index = function() return function() end end }))
        local api = make_api(1, "test", "client", "full")
        local got
        api.channel.register("test:values", function(conn, v) got = v end)

        local function same(a, b)
            if type(a) ~= "table" then return a == b end
            if type(b) ~= "table" then return false end
            for k, v in pairs(a) do if not same(v, b[k]) then return false end end
            for k in pairs(b) do if a[k] == nil then return false end end
            return true
        end
        local values = { true, false, 0, -7, 1.5, 1e300, "", "text", "a:b{c}", string.rep("x", 60000), {},
                         { 1, 2, 3 }, { name = "n", deep = { deeper = { [1] = false, ["2"] = "3" } } } }
        local wrong = {}
        for i, v in ipairs(values) do
            got = nil
            deliver(1, api.pack(v))
            if not same(v, got) then wrong[#wrong + 1] = i end
        end
        got = nil
        deliver(1, "not packed")
        if got ~= "not packed" then wrong[#wrong + 1] = "raw" end
        return table.concat(wrong, " ")
    )";
    int rc = luaL_loadstring(L, code);
    REQUIRE_MESSAGE(rc == 0, lua_tostring(L, -1));
    lua_pushstring(L, KYUBU_SOURCE_DIR "/loader/src/lua/prelude.lua");
    rc = lua_pcall(L, 1, 1, 0);
    REQUIRE_MESSAGE(rc == 0, lua_tostring(L, -1));
    CHECK(std::string(lua_tostring(L, -1)) == "");
    lua_close(L);
}
