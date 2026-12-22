// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>

namespace BbEngine::EyeAdapt {
/// The eye adaptation at the console's pace above 30 FPS (eye_adapt.cpp). After LiveClock and FrameRate: it looks at
/// the frame-time code they leave.
bool Install(std::uint8_t* image, std::size_t size);
}
