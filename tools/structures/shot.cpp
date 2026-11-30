// kyubu-structures, the offline picture (shot.h).
#include "shot.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace kstructures {

kanimator::Camera shot_camera(const sg::Box& box, float yaw_deg, float pitch_deg) {
    kanimator::Camera cam;
    cam.yaw_deg = yaw_deg;
    cam.pitch_deg = pitch_deg;
    Vec3 c;
    float r;
    box_sphere(box, &c, &r);
    cam.frame(c, r);
    cam.far_z = std::max(cam.far_z, cam.distance + 4 * r);
    return cam;
}

namespace {

// The bitmap font has lower-case letters, digits and a few signs; others are drawn as near ones.
std::string printable(const std::string& s) {
    std::string out;
    for (char c : s) out += c == '_' ? '-' : c == '#' ? 'n' : char(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

struct ScreenVertex {
    float x = 0, y = 0, z = 0;   // pixels and the depth, 0 near to 1 far
    float r = 0, g = 0, b = 0, a = 1;
};

uint8_t to_byte(float v) { return uint8_t(std::clamp(v, 0.0f, 255.0f) + 0.5f); }

// A triangle with a depth test (the depth is linear on the screen, as Direct3D's). `glass`: blended by its alpha over what is
// there, tested against the depth and not written to it.
void fill_triangle(anim_capture::Image& im, std::vector<float>& depth, const ScreenVertex& a, const ScreenVertex& b,
                   const ScreenVertex& c, bool glass) {
    const float area = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
    if (std::fabs(area) < 1e-6f) return;
    const int x0 = std::max(0, int(std::floor(std::min({a.x, b.x, c.x}))));
    const int x1 = std::min(im.w - 1, int(std::ceil(std::max({a.x, b.x, c.x}))));
    const int y0 = std::max(0, int(std::floor(std::min({a.y, b.y, c.y}))));
    const int y1 = std::min(im.h - 1, int(std::ceil(std::max({a.y, b.y, c.y}))));
    const float inv = 1.0f / area;
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) {
            const float px = float(x) + 0.5f, py = float(y) + 0.5f;
            const float w0 = ((b.x - px) * (c.y - py) - (c.x - px) * (b.y - py)) * inv;
            const float w1 = ((c.x - px) * (a.y - py) - (a.x - px) * (c.y - py)) * inv;
            const float w2 = 1.0f - w0 - w1;
            if (w0 < -1e-4f || w1 < -1e-4f || w2 < -1e-4f) continue;
            const float z = w0 * a.z + w1 * b.z + w2 * c.z;
            float& d = depth[size_t(y) * size_t(im.w) + size_t(x)];
            const float r = w0 * a.r + w1 * b.r + w2 * c.r, g = w0 * a.g + w1 * b.g + w2 * c.g, bl = w0 * a.b + w1 * b.b + w2 * c.b;
            if (glass) {
                if (z > d) continue;
                const float al = std::clamp(w0 * a.a + w1 * b.a + w2 * c.a, 0.0f, 1.0f);
                const uint8_t* u = im.at(x, y);
                im.set(x, y, to_byte(u[0] + (r - u[0]) * al), to_byte(u[1] + (g - u[1]) * al), to_byte(u[2] + (bl - u[2]) * al));
                continue;
            }
            if (z >= d) continue;
            d = z;
            im.set(x, y, to_byte(r), to_byte(g), to_byte(bl));
        }
}

void draw_mesh(anim_capture::Image& im, std::vector<float>& depth, const Mesh& m, const kanimator::Camera& cam,
               const kanimator::Viewport& vp, bool glass) {
    for (size_t t = 0; t + 2 < m.tris.size(); t += 3) {
        ScreenVertex sv[3];
        bool ok = true;
        for (int k = 0; k < 3 && ok; ++k) {
            const kanimator::MeshVertex& v = m.tris[t + size_t(k)];
            ok = kanimator::project(cam, vp, {v.x, v.y, v.z}, sv[k].x, sv[k].y, &sv[k].z);
            sv[k].r = float((v.color >> 16) & 0xFF);
            sv[k].g = float((v.color >> 8) & 0xFF);
            sv[k].b = float(v.color & 0xFF);
            sv[k].a = float(v.color >> 24) / 255.0f;
        }
        if (ok) fill_triangle(im, depth, sv[0], sv[1], sv[2], glass);
    }
}

void text_with_shadow(anim_capture::Image& im, int x, int y, const std::string& s, int scale, uint32_t rgb) {
    anim_capture::draw_text(im, x + scale, y + scale, s, scale, 0, 0, 0);
    anim_capture::draw_text(im, x, y, s, scale, uint8_t(rgb >> 16), uint8_t(rgb >> 8), uint8_t(rgb));
}

}  // namespace

anim_capture::Image render_scene(const Scene& sc, const kanimator::Camera& cam, int w, int h, const std::string& header) {
    anim_capture::Image im(w, h, 38, 40, 46);   // the window's background
    kanimator::Viewport vp;
    vp.w = float(w);
    vp.h = float(h);
    std::vector<float> depth(size_t(w) * size_t(h), 2.0f);
    draw_mesh(im, depth, sc.solid, cam, vp, false);
    draw_mesh(im, depth, sc.marks, cam, vp, false);
    draw_mesh(im, depth, sc.glass, cam, vp, true);
    const int scale = w >= 1200 ? 2 : 1;
    for (const Label& l : sc.labels) {
        float px, py;
        if (!kanimator::project(cam, vp, l.at, px, py)) continue;
        const std::string t = printable(l.text);
        text_with_shadow(im, int(px) - anim_capture::text_width(t, scale) / 2, int(py) - 7 * scale, t, scale, l.rgb);
    }
    if (!header.empty()) text_with_shadow(im, 8 * scale, 8 * scale, printable(header), scale, 0xFFFFFF);
    return im;
}

}  // namespace kstructures
