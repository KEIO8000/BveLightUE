// Volumetric fog and light shafts (BveFeatures.h), 2026-11-30.
//
// Light that the air itself scatters towards the eye: sunlight falling into a tunnel mouth or
// through the gaps of a truss, the head light's beam in a tunnel, a glow in the air round the
// lamps and signals underground, a little haze outdoors.
//
// The route's distance fog is a post-process material (M_Bve_Fog) matched to BVE's fog; the
// engine's height fog actor (State.Fog) is hidden for it. Here that actor is switched on for its
// volumetric part only. Its plain (analytic) part is cut to nothing with FogMaxOpacity 0 - the
// engine's fog then lets everything through - so the route's fog is not doubled. The volumetric
// part (the engine computes it in a grid of cells in front of the camera, up to Range) adds the
// light of the lights in the air and takes away a little light (extinction). Both are kept small
// by day outdoors (the air is thin there: no veil over the picture, the route's fog stays as it is)
// and grow in the dark - tunnels, underground stations, the night - where the lights shine into
// the air in front of dark walls.
//
// How strongly each light shows in the air is set per light (VolumetricScatteringIntensity): the
// sun once at Setup (every change of the sun makes the engine set it up again), the head light and
// the route's lamps (components of the camera and of the scene actor, made and reused while the
// train runs) whenever a component turns up with another value.
//
// The route's lamps are drawn with MegaLights. With MegaLights the engine lights the fog with them
// in a volume of its own (r.MegaLights.Volume, on by default), rect lights included, shadows by ray
// tracing, and each light's VolumetricScatteringIntensity counts there as well.
//
// -BlVolFog=0 switches all of it off. Other settings: see Setup.
#include "BveFeatures.h"

#include "Camera/CameraActor.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/RectLightComponent.h"
#include "Components/SpotLightComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/ExponentialHeightFog.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

DEFINE_LOG_CATEGORY_STATIC(LogBveVolumetric, Log, All);

namespace
{
	struct FVolSettings
	{
		bool bOn = false;
		float RangeM = 150.f;     // how far the air is computed (m); beyond that the last value holds (the sky too)
		// Optical depth of the air over 100 m: the share of light it takes away there is about this
		// much, and what it scatters is in proportion. Day: outdoors in daylight; Dark: enclosed or night.
		float DepthDay = 0.01f;
		float DepthDark = 0.08f;
		float PhaseG = 0.25f;     // 0 = light scattered equally in all directions, towards 1 = mostly onward
		float AlbedoGrey = 1.f;   // share of the taken-away light that is scattered (not absorbed)
		float Sun = 4.f;          // VolumetricScatteringIntensity of the sun
		// The head light, the route's lamps and the signals are not shown in the air by default: with 6 / 1 / 2
		// the beam, a glow round every lamp and a haze down the tunnel looked unnatural to the user
		// (2026-11-30); -BlVolHead= / -BlVolLamp= / -BlVolSignal= switch them on.
		float Head = 0.f;         // ... the head light's beam
		float HeadSpill = 0.f;    // ... its wide stray light (a veil round the cab, left out)
		float Lamp = 0.f;         // ... the route's lamps (the engine's own default would be 1)
		float Signal = 0.f;       // ... the lit lamps of signals
		float ShaftBloom = 0.f;   // screen-space light shaft bloom of the sun (0 = off)
	};
	FVolSettings Settings;

	UExponentialHeightFogComponent* FogComp = nullptr;
	float AppliedDepth = -1.f;
	double NextScan = 0.0, NextLog = 0.0, Clock = 0.0;
	int32 LightsSet = 0;

	// The height fog's density for an optical depth over 100 m. The engine takes FogDensity / 1000
	// per cm and halves it for the volumetric part (to match its exponential fog): extinction per cm
	// = FogDensity / 1000 * 0.5, over 100 m (10000 cm) FogDensity * 5.
	float DensityFor(float DepthPer100m)
	{
		return FMath::Max(DepthPer100m, 0.f) / 5.f;
	}

	// the kind of light by the tag the scene actor gives it where it makes it (BveFeatures.h BveLightUETag)
	float WantFor(const ULocalLightComponent* L)
	{
		if (L->ComponentHasTag(BveLightUETag::HeadBeam()))
		{
			return Settings.Head;
		}
		if (L->ComponentHasTag(BveLightUETag::HeadSpill()))
		{
			return Settings.HeadSpill;
		}
		if (L->ComponentHasTag(BveLightUETag::Signal()))
		{
			return Settings.Signal;
		}
		return Settings.Lamp;  // the route's lamps: points, spots and the rect lights of tunnels and stations
	}

	int32 SetLights(AActor* Actor)
	{
		int32 Changed = 0;
		if (!Actor)
		{
			return 0;
		}
		Actor->ForEachComponent<ULocalLightComponent>(false, [&](ULocalLightComponent* L)
		{
			const float Want = WantFor(L);
			if (L->VolumetricScatteringIntensity != Want)
			{
				L->SetVolumetricScatteringIntensity(Want);
				++Changed;
			}
		});
		return Changed;
	}

	void SetCVar(const TCHAR* Name, int32 Value)
	{
		if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name))
		{
			Var->Set(Value, ECVF_SetByCode);
		}
	}
}

void BveVolumetric::Setup(FBveFeatureState& State)
{
	const TCHAR* Cmd = FCommandLine::Get();
	// Off unless asked for (-BlVolFog=1): by day the sun's light scattered in the air lifted every
	// dark surface (a white veil over the picture) for about 0.2 ms, and the lights' own glow in the
	// air is kept at 0 anyway (2026-11-30, the user's decision).
	int32 On = 0;
	FParse::Value(Cmd, TEXT("-BlVolFog="), On);
	if (On == 0 || !State.Fog || !State.Fog->GetComponent())
	{
		UE_LOG(LogBveVolumetric, Display, TEXT("volumetric fog: off"));
		return;
	}
	if (FParse::Param(Cmd, TEXT("BlExpFog")))
	{
		// the engine's fog is the route's fog then (BveSceneActor): left as it is
		UE_LOG(LogBveVolumetric, Display, TEXT("volumetric fog: off (-BlExpFog: the engine's fog draws the route's fog)"));
		return;
	}
	FVolSettings& S = Settings;
	FParse::Value(Cmd, TEXT("-BlVolRange="), S.RangeM);
	FParse::Value(Cmd, TEXT("-BlVolDay="), S.DepthDay);
	FParse::Value(Cmd, TEXT("-BlVolDark="), S.DepthDark);
	FParse::Value(Cmd, TEXT("-BlVolG="), S.PhaseG);
	FParse::Value(Cmd, TEXT("-BlVolAlbedo="), S.AlbedoGrey);
	FParse::Value(Cmd, TEXT("-BlVolSun="), S.Sun);
	FParse::Value(Cmd, TEXT("-BlVolHead="), S.Head);
	FParse::Value(Cmd, TEXT("-BlVolSpill="), S.HeadSpill);
	FParse::Value(Cmd, TEXT("-BlVolLamp="), S.Lamp);
	FParse::Value(Cmd, TEXT("-BlVolSignal="), S.Signal);
	FParse::Value(Cmd, TEXT("-BlVolShafts="), S.ShaftBloom);
	S.bOn = true;

	// The grid the engine computes the air in. The engine's "epic" scalability uses cells of 8 pixels
	// and 128 slices, for its fog and for the MegaLights volume; 16 and 64 cost a quarter as much and
	// the air has no fine detail here (-BlVolGrid=, -BlVolSlices= to try others).
	int32 Grid = 16, Slices = 64;
	FParse::Value(Cmd, TEXT("-BlVolGrid="), Grid);
	FParse::Value(Cmd, TEXT("-BlVolSlices="), Slices);
	SetCVar(TEXT("r.VolumetricFog.GridPixelSize"), FMath::Clamp(Grid, 4, 32));
	SetCVar(TEXT("r.VolumetricFog.GridSizeZ"), FMath::Clamp(Slices, 16, 256));
	SetCVar(TEXT("r.MegaLights.Volume.GridPixelSize"), FMath::Clamp(Grid, 4, 32));
	SetCVar(TEXT("r.MegaLights.Volume.GridSizeZ"), FMath::Clamp(Slices, 16, 256));

	FogComp = State.Fog->GetComponent();
	// The plain fog lets everything through: FogMaxOpacity next to 0 (the volumetric part does not
	// use it). Not 0 itself: the engine leaves a fog of opacity 0 out of the scene altogether, its
	// volumetric part with it (UExponentialHeightFogComponent::AddFogIfNeeded). 1e-4 is a ten
	// thousandth of the route's fog at most: nothing on the screen.
	FogComp->SetFogMaxOpacity(1.0e-4f);
	FogComp->SetFogInscatteringColor(FLinearColor::Black);
	FogComp->SetDirectionalInscatteringColor(FLinearColor::Black);
	FogComp->SetStartDistance(0.f);
	FogComp->bVisibleInReflectionCaptures = false;
	FogComp->bVisibleInRealTimeSkyCaptures = false;
	FogComp->SetVolumetricFog(true);
	FogComp->SetVolumetricFogDistance(FMath::Max(S.RangeM, 10.f) * 100.f);
	FogComp->SetVolumetricFogStartDistance(0.f);
	FogComp->SetVolumetricFogScatteringDistribution(FMath::Clamp(S.PhaseG, -0.9f, 0.9f));
	FogComp->SetVolumetricFogExtinctionScale(1.f);
	const uint8 A = (uint8)FMath::Clamp(FMath::RoundToInt(255.f * FMath::Pow(FMath::Clamp(S.AlbedoGrey, 0.f, 1.f), 1.f / 2.2f)), 0, 255);  // an sRGB colour
	FogComp->SetVolumetricFogAlbedo(FColor(A, A, A));
	FogComp->SetVolumetricFogEmissive(FLinearColor::Black);
	AppliedDepth = S.DepthDay;
	FogComp->SetFogDensity(DensityFor(AppliedDepth));
	FogComp->SetVisibility(true);

	if (State.Sun)
	{
		ULightComponent* SunComp = State.Sun->GetLightComponent();
		SunComp->SetVolumetricScatteringIntensity(S.Sun);
		if (S.ShaftBloom > 0.f)
		{
			// screen-space shafts from the bright sky round the sun past whatever stands in front of it
			SunComp->SetEnableLightShaftBloom(true);
			SunComp->SetBloomScale(S.ShaftBloom);
			SunComp->SetBloomThreshold(0.5f);
		}
	}
	LightsSet = SetLights(State.Camera);
	UE_LOG(LogBveVolumetric, Display, TEXT("volumetric fog: range %.0f m, optical depth per 100 m %.3f by day / %.3f in the dark, g %.2f, albedo %.2f; in the air: sun %.1f head light %.1f (stray %.1f) lamps %.1f signals %.1f; grid %d px x %d; shaft bloom %.2f"),
		S.RangeM, S.DepthDay, S.DepthDark, S.PhaseG, S.AlbedoGrey, S.Sun, S.Head, S.HeadSpill, S.Lamp, S.Signal, Grid, Slices, S.ShaftBloom);
}

void BveVolumetric::Reapply(FBveFeatureState& State)
{
	if (Settings.bOn && FogComp)
	{
		// back to what SetupEnvironment made: the height fog hidden (the route's fog is M_Bve_Fog)
		FogComp->SetVolumetricFog(false);
		FogComp->SetFogMaxOpacity(1.f);
		FogComp->SetVisibility(false);
	}
	if (State.Sun)
	{
		// the engine's defaults; BvePost::Reapply sets its light shafts again
		ULightComponent* SunComp = State.Sun->GetLightComponent();
		SunComp->SetVolumetricScatteringIntensity(1.f);
		SunComp->SetEnableLightShaftBloom(false);
		if (UDirectionalLightComponent* Dir = Cast<UDirectionalLightComponent>(SunComp))
		{
			Dir->SetEnableLightShaftOcclusion(false);
		}
	}
	Settings = FVolSettings();
	FogComp = nullptr;
	AppliedDepth = -1.f;
	Setup(State);
}

void BveVolumetric::Tick(const FBveFeatureState& State)
{
	if (!Settings.bOn || !FogComp)
	{
		return;
	}
	Clock += State.DeltaSeconds;
	// Thin air by day outdoors, thicker in the dark (Darkness: tunnels, underground, the night). The
	// change is smooth already (Darkness follows the eye's adaptation); the fog is set again only
	// when the density has moved by a few per cent.
	const float Depth = FMath::Lerp(Settings.DepthDay, Settings.DepthDark, FMath::Clamp(State.Darkness, 0.f, 1.f));
	if (FMath::Abs(Depth - AppliedDepth) > 0.03f * FMath::Max(AppliedDepth, 0.002f))
	{
		AppliedDepth = Depth;
		FogComp->SetFogDensity(DensityFor(Depth));
	}
	// the route's lamps come and go (components are made and reused while the train runs)
	if (Clock >= NextScan)
	{
		NextScan = Clock + 0.25;
		LightsSet += SetLights(State.Owner) + SetLights(State.Camera);
	}
	if (Clock >= NextLog)
	{
		NextLog = Clock + 5.0;
		UE_LOG(LogBveVolumetric, Display, TEXT("volumetric fog: optical depth %.3f per 100 m (dark %.2f enclosed %.2f), lights set so far %d"), AppliedDepth, State.Darkness, State.Enclosed, LightsSet);
	}
}
