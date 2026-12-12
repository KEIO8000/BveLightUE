// How much of the sky the camera's place is open to (BveSceneActor.h, Enclosed / SkyOpen): a few rays cast through
// the scene's triangles on a pool thread, a measurement at a time.
#include "BveSceneActor.h"
#include "BveSceneActorPrivate.h"

#include "Async/Async.h"
#include "Engine/DirectionalLight.h"

// Casts a few rays from above the own train's roof towards the sky and counts how many are stopped
// by the route's objects.
void ABveSceneActor::MeasureEnclosure(const blf::Frame* Frame, const blf::Instance* Instances)
{
	// Straight up, steeply ahead / behind / to the sides, and a ring of low rays all around. Under
	// a bridge or a station roof the low ones get out between the pillars; in a tunnel none does.
	// The rays are cast on another thread: at a station with detailed structures one measurement can
	// take many milliseconds, and on the game thread the picture stuttered.
	if (EnclosureFuture.IsValid())
	{
		if (!EnclosureFuture.IsReady())
		{
			return;
		}
		const FVector2f R = EnclosureFuture.Get();
		EnclosureFuture.Reset();
		// only "mostly closed in" counts: under a station roof or a bridge it is still day
		// from 0.88: an underground stop is closed in all round, a platform roof leaves a little more open
		EnclosedTarget = FMath::SmoothStep(0.88f, 1.0f, R.X);
		SkyOpenTarget = 1.f - R.X;
		AheadTarget = FMath::Max(EnclosedTarget, FMath::SmoothStep(0.9f, 1.0f, R.Y));  // every ray but one shut in
	}
	FEnclosureJob Job;
	FVector* Dirs = Job.Dirs;
	const FVector Up(0, 0, 1);
	const FVector Forward = FVector::VectorPlaneProject(CameraToWorldMatrix.GetUnitAxis(EAxis::X), Up).GetSafeNormal();
	const FVector Right = FVector::CrossProduct(Up, Forward);
	int32 Rays = 0;
	Dirs[Rays++] = Up;
	Dirs[Rays++] = (Up * 0.71 + Forward * 0.71).GetSafeNormal();
	Dirs[Rays++] = (Up * 0.71 - Forward * 0.71).GetSafeNormal();
	Dirs[Rays++] = (Up * 0.5 + Right * 0.87).GetSafeNormal();
	Dirs[Rays++] = (Up * 0.5 - Right * 0.87).GetSafeNormal();
	for (float Az : {25.f, -25.f, 55.f, -55.f, 90.f, -90.f, 125.f, -125.f})
	{
		const float A = FMath::DegreesToRadians(Az);
		// almost level: under a wide bridge the light comes in from the sides, just above the horizon
		Dirs[Rays++] = (Up * 0.07 + Forward * FMath::Cos(A) + Right * FMath::Sin(A)).GetSafeNormal();
	}
	if (Frame->hasSun)
	{
		const FVector ToSun = -FVector(ToUnrealVector(Frame->sunDir)).GetSafeNormal();
		if (ToSun.Z > 0.1)
		{
			Dirs[Rays++] = ToSun;
		}
	}
	// Two passes. From 1.8 m above the eye (above the roof of the own train, which is part of the
	// "route" while it stands still). And from the eye itself, counting only what is further than
	// 1.5 m away (not the cab) and without the ray straight up: a subway tunnel's ceiling can be lower
	// than 1.8 m above the eye, so the first pass alone would see open sky there.
	// A third pass looks at a point 40 m ahead: is the camera looking into a tunnel? (Only the fill
	// light uses it: what lies ahead must not be black while the camera is still outside.)
	Job.Rays = Rays;
	Job.bAhead = FillSun != nullptr && bLightFollowsEnclosure;  // (the game look's fill light; not in the real look)
	Job.Origin = CameraToWorldMatrix.GetOrigin();
	Job.Forward = Forward;
	Job.Items.Reserve(Frame->instanceCount);
	for (uint32 I = 0; I < Frame->instanceCount; ++I)
	{
		const blf::Instance& In = Instances[I];
		if (In.flags & (blf::INST_SKY | blf::INST_DYNAMIC))
		{
			continue;
		}
		const TSharedPtr<FMeshShape, ESPMode::ThreadSafe>* Shape = MeshShapes.Find(In.mesh);
		if (!Shape)
		{
			continue;
		}
		if (const blf::Material* Mat = MaterialRecords.Find(In.material))
		{
			if (Mat->blendClass == blf::BLEND_TRANSLUCENT || Mat->blendClass == blf::BLEND_ADDITIVE)
			{
				continue;  // glass does not make it dark
			}
		}
		Job.Items.Add({*Shape, ToUnrealMatrix(In.world)});
	}
	EnclosureFuture = Async(EAsyncExecution::ThreadPool, [Job = MoveTemp(Job)]() { return ComputeEnclosure(Job); });
}

// The ray casting itself; runs on a pool thread and touches nothing but its job.
FVector2f ABveSceneActor::ComputeEnclosure(const FEnclosureJob& Job)
{
	const FVector* Dirs = Job.Dirs;
	const int32 Rays = Job.Rays;
	const int32 kMaxRays = 16;
	const FVector& Forward = Job.Forward;
	const double MaxDist = 30000.0;  // 300 m
	float Best = 0.f, Ahead = 0.f;
	for (int32 Pass = 0; Pass < (Job.bAhead ? 3 : 2); ++Pass)
	{
	const FVector Origin = Job.Origin + (Pass == 2 ? Forward * 4000.0 + FVector(0, 0, 50.0) : FVector(0, 0, Pass == 0 ? 180.0 : 0.0));
	const float MinHit = Pass != 1 ? 0.f : float(150.0 / MaxDist);  // the steep rays meet a low ceiling about 2 m away
	bool Blocked[kMaxRays] = {};
	for (const FEnclosureJob::FItem& Item : Job.Items)
	{
		const FMeshShape* Shape = Item.Shape.Get();
		const FMatrix& M = Item.World;
		const FVector C = FVector(M.TransformPosition(FVector(Shape->Center)));
		const double R = Shape->Radius * M.GetMaximumAxisScale();
		const FVector OC = C - Origin;
		bool bAny = false;
		for (int32 K = 0; K < Rays; ++K)
		{
			if (Blocked[K])
			{
				continue;
			}
			const double T = FVector::DotProduct(OC, Dirs[K]);
			if (T > -R && T < MaxDist + R && (OC - Dirs[K] * T).SizeSquared() <= R * R)
			{
				bAny = true;
				break;
			}
		}
		if (!bAny)
		{
			continue;
		}
		const FMatrix Inv = M.InverseFast();
		const FVector3f LO = FVector3f(FVector(Inv.TransformPosition(Origin)));
		for (int32 K = 0; K < Rays; ++K)
		{
			if (Blocked[K])
			{
				continue;
			}
			const FVector3f LD = FVector3f(FVector(Inv.TransformVector(Dirs[K] * MaxDist)));  // local ray: LO + t * LD, t in [0, 1]
			const TArray<FVector3f>& P = Shape->Positions;
			const TArray<uint32>& Ix = Shape->Indices;
			for (int32 T = 0; T + 2 < Ix.Num(); T += 3)
			{
				if (Ix[T] >= (uint32)P.Num() || Ix[T + 1] >= (uint32)P.Num() || Ix[T + 2] >= (uint32)P.Num())
				{
					continue;
				}
				const FVector3f& A = P[Ix[T]];
				const FVector3f E1 = P[Ix[T + 1]] - A, E2 = P[Ix[T + 2]] - A;
				const FVector3f PV = FVector3f::CrossProduct(LD, E2);
				const float Det = FVector3f::DotProduct(E1, PV);
				if (FMath::Abs(Det) < 1e-12f)
				{
					continue;
				}
				const float InvDet = 1.f / Det;
				const FVector3f TV = LO - A;
				const float U = FVector3f::DotProduct(TV, PV) * InvDet;
				if (U < 0.f || U > 1.f)
				{
					continue;
				}
				const FVector3f QV = FVector3f::CrossProduct(TV, E1);
				const float V = FVector3f::DotProduct(LD, QV) * InvDet;
				if (V < 0.f || U + V > 1.f)
				{
					continue;
				}
				const float Hit = FVector3f::DotProduct(E2, QV) * InvDet;
				// The ring of nearly level rays only counts what is near: a tunnel wall is, the buildings
				// and bridges of a town are mostly not. Along the track (+-25 degrees, K 5-6) 60 m - a
				// station's ceiling can be met that far ahead; to the sides (55-125 degrees, K 7-12) 30 m -
				// tunnel walls are near, while with a longer reach the posts, signs and roofs of a station
				// around the track would shut every side ray and turn it into a tunnel (dark, sky light down).
				const float Reach = (K >= 5 && K < 13) ? (K >= 7 ? float(3000.0 / MaxDist) : float(6000.0 / MaxDist)) : 1.f;
				if (Hit > MinHit && Hit < Reach)
				{
					Blocked[K] = true;
					break;
				}
			}
		}
	}
	int32 Count = 0;
	const int32 First = Pass == 1 ? 1 : 0;  // Dirs[0] is straight up
	for (int32 K = First; K < Rays; ++K)
	{
		Count += Blocked[K] ? 1 : 0;
	}
	(Pass == 2 ? Ahead : Best) = FMath::Max(Pass == 2 ? Ahead : Best, (float)Count / (Rays - First));
	}
	return FVector2f(Best, Ahead);
}
