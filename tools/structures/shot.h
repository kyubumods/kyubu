// kyubu-structures, the offline picture (`--shot <png>`): the scene drawn by a small software rasteriser (a depth
// buffer, the terrain blended over the rest), so it needs no window or display, with the labels and a header line in the bitmap
// font of the Animator's sheets (mods-dev/anim_capture/src/capture_sheet.h).
#pragma once
#include <string>
#include <vector>

#include "camera.h"
#include "capture_sheet.h"
#include "scene.h"

namespace kstructures {

namespace anim_capture = kyubu::anim_capture;

// The camera of a picture of `box`: turned `yaw_deg`, lifted `pitch_deg`, the box framed.
kanimator::Camera shot_camera(const sg::Box& box, float yaw_deg, float pitch_deg);

// The scene `w` by `h`, the header across the top.
anim_capture::Image render_scene(const Scene& sc, const kanimator::Camera& cam, int w, int h, const std::string& header);

}  // namespace kstructures
