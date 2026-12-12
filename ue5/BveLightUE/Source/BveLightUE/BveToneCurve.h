// What the engine's tone curve shows for neutral colours, as a table (docs/U1_DESIGN.md, the colour table).
//
// The game blends its fog on the screen (shown = lerp(shown pixel, fog colour, share)) and a route's sky dome is
// a picture for the screen. Here the picture is made of light and the engine's film curve comes after it, so the
// materials (tools/ue5/create_materials.py, fog_custom) go from scene colour times exposure (x) to the value on
// the screen, blend there, and go back. The curve between the two is this table: a formula with
// the camera's Film settings, nothing measured.
//
// What is in it: the film curve (FilmSlope, FilmToe, FilmShoulder, FilmBlackClip, FilmWhiteClip, ToneCurveAmount)
// and the sRGB encoding. What is not, on purpose: the colour grade (white balance, saturation, contrast, gamma,
// gain, offset - a style over the whole picture, the dome and the fog take it like everything else), and what
// the lens adds (bloom, vignette, local exposure, grain). It is the curve for greys, used for red, green and blue
// each on its own: exact for greys, and for strong colours what the engine shows is paler than asked for (a blue
// sky by about 13/255 in red - docs/U1_DESIGN.md has the numbers).
//
// Valid for the engine's Filmic tone mapping to an SDR sRGB picture (the only way the application is run:
// BveLink takes no other back buffer). r.LUT.TonemappingMethod, r.LUT.TonemappingSDRInvEOTF, r.LUT.Shaper and
// r.TonemapperGamma change that; the actor warns when one of them is set.
#pragma once

#include "CoreMinimal.h"

namespace BveTone
{
	constexpr int32 Count = 64;  // samples (the materials take them as 16 vectors: fog_custom's Tone0..Tone15)

	struct FFilm
	{
		double Slope = 0.88, Toe = 0.55, Shoulder = 0.26, BlackClip = 0.0, WhiteClip = 0.04, Amount = 1.0;
	};

	struct FTable
	{
		float Y[Count] = {};       // the value on the screen (0..1) at log2(x) = Log0 + i / InvStep; never falling
		float Log0 = 0.f, InvStep = 1.f;

		// The same arithmetic as the materials' node, step for step (fog_custom): what the node does with a
		// value is what these return.
		float Forward(float X) const;
		float Inverse(float Display) const;
	};

	// sRGB encoding and decoding
	double SrgbEncode(double Linear);
	double SrgbDecode(double Display);

	// the value on the screen for x, by the formula (no table)
	double Display(const FFilm& Film, double X);

	// Fills the table; LutSize is r.LUT.Size (the table starts at the first point of the engine's own table, below
	// which the engine draws a straight line to black). False: the settings give no curve (nothing is written).
	bool Build(const FFilm& Film, int32 LutSize, FTable& Out);
}
