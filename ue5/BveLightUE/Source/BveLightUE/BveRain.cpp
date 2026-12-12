// Falling rain in the scene (BveFeatures.h), for the weather "rain" and "heavyrain" (-BlWeather=);
// -BlRain=0 switches it off. Drops on the cab's glass and the wipers are drawn by d3d9.dll when it
// puts the picture together (renderer12.cpp).
//
// No particle system: one static mesh of thin quads, made here once, and a material
// (M_BveRain, tools/ue5/create_rain.py) that moves every quad in the vertex shader. Each quad is
// a drop at a random place in a box around the camera; the box wraps, so drops stay put in the
// world while the camera passes through them, and they fall by the offset passed every frame.
// The quad is the drop's motion-blurred streak relative to the camera: the train's speed comes
// from the camera's motion between frames, so streaks get long and slanted while driving.
// Nothing is computed per drop on this side: a frame costs a few parameter updates.
#include "BveFeatures.h"

#include "blformat.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "MeshDescription.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "StaticMeshAttributes.h"
#include "UnrealClient.h"

DEFINE_LOG_CATEGORY_STATIC(LogBveRain, Log, All);

namespace
{
	// State between frames (there is one scene actor)
	TWeakObjectPtr<UStaticMeshComponent> RainComp;
	TWeakObjectPtr<UMaterialInstanceDynamic> RainMat;
	FVector BoxSize(3000.0, 3000.0, 1400.0);  // cm, around the camera
	FVector DropVelocity(0.0, 0.0, -650.0);   // cm/s in the world: fall and wind
	FVector Shift(0.0);                       // how far the drops have moved (wrapped by the box)
	FVector LastCamPos(0.0);
	FVector CamVelocity(0.0);                 // estimated from the camera's motion
	double SinceMove = 0.0;
	bool bHaveCam = false;
	float Exposure = 0.03f;   // s: the length of a streak is the drop's motion relative to the eye in this time
	float Opacity = 0.35f;
	float LightGain = 1.6f;   // on the sky light's colour (the sky light itself runs at about 0.55)
	float NearCm = 200.f;     // no drops closer than this to the eye (the cab), full at twice
	float DropHalfWidthCm = 0.12f;
	float MinHalfWidthPx = 0.75f;
	float Shown = 0.f;        // smoothed: 0 = no rain shown (tunnel), 1 = all

	UStaticMesh* MakeDropMesh(UObject* Outer, int32 Count, const FVector& Box)
	{
		FMeshDescription MD;
		FStaticMeshAttributes Attr(MD);
		Attr.Register();
		TVertexAttributesRef<FVector3f> Positions = Attr.GetVertexPositions();
		TVertexInstanceAttributesRef<FVector3f> Normals = Attr.GetVertexInstanceNormals();
		TVertexInstanceAttributesRef<FVector3f> Tangents = Attr.GetVertexInstanceTangents();
		TVertexInstanceAttributesRef<float> Signs = Attr.GetVertexInstanceBinormalSigns();
		TVertexInstanceAttributesRef<FVector2f> UVs = Attr.GetVertexInstanceUVs();
		UVs.SetNumChannels(3);
		MD.ReserveNewVertices(Count * 4);
		MD.ReserveNewVertexInstances(Count * 4);
		MD.ReserveNewPolygons(Count * 2);
		MD.ReserveNewEdges(Count * 5);
		const FPolygonGroupID Group = MD.CreatePolygonGroup();
		Attr.GetPolygonGroupMaterialSlotNames()[Group] = TEXT("M0");
		FRandomStream Rng(20261130);
		static const FVector2f Corners[4] = {FVector2f(0.f, 0.f), FVector2f(1.f, 0.f), FVector2f(1.f, 1.f), FVector2f(0.f, 1.f)};
		for (int32 D = 0; D < Count; ++D)
		{
			const FVector3f Seed(Rng.FRand(), Rng.FRand(), Rng.FRand());
			const float R = Rng.FRand();
			// where the drop is in the mesh only matters for the bounds: the material places it
			const FVector3f Center = (Seed - FVector3f(0.5f)) * FVector3f(Box);
			FVertexInstanceID Inst[4];
			for (int32 K = 0; K < 4; ++K)
			{
				const FVertexID V = MD.CreateVertex();
				Positions[V] = Center + FVector3f(Corners[K].X * 2.f, 0.f, Corners[K].Y * 2.f);
				Inst[K] = MD.CreateVertexInstance(V);
				Normals[Inst[K]] = FVector3f(1.f, 0.f, 0.f);
				Tangents[Inst[K]] = FVector3f(0.f, 1.f, 0.f);
				Signs[Inst[K]] = 1.f;
				UVs.Set(Inst[K], 0, Corners[K]);
				UVs.Set(Inst[K], 1, FVector2f(Seed.X, Seed.Y));
				UVs.Set(Inst[K], 2, FVector2f(Seed.Z, R));
			}
			MD.CreateTriangle(Group, {Inst[0], Inst[1], Inst[2]});
			MD.CreateTriangle(Group, {Inst[0], Inst[2], Inst[3]});
		}
		UStaticMesh* Mesh = NewObject<UStaticMesh>(Outer, NAME_None, RF_Transient);
		FStaticMaterial Slot(nullptr, TEXT("M0"));
		Slot.UVChannelData = FMeshUVChannelInfo(1.f);
		Mesh->GetStaticMaterials().Add(Slot);
		UStaticMesh::FBuildMeshDescriptionsParams Params;
		Params.bFastBuild = true;  // the only path available in a packaged application
		Params.bMarkPackageDirty = false;
		Params.bCommitMeshDescription = false;
		Params.bBuildSimpleCollision = false;
		Mesh->BuildFromMeshDescriptions({&MD}, Params);
		return Mesh;
	}
}

void BveRain::Setup(FBveFeatureState& State)
{
	int32 On = 1;
	FParse::Value(FCommandLine::Get(), TEXT("-BlRain="), On);
	const bool bHeavy = State.Weather == TEXT("heavyrain");
	if (On == 0 || !(bHeavy || State.Weather == TEXT("rain")) || !State.World || !State.Owner)
	{
		return;
	}
	UMaterialInterface* Parent = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/BVE/Materials/M_BveRain.M_BveRain"));
	if (!Parent)
	{
		UE_LOG(LogBveRain, Warning, TEXT("rain: M_BveRain is missing (tools/ue5/create_rain.py) - no rain"));
		return;
	}
	// Heavy rain: more and larger drops, falling faster, in more wind. (The numbers of drops are in the header
	// both sides are built with: d3d9.dll takes their ratio as the strength of the rain on the cab's glass.)
	int32 Drops = bHeavy ? blf::kHeavyRainDrops : blf::kRainDrops;
	float FallMs = bHeavy ? 8.5f : 6.5f;
	float WindMs = bHeavy ? 2.5f : 1.0f;
	if (bHeavy)
	{
		Opacity = 0.45f;
		DropHalfWidthCm = 0.16f;
	}
	FParse::Value(FCommandLine::Get(), TEXT("-BlRainDrops="), Drops);
	FParse::Value(FCommandLine::Get(), TEXT("-BlRainFall="), FallMs);
	FParse::Value(FCommandLine::Get(), TEXT("-BlRainWind="), WindMs);
	FParse::Value(FCommandLine::Get(), TEXT("-BlRainOpacity="), Opacity);
	FParse::Value(FCommandLine::Get(), TEXT("-BlRainLight="), LightGain);
	FParse::Value(FCommandLine::Get(), TEXT("-BlRainExposure="), Exposure);
	FParse::Value(FCommandLine::Get(), TEXT("-BlRainNear="), NearCm);
	Drops = FMath::Clamp(Drops, 100, 200000);
	// the wind blows from one side, a little off the world's axes
	DropVelocity = FVector(WindMs * 100.0 * 0.8, WindMs * 100.0 * 0.6, -FallMs * 100.0);

	const double T0 = FPlatformTime::Seconds();
	UStaticMesh* Mesh = MakeDropMesh(State.Owner, Drops, BoxSize);
	UStaticMeshComponent* Comp = NewObject<UStaticMeshComponent>(State.Owner);
	Comp->SetMobility(EComponentMobility::Movable);
	Comp->SetStaticMesh(Mesh);
	UMaterialInstanceDynamic* Mid = UMaterialInstanceDynamic::Create(Parent, State.Owner);
	Comp->SetMaterial(0, Mid);
	Comp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Comp->SetCanEverAffectNavigation(false);
	Comp->SetCastShadow(false);
	Comp->bAffectDynamicIndirectLighting = false;
	Comp->bAffectDistanceFieldLighting = false;
	Comp->bVisibleInRayTracing = false;
	Comp->bVisibleInReflectionCaptures = false;
	Comp->bVisibleInRealTimeSkyCaptures = false;
	Comp->bReceivesDecals = false;
	Comp->SetBoundsScale(1.5f);  // streaks reach out of the box a little
	Comp->SetVisibility(false);
	Comp->RegisterComponent();
	RainComp = Comp;
	RainMat = Mid;
	UE_LOG(LogBveRain, Display, TEXT("rain: %s, %d drops in %.0fx%.0fx%.0f m, fall %.1f m/s, wind %.1f m/s (mesh made in %.0f ms)"), *State.Weather, Drops,
		BoxSize.X / 100.0, BoxSize.Y / 100.0, BoxSize.Z / 100.0, FallMs, WindMs, (FPlatformTime::Seconds() - T0) * 1000.0);
}

void BveRain::Reapply(FBveFeatureState& State)
{
	if (UStaticMeshComponent* Old = RainComp.Get())
	{
		Old->DestroyComponent();
	}
	RainComp.Reset();
	RainMat.Reset();
	// Setup's defaults (heavy rain changes some of them)
	DropVelocity = FVector(0.0, 0.0, -650.0);
	Exposure = 0.03f;
	Opacity = 0.35f;
	LightGain = 1.6f;
	NearCm = 200.f;
	DropHalfWidthCm = 0.12f;
	Shown = 0.f;
	Setup(State);
}

void BveRain::Tick(const FBveFeatureState& State)
{
	UStaticMeshComponent* Comp = RainComp.Get();
	UMaterialInstanceDynamic* Mid = RainMat.Get();
	if (!Comp || !Mid || !State.Camera)
	{
		return;
	}
	const float Dt = FMath::Clamp(State.DeltaSeconds, 0.f, 0.25f);
	const FVector Cam = State.Camera->GetActorLocation();

	// The train's speed from the camera's motion. The camera moves when a new frame of BVE arrives,
	// which need not be every frame here: the motion is divided by the time since it last moved.
	// A jump (a new start, the tracking reset) is not a speed.
	SinceMove += Dt;
	if (!bHaveCam)
	{
		bHaveCam = true;
		LastCamPos = Cam;
		SinceMove = 0.0;
	}
	else if (!Cam.Equals(LastCamPos, 0.01))
	{
		const FVector V = (Cam - LastCamPos) / FMath::Max(SinceMove, 1e-3);
		if (V.Size() < 15000.0)  // 150 m/s
		{
			const double K = 1.0 - FMath::Exp(-SinceMove / 0.3);
			CamVelocity = FMath::Lerp(CamVelocity, V, K);
		}
		LastCamPos = Cam;
		SinceMove = 0.0;
	}
	else if (SinceMove > 0.3)
	{
		// standing still
		CamVelocity *= FMath::Exp(-Dt / 0.3);
	}

	// No rain inside tunnels and underground stations.
	const float Goal = FMath::SmoothStep(0.05f, 0.35f, State.SkyOpen);  // by how much of the sky is in sight (stage 3)
	Shown = FMath::FInterpTo(Shown, Goal, Dt, 3.f);
	const bool bShow = Shown > 0.01f;
	if (Comp->IsVisible() != bShow)
	{
		Comp->SetVisibility(bShow);
	}
	Shift += DropVelocity * Dt;
	for (int32 A = 0; A < 3; ++A)
	{
		Shift[A] = FMath::Fmod(Shift[A], BoxSize[A]);
	}
	if (!bShow)
	{
		return;
	}
	Comp->SetWorldLocation(Cam);

	// where the box wraps, relative to the camera (0..1 of the box per axis)
	FVector Wrap;
	for (int32 A = 0; A < 3; ++A)
	{
		const double U = (Shift[A] - Cam[A]) / BoxSize[A];
		Wrap[A] = U - FMath::FloorToDouble(U);
	}
	const FVector Streak = (DropVelocity - CamVelocity) * Exposure;
	// one pixel, in radians, at the middle of the picture
	float Width = 2560.f;
	if (GEngine && GEngine->GameViewport && GEngine->GameViewport->Viewport)
	{
		Width = FMath::Max(64.f, (float)GEngine->GameViewport->Viewport->GetSizeXY().X);
	}
	const float FovDeg = State.Camera->GetCameraComponent() ? State.Camera->GetCameraComponent()->FieldOfView : 60.f;
	const float Pixel = 2.f * FMath::Tan(FMath::DegreesToRadians(FMath::Clamp(FovDeg, 5.f, 170.f)) * 0.5f) / Width;

	Mid->SetVectorParameterValue(TEXT("Offset"), FLinearColor((float)Wrap.X, (float)Wrap.Y, (float)Wrap.Z, 0.f));
	Mid->SetVectorParameterValue(TEXT("Box"), FLinearColor((float)BoxSize.X, (float)BoxSize.Y, (float)BoxSize.Z, 1.f));
	Mid->SetVectorParameterValue(TEXT("Streak"), FLinearColor((float)Streak.X, (float)Streak.Y, (float)Streak.Z, Opacity * Shown));
	Mid->SetVectorParameterValue(TEXT("Shape"), FLinearColor(NearCm, Pixel, MinHalfWidthPx, DropHalfWidthCm));
	Mid->SetVectorParameterValue(TEXT("Light"), FLinearColor(LightGain, LightGain, LightGain, 0.f));

	static double LastLog = 0.0;
	const double Now = FPlatformTime::Seconds();
	if (Now - LastLog > 5.0)
	{
		LastLog = Now;
		UE_LOG(LogBveRain, Display, TEXT("rain: shown %.2f, train %.1f km/h, streak %.0f cm, pixel %.5f rad"), Shown, CamVelocity.Size() * 0.036, Streak.Size(), Pixel);
	}
}
