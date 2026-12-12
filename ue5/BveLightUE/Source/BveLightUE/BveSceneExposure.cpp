// The scene actor's exposure law (BveSceneActor.h ExposureCurve, docs/LIGHTING_REDESIGN.md 4.5): the curve from the
// metered brightness to the exposure, and the engine's own automatic exposure set up to follow it.
#include "BveSceneActor.h"
#include "BveSceneActorPrivate.h"

#include "Curves/CurveFloat.h"
#include "Engine/Scene.h"

// The exposure for a metered brightness: straight lines between the nodes, level beyond the ends.
float ABveSceneActor::CurveStops(float Meter) const
{
	const int32 N = ExposureCurve.Num();
	if (N == 0)
	{
		return 0.f;
	}
	if (Meter <= ExposureCurve[0].X)
	{
		return ExposureCurve[0].Y;
	}
	for (int32 I = 1; I < N; ++I)
	{
		if (Meter <= ExposureCurve[I].X)
		{
			const FVector2f& A = ExposureCurve[I - 1];
			const FVector2f& B = ExposureCurve[I];
			return FMath::Lerp(A.Y, B.Y, (Meter - A.X) / FMath::Max(B.X - A.X, 1.0e-3f));
		}
	}
	return ExposureCurve[N - 1].Y;
}

// The exposure curve for this DayGain (ExposureCurve): the nodes below, or -BlCurve= as given.
void ABveSceneActor::BuildExposureCurve()
{
	const float DayStops = -FMath::Log2(DayGain);
	// What the meter reads (log2 of the average scene luminance around the line ahead) and the
	// exposure that goes with it. Typical readings with DayGain 32: open daylight about 4.5, under a
	// station roof or a truss 0.3 to 1.0, dusk about -0.4, a tunnel or an underground station about
	// -7, a night with lamps about -5.5.
	//  - from 3 up: the fixed daylight exposure. Nothing that happens in daylight moves it (a
	//    roof passing overhead, a dark train ahead).
	//  - 1.0 and 0.3: under a roof the camera opens by 0.9 and 1.4 stops, so that a roofed platform
	//    keeps about the brightness the game shows (with a fixed exposure it came out much darker).
	//  - -3.5 (a brightly lit station, estimated) and -6.5 (a tunnel): the dark, 0.7 stops more
	//    open than daylight had in the compressed range for a tunnel and 1.3 less for a bright
	//    station - what the tunnel metering of before came to.
	// No part is steeper than 0.8 stops a stop: surfaces drawn "as they are" get brighter in the
	// scene as the camera closes, and with a slope of 1 a picture full of them would run away.
	// The daylight nodes move with DayGain. Checked at 256: daylight meters 3 stops higher
	// and gets the same relative opening as before; tunnels and
	// stations meter as at 32 (within 0.1 stop), so the dark nodes stay. The slope between -3.5 and the
	// roof node is 0.81 at 256.
	// Darker than a tunnel with the game's ambient floor (-BlFloor= below 1): the camera opens further, by
	// 0.4 stops a stop, down to -11.
	const float L = -DayStops - 5.f;
	ExposureCurve = {FVector2f(-11.f, 2.3f), FVector2f(-6.5f, 0.5f), FVector2f(-3.5f, -1.3f), FVector2f(0.3f + L, DayStops + 1.2f), FVector2f(1.0f + L, DayStops + 0.75f), FVector2f(3.0f + L, DayStops)};
	if (ExpK > 0.f)
	{
		// one line (docs/LIGHTING_REDESIGN.md 4.5): daylight's fixed exposure from the knee up; below it the camera
		// opens ExpK stops for every stop the scene is darker, up to ExpMax
		// (ExpKnee is given for DayGain 256: daylight meters as many stops lower as the gain is smaller)
		const float K = FMath::Clamp(ExpK, 0.05f, 0.8f), Max = FMath::Max(ExpMax, DayStops + 0.1f), Knee = ExpKnee - DayStops - 8.f;
		ExposureCurve = {FVector2f(Knee - (Max - DayStops) / K, Max), FVector2f(Knee, DayStops)};
	}
	// Rising in the meter, as CurveStops and the engine's curve need: with a small DayGain (2 or less) the
	// daylight nodes move below the dark ones. (At the usual gains they are in order already and stay as they are.)
	ExposureCurve.StableSort([](const FVector2f& A, const FVector2f& B) { return A.X < B.X; });
	for (int32 I = ExposureCurve.Num() - 1; I > 0; --I)
	{
		if (ExposureCurve[I].X <= ExposureCurve[I - 1].X)
		{
			ExposureCurve.RemoveAt(I);
		}
	}
	// ... and never opening further for a brighter scene: a node that lies above the one before it is left out
	for (int32 I = 1; I < ExposureCurve.Num();)
	{
		if (ExposureCurve[I].Y > ExposureCurve[I - 1].Y)
		{
			ExposureCurve.RemoveAt(I);
		}
		else
		{
			++I;
		}
	}
	FString Curve;
	if (FParse::Value(FCommandLine::Get(), TEXT("-BlCurve="), Curve, false))
	{
		TArray<FString> Nodes;
		Curve.ParseIntoArray(Nodes, TEXT(";"));
		TArray<FVector2f> Parsed;
		for (const FString& N : Nodes)
		{
			FString X, Y;
			if (N.Split(TEXT(":"), &X, &Y))
			{
				Parsed.Add(FVector2f(FCString::Atof(*X), FCString::Atof(*Y)));
			}
		}
		if (Parsed.Num() >= 2)
		{
			Parsed.Sort([](const FVector2f& A, const FVector2f& B) { return A.X < B.X; });
			ExposureCurve = MoveTemp(Parsed);
		}
	}
	FString CurveText;
	for (const FVector2f& N : ExposureCurve)
	{
		CurveText += FString::Printf(TEXT(" %.2f:%.2f"), N.X, N.Y);
	}
	UE_LOG(LogBve, Display, TEXT("range: day gain %.0f, units %.0f, exposure %s, curve%s"), DayGain, Units, bMetered ? TEXT("metered") : TEXT("as before"), *CurveText);
	bEngineCurveDirty = true;
}

// The engine's automatic exposure, set up to do what ExposureCurve says (docs/LIGHTING_REDESIGN.md 4.5). The
// engine's rule: exposure value = the scene's (EVx, clamped to min .. max) - bias - curve(EVx), where EVx is
// log2(average luminance / (LuminanceMax x 0.18)) and the scale on the picture is 1 / (LuminanceMax x 2^value). Beyond its first
// and last node the law holds the exposure still: those are the engine's min and max. In between the curve
// holds EVx minus the value wanted there (the engine reads it from a table of samples; where the law has no
// slope left the two terms would have to cancel exactly, which a table does not do - a quarter of a stop was
// off when min and max were left wide open, 2026-12-02). The engine follows at its own pace: speed up =
// towards a brighter scene (closing), speed down = opening, in stops a second - a straight line while far
// from the goal, eased in the last 1.5 stops.
// What the engine's local exposure takes for middle grey moves with the curve (a scene the law leaves darker
// has its middle lower): the engine's own way. With the exposure pinned (before) its middle was fixed, and the
// shadow side of local exposure brightened every dark scene by a fifth of its stops below grey; the law's
// numbers (ExpK, ExpKnee, ExpMax) are fitted for the engine's way.
void ABveSceneActor::BuildEngineExposure(FPostProcessSettings& PP)
{
	bEngineCurveDirty = false;
	const float XOfMeter = UnitStops - FMath::Log2(EngineLuminanceMax() * 0.18f);  // MeterEV + this = EVx
	const float ValueAtStops0 = AeFixEV + ExposureEVBase + UnitStops;    // exposure value = this - ExposureStops
	const int32 N = ExposureCurve.Num();
	bool bFlat = N < 2;
	if (!bFlat)
	{
		bFlat = true;
		for (int32 I = 1; I < N; ++I)
		{
			bFlat = bFlat && FMath::Abs(ExposureCurve[I].Y - ExposureCurve[0].Y) < 1.0e-3f;
		}
	}
	PP.bOverride_AutoExposureBias = true;
	PP.AutoExposureBias = ExposureComp;
	PP.bOverride_AutoExposureMinBrightness = true;
	PP.bOverride_AutoExposureMaxBrightness = true;
	PP.bOverride_AutoExposureBiasCurve = true;
	if (bFlat)
	{
		// one exposure for everything (a test curve): pinned, no curve
		const float Value = ValueAtStops0 - (N > 0 ? ExposureCurve[0].Y : 0.f);
		PP.AutoExposureMinBrightness = PP.AutoExposureMaxBrightness = Value;
		PP.AutoExposureBiasCurve = nullptr;
		ExposureBiasCurve = nullptr;
	}
	else
	{
		// (a new object each time: the engine bakes the curve into a table and need not notice a change inside it)
		ExposureBiasCurve = NewObject<UCurveFloat>(this);
		FRichCurve& Curve = ExposureBiasCurve->FloatCurve;
		for (const FVector2f& Node : ExposureCurve)
		{
			const float X = Node.X + XOfMeter;
			const FKeyHandle Key = Curve.AddKey(X, X - (ValueAtStops0 - Node.Y));
			Curve.SetKeyInterpMode(Key, RCIM_Linear);
		}
		PP.AutoExposureBiasCurve = ExposureBiasCurve;
		PP.AutoExposureMinBrightness = ExposureCurve[0].X + XOfMeter;
		PP.AutoExposureMaxBrightness = ExposureCurve[N - 1].X + XOfMeter;
		// a finer table than the engine's 64 samples over 30 stops (the law has corners)
		if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(TEXT("r.EyeAdaptation.ExposureCompensationCurveLUT.NumSamples")))
		{
			if (Var->GetInt() < 256)
			{
				Var->Set(256, ECVF_SetByCode);
			}
		}
		// (and reach from -10 to 20 by default: wider where the law's ends lie outside, as with very large light units)
		if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(TEXT("r.EyeAdaptation.ExposureCompensationCurveLUT.MinX")))
		{
			if (PP.AutoExposureMinBrightness - 1.f < Var->GetFloat())
			{
				Var->Set(PP.AutoExposureMinBrightness - 1.f, ECVF_SetByCode);
			}
		}
		if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(TEXT("r.EyeAdaptation.ExposureCompensationCurveLUT.MaxX")))
		{
			if (PP.AutoExposureMaxBrightness + 1.f > Var->GetFloat())
			{
				Var->Set(PP.AutoExposureMaxBrightness + 1.f, ECVF_SetByCode);
			}
		}
	}
	// the time constants of before (OpenSeconds, CloseSeconds) as the engine's speeds: 1 / (seconds x ln 2)
	const float Close = AeCloseSpeed > 0.f ? AeCloseSpeed : 1.f / (FMath::Max(CloseSeconds, 0.01f) * 0.6931f);
	// (Opening: the engine moves at a fixed speed while it is far from its goal, where the scene actor's own exposure
	// went by a time constant - 1 / (seconds x ln 2) is the same speed only near the goal, and the 8 stops of a
	// tunnel took four seconds, with a black picture behind the portal (2026-12-02, the user). The 8 stops in
	// three time constants instead: 3.8 stops a second with OpenSeconds 0.7.)
	const float Open = AeOpenSpeed > 0.f ? AeOpenSpeed : 8.f / (3.f * FMath::Max(OpenSeconds, 0.01f));
	PP.bOverride_AutoExposureSpeedUp = true;
	PP.AutoExposureSpeedUp = Close;
	PP.bOverride_AutoExposureSpeedDown = true;
	PP.AutoExposureSpeedDown = Open;
	UE_LOG(LogBve, Display, TEXT("exposure: the engine's own (%s metering), %s, min %.2f max %.2f, closing %.1f and opening %.1f stops a second, compensation %.2f"),
		AeMode == 2 ? TEXT("histogram") : TEXT("basic"), bFlat ? TEXT("pinned") : *FString::Printf(TEXT("%d curve keys"), N),
		PP.AutoExposureMinBrightness, PP.AutoExposureMaxBrightness, Close, Open, ExposureComp);
}

// The engine's exposure value (EV100, the project extends the luminance range) for ExposureStops: the
// fixed exposure of the compressed range (AeFixEV with the bias -ExposureEVBase) opened by
// ExposureStops. A higher value is a darker picture, so a bias b is the same as the value minus b.
float ABveSceneActor::ExposureEV100() const
{
	return AeFixEV + ExposureEVBase - ExposureStops + UnitStops;
}
