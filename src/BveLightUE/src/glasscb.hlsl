// The constants of the glass shader (kGlassShader, shaders.h), one table for every side: each row is four
// floats of a constant buffer, each float has a name. The includer defines what a row becomes:
//   the shader (`#include "glasscb.hlsl"`; at run time served as shaders.h's kHlslGlassCb, this table written
//   back without its comments; build.ps1's check reads this file): cbuffer members <prefix>_<row>_<name>;
//   C++ (shaders.h): the members <row>.<name> of GlassCB and RainCB, which the code fills and reads by name;
//   the test dump ([Test] GlassDump, glassgpu.h): the names "<row>.<name>" written next to the values, which
//   the readers (test/glass-dump.py, test/fg-reproject.py) look the constants up by.
// So a value that moves to another place moves for all of them, and none of them counts columns. A float that
// holds nothing is named unusedN (N: its place in the row): a row is one 16-byte register of the cbuffer, and
// what a row does not need stays empty rather than holding a value of another meaning.
//   BL_CB(type, register) ... BL_ROW(prefix, row, a, b, c, d) ... BL_CB_END
// (Nothing but these three macros and comments: the file is read by the C++ compiler and by the HLSL one.)

// b0: the glass pass (PSGlass), our blades and the motion vectors of both.
BL_CB(GlassCB, b0)
// the target, pixels, and one pixel of it (UV)
BL_ROW(g, screen, width, height, invWidth, invHeight)
// our blades: how many (0..2), their length with the arm (px), where the rubber starts (share), bladeSmearMax
BL_ROW(g, wiper, blades, length, rubberStart, smearMax)
// the pivots of blade 1 and blade 2 (px)
BL_ROW(g, pivot0, x, y, unused2, unused3)
BL_ROW(g, pivot1, x, y, unused2, unused3)
// the blades' angle now and what they moved in this frame (rad); the angle shown in the frame before (rad)
// and their length then (px)
BL_ROW(g, blade, angle, moved, angleBefore, lengthBefore)
// the pivots of blades 1 and 2 in the frame before (px)
BL_ROW(g, prevPivot, x0, y0, x1, y1)
// the blades as drawn (px)
BL_ROW(g, bladeSize, rubberWidth, armWidth, hubRadius, softEdge)
// our wiper's window, glass pixels (the default view's; our blades are drawn inside it and a hub's radius around)
BL_ROW(g, visible, left, top, right, bottom)
// water: 1 = the water is drawn; fade: the share of the map's height that shows; normal: the strength of its
// normal (lookMul x fade); opacity: the water's opacity at height 1
BL_ROW(g, look, water, fade, normal, opacity)
// shift: the picture's shift per unit of the normal (shares of the picture in the default view - so a fixed
// number of the map's texels: on the screen it grows with a zoom); glassWidth: the glass's width in pictures
// (glassWidthInPictures); index: refraction - 1; bufferScale: the scale of the engine's offset buffer
BL_ROW(g, refract, shift, glassWidth, index, bufferScale)
// given: 1 = the scene's depth is there (t3); glassCm: the glass's distance from the eye; perCm: 1 /
// maxRefractionDistance; lookMin: lookMinMul
BL_ROW(g, depth, given, glassCm, perCm, lookMin)
// nearCm: the scene's distance in cm is this over the depth texture's value (the near plane); bufferLevels:
// the levels of the engine's offset buffer; pixelU, pixelV: a pixel of the refraction's view (a smaller shift's
// source is none)
BL_ROW(g, depth2, nearCm, bufferLevels, pixelU, pixelV)
// the water's own colour at height 1 (the sun's colour x atmosphereShare)
BL_ROW(g, tint, red, green, blue, unused3)
// half a texel of the map on each axis (shares of the map's texture, whatever its size): the map is read no nearer
// its edges, so that the repeating sampler never takes in the opposite edge
BL_ROW(g, edge, halfTexelU, halfTexelV, unused2, unused3)
// the map's place on the glass pixels (glasswiper.hlsl: GlassMapOfPicture, with screen.width and
// refract.glassWidth): the map's shares at the default view's top middle, and the map's width over its height
BL_ROW(g, map, atU, atV, aspect, unused3)
// this frame's view (glassview.h, a row each of the 3 x 3 matrices, m<row><column>): toMap, the screen's pixel
// to the map's shares; toScreen, its inverse (the map to the screen); toPrev, a pixel to the same glass point's
// pixel in the frame before (the identity when there is none)
BL_ROW(g, toMap0, m0, m1, m2, unused3)
BL_ROW(g, toMap1, m0, m1, m2, unused3)
BL_ROW(g, toMap2, m0, m1, m2, unused3)
BL_ROW(g, toScreen0, m0, m1, m2, unused3)
BL_ROW(g, toScreen1, m0, m1, m2, unused3)
BL_ROW(g, toScreen2, m0, m1, m2, unused3)
BL_ROW(g, toPrev0, m0, m1, m2, unused3)
BL_ROW(g, toPrev1, m0, m1, m2, unused3)
BL_ROW(g, toPrev2, m0, m1, m2, unused3)
BL_CB_END

// b1: the passes of one update on the water map (PSRainStamp, PSRainStrip, PSRainMerge, PSWipeBand, PSRainFinal).
// The names are GlassRainParams' and GlassTickOut's. merge.wipeSharp and the rows picture, pivots, sweep and
// wipe are our own wiper's band (the test tool [Test] OwnWiper), read by PSWipeBand alone; the vehicle's wiper
// comes as stamps, not constants.
BL_CB(RainCB, b1)
BL_ROW(r, drop, start, end, random, exp)
BL_ROW(r, drop2, scaleMin, scaleMax, offsetU, offsetV)
BL_ROW(r, drop3, rotateSpeed, tileStep, keepSharp, mipBias)
// keep: 1 - dry, the share of the old height carried over
BL_ROW(r, merge, keep, normalIntensity, normalOffset, wipeSharp)
BL_ROW(r, finish, eraseStill, eraseMoving, coreExpStill, coreExpMoving)
// the picture's width (px; the wiper mask is worked out in the picture's pixels), the blades (0: nothing is
// wiped), where the rubber starts (share), the glass's width (pictures)
BL_ROW(r, picture, width, blades, rubberStart, glassWidth)
// the map's place on the picture (glasswiper.hlsl: GlassMapOfPicture, with picture.width and picture.glassWidth):
// the map's shares at the picture's top middle in the default view, and the map's width over its height
BL_ROW(r, map, atU, atV, aspect, unused3)
// the map's extent in glass units across and down (glasswater.h: glassExtent; 1 x 1 for a panel whose range fits in
// one unit) and their reciprocals: the update's lengths are in units (a unit is GlassRainParams::unitTexels map
// texels), the map's UV is unit coordinates over the extent
BL_ROW(r, extent, x, y, invX, invY)
// the pivots of blades 1 and 2 (px)
BL_ROW(r, pivots, x0, y0, x1, y1)
// the blade's length (px), its angle at position 0 and at 1 (rad)
BL_ROW(r, sweep, length, angle0, angle1, unused3)
// the lowest and the highest blade position passed in this update
BL_ROW(r, wipe, from, to, unused2, unused3)
BL_CB_END
