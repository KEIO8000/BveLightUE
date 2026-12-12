// What the files of the scene actor share (BveSceneActor.cpp and the BveScene*.cpp files that implement its
// other parts): its log, the conversions from BVE's coordinates and colours, the layout of a group's key, and the
// few helpers more than one of them calls.
#pragma once

#include "BveSceneActor.h"

#include "HAL/IConsoleManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

class USkyAtmosphereComponent;

DECLARE_LOG_CATEGORY_EXTERN(LogBve, Log, All);

// set by SetupEngineSky, read by ApplySweep; defined in BveSceneActor.cpp
extern TWeakObjectPtr<USkyAtmosphereComponent> GBveAtmosphere;

// BVE: x right, y up, z forward, metres. Unreal: X forward, Y right, Z up, centimetres.
// Both are left-handed, so this is a cyclic swap of axes plus a scale.
inline constexpr int32 kAxis[3] = {2, 0, 1};  // Unreal axis i takes BVE axis kAxis[i]

inline FVector3f ToUnrealVector(const float* V) { return FVector3f(V[2], V[0], V[1]); }

inline FVector3f ToUnrealPosition(const float* V) { return FVector3f(V[2], V[0], V[1]) * 100.f; }

// BVE matrix (row vectors, row-major) -> Unreal matrix, for points converted with ToUnrealPosition.
inline FMatrix ToUnrealMatrix(const float* W)
{
	FMatrix M = FMatrix::Identity;
	for (int32 I = 0; I < 3; ++I)
	{
		for (int32 J = 0; J < 3; ++J)
		{
			M.M[I][J] = W[kAxis[I] * 4 + kAxis[J]];
		}
		M.M[3][I] = W[12 + kAxis[I]] * 100.0;
	}
	return M;
}

// The game's colours are gamma-encoded multipliers; materials want linear values.
inline float GammaToLinear(float V) { return FMath::Pow(FMath::Clamp(V, 0.f, 1.f), 2.2f); }

inline FLinearColor GammaToLinear(const float* C, float Alpha)
{
	return FLinearColor(GammaToLinear(C[0]), GammaToLinear(C[1]), GammaToLinear(C[2]), FMath::Clamp(Alpha, 0.f, 1.f));
}

// An instance flag of this side's own, beside the sender's (blf::InstanceFlags, the low bits; the sender never sets
// this one): the object is fading in, and is listed in the twin of its group (BveSceneActor.h, edge fade).
inline constexpr uint32 kInstFadeTwin = 0x80000000u;
inline constexpr uint64 kFadeKeyBit = 0x40000000u;  // the same in a group's key

// The key of a group: the mesh, the material (28 bits), the sender's two flags, and whether it is the fade twin.
inline uint64 GroupKey(uint32 Mesh, uint32 Material, uint32 Flags)
{
	return ((uint64)Mesh << 32) | (Material & 0x0FFFFFFFu) | ((Flags & 3u) << 28) | ((Flags & kInstFadeTwin) ? kFadeKeyBit : 0);
}

// The luminance the engine takes for EV100 0 (its "LuminanceMax"): 0.78 / the lens attenuation, 1 with the
// engine's setting of today (r.EyeAdaptation.LensAttenuation 0.78; 1.2 with the 0.65 of older versions). Taken
// for 1.2 at first, the law sat a quarter of a stop off its nodes (2026-12-02).
inline float EngineLuminanceMax()
{
	static const IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(TEXT("r.EyeAdaptation.LensAttenuation"));
	return 0.78f / FMath::Max(Var ? Var->GetFloat() : 0.78f, 0.01f);
}

// -BlLook= ([UE] Look): true for the real look. "real" is the default (2026-11-28): anything but "bve" is the
// real look. Read in BeginPlay (what materials need before the first frame) and in SetupLook (bRealLook,
// which stays false until the first frame as before) - one reading of the switch for both.
inline bool RealLookArg()
{
	FString Look;
	FParse::Value(FCommandLine::Get(), TEXT("-BlLook="), Look);
	return !Look.Equals(TEXT("bve"), ESearchCase::IgnoreCase);
}
