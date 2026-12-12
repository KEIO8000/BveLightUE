// How dark the place is, every tick (BveSceneActor.h): the exposure, the daylight gate and what it gates (the sun,
// the moon, the route's dome, the sky light), the light that follows the enclosure, the head light; with the light
// units and the testing aids that go with them (the measuring discs, -BlTrace=, -BlSweep=).
#include "BveSceneActor.h"
#include "BveSceneActorPrivate.h"

#include "BveLink.h"

#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "HAL/PlatformTime.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialParameterCollection.h"
#include "Materials/MaterialParameterCollectionInstance.h"
#include "UnrealClient.h"

// Measuring (-BlCard=1, docs/LIGHTING_REDESIGN.md stage 0): three white discs (reflectance 0.8, no shadows cast)
// 3.5 m ahead of the camera and 1.1 m below it - facing up, facing the camera, and half-way between. What
// shows on them is the light that falls there, whatever the route's textures are like; the trace line gives
// their places in the picture (shares of its width and height).
void ABveSceneActor::PlaceCards()
{
	if (!bCards)
	{
		return;
	}
	if (Cards.Num() == 0)
	{
		UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere"));
		UMaterialInterface* Parent = ParentMaterial(blf::BLEND_OPAQUE, blf::MAT_LIT);
		if (!Mesh || !Parent)
		{
			UE_LOG(LogBve, Warning, TEXT("cards: the sphere or the lit material is missing"));
			bCards = false;
			return;
		}
		UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(Parent, this);
		MID->SetVectorParameterValue(TEXT("Tint"), FLinearColor(0.8f, 0.8f, 0.8f, 1.f));
		MID->SetVectorParameterValue(TEXT("EmissiveTint"), FLinearColor::Black);
		for (int32 I = 0; I < 3; ++I)
		{
			UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(this);
			C->SetMobility(EComponentMobility::Movable);
			C->SetStaticMesh(Mesh);
			C->SetMaterial(0, MID);
			C->SetCastShadow(false);
			C->SetAffectDistanceFieldLighting(false);
			C->bAffectDynamicIndirectLighting = false;
			C->SetVisibleInRayTracing(false);
			C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			C->SetupAttachment(RootComponent);
			C->SetUsingAbsoluteLocation(true);
			C->SetUsingAbsoluteRotation(true);
			C->SetUsingAbsoluteScale(true);
			C->RegisterComponent();
			Cards.Add(C);
		}
		UE_LOG(LogBve, Display, TEXT("cards: 3 white discs of 50 cm, 3.5 m ahead (up, to the camera, between)"));
	}
	const FVector Origin = CameraToWorldMatrix.GetOrigin();
	const FVector Ahead = CameraToWorldMatrix.GetUnitAxis(EAxis::X), Right = CameraToWorldMatrix.GetUnitAxis(EAxis::Y), Up = CameraToWorldMatrix.GetUnitAxis(EAxis::Z);
	FVector Level = Ahead;
	Level.Z = 0.0;
	Level = Level.GetSafeNormal(1.0e-4, FVector::ForwardVector);
	const FVector Side = FVector::CrossProduct(FVector::UpVector, Level);
	const FVector Normals[3] = {FVector::UpVector, -Level, (FVector::UpVector - Level).GetSafeNormal()};
	for (int32 I = 0; I < 3 && I < Cards.Num(); ++I)
	{
		const FVector P = Origin + Level * 350.0 + Side * ((I - 1) * 75.0) - FVector::UpVector * 110.0;
		Cards[I]->SetWorldLocationAndRotation(P, FRotationMatrix::MakeFromZ(Normals[I]).Rotator());
		Cards[I]->SetWorldScale3D(FVector(0.5, 0.5, 0.01));
		// where it is in the picture: Direct3D's view space is x right, y up, z ahead
		const FVector V = P - Origin;
		const double X = V | Right, Y = V | Up, Z = FMath::Max(V | Ahead, 1.0);
		CardScreen[I] = FVector2f(0.5f + 0.5f * (float)((CardProj[0] * X + CardProj[2] * Z) / Z), 0.5f - 0.5f * (float)((CardProj[1] * Y + CardProj[3] * Z) / Z));
	}
}

// -BlUnits= (BveSceneActor.h Units); read where it is first needed, the same each time.
void ABveSceneActor::ParseUnits()
{
	FParse::Value(FCommandLine::Get(), TEXT("-BlUnits="), Units);
	Units = FMath::Clamp(Units, 0.01f, 4096.f);
	UnitStops = FMath::Log2(Units);
	// Lumen keeps its cached light (surface cache, radiance cache) in half floats at a fixed exposure of its own,
	// EV 4 by default, which covers exposures up to about EV100 12 (the engine's note on the setting). The window
	// moves with the units: 4 + UnitStops, at most 10 (at Units 64: exposures from about -2 to 18).
	if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(TEXT("r.EyeAdaptation.CachedLightingPreExposure")))
	{
		float Want = FMath::Clamp(4.f + UnitStops, 4.f, 10.f);
		FParse::Value(FCommandLine::Get(), TEXT("-BlCachedEV="), Want);  // for trying other values
		if (Var->GetFloat() != Want)
		{
			Var->Set(Want, ECVF_SetByCode);
			UE_LOG(LogBve, Display, TEXT("units: %.0f, Lumen's cached light at EV %.1f"), Units, Want);
		}
	}
}

// Testing: -BlTrace=<seconds> logs what the exposure does at that interval while the run goes on ("trace:"
// lines: seconds since the first frame, meter, exposure stops, sky open, enclosed, frame rate), for
// checking how the camera follows when a train drives into and out of a tunnel. Nothing is changed.
// -BlTraceShot=<folder and name prefix> also saves a picture each time, -BlTraceFrom= / -BlTraceTo= (seconds
// after the first frame) limit both.
void ABveSceneActor::ApplyTrace()
{
	static bool bParsed = false;
	static float Every = 0.f, From = 0.f, To = 1.0e9f;
	static FString Shot;
	static double Start = 0.0, Next = 0.0;
	static int32 Count = 0;
	if (!bParsed)
	{
		bParsed = true;
		FParse::Value(FCommandLine::Get(), TEXT("-BlTrace="), Every);
		FParse::Value(FCommandLine::Get(), TEXT("-BlTraceFrom="), From);
		FParse::Value(FCommandLine::Get(), TEXT("-BlTraceTo="), To);
		FParse::Value(FCommandLine::Get(), TEXT("-BlTraceShot="), Shot, false);
	}
	if (Every <= 0.f || FrameSeq == 0)
	{
		return;
	}
	const double Now = FPlatformTime::Seconds();
	if (Start == 0.0)
	{
		Start = Now;
	}
	const double T = Now - Start;
	if (T < From || T > To || T < Next)
	{
		return;
	}
	Next = T + Every;
	// (the first eight fields are what the test scripts of before read; the rest was added 2026-12-02: the exposure
	// value the engine used, what is left of the daylight, the sun's height, the route's fog colour and kind, the
	// places of the measuring discs)
	UE_LOG(LogBve, Display, TEXT("trace: t=%.2f meter=%.2f stops=%.2f sky=%.2f enclosed=%.2f fps=%.0f cut=%.2f dome=%.4f ev=%.2f fade=%.5f el=%.1f fog=%.2f,%.2f,%.2f/%d cards=%.4f,%.4f;%.4f,%.4f;%.4f,%.4f"),
		T, bMeterValid ? MeterEV : -99.f, ExposureStops,
		SkyOpen, Enclosed, SmoothedFrameMs > 0 ? 1000.f / SmoothedFrameMs : 0.f, SkyCut, RouteSkyLum,
		bEngineEVValid ? EngineEV100 : ExposureEV100(), SkyFade, SunElevationNow, FogKey[3], FogKey[4], FogKey[5], FogKey[0] > 0.f ? (int32)FogKey[6] : 0,
		CardScreen[0].X, CardScreen[0].Y, CardScreen[1].X, CardScreen[1].Y, CardScreen[2].X, CardScreen[2].Y);
	if (!Shot.IsEmpty())
	{
		FScreenshotRequest::RequestScreenshot(FString::Printf(TEXT("%s%05d_%07.2f.png"), *Shot, Count++, T), false, false);
	}
}

// Testing: -BlSweep=<step>,<step>,... changes light settings in steps during one run and logs what the
// engine meters at each step ("sweep:" lines), so that one standing position gives the brightness for
// several settings (docs/EXPOSURE.md, the leak of daylight underground). A step is letters with numbers:
// g<daylight gain> s<sky light> b<sun bounce> a<aerial perspective> p<plugs 0|1> l<route lamps>
// m<ambient floor> h<head light> (factors on the run's own values), d<Lumen's trace distance in metres>,
// x<n> (run the n-th console command of -BlSweepCmd=, '|' between them, '~' for spaces), '*' = also save a
// picture of it.
// -BlSweepAt= (seconds after the first frame, 22), -BlSweepSec= (seconds a step, 6), -BlSweepOut= (folder
// and name prefix of the pictures).
void ABveSceneActor::ApplySweep()
{
	struct FSweep
	{
		bool bParsed = false;
		TArray<FString> Steps;
		float At = 22.f, Sec = 6.f;
		FString Out;
		double Start = 0.0;
		int32 Step = -1;
		double Sum = 0.0, SumStops = 0.0;
		int32 N = 0;
		float BaseGain = 1.f, BaseSky = 1.f, BaseBounce = 1.f, BaseLamps = 1.f, BaseAmbient = 1.f, BaseHead = 1.f, BaseHigh = 1.f;
		bool bBasePlugs = false;
		FString ShotName;  // the picture of this step, taken late in it (when the light has settled)
		TArray<FString> Commands;
	};
	static FSweep S;
	if (!S.bParsed)
	{
		S.bParsed = true;
		FString Spec;
		if (FParse::Value(FCommandLine::Get(), TEXT("-BlSweep="), Spec, false))
		{
			Spec.ParseIntoArray(S.Steps, TEXT(","));
		}
		FParse::Value(FCommandLine::Get(), TEXT("-BlSweepAt="), S.At);
		FParse::Value(FCommandLine::Get(), TEXT("-BlSweepSec="), S.Sec);
		FParse::Value(FCommandLine::Get(), TEXT("-BlSweepOut="), S.Out, false);
		FString Cmd;
		if (FParse::Value(FCommandLine::Get(), TEXT("-BlSweepCmd="), Cmd, false))
		{
			Cmd.ReplaceInline(TEXT("~"), TEXT(" "));  // '~' for the space (the command line splits at spaces)
			Cmd.ParseIntoArray(S.Commands, TEXT("|"));
		}
		S.BaseGain = DayGain;
		S.BaseSky = SkyOutside;
		S.BaseBounce = SunBounce;
		S.BaseLamps = RouteLightGain;
		S.BaseAmbient = AmbientScale;
		S.BaseHead = LowBeam.Candela;
		S.BaseHigh = HighBeam.Candela;
		S.bBasePlugs = bPlugs;
	}
	if (S.Steps.Num() == 0 || FrameSeq == 0)
	{
		return;
	}
	const double Now = FPlatformTime::Seconds();
	if (S.Start == 0.0)
	{
		S.Start = Now;
	}
	const double T = Now - S.Start - S.At;
	const int32 Step = T < 0.0 ? -1 : FMath::Min((int32)(T / S.Sec), S.Steps.Num());
	if (Step >= 0 && Step < S.Steps.Num() && T - Step * S.Sec > 0.5 * S.Sec && bMeterValid)
	{
		S.Sum += MeterEV;
		S.SumStops += ExposureStops;
		++S.N;
	}
	if (!S.ShotName.IsEmpty() && Step == S.Step && T - Step * S.Sec > 0.85 * S.Sec)
	{
		FScreenshotRequest::RequestScreenshot(S.ShotName, false, false);
		S.ShotName.Reset();
	}
	if (Step == S.Step)
	{
		return;
	}
	if (S.Step >= 0 && S.Step < S.Steps.Num())
	{
		UE_LOG(LogBve, Display, TEXT("sweep: step=%d %s meter=%.2f stops=%.2f n=%d gain=%.1f sky=%.2f"), S.Step, *S.Steps[S.Step], S.N > 0 ? S.Sum / S.N : -99.0,
			S.N > 0 ? S.SumStops / S.N : -99.0, S.N, DayGainNow, SkyOpen);
	}
	S.Step = Step;
	S.Sum = S.SumStops = 0.0;
	S.N = 0;
	if (Step >= S.Steps.Num())
	{
		return;  // the last step's settings stay
	}
	float Gain = S.BaseGain, Sky = 1.f, Bounce = 1.f, Aerial = 1.f, Plugs = 1.f, Lamps = 1.f, Ambient = 1.f, Head = 1.f, TraceM = 0.f;
	bool bShot = false;
	const FString& Text = S.Steps[Step];
	for (int32 I = 0; I < Text.Len();)
	{
		const TCHAR C = Text[I++];
		if (C == TEXT('*'))
		{
			bShot = true;
			continue;
		}
		int32 J = I;
		while (J < Text.Len() && (FChar::IsDigit(Text[J]) || Text[J] == TEXT('.')))
		{
			++J;
		}
		const float V = J > I ? FCString::Atof(*Text.Mid(I, J - I)) : 1.f;
		I = J;
		switch (C)
		{
		case TEXT('g'): Gain = FMath::Clamp(V, 1.f, 4096.f); break;
		case TEXT('s'): Sky = V; break;
		case TEXT('b'): Bounce = V; break;
		case TEXT('a'): Aerial = V; break;
		case TEXT('p'): Plugs = V; break;
		case TEXT('l'): Lamps = V; break;
		case TEXT('m'): Ambient = V; break;
		case TEXT('h'): Head = V; break;
		case TEXT('d'): TraceM = V; break;
		case TEXT('x'):
			if (S.Commands.IsValidIndex((int32)V))
			{
				GEngine->Exec(GetWorld(), *S.Commands[(int32)V]);
				UE_LOG(LogBve, Display, TEXT("sweep: command %s"), *S.Commands[(int32)V]);
			}
			break;
		default: break;
		}
	}
	if (Gain != DayGain)
	{
		DayGain = Gain;
		BuildExposureCurve();
	}
	SkyOutside = S.BaseSky * Sky;
	AppliedSkyIntensity = -1.f;
	SunBounce = S.BaseBounce * Bounce;
	RouteLightGain = S.BaseLamps * Lamps;
	AmbientScale = S.BaseAmbient * Ambient;
	LowBeam.Candela = S.BaseHead * Head;
	HighBeam.Candela = S.BaseHigh * Head;
	if (USkyAtmosphereComponent* Atmosphere = GBveAtmosphere.Get())
	{
		Atmosphere->SetAerialPespectiveViewDistanceScale(Aerial);
	}
	if (Camera)
	{
		FPostProcessSettings& PP = Camera->GetCameraComponent()->PostProcessSettings;
		PP.bOverride_LumenMaxTraceDistance = TraceM > 0.f;
		PP.LumenMaxTraceDistance = TraceM > 0.f ? TraceM * 100.f : 20000.f;
	}
	bPlugs = S.bBasePlugs && Plugs > 0.5f;
	if (!bPlugs && PlugAhead && PlugBehind)
	{
		const FTransform Away(FQuat::Identity, CameraToWorldMatrix.GetOrigin() - FVector(0.0, 0.0, 1.0e7), FVector(1.0e-3));
		PlugAhead->SetWorldTransform(Away);
		PlugBehind->SetWorldTransform(Away);
		PlugAheadM = PlugBehindM = 0.f;
	}
	S.ShotName = (bShot && !S.Out.IsEmpty()) ? FString::Printf(TEXT("%s_%02d_%s.png"), *S.Out, Step, *Text.Replace(TEXT("*"), TEXT(""))) : FString();
}

// Sun, moon and the route's sky dome at the strength the daylight gate leaves them (LightFade, SkyFade).
// Called by ApplyDarkness every tick, right after the gate: the gate and what it gates are of the same tick,
// also for the first picture of a place and in the scene-file mode, where no further frame arrives.
void ABveSceneActor::ApplyGatedLights()
{
	if (!bLightInputs)
	{
		return;  // no frame yet: the lights stay as SetupEnvironment made them
	}
	// The route's sky is one picture for the whole day. With the sun by the time of day it is dimmed
	// towards the night (DayScale) and takes the colour of the hour: towards orange while the sun is low.
	// (and it comes back with the daylight, SkyFade: the dome is black by itself while the route's background is,
	// but its picture returns in one frame, at a daylight level while the camera is still open for the tunnel)
	const float SkyKey = DayScale + 8.f * SunWarm + 4.f * FMath::Log2(FMath::Max(SkyFade, 1.0e-4f));
	if (FMath::Abs(SkyKey - AppliedSkyScale) > 0.01f * FMath::Max(DayScale, 0.05f))
	{
		AppliedSkyScale = SkyKey;
		// The dome's colour is a colour on the screen (M_Bve_Sky): with the usual gain of 2 the picture as it is.
		// (0.485 until 2026-12-05, to keep white from being exactly 1: the material jumped to 16 in scene values there.)
		const float K = 0.5f * SkyGain * DayScale * SkyFade;
		const float W = 0.75f * SunWarm;
		const FLinearColor Hour(1.f, FMath::Lerp(1.f, 0.66f, W), FMath::Lerp(1.f, 0.42f, W));
		for (int32 I = 0; I < SkyMaterials.Num() && I < SkyBaseTints.Num(); ++I)
		{
			const FLinearColor& T = SkyBaseTints[I];
			SkyMaterials[I]->SetVectorParameterValue(TEXT("Tint"), FLinearColor(T.R * K * Hour.R, T.G * K * Hour.G, T.B * K * Hour.B, 1.f));
		}
	}
	if (Sun)
	{
		SunLuxNow = SunLuxOpen * LightFade;
		Sun->GetLightComponent()->SetIntensity(SunLuxNow * (1.f - FillOutside));  // (the engine does nothing when the value is the same)
	}
	if (Moon)
	{
		const float Lux = MoonLuxOpen * LightFade;
		if (FMath::Abs(Lux - AppliedMoonLux) > 0.02f * MoonLux * Units || (Lux == 0.f && AppliedMoonLux != 0.f))
		{
			const bool bWasOn = AppliedMoonLux > 0.f, bOn = Lux > 0.f;
			AppliedMoonLux = Lux;
			Moon->GetLightComponent()->SetIntensity(Lux);
			if (bOn != bWasOn)
			{
				Moon->GetLightComponent()->SetVisibility(bOn);
			}
		}
	}
}

// Exposure, head light and fog follow how dark the place is (a tunnel, the night).
void ABveSceneActor::ApplyDarkness(float DeltaSeconds)
{
	if (!Camera)
	{
		return;
	}
	ApplySweep();
	ApplyTrace();
	const float Night = 1.f - FMath::Clamp(LightLevel, 0.f, 1.f);
	// The measurement jumps while girders and roofs pass overhead (a truss bridge made the whole
	// picture pulse); only what lasts about a second counts.
	SkyOpen = FMath::FInterpTo(SkyOpen, SkyOpenTarget, DeltaSeconds, 1.5f);  // (both looks: the fog, the link's output)
	// The enclosure test (Enclosed, EnclosedAhead): what the bve look's light model goes by - the window of its
	// exposure (gen 1, below) and, where the light follows the enclosure (bLightFollowsEnclosure), the sky light,
	// the sun's bounce and the fill sun. Worked out in both looks: the log ("link:"), the trace and
	// FBveFeatureState report it, and Darkness follows Target wherever the exposure does not say how dark it is.
	EnclosedSlow = FMath::FInterpTo(EnclosedSlow, EnclosedTarget, DeltaSeconds, 1.5f);
	AheadSlow = FMath::FInterpTo(AheadSlow, AheadTarget, DeltaSeconds, 1.5f);
	const float EnclosedGoal = FMath::SmoothStep(0.35f, 0.75f, EnclosedSlow);
	const float Target = FMath::Max(EnclosedGoal, Night);
	// the eye opens slowly on the way in and closes fast on the way out
	const float Rate = Target > Darkness ? 1.2f : 3.0f;
	Enclosed = FMath::FInterpTo(Enclosed, EnclosedGoal, DeltaSeconds, Rate);
	const bool bOwnExposure = bMetered || DayGain > 1.f;
	const float DayStops = -FMath::Log2(FMath::Max(DayGain, 1.f));
	// The engine's last exposure read-back, taken once as a pair (FBveViewExtension::PostRenderView_RenderThread):
	// the metered luminance and the exposure below belong to the same frame.
	const FBveViewExtension::FExposureSample Readback = ViewExtension.IsValid() ? ViewExtension->GetExposureSample() : FBveViewExtension::FExposureSample();
	{
		// what the engine exposed the last frame it read back with (in every mode: the trace reports it)
		const float Scale = Readback.ExposureScale;
		if (Scale > 1.0e-12f)
		{
			EngineEV100 = -FMath::Log2(EngineLuminanceMax() * Scale);
			bEngineEVValid = true;
		}
	}
	if (bOwnExposure)
	{
		// ---- stage 2: the exposure from what the camera sees
		// what the engine's metering read a few frames ago, from the same read-back as the exposure above
		// (in every mode: the trace and the log report it)
		const float Luminance = Readback.MeteredLuminance;
		if (Luminance > 1.0e-7f)
		{
			MeterEV = FMath::Log2(Luminance) - UnitStops;  // in the old units, as the curve is
			bMeterValid = true;
		}
		if (bEngineAe && bMetered)
		{
			// The engine exposes by itself (BuildEngineExposure): what it used the last frame comes back through
			// the view extension as the scale it put on the picture, 1 / (LuminanceMax x 2^EV100) with the project's
			// extended luminance range. ExposureStops is that exposure in the scene actor's own terms, for everything
			// that follows the camera (surfaces drawn as they are, the head light, the weather).
			// The read-back includes the compensation (-BlExposureComp, the engine's bias): it is added back here,
			// so that ExposureStops is the law's exposure alone. Otherwise InvExposure would cancel the compensation
			// for surfaces drawn "as they are" while lit surfaces move with it. (EngineEV100 stays what was measured.)
			if (bEngineEVValid)
			{
				ExposureStops = AeFixEV + ExposureEVBase + UnitStops - (EngineEV100 + ExposureComp);
			}
			else
			{
				// No exposure read back yet (the first frames; the meter's value arrives with the same read-back, so
				// there is nothing metered to go by either). What is known is the route's background: a session that
				// starts where it is black starts in a tunnel, and the engine opens for it at once - the law's dark
				// end then, not the daylight start value, which showed signs and signals some nine stops too bright
				// for those frames (the review of 2026-12-02).
				const bool bStartsDark = bBlackSkyCut && RouteSkyLum >= 0.f && RouteSkyLum < BlackSkyLum;
				ExposureStops = (bStartsDark && ExposureCurve.Num() > 0) ? ExposureCurve[0].Y : DayStops;
			}
		}
		else
		{
			// The exposure worked out here (stage 2 before the engine's own, 2026-11-30: -BlEngineAe=0, -BlAe=0, or the
			// bve look with -BlMeter=1 / -BlDayGain= above 1). (Only here: the engine's own exposure does not use it.)
			float Want = -FMath::Log2(FMath::Max(DayGainNow, 1.f));  // not metered: the fixed exposure for this hour's daylight
			if (bMetered && bMeterValid)
			{
				Want = CurveStops(MeterEV);
			}
			// opens slowly on the way into the dark and closes fast on the way out, like the eye
			const float Seconds = FMath::Max(Want > ExposureStops ? OpenSeconds : CloseSeconds, 0.01f);
			ExposureStops += (Want - ExposureStops) * (1.f - FMath::Exp(-DeltaSeconds / Seconds));
		}
		InvExposure = FMath::Pow(2.f, -ExposureStops) * Units;
		// how dark the place is, by how far the camera has opened: 0 at the daylight exposure, 1 from
		// well before the tunnel's on (the head light, the weather)
		Darkness = DayStops < -0.5f ? FMath::SmoothStep(0.2f, 0.7f, (ExposureStops - DayStops) / -DayStops) : FMath::FInterpTo(Darkness, Target, DeltaSeconds, Rate);
	}
	else
	{
		Darkness = FMath::FInterpTo(Darkness, Target, DeltaSeconds, Rate);
		InvExposure = Units;
	}
	if (LookParams && FMath::Abs(InvExposure - AppliedInvExposure) > 0.002f * InvExposure)
	{
		AppliedInvExposure = InvExposure;
		if (UMaterialParameterCollectionInstance* Params = GetWorld()->GetParameterCollectionInstance(LookParams))
		{
			Params->SetScalarParameterValue(TEXT("InvExposure"), InvExposure);
		}
	}
	{
		// the route's background black or nearly so (bBlackSkyCut, BveSceneActor.h): a dark grey counts
		// too (the user, 2026-12-01); BlackSkyLum 0.02 in linear light is about sRGB 39 of 255
		const bool bBackgroundBlack = bBlackSkyCut && RouteSkyLum >= 0.f && RouteSkyLum < BlackSkyLum;
		// The fog black (docs/LIGHTING_REDESIGN.md 4.3): the other way authors mark a tunnel - the game's fog is not
		// shadowed either, so they turn it black where no daylight is (black fog, while the background stays the
		// sky). The same gate, so that gaps in such a tunnel's model let no sun in. Only while the sun is what
		// lights the scene: from the end of dusk on the moon is up (ApplyFrame, -4 degrees), and a night route may
		// have dark fog outdoors.
		const bool bFogOn = FogKey[0] > 0.f && (((FogKey[6] == 1.f || FogKey[6] == 2.f) && FogKey[7] > 0.f) || (FogKey[2] > FogKey[1] && FogKey[2] > 1.f));
		const FLinearColor FogLin = GammaToLinear(FogKey + 3, 1.f);
		if (SkyCut == 0.f || bSnapSkyCut)
		{
			bRouteDayHeld = LightLevel > 0.25f;  // (held while the gate is shut: BveSceneActor.h)
			// The route's light the fog is measured against, held the same way: a route that dims its light inside a
			// fog-marked tunnel would otherwise lower the limit under the fog and let the daylight back in there (the
			// review of this rule, 2026-12-04). A start or a jump takes the new place's light.
			RouteLightHeld = RouteLightLevel;
		}
		const bool bDay = bSunByTimeNow ? SunElevationNow > -4.f : bRouteDayHeld;
		// "Black" is measured against the route's own light, by the fog's brightest channel: a tunnel mark has no
		// light in any channel, while an evening route's fog has the colour of its evening light (a dim orange fog set
		// to the route's dusk light has a luminance close to black and would shut the gate for the whole run). Under the
		// full light of a day route the limit is BlackFogLum as before, so black and dark grey tunnel fogs still shut it. A
		// route whose own light is dark all the time (a night route run at a day hour) gives no fog sign; its
		// background still can. (LightLevel is not used: it falls with the sun by time of day and would open the
		// gate in tunnels at dusk.)
		const float FogPeak = FMath::Max3(FogLin.R, FogLin.G, FogLin.B);
		const bool bRouteDayLight = RouteLightHeld > 0.25f;
		const bool bFogBlack = bBlackFogCut && bFogOn && bDay && bRouteDayLight && FogPeak < BlackFogLum * RouteLightHeld;
		const float Goal = (bBackgroundBlack || bFogBlack) ? 1.f : 0.f;
		const int32 Reason = bBackgroundBlack ? 1 : bFogBlack ? 2 : 0;
		if (Reason != 0)
		{
			SkyCutReason = Reason;
		}
		// A second on the way in at first, three on the way out (2026-12-02, the user: leaving a tunnel the sky
		// changed at once although the cut took a second). The cut was linear in light: with the camera 8 - 10
		// stops open for the tunnel, the first frames of the way back (1 % of the sun) already showed a white
		// sky, long before the exposure (CloseSeconds) could follow. So SkyCut stays the timer and the light
		// follows it in stops (SkyFade): 12 stops eased over the time, which the exposure can keep up with.
		if (bSnapSkyCut)
		{
			// a jump: out of a tunnel into daylight the sun would otherwise take its three seconds to come back
			bSnapSkyCut = false;
			SkyCut = Goal;
		}
		// (Three seconds on the way in as well since 2026-12-02: in one second the 12 stops outran the camera, which
		// opens at about 4 stops a second, and the picture was black for a second and a half behind every portal.)
		SkyCut = FMath::FInterpConstantTo(SkyCut, Goal, DeltaSeconds, 1.f / 3.f);
		SkyFade = SkyCut >= 1.f ? 0.f : FMath::Pow(2.f, -12.f * FMath::SmoothStep(0.f, 1.f, SkyCut));
		{
			// the lights follow it in the real look and by day only (BveSceneActor.h LightFade); around the end of
			// dusk the two meet over a few degrees of the sun's height, so that nothing steps
			const float DayShare = !bRealLook ? 0.f : bSunByTimeNow ? FMath::SmoothStep(-6.f, -2.f, SunElevationNow) : (bRouteDayHeld ? 1.f : 0.f);
			LightFade = FMath::Lerp(1.f, SkyFade, DayShare);
		}
		if ((SkyCut == 0.f || SkyCut == 1.f) && SkyCut != SkyCutLogged)
		{
			if (SkyCutLogged >= 0.f || SkyCut > 0.f)
			{
				UE_LOG(LogBve, Display, TEXT("route's %s %s: daylight gate %s (the lights keep %.0f %%)"), SkyCutReason == 2 ? TEXT("fog") : TEXT("background"),
					SkyCut > 0.f ? TEXT("black") : TEXT("not black"), SkyCut > 0.f ? TEXT("shut") : TEXT("open again"), 100.f * LightFade);
			}
			SkyCutLogged = SkyCut;
		}
	}
	ApplyGatedLights();
	// ---- The light follows the enclosure (bLightFollowsEnclosure: the bve look, or -BlLightSwitch=1 in the real look).
	// LightEnclosed is 0 otherwise: the sky light and the sun's bounce below are then the same everywhere (both are
	// still set here in both looks; the sky light also carries the daylight gate's fade), and the fill sun exists
	// only with the bve look's shares or -BlFillOut= (SetupEnvironment).
	// how far the light itself follows the tunnel test (0 in the real look: the same light everywhere)
	const float LightEnclosed = bLightFollowsEnclosure ? Enclosed : 0.f;
	if (SkyLightComp)
	{
		// The light of the sky is strong outdoors (it makes shade as bright as it should be), but a
		// little of it gets into tunnels and underground stations, and what was a little at 0.55 was
		// plainly too much at 1.5: stations came out brighter than in the game.
		// Where the place is enclosed it goes back to the 0.55 it had.
		const float Want = SkyColorGain * SkyOutside * FMath::Lerp(1.f, FMath::Min(1.f, SkyInside / FMath::Max(SkyOutside, 0.01f)), LightEnclosed) * (bSkyLightFade ? LightFade : 1.f);
		// (in steps of 2 % of itself: a fixed step of 0.01 would leave out the dark end of the fade, which is
		// what the camera sees while it is still open for the tunnel)
		if (FMath::Abs(Want - AppliedSkyIntensity) > 0.02f * FMath::Max(Want, AppliedSkyIntensity) || (Want == 0.f && AppliedSkyIntensity != 0.f))
		{
			AppliedSkyIntensity = Want;
			SkyLightComp->SetIntensity(Want);
		}
	}
	if (Sun)
	{
		// The same for the sun's bounced light: underground, light that has bounced off sunlit ground
		// above gets in through ceilings that have one side only, and twelve times that made stations
		// brighter than in the game. Enclosed places get the plain strength. (In steps: every
		// change makes the engine set the light up again.)
		const float Want = FMath::RoundToFloat(FMath::Lerp(SunBounce, FMath::Min(SunBounce, 1.f), LightEnclosed) * 4.f) / 4.f;
		if (FMath::Abs(Want - AppliedSunBounce) > 0.2f)
		{
			AppliedSunBounce = Want;
			Sun->GetLightComponent()->SetIndirectLightingIntensity(Want);
		}
	}
	if (FillSun)
	{
		const float AheadGoal = FMath::SmoothStep(0.35f, 0.75f, AheadSlow);
		EnclosedAhead = FMath::FInterpTo(EnclosedAhead, AheadGoal, DeltaSeconds, 2.0f);
		FillSun->GetLightComponent()->SetIntensity(SunLuxNow * FMath::Lerp(FillOutside, FMath::Max(FillInside, FillOutside), bLightFollowsEnclosure ? FMath::Max(Enclosed, EnclosedAhead) : 0.f));
	}

	FPostProcessSettings& PP = Camera->GetCameraComponent()->PostProcessSettings;
	float WindowStops = 0.f;  // what the bve look's window opens by (gen 1 below; for FogExposure)
	if (bEngineAe && bMetered && bEngineCurveDirty)
	{
		BuildEngineExposure(PP);
	}
	if (bOwnExposure)
	{
		// The engine's metering stays on (it is what MeterEV reads) and its exposure is pinned (min = max):
		// the whole exposure goes in as the engine's own exposure value, the bias stays 0. Then what the
		// engine takes for middle grey (its local exposure, BvePost.cpp) is what this exposure makes middle
		// grey. (Until 2026-12-01 the bias carried the 5 stops of DayGain, and BvePost handed it over.)
		// In the real look the bias is the look's compensation (-BlExposureComp), as with the engine's own
		// exposure, so that it works with -BlEngineAe=0 too; ExposureStops leaves it out here as well.
		if (!(bEngineAe && bMetered))
		{
			const float EV = ExposureEV100();
			PP.AutoExposureMinBrightness = EV;
			PP.AutoExposureMaxBrightness = EV;
			PP.AutoExposureBias = bRealLook ? ExposureComp : 0.f;
			if (AeMode == 0)
			{
				// -BlAe=0 is the engine's manual exposure: it takes no notice of min and max (its value is EV100 0,
				// which is what AeFixEV stands for), so the whole exposure has to be in the bias. Without this the
				// real look came out some fifteen stops too bright by day (the review of 2026-12-02).
				PP.AutoExposureBias += -(ExposureEVBase - ExposureStops + UnitStops);
			}
		}
	}
	else
	{
		// ---- gen 1, the bve look's window (DayGain 1, not metered; -BlDayGain= above 1 or -BlMeter=1 take the branch above).
		// Daylight: a fixed exposure. In a tunnel the camera meters the picture (the engine's automatic
		// exposure) inside a window around the tunnel's fixed exposure, so that tunnels come out about
		// equally bright on every route - dark walls or white ones, with lamps or without (2026-11-29).
		// AeShift moves the window and the compensation against each other: the exposure in the middle
		// of the window stays -ExposureEVBase + AdaptEV, and AeShift says which picture lands there.
		// How far it may close (AeDown) decides how bright a lamp-lit station is: with the lamps of the
		// route as lights, 1.3 brings stations to about the brightness the game shows, and the tunnels
		// beside them stay about as dark as in the game.
		const float NightBias = NightEV * Night * (1.f - Enclosed);
		if (AeMode > 0)
		{
			const float Centre = AeFixEV + UnitStops - AeShift * Enclosed;
			PP.AutoExposureMinBrightness = Centre - AeUp * Enclosed;
			PP.AutoExposureMaxBrightness = Centre + AeDown * Enclosed;
			PP.AutoExposureBias = -ExposureEVBase + (AdaptEV - AeShift) * Enclosed + NightBias;
		}
		else
		{
			PP.AutoExposureBias = -ExposureEVBase + AdaptEV * Enclosed + NightBias;
		}
		WindowStops = AdaptEV * Enclosed + NightBias;
	}
	{
		// Scene colour times FogExposure is what goes into the tone curve (the fog's and the dome's colour conversion,
		// UpdateFogMaterial): the scale the engine's exposure put on the picture, as read back - whatever the mode.
		// The look's compensation (-BlExposureComp) is taken out of it: like the grade it is a style over the whole
		// picture, and the fog moves with it. Before the first read-back: the same from the scene actor's own values -
		// the engine's exposure value for these stops is AeFixEV + ExposureEVBase + UnitStops - stops (ExposureEV100),
		// its scale 1 / (LuminanceMax x 2^value). (Until 2026-12-05 this was 2^(stops - ExposureEVBase) / Units alone:
		// without AeFixEV, so everything converted came out 2^0.12 = 1.09 times too bright in x.)
		const float Stops = bOwnExposure ? ExposureStops : WindowStops;
		const float Mirror = FMath::Pow(2.f, -AeFixEV - ExposureEVBase + Stops) / Units / EngineLuminanceMax();
		const float Style = (bOwnExposure && bRealLook) ? ExposureComp : 0.f;
		FogExposure = Readback.ExposureScale > 1.0e-30f ? Readback.ExposureScale * FMath::Pow(2.f, -Style) : Mirror;
	}
	// The head light by day: of the HeadDayEV stops between daylight and the dark, the scale of
	// daylight already makes up log2(DayGain); the rest is still taken off the lamp.
	const float HeadDayStops = FMath::Max(HeadDayEV + DayStops, 0.f);
	if (Headlight)
	{
		// The lamp itself always has the same strength. What differs is how bright everything else
		// is: daylight is many thousand times brighter than a tunnel, and a camera exposes for it,
		// so the lamp does not show by day. The range of brightness is compressed here (daylight is
		// only a few times brighter than a tunnel in scene values), so that difference in exposure -
		// HeadDayEV stops - is applied to the lamp instead: full strength in the dark, as good as
		// nothing in daylight, where it also casts no shadows (they moved with the train).
		ApplyHeadlightBeam();
		const FHeadlightBeam& Beam = HeadlightState == blf::HEADLIGHT_HIGH ? HighBeam : LowBeam;
		const float Cd = HeadlightState == blf::HEADLIGHT_OFF ? 0.f : Beam.Candela * FMath::Pow(2.f, -HeadDayStops * (1.f - Darkness));
		Headlight->SetIntensity(Cd * Units * HeadLampShare);
		if (HeadlightRight)
		{
			HeadlightRight->SetIntensity(Cd * Units * HeadLampShare);
		}
		if (HeadSpill)
		{
			// the stray light belongs to the lamp, not to the beam: the low beam's share for both
			HeadSpill->SetIntensity(HeadlightState == blf::HEADLIGHT_OFF ? 0.f : Units * HeadSpillShare * LowBeam.Candela * FMath::Pow(2.f, -HeadDayStops * (1.f - Darkness)));
		}
	}
	UpdateFogMaterial();
}

// Cone and aim of the head light for the state the player chose in BVE; only when it changes.
void ABveSceneActor::ApplyHeadlightBeam()
{
	const bool bOn = HeadlightState != blf::HEADLIGHT_OFF && Darkness > 0.03f;  // by day: not even drawn
	const int32 Key = (int32)HeadlightState + (bOn ? 16 : 0);
	if (!Headlight || AppliedHeadlight == Key)
	{
		return;
	}
	const bool bStateChanged = (AppliedHeadlight & 15) != (int32)HeadlightState;
	AppliedHeadlight = Key;
	Headlight->SetVisibility(bOn);  // off: no light and no shadow maps
	if (HeadlightRight)
	{
		HeadlightRight->SetVisibility(bOn);
	}
	if (HeadSpill)
	{
		HeadSpill->SetVisibility(bOn);
	}
	if (bOn)
	{
		const FHeadlightBeam& Beam = HeadlightState == blf::HEADLIGHT_HIGH ? HighBeam : LowBeam;
		Headlight->SetRelativeRotation(FRotator(Beam.PitchDeg, HeadlightRight ? -Beam.ToeDeg : 0.f, 0.f));
		Headlight->SetInnerConeAngle(Beam.InnerDeg);
		Headlight->SetOuterConeAngle(Beam.OuterDeg);
		if (HeadlightRight)
		{
			HeadlightRight->SetRelativeRotation(FRotator(Beam.PitchDeg, Beam.ToeDeg, 0.f));
			HeadlightRight->SetInnerConeAngle(Beam.InnerDeg);
			HeadlightRight->SetOuterConeAngle(Beam.OuterDeg);
		}
	}
	if (bStateChanged)
	{
		UE_LOG(LogBve, Log, TEXT("head light: %s"), HeadlightState == blf::HEADLIGHT_OFF ? TEXT("off") : HeadlightState == blf::HEADLIGHT_HIGH ? TEXT("high beam") : TEXT("low beam"));
	}
}
