// The colours the scene actor puts on the screen itself (BveSceneActor.h): the colour table of the camera's tone
// curve (BveToneCurve.h) for the materials that blend on the screen, and the route's fog - the post-process
// material M_Bve_Fog, the route's dome, the engine's fog with -BlExpFog.
#include "BveSceneActor.h"
#include "BveSceneActorPrivate.h"

#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Engine/ExponentialHeightFog.h"
#include "Engine/Scene.h"
#include "Materials/MaterialInstanceDynamic.h"

// Fog colour and distances for the post-process material. The colour follows the daylight and gets
// darker in tunnels: fog only shows the light that falls into it.
// A colour on the screen made darker by a factor in linear light: back through the screen's encoding, scaled,
// encoded again (the pair the engine and the materials use).
static FLinearColor DisplayScaled(const FLinearColor& Shown, float LinearFactor)
{
	auto One = [LinearFactor](float V)
	{
		return (float)BveTone::SrgbEncode(LinearFactor * BveTone::SrgbDecode(FMath::Clamp(V, 0.f, 1.f)));
	};
	return FLinearColor(One(Shown.R), One(Shown.G), One(Shown.B), Shown.A);
}

// The colour table (BveToneCurve.h) for the camera's Film settings. A setting that is not overridden has the
// engine's default (a default-made FPostProcessSettings): nothing but the camera gives settings in this
// application's level.
void ABveSceneActor::BuildToneCurve(const FPostProcessSettings& PP)
{
	const FPostProcessSettings Def;
	BveTone::FFilm F;
	F.Slope = PP.bOverride_FilmSlope ? PP.FilmSlope : Def.FilmSlope;
	F.Toe = PP.bOverride_FilmToe ? PP.FilmToe : Def.FilmToe;
	F.Shoulder = PP.bOverride_FilmShoulder ? PP.FilmShoulder : Def.FilmShoulder;
	F.BlackClip = PP.bOverride_FilmBlackClip ? PP.FilmBlackClip : Def.FilmBlackClip;
	F.WhiteClip = PP.bOverride_FilmWhiteClip ? PP.FilmWhiteClip : Def.FilmWhiteClip;
	F.Amount = PP.bOverride_ToneCurveAmount ? PP.ToneCurveAmount : Def.ToneCurveAmount;
	auto Int = [](const TCHAR* Name, int32 Fallback)
	{
		const IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name);
		return Var ? Var->GetInt() : Fallback;
	};
	const int32 LutSize = FMath::Clamp(Int(TEXT("r.LUT.Size"), 32), 2, 256);
	if (!BveTone::Build(F, LutSize, Tone))
	{
		// (the camera has these settings all the same; what the engine draws with them is not known here)
		UE_LOG(LogBve, Error, TEXT("tone curve: no curve for slope %g toe %g shoulder %g black clip %g white clip %g amount %g - the fog and the dome are converted without a film curve"),
			F.Slope, F.Toe, F.Shoulder, F.BlackClip, F.WhiteClip, F.Amount);
		BveTone::FFilm Plain;
		Plain.Amount = 0.0;
		BveTone::Build(Plain, LutSize, Tone);
	}
	// the dome's cap (BveSceneActor.h, DomeKneeX): it joins the curve where the materials' own way back gives the knee
	DomeKneeDisplay = 2.f;
	DomeKneeLog = DomeWhiteLog = 0.f;
	const float Knee = Tone.Forward(DomeKneeX);
	if (Knee > Tone.Y[0] && Knee < Tone.Y[BveTone::Count - 1] - 1.0e-3f)
	{
		const float KneeX = Tone.Inverse(Knee);
		if (KneeX > 0.f && KneeX < DomeWhiteX)
		{
			DomeKneeDisplay = Knee;
			DomeKneeLog = FMath::Log2(KneeX);
			DomeWhiteLog = FMath::Log2(DomeWhiteX);
		}
	}
	++ToneRev;
	AppliedFogScale = -1.f;  // the next fog update hands it out
	UE_LOG(LogBve, Display, TEXT("tone curve: slope %.4f toe %.4f shoulder %.4f black clip %.4f white clip %.4f amount %.4f | table from x=%.6f, %.4f samples a stop: %.6f %.6f %.6f %.6f ... %.6f %.6f | 0.18 -> %.4f, 1 -> %.4f | dome knee %.4f (x %.3f), white x %.2f"),
		F.Slope, F.Toe, F.Shoulder, F.BlackClip, F.WhiteClip, F.Amount, FMath::Pow(2.f, Tone.Log0), Tone.InvStep,
		Tone.Y[0], Tone.Y[1], Tone.Y[2], Tone.Y[3], Tone.Y[BveTone::Count - 2], Tone.Y[BveTone::Count - 1],
		Tone.Forward(0.18f), Tone.Forward(1.f), DomeKneeDisplay, FMath::Pow(2.f, DomeKneeLog), DomeWhiteX);
	if (FParse::Param(FCommandLine::Get(), TEXT("BlToneDump")))
	{
		// (testing: every sample, for the comparison with the reference calculation)
		FString All;
		for (int32 I = 0; I < BveTone::Count; ++I)
		{
			All += FString::Printf(TEXT(" %.7f"), Tone.Y[I]);
		}
		UE_LOG(LogBve, Display, TEXT("tone table: log0 %.7f invstep %.7f |%s"), Tone.Log0, Tone.InvStep, *All);
	}
	// The table is the Filmic curve to an sRGB picture. These switches make the engine draw something else.
	const IConsoleVariable* Gamma = IConsoleManager::Get().FindConsoleVariable(TEXT("r.TonemapperGamma"));
	if (Int(TEXT("r.LUT.TonemappingMethod"), -1) >= 0 || Int(TEXT("r.LUT.TonemappingSDRInvEOTF"), -1) > 0 || Int(TEXT("r.LUT.Shaper"), 0) != 0
		|| (Gamma && Gamma->GetFloat() > 0.f))
	{
		UE_LOG(LogBve, Warning, TEXT("tone curve: r.LUT.TonemappingMethod / r.LUT.TonemappingSDRInvEOTF / r.LUT.Shaper / r.TonemapperGamma is set - the route's fog colour and dome are converted for the Filmic curve to sRGB and will be off"));
	}
}

// Hands the table to the fog material and to every dome part that does not have this build of it yet (a part made
// later, or one made before the camera's settings were).
void ABveSceneActor::PublishToneCurve()
{
	if (ToneRev == 0)
	{
		return;
	}
	auto Send = [this](UMaterialInstanceDynamic* M, bool bDome)
	{
		for (int32 I = 0; I < BveTone::Count / 4; ++I)
		{
			M->SetVectorParameterValue(*FString::Printf(TEXT("Tone%d"), I), FLinearColor(Tone.Y[4 * I], Tone.Y[4 * I + 1], Tone.Y[4 * I + 2], Tone.Y[4 * I + 3]));
		}
		M->SetVectorParameterValue(TEXT("ToneRange"), FLinearColor(Tone.Log0, Tone.InvStep, 0.f, 0.f));
		// (only the dome is capped; a knee above 1 is never reached)
		M->SetVectorParameterValue(TEXT("ToneCap"), bDome ? FLinearColor(DomeKneeDisplay, DomeKneeLog, DomeWhiteLog, 0.f) : FLinearColor(2.f, 0.f, 0.f, 0.f));
	};
	if (FogMaterial && FogToneRev != ToneRev)
	{
		Send(FogMaterial, false);
		FogToneRev = ToneRev;
	}
	for (int32 I = 0; I < SkyMaterials.Num() && I < SkyToneRev.Num(); ++I)
	{
		if (SkyMaterials[I] && SkyToneRev[I] != ToneRev)
		{
			Send(SkyMaterials[I], true);
			SkyToneRev[I] = ToneRev;
		}
	}
}

void ABveSceneActor::UpdateFogMaterial()
{
	// the linear fog's far end, its length divided by FogScale
	auto LinearFogEnd = [&]() { const float S = FMath::Max(FogKey[1], 0.f); return FMath::Max(S + (FMath::Max(FogKey[2], 1.f) - S) / FogScale, 1.f); };
	// exponential kinds: the material gets the density (negative = squared); linear: start and end
	const bool bExp = FogKeyExp();
	const bool bOn = bFog && FogKeyOn();
	// The colour follows the daylight. In a tunnel the fog stays (it is what hides the far end of
	// what BVE draws: without it the tunnel ended in a hole), but its colour goes down to a dark
	// grey - about as bright on the screen as the tunnel walls. (Scaled to 15 % in linear light it
	// was nearly black: a black wall at the end of every tunnel. Left at the route's colour it would
	// be a glowing white wall.)
	const float Dim = DayScale;  // (the route's picture of a sky has no hour of its own: the table of the hour)
	const float Amount = 1.f;
	// by how much of the sky is in sight (stage 3): under a roof the fog keeps most of its colour
	const float TunnelFog = FMath::Lerp(TunnelFogDisplay, 1.f, FMath::SmoothStep(0.03f, 0.35f, SkyOpen));
	// Scene colour times the exposure is what ends up on the screen: the fog colour is a screen
	// colour (white fog was coming out grey: the exposure is well below 1 in daylight).
	const float Exposure = FogExposure;
	// The sky dome of the route is a picture of the daylight sky: it is shown as at the daylight
	// exposure, whatever the camera does meanwhile (it must not fade when the camera opens up in a
	// tunnel - the sky light is taken from it).
	// (the engine's scale at the exposure for this hour's daylight, stops = -log2(DayGainNow): see FogExposure)
	const float SkyExposure = (bMetered || DayGain > 1.f) ? FMath::Pow(2.f, -AeFixEV - ExposureEVBase) / FMath::Max(DayGainNow, 1.f) / Units / EngineLuminanceMax() : Exposure;
	// With the engine's sky (mode 1, BveSceneActor.h FogDarkAt): the colour is the atmosphere's, made in the
	// material; from here only how dark the author made the fog.
	const bool bAtmosphereFog = FogModeArg >= 0 ? FogModeArg == 1 : (!bKeepSky && bRealLook);
	const FLinearColor FogLin = GammaToLinear(FogKey + 3, 1.f);
	float Dark = FMath::SmoothStep(0.f, FMath::Max(FogDarkAt, 1.0e-3f), 0.2126f * FogLin.R + 0.7152f * FogLin.G + 0.0722f * FogLin.B);
	if (bFogSkyOpen)
	{
		Dark *= FMath::SmoothStep(0.03f, 0.35f, SkyOpen);
	}
	// -BlFogTest=<v> (below): read once, the command line does not change. (0 is a value as well: black.)
	static float FogTest = -2.f;
	if (FogTest < -1.5f)
	{
		FogTest = -1.f;
		FParse::Value(FCommandLine::Get(), TEXT("-BlFogTest="), FogTest);
	}
	const bool bFogTest = FogTest >= 0.f;
	// The fog material is a full-screen post-process pass: blended with weight 1 only while it draws something.
	// The engine adds a blendable to the view only when its weight is above 0 (FSceneView::OverridePostProcessSettings),
	// so with weight 0 the pass is not scheduled at all - the default look (engine sky, RouteFog=0) draws no route fog.
	const bool bFogDraws = FogMaterial && (bOn || bFogTest);
	if (FogMaterial && Camera)
	{
		for (FWeightedBlendable& B : Camera->GetCameraComponent()->PostProcessSettings.WeightedBlendables.Array)
		{
			if (B.Object.Get() == FogMaterial.Get())
			{
				B.Weight = bFogDraws ? 1.f : 0.f;
			}
		}
	}
	if (!bFogDraws && SkyMaterials.Num() == 0 && !(Fog && bExpFog))
	{
		// nothing takes the fog's values (no pass, no route dome, no engine fog): set everything again once it does
		AppliedFogScale = -1.f;
		return;
	}
	// Set again only when something it is made from has moved. Each input is compared on its own (one sum of
	// them let opposite changes cancel), and only where it is used: in mode 1 the fog material takes neither
	// the exposure nor the fog's own colour, so they would only rewrite it every frame while the camera moves.
	// The route's dome (bKeepSky) still takes the fog colour, and without the own exposure its exposure too.
	const bool bColourUsed = !bAtmosphereFog || SkyMaterials.Num() > 0;
	const bool bExposureUsed = !bAtmosphereFog || bFogTest || (SkyMaterials.Num() > 0 && !(bMetered || DayGain > 1.f));
	FFogInputs In;
	In.Dim = Dim;
	In.ExposureStops = bExposureUsed ? FMath::Log2(FMath::Max(Exposure, 1.0e-30f)) : 0.f;  // (by day the scale is far below 1e-6)
	In.TunnelFog = bColourUsed ? TunnelFog : 0.f;
	In.DayGainStops = FMath::Log2(FMath::Max(DayGainNow, 1.f));
	In.Dark = bAtmosphereFog ? Dark : 0.f;
	// how far the fog reaches: the end of a linear one, three mean free paths of an exponential one
	const float FogReachM = bExp ? 3.f / FMath::Max(FogKey[7], 1.0e-6f) : LinearFogEnd();
	const float Thick = FogThickArg >= 0.f ? FMath::Min(FogThickArg, 1.f)
		: 1.f - FMath::Clamp(FMath::LogX(10.f, FMath::Max(FogReachM, 1.f) / FMath::Max(FogThickM, 1.f)), 0.f, 1.f);
	In.Thick = bAtmosphereFog ? Thick : 0.f;
	In.LightFadeStops = (Fog && bExpFog) ? FMath::Log2(FMath::Max(LightFade, 1.0e-6f)) : 0.f;
	In.SkyFadeStops = SkyMaterials.Num() > 0 ? FMath::Log2(FMath::Max(SkyFade, 1.0e-6f)) : 0.f;
	In.bAtmosphere = bAtmosphereFog;
	// (the steps are those the single key of before allowed each term)
	const FFogInputs& A = AppliedFog;
	if (AppliedFogScale >= 0.f && In.bAtmosphere == A.bAtmosphere && FMath::Abs(In.Dim - A.Dim) < 0.01f
		&& FMath::Abs(In.ExposureStops - A.ExposureStops) < 0.0025f && FMath::Abs(In.TunnelFog - A.TunnelFog) < 0.01f / 64.f
		&& FMath::Abs(In.DayGainStops - A.DayGainStops) < 0.01f / 8.f && FMath::Abs(In.Dark - A.Dark) < 0.01f / 32.f
		&& FMath::Abs(In.LightFadeStops - A.LightFadeStops) < 0.01f && FMath::Abs(In.Thick - A.Thick) < 0.01f
		&& FMath::Abs(In.SkyFadeStops - A.SkyFadeStops) < 0.01f)
	{
		return;
	}
	AppliedFogScale = 1.f;  // (set to -1 elsewhere to force the next update)
	AppliedFog = In;
	PublishToneCurve();  // (the colour table, to the materials that do not have this build of it yet)
	// The route's fog colour is a colour on the screen, as the game blends it; darker = scaled in linear light.
	const FLinearColor FogDay = DisplayScaled(FLinearColor(FogKey[3], FogKey[4], FogKey[5], 1.f), FMath::Max(Dim, 0.f));
	const FLinearColor FogShown(FogDay.R * TunnelFog, FogDay.G * TunnelFog, FogDay.B * TunnelFog, 1.f);
	const float FogStartCm = FMath::Max(FogKey[1], 0.f) * 100.f, FogEndCm = LinearFogEnd() * 100.f;
	// exponential kinds: the density (negative = squared); the linear kind: 0
	const float NodeDensity = (!bExp ? 0.f : FogKey[6] == 2.f ? -FogKey[7] : FogKey[7]) * FogScale;
	// scene colour times this goes into the tone curve; the materials divide by it as well, so never 0
	const float FogConv = FMath::Max(FogDisplayScale * Exposure, 1.0e-30f);
	const float SkyConv = FMath::Max(FogDisplayScale * SkyExposure, 1.0e-30f);
	if (FogMaterial)
	{
		FogMaterial->SetVectorParameterValue(TEXT("FogColor"), FogShown);
		// start, end (cm), display scale, cut-off (cm: the sky dome, 30 km away, gets no fog)
		FogMaterial->SetVectorParameterValue(TEXT("FogParams"), FLinearColor(FogStartCm, FogEndCm, FogConv, bOn ? Amount : 0.f));
		// (The sky's own pixels are left alone: what the sky shows is decided at the source - the sun and the moon
		// fade with the route's background, and the atmosphere, the clouds and the sky light follow them.)
		// (No fog: a cut-off at 0 - every pixel lies beyond it and is passed on as it is. A negative value is the
		// dome material's sign and would send the whole picture through the dome's colour conversion.)
		FogMaterial->SetScalarParameterValue(TEXT("FogCut"), bOn ? 1.5e6f : 0.f);
		FogMaterial->SetScalarParameterValue(TEXT("FogMode"), bAtmosphereFog ? 1.f : 0.f);
		FogMaterial->SetScalarParameterValue(TEXT("FogDark"), Dark);
		FogMaterial->SetScalarParameterValue(TEXT("FogThick"), Thick);
		FogMaterial->SetScalarParameterValue(TEXT("FogDensity"), NodeDensity);
		// -BlFogTest=<v>: the whole picture becomes "fog" of the display value v (checks the colour table: with
		// -BlToneCal -BlLocalExp=0 the picture must show v)
		if (bFogTest)
		{
			const float Test = FMath::Min(FogTest, 1.f);
			FogMaterial->SetVectorParameterValue(TEXT("FogColor"), FLinearColor(Test, Test, Test, 1.f));
			FogMaterial->SetScalarParameterValue(TEXT("FogMode"), 0.f);  // (the display colour asked for, not the atmosphere's)
			FogMaterial->SetScalarParameterValue(TEXT("FogCut"), 1.0e12f);
			FogMaterial->SetScalarParameterValue(TEXT("FogDensity"), 0.f);  // the linear kind, complete from 1 cm on
			FogMaterial->SetVectorParameterValue(TEXT("FogParams"), FLinearColor(0.f, 1.f, FogConv, 1.f));
		}
	}
	// The route's dome, whether or not there is a fog material (-BlExpFog, or the material missing: until
	// 2026-12-05 the dome then got none of its values).
	// The game draws its sky dome with fog as well, at the dome's own (small) size: a dome of 1 km in fog that
	// ends at 2.4 km is a good third white. The game fogs every pixel by its depth along the view axis, the dome
	// included: the sky is whiter towards the horizon ahead and clearer overhead. The dome is drawn SkyScale times
	// larger here (30 km away), so its depth divided by that is the depth the game fogged it at. (The dome writes
	// no depth, so it applies the same fog in its own material.)
	// The dome's fog colour goes through the same daylight gate as the dome's picture (SkyFade, in its Tint:
	// ApplyGatedLights). Without it a tunnel's black background still showed the route's light fog, added at full
	// strength (the review of 2026-12-02, item 11). The picture fades in linear light; the fog colour, a colour
	// on the screen, takes the same fade there - with the gate open (SkyFade 1) nothing changes.
	const FLinearColor DomeFog = DisplayScaled(FogShown, FMath::Clamp(SkyFade, 0.f, 1.f));
	for (UMaterialInstanceDynamic* SkyMID : SkyMaterials)
	{
		if (SkyMID)
		{
			SkyMID->SetVectorParameterValue(TEXT("FogColor"), DomeFog);
			SkyMID->SetVectorParameterValue(TEXT("FogParams"), FLinearColor(FogStartCm, FogEndCm, SkyConv, bOn ? 1.f : 0.f));
			SkyMID->SetScalarParameterValue(TEXT("SkyFog"), SkyInvScale);
			SkyMID->SetScalarParameterValue(TEXT("FogDensity"), NodeDensity);
		}
	}
	if (Fog && bExpFog)
	{
		// (a trial path: the route's fog colour in daylight's scale - DayGainNow, or by day in the real look it was
		// 256 times too dark - and faded with the lights where the route marks a tunnel; it does not take the
		// atmosphere's colour as the fog material's mode 1 does)
		UExponentialHeightFogComponent* FogComp = Fog->GetComponent();
		FogComp->SetVisibility(bOn);  // (the same "fog on" test as the material's: the exponential kinds too)
		if (bOn)
		{
			// The engine's fog density is per 1000 cm: per metre it is FogDensity / 10. Like the material, the
			// exponential density is taken times FogScale and the linear fog's length divided by it.
			float Density = 0.f, StartM = 0.f;
			if (bExp)
			{
				// kind 1 (1 - exp(-d x)) exactly; kind 2 (1 - exp(-(d x)^2)) hides half at the same distance
				Density = 10.f * FogKey[7] * FogScale * (FogKey[6] == 2.f ? 0.8326f : 1.f);  // (0.8326 = sqrt(ln 2))
			}
			else
			{
				// The game's linear fog: the density is chosen so that the engine's hides half where the game's
				// hides three quarters.
				const float Start = FMath::Max(FogKey[1], 0.f);
				const float Range = (FogKey[2] - Start) / FogScale;  // metres
				Density = 10.f * 0.693f / FMath::Max(Start + 0.75f * Range, 1.f);
				StartM = Start + 0.08f * Range;
			}
			FogComp->SetFogDensity(FMath::Min(Density, 10.f));  // (the engine's own limit for the property)
			FogComp->SetStartDistance(StartM * 100.f);
		}
		const FLinearColor C = GammaToLinear(FogKey + 3, 1.f);
		const float FK = FogGain * Dim * Units * FMath::Max(DayGainNow, 1.f) * LightFade;
		FogComp->SetFogInscatteringColor(FLinearColor(C.R * FK, C.G * FK, C.B * FK));
	}
}
