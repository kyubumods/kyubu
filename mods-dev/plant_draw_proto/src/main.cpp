// plant_draw_proto: probe plant-draw-site. Checks that the end of the plant pass sees the
// matrices the plants were drawn with, and draws one of the game's models a few blocks in front of the camera there.
#include <cstdint>
#include <cstring>

#include "kyubu.hpp"

namespace {

kyubu::Mod* g_mod = nullptr;

using GetFn = void*(__fastcall*)(void* loader, void* edx, int32_t slot);
using SetColourFn = void(__fastcall*)(void* shader, void* edx, const float* colour);
using SetOpacityFn = void(__fastcall*)(void* shader, void* edx, float opacity);
using SetMatricesFn = void(__fastcall*)(void* shader, void* edx, const float* w, const float* v, const float* p);
using DrawFn = void(__fastcall*)(void* model, void* edx);

GetFn g_get = nullptr;
SetColourFn g_colour = nullptr;
SetOpacityFn g_opacity = nullptr;
SetMatricesFn g_matrices = nullptr;
DrawFn g_draw = nullptr;

const float* g_plant_view = nullptr;
const float* g_plant_proj = nullptr;
int g_plants = 0, g_sites = 0, g_sites_this_frame = 0, g_most_in_frame = 0;
int g_compared = 0, g_same = 0, g_drawn = 0, g_frames = 0;
float g_distance = 6.0f, g_scale = 0.25f;
int32_t g_slot = 0x347;

template <class T> T rd(uintptr_t a) { T v{}; std::memcpy(&v, reinterpret_cast<void*>(a), sizeof v); return v; }

void plant_site(KyubuCpuContext* ctx, void*) {
    ++g_plants;
    g_plant_view = reinterpret_cast<const float*>(rd<uint32_t>(ctx->ebp + 0x1C));
    g_plant_proj = reinterpret_cast<const float*>(rd<uint32_t>(ctx->ebp + 0x20));
}

void pass_end(KyubuCpuContext* ctx, void*) {
    ++g_sites;
    ++g_sites_this_frame;
    const uintptr_t gc = ctx->edi;
    const float* view = reinterpret_cast<const float*>(ctx->esp + 0x79C);
    const float* proj = reinterpret_cast<const float*>(ctx->esp + 0x74C);
    const float* tint = reinterpret_cast<const float*>(ctx->esp + 0x73C);
    if (g_plant_view) {
        ++g_compared;
        if (g_plant_view == view && g_plant_proj == proj) ++g_same;
        g_plant_view = g_plant_proj = nullptr;
    }
    void* shader = reinterpret_cast<void*>(rd<uint32_t>(gc + 0x800580));
    void* model = g_get(reinterpret_cast<void*>(gc + 0x300), nullptr, g_slot);
    if (!shader || !model) return;

    const float eye[3] = {
        -(view[12] * view[0] + view[13] * view[1] + view[14] * view[2]),
        -(view[12] * view[4] + view[13] * view[5] + view[14] * view[6]),
        -(view[12] * view[8] + view[13] * view[9] + view[14] * view[10]),
    };
    const float facing = proj[11] > 0.0f ? 1.0f : -1.0f;
    const float forward[3] = {view[2] * facing, view[6] * facing, view[10] * facing};
    const uintptr_t m = reinterpret_cast<uintptr_t>(model);
    const float size[3] = {float(rd<int32_t>(m + 0x44)), float(rd<int32_t>(m + 0x48)), float(rd<int32_t>(m + 0x4C))};

    float world[16] = {g_scale, 0, 0, 0, 0, g_scale, 0, 0, 0, 0, g_scale, 0, 0, 0, 0, 1};
    for (int i = 0; i < 3; ++i) world[12 + i] = eye[i] + forward[i] * g_distance - size[i] * g_scale * 0.5f;

    g_opacity(shader, nullptr, 1.0f);
    g_colour(shader, nullptr, tint);
    g_matrices(shader, nullptr, world, view, proj);
    g_draw(model, nullptr);
    ++g_drawn;
}

}  // namespace

struct PlantDrawProto {
    explicit PlantDrawProto(kyubu::Mod& m) : mod(m) {
        if (m.side() != KY_SIDE_CLIENT) return;
        g_mod = &m;
        g_distance = float(m.config_float("distance", 6.0));
        g_scale = float(m.config_float("scale", 0.25));
        g_slot = int32_t(m.config_float("slot", 0x347));
        const uintptr_t plant = m.symbol("plant_draw_proto:renderPlantDrawSite");
        const uintptr_t end = m.symbol("plant_draw_proto:plantPassEndSite");
        g_get = reinterpret_cast<GetFn>(m.symbol("ModelLoader::get"));
        g_colour = reinterpret_cast<SetColourFn>(m.symbol("cube::CubeShader::setColour"));
        g_opacity = reinterpret_cast<SetOpacityFn>(m.symbol("cube::CubeShader::setOpacity"));
        g_matrices = reinterpret_cast<SetMatricesFn>(m.symbol("cube::CubeShader::setMatrices"));
        g_draw = reinterpret_cast<DrawFn>(m.symbol("Model::draw"));
        if (!plant || !end || !g_get || !g_colour || !g_opacity || !g_matrices || !g_draw) {
            m.warn("pdp: a symbol is missing");
            return;
        }
        KyubuId id = 0;
        if (m.api()->hook_mid(m.handle(), plant, &plant_site, nullptr, &id) != KY_OK ||
            m.api()->hook_mid(m.handle(), end, &pass_end, nullptr, &id) != KY_OK) {
            m.warn("pdp: hook_mid failed");
            return;
        }
        m.info("pdp: hooked plant draw %08x and pass end %08x", (unsigned)plant, (unsigned)end);
        m.on("frame.begin", [](KyubuEvent&) {
            if (g_sites_this_frame > g_most_in_frame) g_most_in_frame = g_sites_this_frame;
            g_sites_this_frame = 0;
            if (g_drawn > 0 && ++g_frames % 120 == 0 && g_mod) {
                const bool held = g_same == g_compared && g_most_in_frame == 1;
                const char* verdict = !held ? "no" : g_compared >= 60 ? "ok" : "waiting";
                g_mod->info("pdp: verdict %s plants %d sites %d most_per_frame %d compared %d same %d drawn %d", verdict,
                            g_plants, g_sites, g_most_in_frame, g_compared, g_same, g_drawn);
            }
        });
    }
    kyubu::Mod& mod;
};

KYUBU_MOD("plant_draw_proto", KY_SIDE_CLIENT, PlantDrawProto)
