// The scene actor's lights of the route (BveSceneActor.h, docs/LIGHTS.md): the sky light's colour against the
// route's dome, the pools of lamp components handed to the nearest lamps every frame, and the plugs at the two
// ends of what the game draws.
#include "BveSceneActor.h"
#include "BveSceneActorPrivate.h"

#include "BveFeatures.h"

#include "Components/PointLightComponent.h"
#include "Components/RectLightComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/StaticMeshComponent.h"

// The route's own lights (station lamps, street lights: structures a rule names as light sources).
// In daylight a lamp is as good as invisible; with the compressed range of brightness used here it
// is dimmed instead, like the head light.
// The sky light takes the colour of the route's sky dome, a blue one by day. The game itself lights
// the shade with its colourless ambient light, and against that a blue shade stands out: shadows on
// pale paint looked like blue bands, sunlit ballast pale and cold (2026-11-29). The light of the sky
// is therefore tinted against the dome's average colour (SkyNeutral says how strongly).
void ABveSceneActor::UpdateSkyLightColor()
{
	if (!SkyLightComp || SkyMeanSum.A <= 0.f)
	{
		return;
	}
	const FLinearColor Avg(SkyMeanSum.R / SkyMeanSum.A, SkyMeanSum.G / SkyMeanSum.A, SkyMeanSum.B / SkyMeanSum.A);
	const float Lum = 0.3f * Avg.R + 0.59f * Avg.G + 0.11f * Avg.B;
	if (Lum < 1.0e-4f)
	{
		return;
	}
	// The light the capture collects is much bluer than the dome's average (the zenith counts most,
	// the pale haze at the horizon hardly): cancelling the average once changed little (shade on
	// pale paint stayed visibly blue). SkyNeutral is
	// the power the correction is raised to; the brightness stays.
	auto Against = [&](float C) { return FMath::Pow(FMath::Clamp(Lum / FMath::Max(C, 1.0e-4f), 0.25f, 4.f), SkyNeutral); };
	FLinearColor Tint(Against(Avg.R), Against(Avg.G), Against(Avg.B));
	const float TintLum = 0.3f * Tint.R + 0.59f * Tint.G + 0.11f * Tint.B;
	Tint = FLinearColor(Tint.R / TintLum, Tint.G / TintLum, Tint.B / TintLum);
	// The sky light keeps its colour as an 8-bit colour (SetLightColor clips at 1): the largest channel
	// goes to 1 and the rest of the tint into the intensity (SkyColorGain, applied in ApplyDarkness).
	// Before (2026-11-30 review) a tint of (1.45, 0.85, 0.56) arrived as (1, 0.85, 0.56): 13 % less
	// sky light in the shade and only two thirds of the correction of the blue.
	const float Peak = FMath::Max3(Tint.R, Tint.G, Tint.B);
	SkyLightComp->SetLightColor(FLinearColor(Tint.R / Peak, Tint.G / Peak, Tint.B / Peak));
	SkyColorGain = Peak;
	AppliedSkyIntensity = -1.f;
	UE_LOG(LogBve, Display, TEXT("sky light: dome average %.3f %.3f %.3f, tint %.2f %.2f %.2f"), Avg.R, Avg.G, Avg.B, Tint.R, Tint.G, Tint.B);
}

ULocalLightComponent* ABveSceneActor::RouteLight(int32 Pool, int32 Index) const
{
	return Pool == 0 ? static_cast<ULocalLightComponent*>(RoutePoints[Index].Get())
	     : Pool == 1 ? static_cast<ULocalLightComponent*>(RouteSpots[Index].Get())
	                 : static_cast<ULocalLightComponent*>(RouteRects[Index].Get());
}

void ABveSceneActor::PlaceRouteLights(const blf::Light* Lights, uint32 Count)
{
	if (RouteLightGain <= 0.f || !bEnvironmentReady)
	{
		Count = 0;
	}
	Count = FMath::Min<uint32>(Count, blf::kMaxLights);
	++RouteLightFrame;
	// With daylight at its own scale (stage 2) a lamp keeps its strength: by day it adds a
	// thirtieth of what the sun does, which shows under a roof and nowhere else - as it is.
	const float Dim = DayGain > 1.f ? 1.f : FMath::Lerp(0.04f, 1.f, Darkness);
	const float Scale = RouteLightGain * Dim;
	// Shadows of the lamps (2026-12-01, the user): only where the lamps are what lights the scene - the
	// route's background turned black (SkyCut) or the sun set - and only for the lamps near the train,
	// LampShadowAheadM in front of the cab and LampShadowBehindM behind it, as the camera looks. All of
	// them with shadows cost too much at a station with many lamps. -BlLampShadows=0: off.
	// (by what is left of the daylight, SkyFade: since the fade runs in stops, half-way of SkyCut is 1/64 of
	// the sun already; under a quarter of it the lamps are what one sees)
	// (LightFade, not the gate itself: where the gate leaves the lights on - the bve look - the sun is still what lights the place)
	const bool bShadowTime = bLampShadows && (LightFade < 0.25f || (bSunByTimeNow && SunElevationNow < 0.f));
	const FVector ShadowFrom = CameraToWorldMatrix.GetOrigin();
	FVector ShadowAlong = CameraToWorldMatrix.GetUnitAxis(EAxis::X);
	ShadowAlong.Z = 0.0;
	ShadowAlong = ShadowAlong.GetSafeNormal(1.0e-4, FVector::ForwardVector);
	int32 Shown = 0, Shadowed = 0;
	for (uint32 I = 0; I < Count; ++I)
	{
		const blf::Light& L = Lights[I];
		const bool bRect = (L.flags & blf::LIGHT_RECT) != 0, bSpot = !bRect && (L.flags & blf::LIGHT_SPOT) != 0, bSignal = (L.flags & blf::LIGHT_SIGNAL) != 0;
		const int32 Pool = bRect ? 2 : bSpot ? 1 : 0;
		// a lamp is known by where it is (to 5 cm) and what kind it is
		const FVector Pos(ToUnrealPosition(L.pos));
		uint64 Key = (uint64)(int64)FMath::RoundToInt64(Pos.X / 5.0) * 73856093ull ^ (uint64)(int64)FMath::RoundToInt64(Pos.Y / 5.0) * 19349663ull ^
		             (uint64)(int64)FMath::RoundToInt64(Pos.Z / 5.0) * 83492791ull ^ ((uint64)L.flags << 56);
		Key = Key ? Key : 1;
		TArray<FRouteSlot>& Slots = RouteSlots[Pool];
		int32 Index = INDEX_NONE;
		bool bNew = false;
		if (const int32* Known = RouteSlotOf[Pool].Find(Key))
		{
			Index = *Known;
			if (Slots[Index].SeenFrame == RouteLightFrame)
			{
				continue;  // the same lamp twice in one frame (a structure drawn twice)
			}
		}
		else
		{
			bNew = true;
			for (int32 K = 0; K < Slots.Num(); ++K)
			{
				if (Slots[K].Key == 0)
				{
					Index = K;
					break;
				}
			}
			if (Index == INDEX_NONE)
			{
				ULocalLightComponent* N = Pool == 2 ? static_cast<ULocalLightComponent*>(NewObject<URectLightComponent>(this))
				                        : Pool == 1 ? static_cast<ULocalLightComponent*>(NewObject<USpotLightComponent>(this))
				                                    : static_cast<ULocalLightComponent*>(NewObject<UPointLightComponent>(this));
				N->SetMobility(EComponentMobility::Movable);
				N->SetupAttachment(RootComponent);
				N->SetIntensityUnits(ELightUnits::Candelas);
				N->SetCastShadows(false);
				N->SetVisibility(false);
				N->RegisterComponent();
				if (Pool == 2)
				{
					RouteRects.Add(CastChecked<URectLightComponent>(N));
				}
				else if (Pool == 1)
				{
					RouteSpots.Add(CastChecked<USpotLightComponent>(N));
				}
				else
				{
					RoutePoints.Add(CastChecked<UPointLightComponent>(N));
				}
				Index = Slots.AddDefaulted();
			}
			Slots[Index].Key = Key;
			Slots[Index].Intensity = -1.f;
			RouteSlotOf[Pool].Add(Key, Index);
		}
		FRouteSlot& Slot = Slots[Index];
		Slot.SeenFrame = RouteLightFrame;
		ULocalLightComponent* C = RouteLight(Pool, Index);
		// what the lamp looks like: when that changes at the same place (a lens of another colour, a
		// light standing for several lamps whose cell changed size), it is set up again
		const uint32 Look = HashCombineFast(HashCombineFast(GetTypeHash(FVector3f(L.color[0], L.color[1], L.color[2])), GetTypeHash(L.radius)),
			HashCombineFast(GetTypeHash(L.coneDeg), HashCombineFast(GetTypeHash(L.length), HashCombineFast(GetTypeHash(L.width), GetTypeHash(FVector3f(L.dir[0], L.dir[1], L.dir[2]))))));
		if (bNew || Slot.Look != Look)
		{
			Slot.Look = Look;
			// everything that does not change while the lamp stays
			FRotator Rot = FRotator::ZeroRotator;
			const FVector Dir = FVector(ToUnrealVector(L.dir)).GetSafeNormal();
			if (bRect)
			{
				const FVector Axis = FVector(ToUnrealVector(L.axis)).GetSafeNormal();
				Rot = (Dir.IsNearlyZero() || Axis.IsNearlyZero()) ? FRotator(-90.f, 0.f, 0.f) : FRotationMatrix::MakeFromXY(Dir, Axis).Rotator();
				URectLightComponent* R = CastChecked<URectLightComponent>(C);
				// a lamp with a shape: shines to one side, as long and wide as the fixture
				// A lamp painted into a texture is as narrow as its picture, and right in front of it such a
				// narrow source burns the surface next to it white (e.g. a beam under a ceiling line).
				// Wider at the same intensity (candelas): the same light
				// further away, less of it close by (-BlPaintedMinCm=).
				const bool bPaintedRect = (L.flags & blf::LIGHT_PAINTED) != 0;
				R->SetSourceWidth(FMath::Clamp(L.length, 0.05f, 10.f) * 100.f);
				R->SetSourceHeight(FMath::Clamp(bPaintedRect ? FMath::Max(L.width, PaintedMinCm * 0.01f) : L.width, 0.03f, 2.f) * 100.f);
				// Barn doors (the engine's shade on a rect light) for lamps that are only painted into a wall
				// texture: tried at 45 degrees, which mostly hid the light of things that were not lamps (white
				// signs, now dropped by the DLL). The doors cut sharp triangles of light
				// into the surfaces under a ceiling line, so the default is the engine's (88 degrees, 20 cm: next to none); the
				// wider source above keeps the near surfaces from burning instead (-BlLampBarnDeg=, -BlLampBarnCm=).
				const bool bPaintedLamp = (L.flags & blf::LIGHT_PAINTED) != 0;
				R->SetBarnDoorAngle(bPaintedLamp ? LampBarnDeg : 88.f);
				R->SetBarnDoorLength(bPaintedLamp ? LampBarnCm : 20.f);
			}
			else if (bSpot)
			{
				Rot = Dir.IsNearlyZero() ? FRotator(-90.f, 0.f, 0.f) : Dir.Rotation();
				USpotLightComponent* S = CastChecked<USpotLightComponent>(C);
				S->SetOuterConeAngle(FMath::Clamp(L.coneDeg, 1.f, 80.f));
				S->SetInnerConeAngle(FMath::Clamp(L.coneDeg * 0.6f, 0.f, 80.f));
				S->SetSourceRadius(10.f);
			}
			else
			{
				// a signal's lamp is as small as a lens
				CastChecked<UPointLightComponent>(C)->SetSourceRadius(bSignal ? 4.f : 10.f);
			}
			// what kind of lamp it is, for the features (BveFeatures.h BveLightUETag; a slot is reused for other lamps)
			if (bSignal)
			{
				C->ComponentTags.AddUnique(BveLightUETag::Signal());
			}
			else
			{
				C->ComponentTags.Remove(BveLightUETag::Signal());
			}
			C->SetWorldLocationAndRotation(Pos, Rot);
			C->SetLightColor(FLinearColor(L.color[0], L.color[1], L.color[2]));
			C->SetAttenuationRadius(FMath::Max(L.radius, 1.f) * 100.f);
			C->SetVisibility(true);
		}
		{
			bool bNear = false;
			if (bShadowTime && !bSignal)
			{
				// a few metres more to keep it than to get it, so that a lamp at the edge does not flicker
				const double Along = (Pos - ShadowFrom) | ShadowAlong;
				const double Grace = C->CastShadows ? 500.0 : 0.0;
				bNear = Along <= LampShadowAheadM * 100.0 + Grace && Along >= -(LampShadowBehindM * 100.0 + Grace);
			}
			const bool bShadow = !bSignal && (bRouteShadows || (L.flags & blf::LIGHT_SHADOW) != 0 || bNear);
			if (C->CastShadows != bShadow)
			{
				C->SetCastShadows(bShadow);
			}
			Shadowed += bShadow ? 1 : 0;
		}
		// lamps found by their looks and signals have gains of their own
		// lamps that are only painted into a wall texture: underground only (outdoors the same test
		// finds lit windows and white signs). Underground is where little sky is in sight - or where the
		// route's background is black (SkyCut): an underground station with openings to a black background
		// lets the sky test see some sky, and its painted lamps would stay dark by the sky test alone.
		const float Painted = (L.flags & blf::LIGHT_PAINTED) ? PaintedGain * FMath::Max(SkyCut, 1.f - FMath::SmoothStep(0.10f, 0.45f, SkyOpen)) : 1.f;
		const float Want = Units * L.intensity * Painted * (bSignal ? SignalGain * Dim : bRect ? Scale * LampGain : Scale);
		if (FMath::Abs(Want - Slot.Intensity) > 0.01f * FMath::Max(Want, 0.01f))
		{
			Slot.Intensity = Want;
			C->SetIntensity(Want);
		}
		++Shown;
	}
	// lamps that are no longer among the nearest give their component back
	for (int32 Pool = 0; Pool < 3; ++Pool)
	{
		TArray<FRouteSlot>& Slots = RouteSlots[Pool];
		for (int32 K = 0; K < Slots.Num(); ++K)
		{
			if (Slots[K].Key != 0 && Slots[K].SeenFrame != RouteLightFrame)
			{
				RouteSlotOf[Pool].Remove(Slots[K].Key);
				Slots[K].Key = 0;
				RouteLight(Pool, K)->SetVisibility(false);
			}
		}
	}
	RouteLightsShown = Shown;
	RouteShadowsShown = Shadowed;
}

// The plugs at the two ends of what the game draws (BveSceneActor.h): boards the camera does not
// see, which stop bounced light and the light of the sky.
void ABveSceneActor::PlacePlugs()
{
	if (!bPlugs || !PlugAhead || !PlugBehind)
	{
		return;
	}
	const FVector CamPos = CameraToWorldMatrix.GetOrigin();
	const FVector CamForward = CameraToWorldMatrix.GetUnitAxis(EAxis::X);
	auto Place = [&](UStaticMeshComponent* Plug, const FVector& Centre, const FVector2D& SizeM, float& ShownM)
	{
		const FVector ToCamera = (CamPos - Centre).GetSafeNormal(1.0e-4, -CamForward);
		// the board is a square metre in the plane across its x axis
		Plug->SetWorldTransform(FTransform(FRotationMatrix::MakeFromX(ToCamera).ToQuat(), Centre, FVector(1.0, SizeM.X, SizeM.Y)));
		ShownM = (float)(FVector::Dist(CamPos, Centre) / 100.0);
	};
	auto Hide = [&](UStaticMeshComponent* Plug, float& ShownM)
	{
		if (ShownM != 0.f)
		{
			Plug->SetWorldTransform(FTransform(FQuat::Identity, CamPos - FVector(0.0, 0.0, 1.0e7), FVector(1.0e-3)));
			ShownM = 0.f;
		}
	};
	// Where the unbroken run of things ends: rails, walls and poles come every few tens of metres as far
	// as the game draws the line; single far things beyond (a tower block a kilometre off) do not
	// count - a plug placed at them would leave the tunnel's open end ahead open. In steps of 25 m, the run ends where 75 m in a row hold nothing; the plug goes to
	// the middle of the last 60 m of it.
	auto FarEnd = [&](const TArray<FVector>& Points, FVector& Centre) -> double
	{
		const int32 Bins = 80;  // 2 km
		bool Held[Bins] = {};
		for (const FVector& P : Points)
		{
			const int32 B = (int32)(FVector::Dist(P, CamPos) / 2500.0);
			if (B < Bins)
			{
				Held[B] = true;
			}
		}
		int32 End = -1, Empty = 0;
		for (int32 B = 0; B < Bins; ++B)
		{
			if (Held[B])
			{
				End = B;
				Empty = 0;
			}
			else if (++Empty >= 3 && End >= 0)
			{
				break;
			}
		}
		if (End < 0)
		{
			Centre = CamPos;
			return 0.0;
		}
		const double Far = (End + 1) * 2500.0;
		FVector Sum = FVector::ZeroVector;
		int32 N = 0;
		for (const FVector& P : Points)
		{
			const double D = FVector::Dist(P, CamPos);
			if (D <= Far && D > Far - 6000.0)
			{
				Sum += P;
				++N;
			}
		}
		Centre = N > 0 ? Sum / N : CamPos;
		return N > 0 ? FVector::Dist(Centre, CamPos) : 0.0;
	};
	// (What shows through an open end is the outside as it is: the sky is not hidden in the picture any more.)
	FVector Centre;
	// ahead: where what is drawn ends. Outdoors that is a board of a few degrees at the horizon.
	if (AheadPoints.Num() >= 8 && FarEnd(AheadPoints, Centre) > 10000.0)
	{
		Place(PlugAhead, Centre, FVector2D(160.0, 90.0), PlugAheadM);
	}
	else
	{
		Hide(PlugAhead, PlugAheadM);
	}
	// behind: at the last thing still there. Near the camera only while the place is enclosed.
	const double Behind = BehindPoints.Num() >= 4 ? FarEnd(BehindPoints, Centre) : 0.0;
	if (Behind > 15000.0)
	{
		Place(PlugBehind, Centre, FVector2D(160.0, 90.0), PlugBehindM);
	}
	else if (SkyOpen < 0.12f)
	{
		if (Behind < 2500.0)
		{
			Centre = CamPos - CamForward * 2500.0;  // nothing there (a start in a tunnel): 25 m behind the cab
		}
		Place(PlugBehind, Centre, FVector2D(90.0, 60.0), PlugBehindM);
	}
	else
	{
		Hide(PlugBehind, PlugBehindM);
	}
}
