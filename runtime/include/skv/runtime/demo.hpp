// SKVision runtime: built-in demo job for the simulated camera.
#pragma once
#include "skv/image.hpp"
#include "skv/runtime/value.hpp"

namespace skv::rt {
ImageU8 demoTeachImage();  // the simulated bracket at its teach pose (512, 384, 0 deg)
json makeDemoJob();        // includes a shape model trained on demoTeachImage()
}  // namespace skv::rt
