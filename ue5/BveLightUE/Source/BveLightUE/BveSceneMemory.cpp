// The scene actor's giving back (BveSceneActor.h, REC_RELEASE in blformat.h): what BVE gave back leaves the maps at
// once, its instance groups are destroyed a few a frame, the places of moving objects that are no longer used are
// taken away, and every 10 s a "memory:" line says what is held and what went.
#include "BveSceneActor.h"
#include "BveSceneActorPrivate.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "HAL/PlatformTime.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "RHIGlobals.h"

// ---------------------------------------------------------------- giving back (REC_RELEASE)

// BVE gave back what no frame has used for a while and lies far away (blformat.h). The maps let go
// at once - a texture keeps BVE's id and may come again in the very next record - and the instance
// groups drawn with a mesh or material that went are destroyed over the next frames (ProcessReleases).
// The engine's garbage collection then frees the meshes, textures and materials nothing holds any more.
void ABveSceneActor::ReleaseRecord(const uint8* Body)
{
	const blf::Release* H = (const blf::Release*)Body;
	const uint32* Ids = (const uint32*)(H + 1);
	TSet<uint32> Set;
	Set.Reserve(H->count);
	for (uint32 I = 0; I < H->count; ++I)
	{
		Set.Add(Ids[I]);
	}
	if (ReleasedMeshIds.Num() + ReleasedMaterialIds.Num() + ReleasedTextureIds.Num() > 300000)  // (only for counting what comes back)
	{
		ReleasedMeshIds.Empty();
		ReleasedMaterialIds.Empty();
		ReleasedTextureIds.Empty();
	}
	switch (H->kind)
	{
	case blf::RELEASE_TEXTURE:
		for (const uint32 Id : Set)
		{
			// (a material still bound to it would keep it alive; BVE gives a texture back only after its materials)
			DropTextureVariants(Id);
			TextureById.Remove(Id);
			TextureMean.Remove(Id);
			TextureAll.Remove(Id);
			TextureShown.Remove(Id);
			TextureCut.Remove(Id);
			TextureSurface.Remove(Id);
			int64 Bytes = 0;
			if (TextureBytes.RemoveAndCopyValue(Id, Bytes))
			{
				TextureBytesHeld -= Bytes;
				ReleasedTotal.TextureBytes += Bytes;
				ReleasedWindow.TextureBytes += Bytes;
				++ReleasedTotal.Textures;
				++ReleasedWindow.Textures;
				ReleasedTextureIds.Add(Id);
			}
		}
		break;
	case blf::RELEASE_MESH:
		for (const uint32 Id : Set)
		{
			MeshById.Remove(Id);
			MeshShapes.Remove(Id);  // (a measurement running on another thread holds its own reference)
			ReleasedMeshIds.Add(Id);
			int64 Bytes = 0;
			if (MeshBytes.RemoveAndCopyValue(Id, Bytes))
			{
				MeshBytesHeld -= Bytes;
				ReleasedTotal.MeshBytes += Bytes;
				ReleasedWindow.MeshBytes += Bytes;
			}
			++ReleasedTotal.Meshes;
			++ReleasedWindow.Meshes;
		}
		for (const TPair<uint64, FGroup>& Pair : Groups)
		{
			if (Set.Contains((uint32)(Pair.Key >> 32)))
			{
				GroupsToDestroy.Add(Pair.Key);
			}
		}
		break;
	case blf::RELEASE_MATERIAL:
		for (const uint32 Id : Set)
		{
			MaterialById.Remove(Id);
			FadeMaterialById.Remove(Id);  // (its fade twin, if it had one)
			MaterialRecords.Remove(Id);
			ReleasedMaterialIds.Add(Id);
			++ReleasedTotal.Materials;
			++ReleasedWindow.Materials;
		}
		for (const TPair<uint64, FGroup>& Pair : Groups)
		{
			if (Set.Contains((uint32)(Pair.Key & 0x0FFFFFFFu)))  // (GroupKey)
			{
				GroupsToDestroy.Add(Pair.Key);
			}
		}
		break;
	default:
		break;
	}
}

void ABveSceneActor::DestroyGroup(FGroup& G, bool bReleased)
{
	if (G.bParked)
	{
		--ParkedGroups;
	}
	for (const uint32 Id : G.KeptIds)
	{
		KeptIdSet.Remove(Id);  // (what it kept goes with it)
	}
	for (UStaticMeshComponent* C : G.Solo)
	{
		if (IsValid(C))
		{
			C->DestroyComponent();
		}
	}
	if (G.bSky && G.SkyMID)
	{
		// the sky of another scenario: its material and its part of the sky light's colour go with it
		const int32 I = SkyMaterials.IndexOfByKey(G.SkyMID);
		if (I != INDEX_NONE)
		{
			SkyMaterials.RemoveAt(I);
			if (SkyBaseTints.IsValidIndex(I))
			{
				SkyBaseTints.RemoveAt(I);
			}
			if (SkyToneRev.IsValidIndex(I))
			{
				SkyToneRev.RemoveAt(I);
			}
		}
		if (G.SkyMeanPart.A > 0.f)
		{
			SkyMeanSum -= G.SkyMeanPart;
			UpdateSkyLightColor();
		}
	}
	if (IsValid(G.Component))
	{
		G.Component->DestroyComponent();
	}
	G.Component = nullptr;
	if (bReleased)
	{
		++ReleasedTotal.Groups;
		++ReleasedWindow.Groups;
	}
}

// Destroying a component unregisters it from the scene (render state, shadows, ray tracing): a few at a
// time, at most ReleaseMs a frame - giving back everything at once once took 110 ms in one frame.
void ABveSceneActor::ProcessReleases()
{
	if (GroupsToDestroy.Num() == 0)
	{
		return;
	}
	const double T0 = FPlatformTime::Seconds();
	int32 Done = 0;     // groups destroyed
	int32 Handled = 0;  // groups destroyed or rebound: both re-create render state, both count against ReleaseMs
	while (GroupsToDestroy.Num() > 0 && (Handled == 0 || FPlatformTime::Seconds() - T0 < ReleaseMs / 1000.0))
	{
		const uint64 Key = GroupsToDestroy.Pop(EAllowShrinking::No);
		if (FGroup* G = Groups.Find(Key))  // (a group of a mesh and a material that both went is listed twice)
		{
			const TObjectPtr<UStaticMesh>* Mesh = MeshById.Find((uint32)(Key >> 32));
			const TObjectPtr<UMaterialInstanceDynamic>* Mat = MaterialById.Find((uint32)(Key & 0x0FFFFFFFu));
			if (Mesh && Mat)
			{
				// Both sent again meanwhile (BVE keeps its copy and sends the same record under the same
				// id when a draw wants it back): the group stays, now drawn with the new objects.
				if (!G->bSky)
				{
					UStaticMesh* NewMesh = Mesh->Get();
					UMaterialInterface* NewMat = Mat->Get();
					// What is fading in is drawn with the material's fade twin, and the old twin went with the old
					// material: a twin group's component, and the components of moving objects that are fading, get
					// the twin of the new one.
					UMaterialInterface* NewFade = (G->bFade || G->SoloFade.Contains(1)) ? FadeMaterialFor((uint32)(Key & 0x0FFFFFFFu)) : nullptr;
					auto Rebind = [&](UStaticMeshComponent* C, UMaterialInterface* Material)
					{
						if (IsValid(C) && C->GetStaticMesh() != NewMesh)
						{
							C->SetStaticMesh(NewMesh);
						}
						if (IsValid(C) && C->GetMaterial(0) != Material)
						{
							C->SetMaterial(0, Material);
						}
					};
					Rebind(G->Component, G->bFade && NewFade ? NewFade : NewMat);
					for (int32 S = 0; S < G->Solo.Num(); ++S)
					{
						const bool bFading = G->SoloFade.IsValidIndex(S) && G->SoloFade[S] != 0;
						if (bFading && !NewFade)
						{
							G->SoloFade[S] = 0;  // (no twin to be had: it goes on with the material itself)
						}
						Rebind(G->Solo[S], bFading && NewFade ? NewFade : NewMat);
					}
				}
				++Handled;
				++ReleasedTotal.Rebound;
				++ReleasedWindow.Rebound;
				continue;
			}
			DestroyGroup(*G);
			Groups.Remove(Key);
			if (Key & kFadeKeyBit)
			{
				FadeGroupKeys.RemoveSingleSwap(Key, EAllowShrinking::No);
			}
			++Done;
			++Handled;
		}
	}
	if (Done > 0)
	{
		Components.RemoveAllSwap([](const TObjectPtr<UInstancedStaticMeshComponent>& C) { return !IsValid(C); }, EAllowShrinking::No);
		SoloComponents.RemoveAllSwap([](const TObjectPtr<UStaticMeshComponent>& C) { return !IsValid(C); }, EAllowShrinking::No);
	}
	const double Ms = (FPlatformTime::Seconds() - T0) * 1000.0;
	TeardownSec += Ms / 1000.0;  // (what is left of ReleaseMs is for the places of moving objects: TrimPlaces)
	ReleasedWindow.WorstMs = FMath::Max(ReleasedWindow.WorstMs, Ms);
	ReleasedTotal.WorstMs = FMath::Max(ReleasedTotal.WorstMs, Ms);
}

void ABveSceneActor::LogMemory(double Now)
{
	if (Now - LastMemoryLog < 10.0)
	{
		return;
	}
	LastMemoryLog = Now;
	// What the scene holds by kind: groups of moving objects and their components of their own, shown or hidden (a
	// hidden one waits for its place to be wanted again or taken away: TrimPlaces), and the instance components that
	// are in the scene with no instance (until they are parked). Until 2026-12-07 the hidden ones and the empty ones
	// piled up by the thousand with every jump.
	int32 MovingGroups = 0, SoloShown = 0, SoloHidden = 0;
	for (const TPair<uint64, FGroup>& Pair : Groups)
	{
		const FGroup& G = Pair.Value;
		if (!G.bDynamic)
		{
			continue;
		}
		++MovingGroups;
		for (const UStaticMeshComponent* C : G.Solo)
		{
			if (!IsValid(C))
			{
				continue;
			}
			if (C->IsVisible())
			{
				++SoloShown;
			}
			else
			{
				++SoloHidden;
			}
		}
	}
	int32 InScene = 0, InSceneEmpty = 0;
	for (const TObjectPtr<UInstancedStaticMeshComponent>& C : Components)
	{
		if (IsValid(C) && C->IsRegistered())
		{
			++InScene;
			InSceneEmpty += C->GetInstanceCount() == 0 ? 1 : 0;
		}
	}
	const FPlatformMemoryStats Mem = FPlatformMemory::GetStats();
	const double MB = 1.0 / (1024.0 * 1024.0);
	UE_LOG(LogBve, Display, TEXT("memory: held textures %d (%.1f MB), meshes %d (%.1f MB), materials %d, groups %d (moving %d), components %d (in the scene %d, empty %d) + solo %d (shown %d, hidden %d) | given back in 10 s: textures %d (%.1f MB), meshes %d (%.1f MB), materials %d, groups %d (rebound %d), longest %.2f ms; since the start: textures %d (%.1f MB), meshes %d (%.1f MB), materials %d, groups %d (rebound %d), longest %.2f ms; %d groups waiting | sent again: textures %d, meshes %d, materials %d (since the start %d / %d / %d) | private %.0f MB, GPU textures %.0f MB"),
		TextureById.Num(), TextureBytesHeld * MB, MeshById.Num(), MeshBytesHeld * MB, MaterialById.Num(), Groups.Num(), MovingGroups, Components.Num(), InScene, InSceneEmpty,
		SoloComponents.Num(), SoloShown, SoloHidden,
		ReleasedWindow.Textures, ReleasedWindow.TextureBytes * MB, ReleasedWindow.Meshes, ReleasedWindow.MeshBytes * MB, ReleasedWindow.Materials, ReleasedWindow.Groups, ReleasedWindow.Rebound, ReleasedWindow.WorstMs,
		ReleasedTotal.Textures, ReleasedTotal.TextureBytes * MB, ReleasedTotal.Meshes, ReleasedTotal.MeshBytes * MB, ReleasedTotal.Materials, ReleasedTotal.Groups, ReleasedTotal.Rebound, ReleasedTotal.WorstMs,
		GroupsToDestroy.Num(), ReleasedWindow.TexturesAgain, ReleasedWindow.MeshesAgain, ReleasedWindow.MaterialsAgain, ReleasedTotal.TexturesAgain, ReleasedTotal.MeshesAgain,
		ReleasedTotal.MaterialsAgain, Mem.UsedVirtual * MB, (double)(GRHIGlobals.NonStreamingTextureMemorySizeInKB + GRHIGlobals.StreamingTextureMemorySizeInKB) / 1024.0);
	ReleasedWindow = FReleaseCount();
}

// Takes the places of a group of moving objects above Keep away, from the top, so that its arrays stay of one length
// whenever the time runs out: Next (this frame's places), Used, SlotIds, SoloFade and Solo, whose components are destroyed.
// Current follows when Next becomes it at the end of the frame - for instances (-BlNoSolo) the instance update
// then removes the ones above. At least one place a frame; otherwise within what ProcessReleases has left of
// ReleaseMs, the rest in the next frames (after a flood of objects that moved for a moment, thousands of
// components were waiting at once).
void ABveSceneActor::TrimPlaces(FGroup& G, int32 Keep)
{
	const double T0 = FPlatformTime::Seconds();
	const double Budget = ReleaseMs / 1000.0 - TeardownSec;
	int32 Num = G.Next.Num();
	while (Num > Keep && (PlacesTrimmed == 0 || FPlatformTime::Seconds() - T0 < Budget))
	{
		--Num;
		while (G.Solo.Num() > Num)
		{
			UStaticMeshComponent* C = G.Solo.Pop(EAllowShrinking::No);
			if (IsValid(C))
			{
				C->DestroyComponent();  // (out of SoloComponents at the end of the frame's update, all at once)
			}
		}
		++PlacesTrimmed;
	}
	G.Next.SetNum(Num, EAllowShrinking::No);
	G.Used.SetNum(Num, EAllowShrinking::No);
	G.SlotIds.SetNum(Num, EAllowShrinking::No);
	G.SoloFade.SetNum(FMath::Min(G.SoloFade.Num(), Num), EAllowShrinking::No);
	TeardownSec += FPlatformTime::Seconds() - T0;
}
