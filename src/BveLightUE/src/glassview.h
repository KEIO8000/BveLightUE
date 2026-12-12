// The water on the cab's glass is fixed to the panel (docs/GLASS_RAIN_DESIGN.md 2.2): where the panel lies on the
// screen in a frame comes from BVE's own draw of a panel element in that frame. This is what the CPU half hands the
// half on the card for each rendered frame - nothing else is in this file.
#pragma once

namespace bl {

// One per rendered frame, from the frame's H (glassparts.h: GlassPanelTrack - its reference draw, else the last H
// seen, else the default view; glassViewOf). Matrices are m[row][column] and act on column vectors; they are
// computed in double and stored as float. What the floats cost, taken as the card takes them (glasswiper.hlsl:
// GlassViewPoint) at every pixel centre of a 2560 and a 3840 px wide screen under the cab's measured sway and a zoom
// up to 2 (test/glasssim.cpp, checkPanelPlace): toMap at most 2.5e-4 map texels off the double value (its bound there
// 8.4e-4), toPrevious at most 5.3e-4 px (bound 1.9e-3).
// What the card's half may rely on (glassViewOf; test/glasssim.cpp checks both):
//   - toMap always has an inverse: an H without one is replaced by the default view (and toPrevious is the identity
//     then);
//   - toPrevious is exactly the identity, bit for bit, when there is no previous presented frame to follow and when
//     the frame's H is bit for bit the H the previous presented frame was drawn with (the view did not move: the
//     glass's motion is exactly 0).
struct GlassView {
    float toMap[3][3];       // (u w, v w, w) = toMap x (x, y, 1): screen pixel centre -> shares of the water map (v down)
    float toPrevious[3][3];  // (x' w, y' w, w) = toPrevious x (x, y, 1): the same glass point's pixel in the previous presented frame
};

}  // namespace bl
