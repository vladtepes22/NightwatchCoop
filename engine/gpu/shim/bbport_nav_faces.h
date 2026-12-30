// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace BbNavFaces {
/// bbgpu_patch_image, after BbEngine::Install (whose frame hook calls Tick) and coop::HooksInit, every mode.
void Install();
/// The game's main thread, once a frame (engine/features.cpp OnFrame).
void Tick();
} // namespace BbNavFaces
