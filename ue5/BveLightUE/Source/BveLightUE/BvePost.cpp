// Local exposure (BveFeatures.h): the engine's standard local tone mapping, as Unreal's own game
// templates switch it on (r.DefaultFeature.LocalExposure.HighlightContrastScale / ShadowContrastScale
// = 0.8 in the Third Person, First Person and other templates of UE 5.8). Nothing is decided about the
// scene here - no tunnel test, no thresholds of our own: the engine works on the picture alone. It
// splits the brightness into a blurred base (a bilateral grid) and the detail on top, and lowers the
// contrast of the base only, so a bright area beside a dark one keeps detail in both.
//
// The engine turns the squeezing around middle grey as its own exposure sees it, without the exposure
// bias. In the real look the engine exposes by itself (BuildEngineExposure in BveSceneExposure.cpp, since
// 2026-12-02): with its own exposure, local exposure's middle grey moves with the compensation curve (a
// scene the law leaves darker has its middle lower) - the engine's standard behaviour, which the law is
// fitted for. With -BlEngineAe=0 the exposure is pinned as the engine's own exposure value (ApplyDarkness).
// In both the bias is only the look's compensation (-BlExposureComp, 0 by default). The bve look still
// carries part of its exposure in the bias (the tunnel window, the night). Whatever the bias is, it is
// handed over as the middle grey's offset every frame (Tick). (Before 2026-12-01 the real look's bias
// carried the stops of DayGain; left alone, the engine counted sunlit ground five stops over middle grey
// and pulled the whole picture down.)
//
// Arguments: -BlLocalExp=0|1 (on by default), -BlLeHigh= / -BlLeShadow= (contrast of the bright / dark
// areas, 1 = untouched, the templates' 0.8 by default).
//
// Also here: light shafts from the sun (SetupShafts, off by default).
#include "BveFeatures.h"

#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Engine/DirectionalLight.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

DEFINE_LOG_CATEGORY_STATIC(LogBvePost, Log, All);

namespace
{
	bool bOn = false;
	float AppliedGrey = -100.f;

	FPostProcessSettings* Settings(const FBveFeatureState& State)
	{
		return State.Camera ? &State.Camera->GetCameraComponent()->PostProcessSettings : nullptr;
	}
}

// Light shafts from the sun (screen space): the bright sky round the sun streams past whatever stands
// in front of it - poles, overhead wires, a station roof. The engine's standard directional-light
// feature, cheap, and independent of the volumetric fog, which stays off by day (BveVolumetric.cpp).
// Only visible when the sun is in or near the picture. -BlShafts=<bloom scale> (0 = off),
// -BlShaftThreshold=, -BlShaftOcclusion=0|1.
static void SetupShafts(const FBveFeatureState& State)
{
	const TCHAR* Cmd = FCommandLine::Get();
	float Scale = 0.f, Threshold = 0.5f;
	int32 Occlusion = 0;
	FParse::Value(Cmd, TEXT("-BlShafts="), Scale);
	FParse::Value(Cmd, TEXT("-BlShaftThreshold="), Threshold);
	FParse::Value(Cmd, TEXT("-BlShaftOcclusion="), Occlusion);
	if (!State.Sun || (Scale <= 0.f && Occlusion == 0))
	{
		return;
	}
	if (UDirectionalLightComponent* Sun = Cast<UDirectionalLightComponent>(State.Sun->GetLightComponent()))
	{
		if (Scale > 0.f)
		{
			Sun->SetEnableLightShaftBloom(true);
			Sun->SetBloomScale(Scale);
			Sun->SetBloomThreshold(Threshold);
		}
		Sun->SetEnableLightShaftOcclusion(Occlusion != 0);
		UE_LOG(LogBvePost, Display, TEXT("light shafts: bloom %.2f (threshold %.2f), occlusion %d"), Scale, Threshold, Occlusion);
	}
}

void BvePost::Setup(FBveFeatureState& State)
{
	SetupShafts(State);
	const TCHAR* Cmd = FCommandLine::Get();
	int32 On = 1;
	FParse::Value(Cmd, TEXT("-BlLocalExp="), On);
	bOn = On != 0;
	FPostProcessSettings* PP = Settings(State);
	if (!bOn || !PP)
	{
		UE_LOG(LogBvePost, Display, TEXT("local exposure: off"));
		return;
	}
	float High = 0.8f, Shadow = 0.8f;
	FParse::Value(Cmd, TEXT("-BlLeHigh="), High);
	FParse::Value(Cmd, TEXT("-BlLeShadow="), Shadow);
	PP->bOverride_LocalExposureHighlightContrastScale = true;
	PP->LocalExposureHighlightContrastScale = FMath::Clamp(High, 0.f, 1.f);
	PP->bOverride_LocalExposureShadowContrastScale = true;
	PP->LocalExposureShadowContrastScale = FMath::Clamp(Shadow, 0.f, 1.f);
	PP->bOverride_LocalExposureMiddleGreyBias = true;
	BvePost::Tick(State);
	UE_LOG(LogBvePost, Display, TEXT("local exposure: highlight contrast %.2f, shadow contrast %.2f (engine defaults otherwise)"),
		PP->LocalExposureHighlightContrastScale, PP->LocalExposureShadowContrastScale);
}

void BvePost::Reapply(FBveFeatureState& State)
{
	// (the sun's light shafts were switched off by BveVolumetric::Reapply just before)
	if (FPostProcessSettings* PP = Settings(State))
	{
		PP->bOverride_LocalExposureHighlightContrastScale = false;
		PP->bOverride_LocalExposureShadowContrastScale = false;
		PP->bOverride_LocalExposureMiddleGreyBias = false;
	}
	bOn = false;
	AppliedGrey = -100.f;
	Setup(State);
}

void BvePost::Tick(const FBveFeatureState& State)
{
	FPostProcessSettings* PP = bOn ? Settings(State) : nullptr;
	if (!PP)
	{
		return;
	}
	const float Grey = -PP->AutoExposureBias;
	if (FMath::Abs(Grey - AppliedGrey) > 0.01f)
	{
		PP->LocalExposureMiddleGreyBias = Grey;
		AppliedGrey = Grey;
	}
}
