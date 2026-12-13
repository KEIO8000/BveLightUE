// The scene actor's resources (BveSceneActor.h): the textures, materials and meshes BVE sends, made into engine
// objects as they come - the parent materials, a texture's second object for a second wrap setting, the
// reflectance rule on a material's colour, and the fade twin of a material (edge fade).
#include "BveSceneActor.h"
#include "BveSceneActorPrivate.h"

#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "MeshDescription.h"
#include "StaticMeshAttributes.h"
#include "StaticMeshOperations.h"
#include "TextureResource.h"

namespace
{
TextureAddress ToAddress(uint32 D3DAddress)
{
	switch (D3DAddress)
	{
	case 2: return TA_Mirror;
	case 3:
	case 4: return TA_Clamp;
	default: return TA_Wrap;
	}
}
}  // namespace

// bFade: the parent's fade twin (M_Bve_..._Fade, tools/ue5/create_materials.py), for objects that are fading in.
// An application packaged before the twins existed has none: no error then, the caller switches the fade off.
UMaterialInterface* ABveSceneActor::ParentMaterial(uint32 BlendClass, uint32 Flags, bool bFade) const
{
	static const TCHAR* BlendNames[] = {TEXT("Opaque"), TEXT("Masked"), TEXT("Translucent"), TEXT("Additive")};
	const bool bLit = (Flags & blf::MAT_LIT) != 0 && BlendClass != blf::BLEND_ADDITIVE;
	const FString Name = FString::Printf(TEXT("M_Bve_%s_%s%s%s"), bLit ? TEXT("Lit") : TEXT("Unlit"),
		BlendNames[FMath::Min<uint32>(BlendClass, 3)], (Flags & blf::MAT_TWO_SIDED) ? TEXT("_2S") : TEXT(""), bFade ? TEXT("_Fade") : TEXT(""));
	const FString Path = FString::Printf(TEXT("/Game/BVE/Materials/%s.%s"), *Name, *Name);
	UMaterialInterface* M = LoadObject<UMaterialInterface>(nullptr, *Path, FStringView(), bFade ? (uint32)(LOAD_NoWarn | LOAD_Quiet) : (uint32)LOAD_None);
	if (!M && !bFade)
	{
		UE_LOG(LogBve, Error, TEXT("parent material missing: %s"), *Path);
	}
	return M;
}

// The texture object a material draws with: wrap or clamp at the texture's edges, as the game draws with
// this material. In the engine that setting belongs to the texture (its sampler is made with its resource),
// so a texture the game draws both ways gets a second texture object for the second setting - before, the
// one object took the setting of whichever material came last, for all of them (review 2026-12-04; a pole
// whose texture is clamped showed the filler colour of the texture's far edge when it wrapped).
UTexture2D* ABveSceneActor::TextureFor(const blf::Material& Record)
{
	TObjectPtr<UTexture2D>* Found = TextureById.Find(Record.texture);
	UTexture2D* Base = Found ? Found->Get() : nullptr;
	if (!Base)
	{
		return nullptr;
	}
	const TextureAddress X = ToAddress(Record.addrU), Y = ToAddress(Record.addrV);
	if (Base->AddressX == X && Base->AddressY == Y)
	{
		TextureModeClaimed.Add(Record.texture);
		return Base;
	}
	if (!TextureModeClaimed.Contains(Record.texture))
	{
		// its first material: the texture itself takes the setting
		TextureModeClaimed.Add(Record.texture);
		Base->AddressX = X;
		Base->AddressY = Y;
		Base->UpdateResource();
		return Base;
	}
	const uint64 Key = ((uint64)Record.texture << 8) | ((uint64)X << 4) | (uint64)Y;
	if (TObjectPtr<UTexture2D>* Variant = TextureVariants.Find(Key))
	{
		return Variant->Get();
	}
	// the same picture once more, with the other setting (the copy the engine keeps of a run-time texture's levels)
	FTexturePlatformData* Src = Base->GetPlatformData();
	UTexture2D* Tex = Src ? UTexture2D::CreateTransient(Base->GetSizeX(), Base->GetSizeY(), PF_B8G8R8A8) : nullptr;
	if (!Tex)
	{
		return Base;
	}
	Tex->SRGB = Base->SRGB;
	Tex->NeverStream = true;
	FTexturePlatformData* Dst = Tex->GetPlatformData();
	for (int32 L = 0; L < Src->Mips.Num(); ++L)
	{
		FByteBulkData& From = Src->Mips[L].BulkData;
		const int64 Bytes = From.GetBulkDataSize();
		const void* Pixels = From.LockReadOnly();
		if (!Pixels || Bytes <= 0)
		{
			From.Unlock();
			UE_LOG(LogBve, Warning, TEXT("texture %u is drawn with two wrap settings, but its levels are not there to copy: it keeps the first"), Record.texture);
			return Base;
		}
		if (L > 0)
		{
			Dst->Mips.Add(new FTexture2DMipMap(Src->Mips[L].SizeX, Src->Mips[L].SizeY, 1));
		}
		FByteBulkData& To = Dst->Mips[L].BulkData;
		To.Lock(LOCK_READ_WRITE);
		FMemory::Memcpy(To.Realloc(Bytes), Pixels, Bytes);
		To.Unlock();
		From.Unlock();
	}
	Tex->AddressX = X;
	Tex->AddressY = Y;
	Tex->UpdateResource();
	TextureVariants.Add(Key, Tex);
	TextureBytesHeld += TextureBytes.FindRef(Record.texture);
	UE_LOG(LogBve, Display, TEXT("texture %u is drawn with a second wrap setting (%d %d): a second texture object for it (%d in all)"), Record.texture, (int32)X, (int32)Y,
		TextureVariants.Num());
	return Tex;
}

// The second objects of a texture (TextureFor) go with it: when it is given back or sent again.
void ABveSceneActor::DropTextureVariants(uint32 Id)
{
	TextureModeClaimed.Remove(Id);
	for (auto It = TextureVariants.CreateIterator(); It; ++It)
	{
		if ((uint32)(It.Key() >> 8) == Id)
		{
			TextureBytesHeld -= TextureBytes.FindRef(Id);
			It.RemoveCurrent();
		}
	}
}

void ABveSceneActor::BindTexture(UMaterialInstanceDynamic* Material, const blf::Material& Record)
{
	if (UTexture2D* Tex = TextureFor(Record))
	{
		Material->SetTextureParameterValue(TEXT("Tex"), Tex);
	}
}

void ABveSceneActor::AddTexture(const uint8* Body)
{
	const blf::Texture* H = (const blf::Texture*)Body;
	const uint8* Pixels = Body + sizeof(blf::Texture) + ((H->nameBytes + 3) & ~3u);
	if (H->width == 0 || H->height == 0 || H->mips == 0)
	{
		// a record without texels is a fault on BVE's side (0.2.0-0.2.3 sent every texture with 0 levels, and the
		// scene went untextured without a word): said for the first few; the rest show only as a lower textures= in
		// the link line (it counts the textures made)
		static int32 Dropped = 0;
		if (++Dropped <= 5)
		{
			UE_LOG(LogBve, Warning, TEXT("texture %u dropped: its record says %ux%u with %u levels (no texels to use)"), H->id, H->width, H->height, H->mips);
		}
		return;
	}
	UTexture2D* Tex = UTexture2D::CreateTransient(H->width, H->height, PF_B8G8R8A8);
	if (!Tex)
	{
		return;
	}
	{
		// The mean colour in linear light, from the full-size level (at most about 4000 texels of it): of
		// everything, and of what shows (weighted by alpha - the transparent part of a cut-out texture is
		// usually filled with black, which says nothing about the surface).
		const uint32 StepX = FMath::Max<uint32>(1, H->width / 64), StepY = FMath::Max<uint32>(1, H->height / 64);
		double All[3] = {0, 0, 0}, Shown[3] = {0, 0, 0}, Cut[3] = {0, 0, 0}, Alpha = 0;
		// the same of the surface alone: without the texels that are black on purpose (BveSceneActor.h AlbedoBlack)
		double SAll[3] = {0, 0, 0}, SShown[3] = {0, 0, 0}, SCut[3] = {0, 0, 0}, SAlpha = 0;
		int32 N = 0, NCut = 0, SN = 0, SNCut = 0;
		for (uint32 Y = StepY / 2; Y < H->height; Y += StepY)
		{
			const uint8* Row = Pixels + (int64)Y * H->width * 4;
			for (uint32 X = StepX / 2; X < H->width; X += StepX)
			{
				const uint8* P = Row + X * 4;
				const float A = P[3] / 255.f;
				const bool bDrawn = P[3] >= 128;  // (the cut-out materials clip at 0.5)
				float Lum = 0.f, V3[3];
				for (int32 C = 0; C < 3; ++C)
				{
					// (the texture is uploaded as sRGB: the same curve the GPU decodes it with - a plain 2.2 power
					// reads the darkest texels five times too dark, and the rule then lifts them far past its floor)
					const float V = FLinearColor::sRGBToLinearTable[P[2 - C]];
					All[C] += V;
					Shown[C] += V * A;
					Cut[C] += bDrawn ? V : 0.f;
					Lum += V * (C == 0 ? 0.2126f : C == 1 ? 0.7152f : 0.0722f);
					V3[C] = V;
				}
				if (Lum >= AlbedoBlack)
				{
					for (int32 C = 0; C < 3; ++C)
					{
						SAll[C] += V3[C];
						SShown[C] += V3[C] * A;
						SCut[C] += bDrawn ? V3[C] : 0.f;
					}
					SAlpha += A;
					SNCut += bDrawn ? 1 : 0;
					++SN;
				}
				Alpha += A;
				NCut += bDrawn ? 1 : 0;
				++N;
			}
		}
		if (NCut > 0)
		{
			TextureCut.Add(H->id, FLinearColor((float)(Cut[0] / NCut), (float)(Cut[1] / NCut), (float)(Cut[2] / NCut), (float)NCut / N));
		}
		else
		{
			TextureCut.Remove(H->id);
		}
		if (N > 0)
		{
			TextureAll.Add(H->id, FLinearColor((float)(All[0] / N), (float)(All[1] / N), (float)(All[2] / N), 1.f));
			const double W = FMath::Max(Alpha, 1.0e-6);
			TextureShown.Add(H->id, FLinearColor((float)(Shown[0] / W), (float)(Shown[1] / W), (float)(Shown[2] / W), (float)(Alpha / N)));
			FSurfaceMean S;
			S.bAll = SN > 0;
			S.bShown = SAlpha > 1.0e-6;
			S.bCut = SNCut > 0;
			if (S.bAll) S.All = FLinearColor((float)(SAll[0] / SN), (float)(SAll[1] / SN), (float)(SAll[2] / SN), 1.f);
			if (S.bShown) S.Shown = FLinearColor((float)(SShown[0] / SAlpha), (float)(SShown[1] / SAlpha), (float)(SShown[2] / SAlpha), 1.f);
			if (S.bCut) S.Cut = FLinearColor((float)(SCut[0] / SNCut), (float)(SCut[1] / SNCut), (float)(SCut[2] / SNCut), 1.f);
			TextureSurface.Add(H->id, S);
		}
	}
	Tex->SRGB = true;
	Tex->NeverStream = true;
	FTexturePlatformData* Data = Tex->GetPlatformData();
	uint32 W = H->width, Ht = H->height;
	int64 AllBytes = 0;
	for (uint32 L = 0; L < H->mips; ++L)
	{
		const int64 Bytes = (int64)W * Ht * 4;
		AllBytes += Bytes;
		if (L > 0)
		{
			Data->Mips.Add(new FTexture2DMipMap(W, Ht, 1));
		}
		if (L + 1 == H->mips)
		{
			// the smallest level is the average colour of the texture (for the sky: the colour of its light)
			TextureMean.Add(H->id, FLinearColor::FromSRGBColor(FColor(Pixels[2], Pixels[1], Pixels[0], 255)));
		}
		FByteBulkData& Bulk = Data->Mips[L].BulkData;
		Bulk.Lock(LOCK_READ_WRITE);
		FMemory::Memcpy(Bulk.Realloc(Bytes), Pixels, Bytes);
		Bulk.Unlock();
		Pixels += Bytes;
		W = FMath::Max<uint32>(W >> 1, 1);
		Ht = FMath::Max<uint32>(Ht >> 1, 1);
	}
	DropTextureVariants(H->id);  // (sent again: what was made of the old contents goes)
	for (const TPair<uint32, blf::Material>& M : MaterialRecords)
	{
		if (M.Value.texture == H->id)  // a material is already waiting for it: its address mode from the start
		{
			Tex->AddressX = ToAddress(M.Value.addrU);
			Tex->AddressY = ToAddress(M.Value.addrV);
			TextureModeClaimed.Add(H->id);
			break;
		}
	}
	Tex->UpdateResource();
	TextureById.Add(H->id, Tex);
	{
		int64& Held = TextureBytes.FindOrAdd(H->id);  // sent again with new contents: replaces the old one
		TextureBytesHeld += AllBytes - Held;
		Held = AllBytes;
		if (ReleasedTextureIds.Remove(H->id) > 0)
		{
			++ReleasedTotal.TexturesAgain;
			++ReleasedWindow.TexturesAgain;
		}
	}

	// materials that arrived before their texture, or use a texture that was sent again
	for (const TPair<uint32, blf::Material>& M : MaterialRecords)
	{
		if (M.Value.texture == H->id)
		{
			// (the material and, if it has one, its fade twin: whatever is set on one is set on both)
			for (TObjectPtr<UMaterialInstanceDynamic>* MID : {MaterialById.Find(M.Key), FadeMaterialById.Find(M.Key)})
			{
				if (MID)
				{
					(*MID)->SetTextureParameterValue(TEXT("Tex"), TextureFor(M.Value));  // (its own object if it wraps differently)
					if (AlbedoMin > 0.f)
					{
						(*MID)->SetVectorParameterValue(TEXT("Tint"), TintFor(M.Value));  // (the reflectance rule needs the texture's mean)
					}
				}
			}
		}
	}
}

// The factor that brings a lit material's mean colour up to AlbedoMin (BveSceneActor.h AlbedoMin); 1 for
// everything else.
float ABveSceneActor::AlbedoGainFor(const blf::Material& M) const
{
	if (AlbedoMin <= 0.f || !(M.flags & blf::MAT_LIT) || M.blendClass == blf::BLEND_ADDITIVE)
	{
		return 1.f;
	}
	FLinearColor Mean = FLinearColor::White;  // no texture: the material's colour is the surface's
	if (M.texture != blf::kNone)
	{
		// what the material shows of the texture: all of it, what its cut-out leaves, or weighted by its alpha.
		// The cut-out clips the texture's alpha times the material's at 0.5, and TextureCut knows the texture's
		// alpha alone: a material with an alpha of its own below 1 cuts at other texels, so it takes the
		// alpha-weighted mean instead (close enough for a floor on the mean colour; alpha 1 is the usual case).
		const bool bCutByTexture = M.blendClass == blf::BLEND_MASKED && M.diffuse[3] >= 0.999f;
		// The mean is taken of the surface alone, without the texels that are black on purpose. Authors paint
		// black what must not show - the gaps of a car's underframe behind its equipment, the ground beneath a
		// car where its shadow lies (black, with a rim fading to grey). Counted in, the black pulled the mean
		// down and the factor up: the shadow's grey rim was raised to white, a white band beside every car.
		// Without it, the floor lifts what the author painted (the equipment, the rim) to where a dark surface
		// is in the world. A texture that is black all over has no surface to lift and is left as it is.
		const FSurfaceMean* S = TextureSurface.Find(M.texture);
		if (!S)
		{
			return 1.f;  // not arrived yet (AddTexture sets the tint again)
		}
		const bool bHas = M.blendClass == blf::BLEND_OPAQUE ? S->bAll : bCutByTexture ? S->bCut : S->bShown;
		if (!bHas)
		{
			return 1.f;  // all black, or nothing of it is drawn
		}
		Mean = M.blendClass == blf::BLEND_OPAQUE ? S->All : bCutByTexture ? S->Cut : S->Shown;
	}
	const FLinearColor D = GammaToLinear(M.diffuse, 1.f);
	const float A = 0.2126f * Mean.R * D.R + 0.7152f * Mean.G * D.G + 0.0722f * Mean.B * D.B;
	if (A >= AlbedoMin || A < AlbedoBlack || A <= 1.0e-7f)
	{
		return 1.f;
	}
	return AlbedoMin / A;
}

// What a material's "Tint" is set to: its colour, with what the kinds of material need.
FLinearColor ABveSceneActor::TintFor(const blf::Material& M) const
{
	FLinearColor Tint = GammaToLinear(M.diffuse, M.diffuse[3]);
	if (!(M.flags & blf::MAT_LIT) || M.blendClass == blf::BLEND_ADDITIVE)
	{
		// Drawn without lighting, the game shows the texture as it is: as bright as a lit surface in
		// full sun. Such surfaces (lamps, signals, signs) also light their surroundings here.
		const float Gain = UnlitGain * (1.f + M.emissiveGain);
		Tint.R *= Gain;
		Tint.G *= Gain;
		Tint.B *= Gain;
	}
	else
	{
		const float Gain = AlbedoGainFor(M);
		Tint.R *= Gain;
		Tint.G *= Gain;
		Tint.B *= Gain;
	}
	if (M.blendClass == blf::BLEND_TRANSLUCENT && M.diffuse[3] < 0.999f &&
		(!(M.flags & blf::MAT_LIT) || FMath::Max3(M.emissive[0], M.emissive[1], M.emissive[2]) > 0.5f))
	{
		// A glowing surface the game fades with its material's alpha (the glow of a signal fades out
		// near the train, where it is meant to be invisible). The game blends display values, the
		// engine blends light: something bright over a dark background at alpha a shows as a x bright
		// on the screen, which is a^2.2 of its light. Unchanged, a nearly transparent glow would show
		// as a visible disc in a dark tunnel.
		Tint.A = FMath::Pow(M.diffuse[3], 2.2f);
	}
	return Tint;
}

// The game lights a surface with "ambient + sun". The sun (with shadows) and the light of the
// sky come from the engine; the game's ambient term is added as a floor on top, so that places the
// engine's light cannot reach (tunnels, deep shade) look like the route's author set them up
// instead of black.
FLinearColor ABveSceneActor::EmissiveFor(const blf::Material& M) const
{
	if (!(M.flags & blf::MAT_LIT))
	{
		return FLinearColor::Black;  // drawn without lighting: its colour is all there is (the parent material has no such input)
	}
	const FLinearColor D = GammaToLinear(M.diffuse, 1.f);
	// the floor, plus the glow a rule gives the texture (docs/LIGHTS.md): light of the dark part of the world
	const float Glow = M.emissiveGain * Units;  // (the floor is in the engine's units already, through SunLuxBase)
	return FLinearColor(D.R * (AmbientFloor.R + Glow), D.G * (AmbientFloor.G + Glow), D.B * (AmbientFloor.B + Glow));
}

// The material's own glow, as the route's author set it. The game adds it as a colour on the
// screen, whatever the light: the parent material multiplies it by InvExposure, so that it looks
// the same in daylight and in the dark (stage 2).
FLinearColor ABveSceneActor::EmissiveDisplayFor(const blf::Material& M) const
{
	if (!(M.flags & blf::MAT_LIT))
	{
		return FLinearColor::Black;
	}
	// A lit surface that also glows by itself (tunnel walls are often made that way, so that
	// they show in the game's dim tunnels): LitGlowScale says how much of it is kept.
	return GammaToLinear(M.emissive, 1.f) * LitGlowScale;
}

void ABveSceneActor::AddMaterial(const uint8* Body)
{
	const blf::Material& M = *(const blf::Material*)Body;
	UMaterialInterface* Parent = ParentMaterial(M.blendClass, M.flags);
	if (!Parent)
	{
		return;
	}
	UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(Parent, this);
	if (AlbedoMin > 0.f)
	{
		const float Gain = AlbedoGainFor(M);
		if (Gain > 1.001f)
		{
			// (every strong lift is logged: those are the ones that can show what the texture hides)
			if (AlbedoLifted++ < 40 || Gain >= 8.f)
			{
				UE_LOG(LogBve, Display, TEXT("reflectance: material %u (texture %u, blend %u, lit %d) mean %.4f, x %.1f"), M.id, M.texture,
					(uint32)M.blendClass, (M.flags & blf::MAT_LIT) ? 1 : 0, AlbedoMin / Gain, Gain);
			}
		}
	}
	SetMaterialParameters(MID, M);
	MaterialRecords.Add(M.id, M);
	MaterialById.Add(M.id, MID);
	// (sent again under its number: a fade twin made of the old record goes; the next object that fades gets a new one)
	FadeMaterialById.Remove(M.id);
	if (ReleasedMaterialIds.Remove(M.id) > 0)
	{
		++ReleasedTotal.MaterialsAgain;
		++ReleasedWindow.MaterialsAgain;
	}
}

// What a material instance is given from its record. One function for a material and for its fade twin (the twin's
// parent has the same parameters, and "Coverage" besides, which is not set here: it is each object's own).
void ABveSceneActor::SetMaterialParameters(UMaterialInstanceDynamic* MID, const blf::Material& M)
{
	MID->SetVectorParameterValue(TEXT("Tint"), TintFor(M));
	MID->SetVectorParameterValue(TEXT("EmissiveTint"), EmissiveFor(M));
	if (M.flags & blf::MAT_LIT)
	{
		const FLinearColor Glow = EmissiveDisplayFor(M);
		if (Glow.R + Glow.G + Glow.B > 0.f)
		{
			MID->SetVectorParameterValue(TEXT("EmissiveDisplay"), Glow);
		}
	}
	if (SpecularLevel > 0.f && (M.flags & blf::MAT_LIT))
	{
		MID->SetScalarParameterValue(TEXT("Specular"), SpecularLevel);
	}
	if ((M.flags & blf::MAT_HOT_GLOW) && (M.flags & blf::MAT_LIT))
	{
		// a lamp painted into the texture: its nearly white texels shine (the light itself is placed by the sender)
		MID->SetScalarParameterValue(TEXT("HotGlow"), PaintedGlow * Units);
	}
	if (BumpScale > 0.f && (M.flags & blf::MAT_LIT) && M.blendClass != blf::BLEND_TRANSLUCENT && M.blendClass != blf::BLEND_ADDITIVE)
	{
		MID->SetScalarParameterValue(TEXT("BumpScale"), BumpScale);
	}
	BindTexture(MID, M);
}

// The fade twin of a material: an instance of the parent's twin with the material's own parameters, made when an
// object drawn with it first fades in (most materials never have one). Null when the material has gone, or when
// there is no twin parent for its kind (BeginPlay has loaded all of them, or switched the edge fade off: not
// expected). The object then appears at once; counted, and said in the log the first time.
UMaterialInstanceDynamic* ABveSceneActor::FadeMaterialFor(uint32 Id)
{
	if (TObjectPtr<UMaterialInstanceDynamic>* Found = FadeMaterialById.Find(Id))
	{
		return Found->Get();
	}
	const blf::Material* Record = MaterialRecords.Find(Id);
	UMaterialInterface* Parent = Record ? ParentMaterial(Record->blendClass, Record->flags, /*bFade*/ true) : nullptr;
	if (!Parent)
	{
		if (++FadeNoTwinTotal == 1)
		{
			UE_LOG(LogBve, Warning, TEXT("edge fade: no fade material for material %u (%s): what is drawn with it appears at once (counted as fadeNoTwin in the link line)"), Id,
				Record ? TEXT("no twin parent for its kind") : TEXT("the material is not there"));
		}
		return nullptr;
	}
	UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(Parent, this);
	SetMaterialParameters(MID, *Record);
	FadeMaterialById.Add(Id, MID);
	return MID;
}

void ABveSceneActor::AddMesh(const uint8* Body)
{
	const blf::Mesh* H = (const blf::Mesh*)Body;
	const float* Pos = (const float*)(Body + sizeof(blf::Mesh) + ((H->nameBytes + 3) & ~3u));
	const float* Nrm = (H->flags & blf::MESH_NORMALS) ? Pos + 3 * H->vertexCount : nullptr;
	const float* UV = (H->flags & blf::MESH_UVS) ? Pos + (Nrm ? 6 : 3) * H->vertexCount : nullptr;
	const uint32* Idx = (const uint32*)(Pos + ((Nrm ? 6 : 3) + (UV ? 2 : 0)) * H->vertexCount);

	FMeshDescription MD;
	FStaticMeshAttributes Attr(MD);
	Attr.Register();
	TVertexAttributesRef<FVector3f> Positions = Attr.GetVertexPositions();
	TVertexInstanceAttributesRef<FVector3f> Normals = Attr.GetVertexInstanceNormals();
	TVertexInstanceAttributesRef<FVector2f> UVs = Attr.GetVertexInstanceUVs();
	MD.ReserveNewVertices(H->vertexCount);
	MD.ReserveNewVertexInstances(H->indexCount);
	MD.ReserveNewPolygons(H->indexCount / 3);
	MD.ReserveNewEdges(H->indexCount);
	const FPolygonGroupID Group = MD.CreatePolygonGroup();
	Attr.GetPolygonGroupMaterialSlotNames()[Group] = TEXT("M0");

	TArray<FVertexID> Verts;
	Verts.SetNumUninitialized(H->vertexCount);
	for (uint32 V = 0; V < H->vertexCount; ++V)
	{
		Verts[V] = MD.CreateVertex();
		Positions[Verts[V]] = ToUnrealPosition(Pos + 3 * V);
	}
	int32 Made = 0;
	for (uint32 I = 0; I + 2 < H->indexCount; I += 3)
	{
		// Unreal's front faces wind the other way round than Direct3D 9's
		const uint32 A = Idx[I], B = Idx[I + (bFlipWinding ? 2 : 1)], C = Idx[I + (bFlipWinding ? 1 : 2)];
		if (A >= H->vertexCount || B >= H->vertexCount || C >= H->vertexCount || A == B || B == C || A == C)
		{
			continue;
		}
		FVertexInstanceID Inst[3];
		const uint32 Src[3] = {A, B, C};
		for (int32 K = 0; K < 3; ++K)
		{
			Inst[K] = MD.CreateVertexInstance(Verts[Src[K]]);
			if (Nrm)
			{
				Normals[Inst[K]] = ToUnrealVector(Nrm + 3 * Src[K]).GetSafeNormal(1e-8f, FVector3f::UpVector);
			}
			if (UV)
			{
				UVs.Set(Inst[K], 0, FVector2f(UV[2 * Src[K]], UV[2 * Src[K] + 1]));
			}
		}
		MD.CreateTriangle(Group, {Inst[0], Inst[1], Inst[2]});
		++Made;
	}
	if (Made == 0)
	{
		return;
	}
	Triangles += Made;
	if (H->indexCount <= 60000)
	{
		// a new object each time: a measurement running on another thread may still hold the old one
		TSharedPtr<FMeshShape, ESPMode::ThreadSafe> NewShape = MakeShared<FMeshShape, ESPMode::ThreadSafe>();
		MeshShapes.Add(H->id, NewShape);
		FMeshShape& Shape = *NewShape;
		Shape.Positions.SetNumUninitialized(H->vertexCount);
		FBox3f Box(ForceInit);
		for (uint32 V = 0; V < H->vertexCount; ++V)
		{
			Shape.Positions[V] = ToUnrealPosition(Pos + 3 * V);
			Box += Shape.Positions[V];
		}
		Shape.Indices.Append(Idx, H->indexCount - H->indexCount % 3);
		Shape.Center = Box.GetCenter();
		Shape.Radius = Box.GetExtent().Size();
	}
	FStaticMeshOperations::ComputeTriangleTangentsAndNormals(MD);
	FStaticMeshOperations::ComputeTangentsAndNormals(MD, Nrm ? EComputeNTBsFlags::Tangents : (EComputeNTBsFlags::Normals | EComputeNTBsFlags::Tangents));

	UStaticMesh* Mesh = NewObject<UStaticMesh>(this, NAME_None, RF_Transient);
	FStaticMaterial Slot(nullptr, TEXT("M0"));
	Slot.UVChannelData = FMeshUVChannelInfo(1.f);  // texture streaming asks for it; these textures never stream
	Mesh->GetStaticMaterials().Add(Slot);
	UStaticMesh::FBuildMeshDescriptionsParams Params;
	Params.bFastBuild = true;  // the only path available in a packaged application
	Params.bMarkPackageDirty = false;
	Params.bCommitMeshDescription = false;
	Params.bBuildSimpleCollision = false;
	Mesh->BuildFromMeshDescriptions({&MD}, Params);
	MeshById.Add(H->id, Mesh);
	{
		const int64 Bytes = (int64)H->vertexCount * ((Nrm ? 6 : 3) + (UV ? 2 : 0)) * 4 + (int64)H->indexCount * 4;
		int64& Held = MeshBytes.FindOrAdd(H->id);
		MeshBytesHeld += Bytes - Held;
		Held = Bytes;
		if (ReleasedMeshIds.Remove(H->id) > 0)
		{
			++ReleasedTotal.MeshesAgain;
			++ReleasedWindow.MeshesAgain;
		}
	}
}
