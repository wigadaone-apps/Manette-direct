// SPDX-License-Identifier: GPL-3.0-only
// Manette Directe, 2027-01-01.
#pragma once

#include "metal_video_renderer.hpp"

#include <string>
#include <vector>

namespace lunaone::apple
{
// The measures, to draw in the picture: in the black bar above the game when it
// can hold them, on one line, as on a Mac's own screen, or on several; otherwise
// on a small card over the game, top right.
//
// `view`: what the picture fills, in pixels, `scale` of them for a point;
// `width` x `height`: the game's own picture.
MetalVideoRenderer::Note MeasuresNote(const std::vector<std::string>& lines, CGSize view, double scale, int width, int height);
} // namespace lunaone::apple
