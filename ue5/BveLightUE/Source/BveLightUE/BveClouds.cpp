// Clouds and weather of the engine sky (BveFeatures.h, docs/U1_ROADMAP.md "G-雲").
//
// The clouds are a dynamic instance of the engine's volumetric cloud material
// (/Engine/EngineSky/VolumetricClouds/m_SimpleVolumetricCloud_Inst). Its parameters (read from the
// material with the editor, 2026-11-30): Cloud_GlobalCoverage (default -0.2, added to the noise:
// positive = more cloud), Cloud_GlobalDensity (default 0.008), Layout_CloudType (visibility of
// the four cloud types of the layout texture: r stratocumulus, g altostratus, b cirrostratus,
// a nimbostratus - the last only with StormClouds > 0), Layout_CloudPerTypeScale (size of the
// layout per type), Layout_CloudGlobalScale (km over which the layout repeats, 256),
// Layout_GlobalTexturePlacement (offset rgb and rotation of the layout and the noise),
// Layout_WindControls (moves only the noise, not the layout: the clouds change shape in place
// instead of drifting), StormClouds, Storm_AlbedoColor, Storm_LightningColor, Cloud_AlbedoColor.
// The first try with a dynamic instance (2026-11-29) set the density to 1.0 - 125 times the
// material's own value - and the cover to 0.35..0.95; that, not the dynamic instance, is the
// likely reason it drew no clouds (not verified yet in the packaged application).
#include "BveFeatures.h"

#include "Components/DirectionalLightComponent.h"
#include "Components/VolumetricCloudComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Math/RandomStream.h"
#include "Misc/CommandLine.h"
#include "Misc/DateTime.h"
#include "Misc/Parse.h"

DEFINE_LOG_CATEGORY_STATIC(LogBveClouds, Log, All);

namespace
{
	// One kind of weather (-BlWeather=<Name>).
	struct FCloudKind
	{
		const TCHAR* Name;
		float Sun;                // share of the sun that gets through (FBveFeatureState::WeatherSun)
		float Bottom, Height;     // km: where the layer starts and how thick it is
		float Coverage;           // Cloud_GlobalCoverage
		float Density;            // Cloud_GlobalDensity
		FLinearColor Types;       // Layout_CloudType
		FLinearColor TypeScale;   // Layout_CloudPerTypeScale: larger = smaller cells
		float Storm;              // StormClouds: 0 ordinary clouds .. 1 storm clouds (dark, nimbostratus)
		FLinearColor Albedo;      // Cloud_AlbedoColor (a: how dark the shadows inside the clouds are)
		FLinearColor StormAlbedo; // Storm_AlbedoColor
	};

	// Cumulus (fair, partly): stratocumulus of the layout only, small cells, a low layer some 2 km
	// thick. Stratocumulus (cloudy): larger cells, more cover, altostratus added. Stratus and
	// nimbostratus (overcast, rain, heavyrain): a flat low layer that fills the sky, storm clouds
	// for rain (darker bases). Cirrus is not done: one volumetric layer cannot hold it (later).
	// The values are first guesses, to be tuned with pictures.
	const FCloudKind Kinds[] = {
		//  name          sun   bottom height cover  density  types (sc, as, cs, ns)                 type scale                            storm albedo                                  storm albedo
		{TEXT("clear"),     1.0f, 3.0f, 2.0f, -1.0f, 0.f,    FLinearColor(0.f, 0.f, 0.f, 0.f),   FLinearColor(1.f, 1.f, 1.f, 1.f), 0.f, FLinearColor(0.98f, 0.98f, 0.98f, 0.5f), FLinearColor(0.3f, 0.3375f, 0.375f, 0.333f)},
		{TEXT("fair"),      1.0f, 1.2f, 2.0f, -0.25f, 0.010f, FLinearColor(1.f, 0.f, 0.f, 0.f),   FLinearColor(4.f, 1.f, 1.f, 1.f), 0.f, FLinearColor(0.98f, 0.98f, 0.98f, 0.5f), FLinearColor(0.3f, 0.3375f, 0.375f, 0.333f)},
		{TEXT("partly"),    0.9f, 1.2f, 2.2f, -0.05f, 0.012f, FLinearColor(1.f, 0.f, 0.f, 0.f),   FLinearColor(3.f, 1.f, 1.f, 1.f), 0.f, FLinearColor(0.98f, 0.98f, 0.98f, 0.5f), FLinearColor(0.3f, 0.3375f, 0.375f, 0.333f)},
		{TEXT("cloudy"),    0.7f, 1.0f, 2.5f, 0.15f,  0.015f, FLinearColor(1.f, 1.f, 0.f, 0.f),   FLinearColor(2.f, 1.f, 1.f, 1.f), 0.f, FLinearColor(0.9f, 0.9f, 0.92f, 0.5f),   FLinearColor(0.3f, 0.3375f, 0.375f, 0.333f)},
		{TEXT("overcast"),  0.3f, 0.6f, 1.5f, 0.5f,   0.020f, FLinearColor(0.6f, 1.f, 0.f, 0.f),  FLinearColor(1.f, 1.f, 1.f, 1.f), 0.f, FLinearColor(0.8f, 0.8f, 0.82f, 0.5f),   FLinearColor(0.3f, 0.3375f, 0.375f, 0.333f)},
		{TEXT("rain"),      0.2f, 0.5f, 2.5f, 0.6f,   0.030f, FLinearColor(0.5f, 1.f, 0.f, 1.f),  FLinearColor(1.f, 1.f, 1.f, 1.f), 1.f, FLinearColor(0.7f, 0.7f, 0.72f, 0.5f),   FLinearColor(0.3f, 0.3375f, 0.375f, 0.333f)},
		{TEXT("heavyrain"), 0.1f, 0.3f, 3.0f, 0.8f,   0.050f, FLinearColor(0.f, 0.5f, 0.f, 2.f),  FLinearColor(1.f, 1.f, 1.f, 1.f), 1.f, FLinearColor(0.5f, 0.5f, 0.52f, 0.5f),   FLinearColor(0.18f, 0.2f, 0.22f, 0.25f)},
	};

	// what Tick needs (one scene actor)
	TWeakObjectPtr<UMaterialInstanceDynamic> CloudMID;
	TWeakObjectPtr<AActor> CloudActor;  // (Reapply takes it away)
	bool bCloudLightSet = false;        // -BlCloudLight= changed the sun (Reapply puts it back)
	FLinearColor Placement = FLinearColor(0.f, 0.f, 0.f, 0.f);  // Layout_GlobalTexturePlacement
	FVector2D DriftUV = FVector2D::ZeroVector;                  // layout units per second
	double DriftSeconds = 0.0;
	bool bPlaced = false;   // Placement and DriftSeconds kept across Reapply: the sky stays where it was
	int32 PlacedSeed = 0;
	float PlacedWindAngle = 0.f;

	// -BlCloudSet=Name=v;Name=r,g,b,a;...  any parameter of the material, for trying things out
	void ApplySetArgument(UMaterialInstanceDynamic* MID)
	{
		FString Set;
		if (!FParse::Value(FCommandLine::Get(), TEXT("-BlCloudSet="), Set, false))
		{
			return;
		}
		TArray<FString> Items;
		Set.ParseIntoArray(Items, TEXT(";"));
		for (const FString& Item : Items)
		{
			FString Name, Value;
			if (!Item.Split(TEXT("="), &Name, &Value))
			{
				continue;
			}
			TArray<FString> V;
			Value.ParseIntoArray(V, TEXT(","));
			if (V.Num() == 1)
			{
				MID->SetScalarParameterValue(FName(*Name), FCString::Atof(*V[0]));
			}
			else if (V.Num() >= 3)
			{
				MID->SetVectorParameterValue(FName(*Name), FLinearColor(FCString::Atof(*V[0]), FCString::Atof(*V[1]), FCString::Atof(*V[2]), V.Num() > 3 ? FCString::Atof(*V[3]) : 1.f));
			}
			UE_LOG(LogBveClouds, Display, TEXT("cloud parameter %s = %s"), *Name, *Value);
		}
	}
}

void BveClouds::Setup(FBveFeatureState& State)
{
	if (!State.bEngineSky || !State.World)
	{
		return;
	}
	// Weather: kinds and amounts of clouds and how much of the sun gets through.
	// -BlWeather=clear | fair (default) | partly | cloudy | overcast | rain | heavyrain
	const FString Weather = State.Weather.IsEmpty() ? FString(TEXT("fair")) : State.Weather;
	const FCloudKind* Kind = &Kinds[1];
	for (const FCloudKind& K : Kinds)
	{
		if (Weather == K.Name)
		{
			Kind = &K;
		}
	}
	float Bottom = Kind->Bottom, Height = Kind->Height, Coverage = Kind->Coverage, Density = Kind->Density, Sun = Kind->Sun;
	FParse::Value(FCommandLine::Get(), TEXT("-BlCloudBottom="), Bottom);
	FParse::Value(FCommandLine::Get(), TEXT("-BlCloudHeight="), Height);
	FParse::Value(FCommandLine::Get(), TEXT("-BlCloudCover="), Coverage);
	FParse::Value(FCommandLine::Get(), TEXT("-BlCloudDensity="), Density);
	FParse::Value(FCommandLine::Get(), TEXT("-BlCloudSun="), Sun);
	State.WeatherSun = Sun;
	const bool bClouds = Density > 0.f && Kind->Types != FLinearColor::Transparent;

	// Where the cloud pattern lies: the date and the scenario's start time are not known here, so
	// each launch takes a new place (-BlCloudSeed=<int> fixes it for tests). A change of the weather
	// settings while BVE runs keeps the place and the drift so far (only a new -BlCloudSeed moves it).
	int32 Seed = bPlaced ? PlacedSeed : (int32)(FDateTime::Now().GetTicks() / ETimespan::TicksPerSecond);
	FParse::Value(FCommandLine::Get(), TEXT("-BlCloudSeed="), Seed);
	if (!bPlaced || Seed != PlacedSeed)
	{
		FRandomStream Random(Seed);
		// the layout repeats every Layout_CloudGlobalScale km: any offset in 0..1 is a new place;
		// b moves the noise up or down (other shapes), a turns the whole pattern
		Placement = FLinearColor(Random.FRand(), Random.FRand(), Random.FRand(), Random.FRand() * 2.f * PI);
		PlacedWindAngle = Random.FRand() * 2.f * PI;  // (same draw order as before: a given seed gives the same sky)
		DriftSeconds = 0.0;
		PlacedSeed = Seed;
		bPlaced = true;
	}
	// Drift: the material's own wind moves only its noise (the clouds change shape where they
	// are); moving the placement carries layout and noise along together. -BlCloudWind=<m/s>
	float Wind = 3.f;
	FParse::Value(FCommandLine::Get(), TEXT("-BlCloudWind="), Wind);
	const float WindAngle = PlacedWindAngle;
	const float GlobalScaleKm = 256.f;
	DriftUV = FVector2D(FMath::Cos(WindAngle), FMath::Sin(WindAngle)) * (Wind / (GlobalScaleKm * 1000.f));

	UMaterialInterface* CloudParent = bClouds ? LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/EngineSky/VolumetricClouds/m_SimpleVolumetricCloud_Inst.m_SimpleVolumetricCloud_Inst")) : nullptr;
	if (CloudParent)
	{
		AActor* Clouds = State.World->SpawnActor<AActor>();
		CloudActor = Clouds;
		UVolumetricCloudComponent* CloudComp = NewObject<UVolumetricCloudComponent>(Clouds);
		Clouds->SetRootComponent(CloudComp);
		// -BlCloudPlain: the engine's material as it is (only the layer differs), for comparison
		if (FParse::Param(FCommandLine::Get(), TEXT("BlCloudPlain")))
		{
			CloudComp->SetMaterial(CloudParent);
		}
		else
		{
			UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(CloudParent, Clouds);
			MID->SetScalarParameterValue(TEXT("Cloud_GlobalCoverage"), Coverage);
			MID->SetScalarParameterValue(TEXT("Cloud_GlobalDensity"), Density);
			MID->SetVectorParameterValue(TEXT("Layout_CloudType"), Kind->Types);
			MID->SetVectorParameterValue(TEXT("Layout_CloudPerTypeScale"), Kind->TypeScale);
			MID->SetScalarParameterValue(TEXT("Layout_CloudGlobalScale"), GlobalScaleKm);
			MID->SetScalarParameterValue(TEXT("StormClouds"), Kind->Storm);
			MID->SetVectorParameterValue(TEXT("Cloud_AlbedoColor"), Kind->Albedo);
			MID->SetVectorParameterValue(TEXT("Storm_AlbedoColor"), Kind->StormAlbedo);
			MID->SetVectorParameterValue(TEXT("Storm_LightningColor"), FLinearColor(0.f, 0.f, 0.f, 0.f));  // no lightning flashes
			// a little of the material's own noise wind, along the drift: the clouds change slowly as they go
			MID->SetVectorParameterValue(TEXT("Layout_WindControls"), FLinearColor(FMath::Cos(WindAngle), FMath::Sin(WindAngle), 0.f, Wind > 0.f ? 0.05f : 0.f));
			MID->SetVectorParameterValue(TEXT("Layout_GlobalTexturePlacement"), Placement);
			ApplySetArgument(MID);
			CloudComp->SetMaterial(MID);
			CloudMID = MID;
		}
		CloudComp->SetLayerBottomAltitude(Bottom);
		CloudComp->SetLayerHeight(Height);
		// GPU cost: fewer samples along the view rays and the shadow rays (-BlCloudSteps=, -BlCloudShadowSteps=,
		// 1 = the engine's default); the sky light's capture of the clouds needs even fewer
		float Steps = 1.f, ShadowSteps = 1.f;
		FParse::Value(FCommandLine::Get(), TEXT("-BlCloudSteps="), Steps);
		FParse::Value(FCommandLine::Get(), TEXT("-BlCloudShadowSteps="), ShadowSteps);
		CloudComp->SetViewSampleCountScale(Steps);
		CloudComp->SetShadowViewSampleCountScale(ShadowSteps);
		CloudComp->RegisterComponent();
	}
	// -BlCloudLight=<scale>: brightness of the sunlight scattered in the clouds only (the sun is
	// weakened by WeatherSun for the ground; the tops of real clouds stay sunlit)
	float CloudLight = 1.f;
	if (FParse::Value(FCommandLine::Get(), TEXT("-BlCloudLight="), CloudLight) && State.Sun)
	{
		if (UDirectionalLightComponent* SunComp = Cast<UDirectionalLightComponent>(State.Sun->GetLightComponent()))
		{
			SunComp->CloudScatteredLuminanceScale = FLinearColor(CloudLight, CloudLight, CloudLight);
			SunComp->MarkRenderStateDirty();
			bCloudLightSet = true;
		}
	}
	UE_LOG(LogBveClouds, Display, TEXT("engine sky: weather %s, clouds from %.1f km, %.1f km thick, cover %.2f, density %.3f, storm %.1f, sun %.2f, seed %d, wind %.1f m/s%s"),
		Kind->Name, Bottom, Height, Coverage, Density, Kind->Storm, State.WeatherSun, Seed, Wind,
		bClouds && !CloudParent ? TEXT(" (the cloud material is missing)") : !bClouds ? TEXT(" (no clouds)") : TEXT(""));
}

void BveClouds::Reapply(FBveFeatureState& State)
{
	if (AActor* Old = CloudActor.Get())
	{
		Old->Destroy();
	}
	CloudActor.Reset();
	CloudMID.Reset();
	DriftUV = FVector2D::ZeroVector;  // (set again by Setup; Placement and DriftSeconds stay)
	if (bCloudLightSet && State.Sun)
	{
		if (UDirectionalLightComponent* SunComp = Cast<UDirectionalLightComponent>(State.Sun->GetLightComponent()))
		{
			SunComp->CloudScatteredLuminanceScale = FLinearColor(1.f, 1.f, 1.f);  // the engine's default
			SunComp->MarkRenderStateDirty();
		}
		bCloudLightSet = false;
	}
	State.WeatherSun = 1.f;  // (Setup sets it only with the engine's sky)
	Setup(State);
}

void BveClouds::Tick(const FBveFeatureState& State)
{
	UMaterialInstanceDynamic* MID = CloudMID.Get();
	if (!MID || DriftUV.IsZero() || State.DeltaSeconds <= 0.f)
	{
		return;
	}
	// Slow drift of the whole cloud field. The time is summed in double: a step of a frame is about
	// 2e-7 of the layout, near the resolution of a float around 0.5.
	DriftSeconds += State.DeltaSeconds;
	FLinearColor P = Placement;
	P.R = (float)(Placement.R + DriftUV.X * DriftSeconds);
	P.G = (float)(Placement.G + DriftUV.Y * DriftSeconds);
	MID->SetVectorParameterValue(TEXT("Layout_GlobalTexturePlacement"), P);
}
