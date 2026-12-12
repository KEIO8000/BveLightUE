// Builds a BVE scene at run time, from a .blscene file (U1-1) or from the live link to BVE (U1-2).
// See docs/U1_DESIGN.md.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "GameFramework/GameModeBase.h"

#include "BveLink.h"
#include "blformat.h"
#include "BveFeatures.h"
#include "BveToneCurve.h"

#include "BveSceneActor.generated.h"

class ACameraActor;
class ADirectionalLight;
class UInstancedStaticMeshComponent;
class UStaticMeshComponent;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class UStaticMesh;
class UTexture2D;

/** Game mode of the BveLightUE application: no pawn, spawns the scene actor. */
UCLASS()
class ABveGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	ABveGameMode();
	virtual void StartPlay() override;
};

/**
 * Creates textures, materials, static meshes and instances from BVE's data - nothing comes from
 * cooked assets except the parent materials.
 *
 * Command line:
 *   -BveLink=<pid>       live link: take the scene from the BVE process <pid> and send images back
 *   -BlScene=<path>      or: load one frame from a .blscene file
 *   -BlShot=<file.png>   save a screenshot once the image has settled, and write <file>.txt with timings
 *   -BlQuit              exit after the screenshot
 *   -BlNoFlip            keep BVE's triangle winding (debugging)
 *   -BlUeSky             show the engine's sky atmosphere instead of BVE's sky dome
 *   -BlSkyGain= -BlUnlit= -BlHeadlight=<cd> -BlHighBeam=<cd> -BlFogGain= -BlNoFog -BlRouteFog= -BlAmbient=   look (docs/U1_DESIGN.md)
 *   -BlSun=<lux> -BlSky=<intensity> -BlExposure=<bias>   brightness of the sun, the sky light and the image
 *   -BlEdgeFade=0|1 -BlEdgeFadeSec=<s> -BlEdgeFadeFromM=<m> -BlEdgeFadeHoldSec=<s>   what comes into BVE's drawing range far away fades in (docs/EDGE_FADE.md)
 */
UCLASS()
class ABveSceneActor : public AActor
{
	GENERATED_BODY()

public:
	ABveSceneActor();
	virtual ~ABveSceneActor();
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
	virtual void Tick(float DeltaSeconds) override;

private:
	// one record each (payload of a blf record)
	void AddTexture(const uint8* Body);
	void AddMesh(const uint8* Body);
	void AddMaterial(const uint8* Body);
	/** Places the instances of a frame and updates camera, projection and sun. */
	void ApplyFrame(const uint8* Body);
	// the parts of ApplyFrame before and after the instances, in the order it calls them
	void ApplyFrameInputs(const blf::Frame* Frame);
	void ApplyFrameCameraMatrix(const blf::Frame* Frame);
	void ApplyFrameView(const blf::Frame* Frame, const blf::Instance* Instances);
	void ApplyFrameDaylight(const blf::Frame* Frame);
	void ApplyFrameFog(const blf::Frame* Frame);
	/** REC_RELEASE (blformat.h): BVE gave back meshes, materials or textures no frame has used for a while. */
	void ReleaseRecord(const uint8* Body);

	bool LoadSceneFile(const FString& Path);
	void SetupEnvironment();
	// the parts of SetupEnvironment, in the order it calls them
	void SetupLook(float& SunLux, float& ExposureEV, float& SkyIntensity, float& SunAngle, float& Toe, float& Slope);
	void SetupSun(class UWorld* World, float SunAngle);
	void SetupEngineSky(class UWorld* World);
	void SetupSkyLight(class UWorld* World, float SkyIntensity);
	void SetupFog(class UWorld* World);
	void SetupFogMaterial(class UCameraComponent* Cam);
	void SetupPlugs();
	void SetupHeadlight(class UCameraComponent* Cam);
	void SetupExposure(struct FPostProcessSettings& PP, float ExposureEV);
	void SetupToneCurve(struct FPostProcessSettings& PP, float Toe, float Slope);
	void SetupLightingMethods(struct FPostProcessSettings& PP);
	void SetupFeatures();
	void BindTexture(UMaterialInstanceDynamic* Material, const blf::Material& Record);
	UTexture2D* TextureFor(const blf::Material& Record);
	void DropTextureVariants(uint32 Id);
	UMaterialInterface* ParentMaterial(uint32 BlendClass, uint32 Flags, bool bFade = false) const;
	/** Everything a material instance is given from its record: the same for a material and for its fade twin. */
	void SetMaterialParameters(UMaterialInstanceDynamic* Material, const blf::Material& Record);
	/** The fade twin of a material (edge fade, below), made when it is first wanted; null when there is none to be had. */
	UMaterialInstanceDynamic* FadeMaterialFor(uint32 Id);

	UPROPERTY(Transient)
	TMap<uint32, TObjectPtr<UTexture2D>> TextureById;

	// a texture the game draws with a second wrap/clamp setting: one more object per setting (TextureFor);
	// key: texture id << 8 | address X << 4 | address Y
	UPROPERTY(Transient)
	TMap<uint64, TObjectPtr<UTexture2D>> TextureVariants;
	TSet<uint32> TextureModeClaimed;  // textures whose own setting a material has taken

	UPROPERTY(Transient)
	TMap<uint32, TObjectPtr<UMaterialInstanceDynamic>> MaterialById;

	// the fade twins of the materials that have had an object fading in (FadeMaterialFor); they go with their material
	UPROPERTY(Transient)
	TMap<uint32, TObjectPtr<UMaterialInstanceDynamic>> FadeMaterialById;
	// The parents of the fade twins (M_Bve_..._Fade), loaded at the start and held: the first object that fades in
	// comes in the middle of a ride, and loading its material's parent only then would hold that frame up.
	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInterface>> FadeParents;

	UPROPERTY(Transient)
	TMap<uint32, TObjectPtr<UStaticMesh>> MeshById;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UInstancedStaticMeshComponent>> Components;

	// moving objects: one component each (see the instance update in ApplyFrame); -BlNoSolo = as instances
	UPROPERTY(Transient)
	TArray<TObjectPtr<UStaticMeshComponent>> SoloComponents;
	bool bSoloDynamic = true;

	UPROPERTY(Transient)
	TObjectPtr<ACameraActor> Camera;

	UPROPERTY(Transient)
	TObjectPtr<ADirectionalLight> Sun;

	// The game's sun casts no shadows: it also lights the inside of tunnels, and routes are made
	// with that in mind (underground lines keep a "sun" on). This second sun without shadows gives
	// that light back where the real one is shut out: FillOutside of it everywhere (the first sun is
	// reduced by the same share, so open ground stays as bright), FillInside while the camera is
	// in a tunnel. -BlFillOut= / -BlFillIn=
	UPROPERTY(Transient)
	TObjectPtr<ADirectionalLight> FillSun;
	float FillOutside = 0.1f;
	float FillInside = 1.0f;
	// The night of the sun by the time of day, with the engine's sky: a weak bluish moon. Without
	// it everything a lamp does not reach was black and the sky a black sheet (2026-11-30). It
	// lights the ground a little, casts soft shadows and - as the atmosphere's second light - gives
	// the sky its dark blue, which the sky light then spreads into the shade.
	UPROPERTY(Transient)
	TObjectPtr<ADirectionalLight> Moon;
	float MoonLux = 0.05f;  // -BlMoon= (in the units of the lamps; 0 = no moon)
	float AppliedMoonLux = -1.f;
	float SunLuxNow = 0.f;  // the sun's full strength for this frame
	// what the frame says before the daylight gate (ApplyFrame); ApplyGatedLights writes them times LightFade
	float SunLuxOpen = 0.f, MoonLuxOpen = 0.f;
	bool bLightInputs = false;  // a frame has been applied
	void ApplyGatedLights();

	// the instances of one (mesh, material) pair
	struct FGroup
	{
		UInstancedStaticMeshComponent* Component = nullptr;
		TArray<FTransform> Current, Next;
		// The numbers of the objects the sender listed this frame (blf::Instance::id; made of the place for a
		// sender that gives none), entry by entry with Next as it comes. By these an object is the same one
		// as in the last frame - not by where it stands (until 2026-12-05: by its place rounded to 1 cm, which
		// left old copies standing when an object was placed anew a little off, and gave a moving object the
		// place of whichever one had been nearest).
		TArray<uint32> NextIds;
		float SkyScale = 1.f;
		// Moving objects keep their place in the component from frame to frame (the engine takes an
		// instance's motion from "the same index last frame"): Used marks the places that hold one, SlotIds
		// says which object. The places above the highest one in use go when IdleTailFrames reaches
		// TrimAfterFrames (TrimPlaces).
		bool bDynamic = false;
		TArray<uint8> Used;
		TArray<uint32> SlotIds;
		TArray<UStaticMeshComponent*> Solo;
		int32 IdleTailFrames = 0;  // frames in a row in which nothing was in the places above the highest one in use
		int32 EmptyFrames = 0;  // frames in a row without an instance
		double TwinEmptySince = -1.0;  // a twin group (bFade): FadeClock when it became empty, under 0 while it has instances (kTwinDropSec)
		bool bParked = false;   // taken out of the scene meanwhile (see ParkEmptyGroups)
		bool bSky = false;
		// The twin of a group, for its objects that are fading in (edge fade, below): the same mesh, drawn with the
		// material's fade twin; how far each instance has come is its custom data. Never keeps anything (Kept).
		bool bFade = false;
		// moving objects in components of their own: which of them wear the material's fade twin now (entry by entry with Solo)
		TArray<uint8> SoloFade;
		// Things the game stopped drawing once they were behind the camera stay for a while (Kept):
		// Listed is what the game listed last frame. (ListedIds: with the edge fade, for moving objects too.)
		TArray<FTransform> Listed, Kept;
		TArray<uint32> ListedIds, KeptIds;  // their numbers, entry by entry
		TArray<double> KeptAt;   // for each of Kept: how far the camera had come when it was kept (CamOdo)
		bool bParkSoon = false;  // empty after the scene was replaced: taken out without waiting ParkAfterFrames
		// a part of the sky dome: its own material and its share of the sky light's colour (taken out again when it goes)
		UMaterialInstanceDynamic* SkyMID = nullptr;
		FLinearColor SkyMeanPart = FLinearColor(0, 0, 0, 0);
	};
	// Giving back (REC_RELEASE): the groups of a mesh or material BVE gave back are destroyed a few at a
	// time (ReleaseMs a frame, -BlReleaseMs=); what they held is collected by the engine's garbage
	// collection (every minute). Every 10 s a "memory:" line says what is held and what went.
	void ProcessReleases();
	void DestroyGroup(FGroup& G, bool bReleased = true);  // bReleased: counted with what the game gave back
	void LogMemory(double Now);
	TArray<uint64> GroupsToDestroy;
	float ReleaseMs = 1.f;
	// Taking components out of the scene in a frame - the groups given back and the places of moving objects that
	// are no longer used - takes ReleaseMs at most together: what is left waits for the next frame.
	double TeardownSec = 0.0;  // spent in this frame
	int32 PlacesTrimmed = 0;   // places of moving objects taken away in this frame
	// A moving object's place is only lent: places above the highest one in use that have been unused for this many
	// frames (about 2 s) are taken away, with their components. Without that, every object that was ever moving
	// for a moment kept a hidden component of its own until BVE gave its mesh or material back - 17,000 of them after
	// three jumps (2026-12-07). Passing trains do not churn: a place is reused as long as it is wanted.
	int32 TrimAfterFrames = 120;
	void TrimPlaces(FGroup& G, int32 Keep);
	// what the update of the moving objects' places works in, kept from frame to frame so that it allocates nothing
	TArray<FTransform> PlaceScratch;
	TArray<uint8> ClaimedScratch, FreshScratch;
	TMap<uint32, int32> PlaceOfScratch;
	TMap<uint32, int64> TextureBytes, MeshBytes;  // what each took as it came
	int64 TextureBytesHeld = 0, MeshBytesHeld = 0;
	TSet<uint32> ReleasedTextureIds, ReleasedMeshIds, ReleasedMaterialIds;  // to count what comes back
	struct FReleaseCount
	{
		int32 Textures = 0, Meshes = 0, Materials = 0, Groups = 0, TexturesAgain = 0, MeshesAgain = 0, MaterialsAgain = 0;
		int32 Rebound = 0;  // groups queued for destruction whose mesh and material were both sent again: kept, rebound
		int64 TextureBytes = 0, MeshBytes = 0;
		double WorstMs = 0;
	};
	FReleaseCount ReleasedTotal, ReleasedWindow;
	double LastMemoryLog = 0;
	// The game draws nothing that lies behind the camera: a tunnel ends a few metres behind the
	// train and is open to the sky there. That hole lets daylight in - nothing to speak of while
	// daylight was as weak as the lamps, a large part of a tunnel's light with daylight at its own
	// scale (stage 2). What has gone out of sight behind the camera is therefore kept
	// until it is KeepBehindM away: it goes on closing the tunnel, and casting its shadow.
	float KeepBehindM = 250.f;  // -BlKeepBehind= (0 = off)
	FVector LastCameraPos = FVector::ZeroVector;
	int32 KeptInstances = 0;
	// the numbers of all objects of the frame, of every group (filled when the frame first asks: ApplyFrame)
	TSet<uint32> FrameIds;
	bool bWarnedNoId = false;
	// ---- Edge fade (docs/EDGE_FADE.md, 2026-12-09). The game draws the line only so far ahead (about 1 km of
	// track), and at that end objects appear from one frame to the next. Routes hid it with their fog, which the
	// real look does not draw. Here an object that is listed for the first time, far away, fades in over
	// EdgeFadeSec by a dither - the way the engine lets a primitive appear at its cull distance, but by time and
	// per object: the engine's own cull distances go by the distance from the camera, and BVE's range goes along
	// the track - a far backdrop kilometres to the side would never be drawn.
	// An opaque material cannot be dithered, so while it fades an object is drawn by the twin of its group
	// (FGroup::bFade, GroupKey) with the fade twin of its material (M_Bve_..._Fade: masked, the dither in its opacity
	// mask); when it has come in it is listed in its own group like any other. Nothing fades: every component,
	// material and draw is what it would be without all this (a twin group that has been empty for a while is
	// destroyed). What does not fade: everything a new world lists
	// in its first EdgeFadeHoldSec (BVE shows a new place at once, but lists it over several frames), what appears
	// nearer than EdgeFadeFromM (a dissolve next to the camera would look like a fault), what was shown in the last
	// frame or is kept, what was listed until a moment ago (GoneIds: a lamp that flashes is listed and not listed
	// in turn), and what takes the place of an object that went in the same frame (a signal that changes its
	// aspect is another object at the same place): none of these is coming into range. Nothing fades out.
	bool bEdgeFade = true;         // -BlEdgeFade=0 ([UE] EdgeFade): everything appears at once, as before
	float EdgeFadeSec = 2.f;       // -BlEdgeFadeSec=
	float EdgeFadeFromM = 300.f;   // -BlEdgeFadeFromM=: the nearest point of the object's bounds is at least this far away
	float EdgeFadeHoldSec = 1.f;   // -BlEdgeFadeHoldSec=: for so long after a new world's first frame nothing starts to fade
	// The time the edge fade's waits go by: it runs while frames come, a tenth of a second a frame at most - not
	// the clock, by which BVE may take longer than the hold to bring up a place after its first frame. The hold
	// lasts EdgeFadeHoldSec of it from the last new world's first frame, a jump within one, or a frame in which a
	// scene was put up (ApplyFrame).
	double FadeClock = 0.0, FadeHoldFrom = -1.0e9;
	// The standing objects that were shown and are no longer listed, by number, and when they went (FadeClock):
	// one that is listed again within kFadeGoneSec has not come into range, it is there at once.
	// (Not longer than the sender keeps a far object's number once it is no longer drawn - uetrack.cpp, kForgetSec,
	// 2 s: after that it comes back under a new number, as a new object.)
	static constexpr double kFadeGoneSec = 2.0;
	TMap<uint32, double> GoneIds;
	// ... and those of this frame by the cell of their origin (25 cm): what begins to fade in this frame at the
	// place of one of them has taken its place (ApplyFrame), and is there at once as well.
	static constexpr double kFadeGoneCell = 25.0;  // cm
	struct FGone
	{
		uint32 Id = 0;
		uint32 Mesh = 0;
	};
	TMap<FIntVector, FGone> GoneCellScratch;
	struct FFadeNew
	{
		uint32 Id = 0;
		uint32 Mesh = 0;
		FVector At = FVector::ZeroVector;
	};
	TArray<FFadeNew> FadeNewScratch;   // what began to fade in this frame, until the frame's gone places are known
	TArray<uint64> TwinDropScratch;    // twin groups that have been empty for a while: destroyed at the end of the frame
	bool bWarnedFadeData = false;
	int32 FadeBackTotal = 0, FadeAtOnceTotal = 0, FadeBurstTotal = 0, FadeNoTwinTotal = 0, TwinsDroppedTotal = 0;  // for the log
	// Of this frame: the objects listed (those that stand where their group listed them in the last frame, and
	// those FadesIn was asked about), those of them that were not shown in the last frame, and of those the ones
	// near the camera (within EdgeFadeFromM).
	int32 FadeAsked = 0, FadeAskedNew = 0, FadeNewNear = 0;
	struct FFade
	{
		double Start = 0.0;   // FadeClock when it began to fade in
		uint32 Seen = 0;      // FadeTick of the last frame that drew it fading
	};
	TMap<uint32, FFade> FadeStart;   // the objects that are fading in, by number
	// The numbers of the objects shown in the last frame: FrameIds of the last frame that filled it (with the edge
	// fade a frame fills it whenever any group's list has changed, so it holds for the frames in between too).
	TSet<uint32> ShownIds;
	TSet<uint32> KeptIdSet;          // the numbers of everything kept, of every group (Kept): shown as well
	TArray<uint64> FadeGroupKeys;    // the twin groups there are
	TArray<float> FadeScratch;
	double FadeNow = 0.0;            // the time of the frame being applied
	uint32 FadeTick = 0;             // counts the frames applied
	/** Is this object, listed now, fading in? Starts the fade of one that is new and far away. */
	bool FadesIn(const blf::Instance& In, const UStaticMesh* Mesh, const FVector& CamPos, bool bWorldStart);
	/** How far a fading object has come, 0 .. 1 (1: not fading); marks it as drawn in this frame. */
	float FadeCoverage(uint32 Id);
	/** The component of a group, once its mesh and its material have arrived (false until then). */
	bool MakeGroupComponent(FGroup& G, const blf::Instance& In, bool bFade);
	// When the scene is replaced (a jump to a station or by distance, another scenario) nothing kept
	// holds: the sender starts a new world then, with the camera back at its origin, and says so in
	// blf::Frame::world. (The camera moving 50 m in one frame was the test before; it saw none of the
	// jumps made near a world's start, and kept walls stood at the new place.)
	uint32 LastWorld = 0;  // blf::Frame::world of the last frame (0: none yet, or a sender that does not tell)
	// Should a replaced scene ever go unnoticed, what was kept must not stay for good (it stayed until
	// BVE was closed): the way the camera has come is added up, and nothing is kept for longer than
	// KeepBehindM + 50 m of it - by then the train has left it out of reach anyway.
	double CamOdo = 0.0;   // cm
	// The same hole at the other end: the game draws the line only so far ahead, and a tunnel that
	// goes on beyond is open to the sky there (the sky light that got in lit the tunnel's walls as
	// strongly as its own lamps). Two plugs close the ends: large black boards
	// that the camera does not see and that cast no shadow, but stop bounced light and the light of
	// the sky (the engine's "affects indirect lighting while hidden"). One stands where what is drawn
	// ends ahead - outdoors it hides a sliver of sky at the horizon, which changes nothing. The one
	// behind stands at the last thing still there; while that is near (after a jump, at the start)
	// it would take a good part of the sky from behind, so it is only put up when the place is
	// enclosed (the one use the tunnel test keeps: a wrong test costs a little sky light, no more).
	UPROPERTY(Transient)
	TObjectPtr<UStaticMesh> PlugMesh;
	UPROPERTY(Transient)
	TObjectPtr<UStaticMeshComponent> PlugAhead;
	UPROPERTY(Transient)
	TObjectPtr<UStaticMeshComponent> PlugBehind;
	bool bPlugs = true;  // -BlPlug=0
	TArray<FVector> AheadPoints, BehindPoints;  // where things are, ahead of and behind the camera (this frame)
	float PlugAheadM = 0.f, PlugBehindM = 0.f;  // how far away the plugs stand (0 = not up)
	void PlacePlugs();
	int32 ParkedGroups = 0;
	int32 ParkAfterFrames = 600;  // -BlParkAfter= (0 = never)
	TMap<uint64, FGroup> Groups;
	TMap<uint32, blf::Material> MaterialRecords;

	TUniquePtr<FBveLink> Link;
	TSharedPtr<FBveViewExtension, ESPMode::ThreadSafe> ViewExtension;
	TArray<uint8> FrameBuffer;
	uint32 FrameSeq = 0;

	bool bFlipWinding = true;
	bool bTwilight = true;      // -BlTwilight=0: the sun's light gone at -8 degrees as before (engine sky only)
	bool bKeepSky = true;       // show BVE's sky dome (-BlUeSky: the engine's sky atmosphere instead)
	float SkyGain = 2.0f;       // brightness of BVE's sky dome (-BlSkyGain=)
	// The route's own background (BVE's sky dome) black: route authors switch to an all-black background
	// for an underground section, so that gaps in the tunnel's model show black in the game. The engine's
	// sun would shine through those gaps (no shadows in the game, so the authors did not need a closed
	// tunnel). While it is black, the sun, the sky light and the moon fade out (SkyCut, 0 .. 1).
	bool bBlackSkyCut = true;   // -BlBlackSkyCut=0: off
	float BlackSkyLum = 0.02f;  // the dome counts as black below this (linear, texture mean x colour; -BlBlackSkyLum=)
	float FrameSkyMax = -1.f;   // brightest part of the route's sky dome this frame (linear; -1: none drawn)
	float RouteSkyLum = -1.f;   // the same for the last frame that drew the dome
	float SkyCut = 0.f;         // the timer: 1 s in, 3 s out
	float SkyFade = 1.f;        // what the gate leaves of the daylight: 12 stops along SkyCut, 0 at its end
	// What the gate leaves of the lights themselves (the sun, the sky light, the moon): SkyFade in the real look
	// by day. Not in the bve look (the review of 2026-12-02): its tunnels are lit by the fill sun, and with the
	// gate on the lights a black-background tunnel was left with the floor and the lamps alone, darker than
	// the game - there only the dome follows SkyFade. And not by night: a night route's dark picture of a sky
	// counts as "black" too, and the moon and the night's sky light must stay outdoors (what could get into a
	// tunnel through gaps is a fraction of a lux).
	float LightFade = 1.f;
	// Without the time of day, "day" is read from the route's own light level - but only while the gate is open:
	// some authors dim the light inside a tunnel, and read there the route would turn into a "night route" in the
	// middle of a gated tunnel and get its sun back (the review of 2026-12-02).
	bool bRouteDayHeld = true;
	float SkyCutLogged = -1.f;
	float UnlitGain = 2.2f;     // brightness of surfaces BVE draws without lighting (-BlUnlit=)
	float HeadlightCd = 4000.f;   // head light, candela (-BlHeadlight=, 0 = off): the low beam's
	// The two beams of the head light (docs/LIGHTS.md); the player switches them in BVE (blf::Frame::headlight).
	struct FHeadlightBeam
	{
		float Candela;
		float PitchDeg;
		float InnerDeg;
		float OuterDeg;
		float ToeDeg;   // each of the two lamps turned this far outwards (the beam's width; see HeadlightRight)
	};
	// From footage out of real cabs. Low beam: the track is lit to some
	// 25 m and the light is gone by 30 m. High beam: aimed far ahead - twice the light beyond 40 m,
	// a little less than the low beam close by. (The low beam is not aimed at the 10 m where its
	// light is strongest in that footage: from a BVE cab the track only comes into view further out,
	// and a beam aimed that low lit nothing one could see.) The ground gets little from a lamp a
	// metre above it - what shows are the things that face the train: pillars, walls, signs.
	// Two lamps since 2026-12-01 (the user: a round pool of light is not what a train's lamps give). Each
	// cone is narrower than the one round cone was, and the two are turned outwards: together a beam about
	// twice as wide as high, brightest in the middle where both overlap. (Turned out by more than the inner
	// cone - 6 and 3.5 degrees at first - the high beam lit the two tunnel walls and left the middle dark.)
	FHeadlightBeam LowBeam = {4000.f, -3.5f, 3.f, 9.f, 3.f};    // Candela = HeadlightCd (was one cone 3 / 11 degrees)
	// High beam: reaches far. 12000 cd aimed 1 degree down met the track 100 m ahead and added hardly
	// anything beyond the low beam's range (2026-11-29); now nearly level and as strong as a real one.
	FHeadlightBeam HighBeam = {120000.f, -0.35f, 2.f, 5.f, 1.5f};  // Candela: -BlHighBeam= (was one cone 2.5 / 7)
	uint32 HeadlightState = 1;    // blf::HeadlightState of the last frame
	int32 AppliedHeadlight = -1;  // state whose cone / aim the light has now
	void ApplyHeadlightBeam();
	float FogGain = 1.3f;       // brightness of the fog colour (-BlFogGain=)
	// Whether the route's fog is drawn. A route's fog is a flat colour that grows with distance: the game's way to
	// hide where its drawing ends. In the real look it is not drawn by default (2026-12-03): the air is the engine's
	// atmosphere, which has the right colour in every direction and at every hour. Drawn, the route's fog put a flat
	// band with a sharp edge over the far scenery and, towards a low sun, dyed everything (tunnels, stations, day and
	// night lose nothing without it). [UE] RouteFog = 1 / -BlRouteFog=1 draws it again;
	// the game's look draws it as before; -BlNoFog: never.
	bool bFog = true;
	// How thick the route's fog is drawn against the game's own ([UE] FogScale, -BlFogScale=): the
	// exponential density times this, the linear fog's length divided by it
	float FogScale = 1.f;
	FMatrix CameraToWorldMatrix = FMatrix::Identity;

	// What the camera sees of the sky, found by casting a few rays through the scene's triangles:
	// 0 in the open, 1 in a tunnel. Drives the exposure, the head light and the brightness of the fog.
	struct FMeshShape
	{
		TArray<FVector3f> Positions;
		TArray<uint32> Indices;
		FVector3f Center = FVector3f::ZeroVector;
		float Radius = 0.f;
	};
	TMap<uint32, TSharedPtr<FMeshShape, ESPMode::ThreadSafe>> MeshShapes;
	struct FEnclosureJob
	{
		struct FItem
		{
			TSharedPtr<FMeshShape, ESPMode::ThreadSafe> Shape;
			FMatrix World;
		};
		TArray<FItem> Items;
		FVector Dirs[16];
		int32 Rays = 0;
		bool bAhead = false;  // the third pass (40 m ahead): only where the fill light follows the enclosure
		FVector Origin, Forward;
	};
	static FVector2f ComputeEnclosure(const FEnclosureJob& Job);
	TFuture<FVector2f> EnclosureFuture;
	float Enclosed = 0.f;        // smoothed
	// Stage 3: how much of the sky the camera's place is open to - the share of the rays that get out,
	// as a number, not a yes or no: 0 in a tunnel, about 0.15 under a platform roof, 1 in
	// the open. Each use takes it in its own soft way (fog colour, lamps painted into walls, rain,
	// the drops on the glass), so that a place between a tunnel and the open is treated as between.
	float SkyOpenTarget = 1.f, SkyOpen = 1.f;
	float EnclosedTarget = 0.f;  // of the last measurement
	float AheadTarget = 0.f, EnclosedAhead = 0.f;  // the same for a point ahead of the camera (or the camera itself)
	// exposure metering in tunnels (ApplyDarkness)
	int32 AeMode = 1;
	float AeFixEV = -0.12f;    // EV100 that gives the exposure of the manual mode (found by comparing pictures)
	float AeShift = 1.77f, AeUp = 1.2f, AeDown = 1.3f;
	// Stops a second the exposure closes when the picture gets brighter (-BlAeSpeedUp=). With 2.5 the first
	// second or two in a station came out clearly brighter than in the game; with 8 about as bright.
	float AeSpeedUp = 8.f;
	// How much of the sun's light goes on as bounced light (-BlSunBounce=). At 1 the bounce was all
	// but absent - switching it off hardly changed shade, and the underside of a roof above
	// sunlit ballast got a tenth of what a hand calculation gives - although the engine's own view of
	// what its rays hit shows the scene lit as it should be. Why is not known. At 12 the roof's
	// underside is about where the calculation puts it, and light reaches into a tunnel's mouth.
	float SunBounce = 12.f;
	float AppliedSunBounce = -1.f;
	// Whether the sky light, the sun's bounce and the fill sun change with the tunnel test
	// (Enclosed). Off in the real look since 2026-11-30: the light stays the same everywhere and the
	// engine's own occlusion (Lumen) keeps it out of tunnels; a wrong test (a platform roof
	// taken for a tunnel) then no longer changes the light. On in the bve look. -BlLightSwitch=0|1
	bool bLightFollowsEnclosure = true;
	// ---- Stage 2 (2026-11-30): daylight at a scale of its own, and an exposure that follows the picture.
	// The world has two parts. The dark part - the game's ambient floor, the lamps of the route, the
	// head light, glowing surfaces - keeps the units it had. Daylight - the sun, the sky and what they
	// bounce - is DayGain times as strong as before, and the camera closes by as much for it. A tunnel
	// is then many times darker than the open in scene values, as it really is, and the exposure can
	// be taken from what the camera sees (the engine meters the average brightness; ExposureCurve
	// turns it into an exposure) instead of from a test whether the place is enclosed. A wrong test
	// (a platform roof taken for a tunnel) no longer changes the picture.
	// The real look sets 256 (32 until 2026-12-01: more daylight got underground the higher it went; the
	// leak was the engine's bounced light treating the route's one-sided boards as open to the sun, now
	// closed by BveTwoSidedRt.h, and its haze lit inside tunnels, now started beyond the route's world).
	float DayGain = 1.f;       // -BlDayGain= (1 = the compressed range of before)
	// The light units (2026-12-01, the user): every light and glow goes to the engine Units times what the
	// numbers in this file say, and the camera closes by as many stops (UnitStops), so the picture stays the
	// same. 64 puts daylight at the values of an ordinary UE scene: the sun about 120,000 lux, the exposure about
	// EV100 15 by day (before: about 2,000 lux, EV100 9). Checked at 1, 64 and 256: the same picture within 1 %.
	// (At first 32 and more came out darker - 12 % at 64: the fog / sky material floored the exposure it divides
	// by at 1e-4, and daylight's exposure is below that from 32 on; tools/ue5/create_materials.py, 2026-12-01.)
	// The tuned numbers here stay in the old units;
	// Units enters only where a value goes to the engine or comes back (lights, glows, exposure, the meter).
	// -BlUnits= (1 = as before 2026-12-01)
	float Units = 64.f;
	// Share of the game's ambient floor (AmbientFloor) that is kept: light the engine does not have, added to
	// every lit surface so that tunnels look as bright as in the game. -BlFloor= (1 = all of it)
	float FloorGain = 1.f;
	float UnitStops = 6.f;
	void ParseUnits();
	float DayGainNow = 1.f;    // what is left of it at this hour and with this route's light (1 at night)
	float NightStops = 5.f;    // the route's light this many stops under daylight counts as night (DayGainNow = 1)
	bool bMetered = false;     // -BlMeter=0|1: the exposure follows the metered brightness
	bool bMeterValid = false;
	float MeterEV = 0.f;       // log2 of the average scene luminance the engine metered (a few frames old)
	// Stops the exposure is opened by against the fixed daylight exposure of the compressed range
	// (-log2 DayGain by day, about 0 in a tunnel).
	float ExposureStops = 0.f;
	float OpenSeconds = 0.7f, CloseSeconds = 0.25f;  // how fast it follows (-BlOpenSec=, -BlCloseSec=)
	TArray<FVector2f> ExposureCurve;  // (MeterEV, ExposureStops), rising in MeterEV (-BlCurve=x:y;x:y;...)
	float CurveStops(float Meter) const;
	float ExposureEV100() const;  // the engine's exposure value that gives ExposureStops (no bias)
	void BuildExposureCurve();    // ExposureCurve for DayGain (or -BlCurve=)
	float InvExposure = 1.f;   // 2^-ExposureStops: what surfaces drawn "as they are" are multiplied by (MPC_Bve)
	float AppliedInvExposure = -1.f;
	UPROPERTY(Transient)
	TObjectPtr<class UMaterialParameterCollection> LookParams;
	FLinearColor EmissiveDisplayFor(const blf::Material& M) const;
	float NightEV = 1.0f;      // stops the exposure opens at night (outdoors)
	float HeadDayEV = 7.f;     // stops between the exposure for daylight and for the dark, as the head light sees it
	// What the tone curve shows for scene colour times exposure, for the materials that blend on the screen (the
	// route's fog colour, the route's dome): the engine's formula with the camera's Film settings (BveToneCurve.h),
	// built once the camera's settings are (BuildToneCurve) and handed to each material once (PublishToneCurve).
	BveTone::FTable Tone;
	int32 ToneRev = 0;      // 0: not built yet; goes up with every build
	int32 FogToneRev = 0;   // the build the fog material has
	TArray<int32> SkyToneRev;  // parallel to SkyMaterials: the build each dome part has
	// The dome's white. The way back through the tone curve explodes near white (a value of 1 on the screen is
	// about 12 in scene values): clouds that bright made the sky light several times stronger and blue. A picture
	// of a sky has no light sources in it - its white is a sunlit cloud. So above the screen value that stands
	// for DomeKneeX the dome goes on in a straight line (screen value against log2 of the scene value) to
	// DomeWhiteX at white. (Until 2026-12-05 this was done by overwriting the last points of a measured table;
	// the values are the ones that gave.)
	static constexpr float DomeKneeX = 2.0f, DomeWhiteX = 2.4f;
	float DomeKneeDisplay = 2.f, DomeKneeLog = 0.f, DomeWhiteLog = 0.f;  // (a knee above 1: no cap)
	void BuildToneCurve(const struct FPostProcessSettings& PP);
	void PublishToneCurve();
	float TunnelFogDisplay = 0.2f;  // the fog colour in a tunnel, as a share of the route's (display values; -BlTunnelFog=)
	float FogExposure = 1.f;   // the scale the engine's exposure puts on the picture (without the look's compensation), for the fog's colour conversion
	float SkyInvScale = 0.f;   // 1 / how much larger than in the game the sky dome is drawn
	float LitGlowScale = 1.f;  // share kept of the own glow of lit materials (-BlLitGlow=)
	// The sun's part of the light on a sunlit surface (-BlSunShare=). 0.8: with 1 sunlit surfaces came
	// out brighter than in the game through the film tone curve.
	float SunShareScale = 0.75f;  // 0.75 since the sky and the bounce add more
	float BumpScale = 0.f;      // relief from the brightness of the textures, centimetres (a trial; -BlBump=)
	float IndirectGain = 1.f;   // strength of bounced and sky light (-BlIndirect=)
	float SpecularLevel = 0.f;  // highlights of lit surfaces; the game has none (-BlSpecular=)
	float EnclosedSlow = 0.f, AheadSlow = 0.f;  // the measurements, smoothed over about a second
	float Darkness = 0.f;        // smoothed: enclosed or night
	float ExposureEVBase = 0.9f, AdaptEV = 1.5f;
	float LightLevel = 1.f;      // the route's light: 1 = ordinary daylight
	// The route's own light (ambient + the sun's diffuse, linear) before the sun by time of day takes any of it away:
	// what the fog's colour is measured against for the daylight gate (ApplyDarkness)
	float RouteLightLevel = 1.f;
	float RouteLightHeld = 1.f;  // RouteLightLevel as it was when the gate last stood open (ApplyDarkness)
	void MeasureEnclosure(const blf::Frame* Frame, const blf::Instance* Instances);
	void ApplyDarkness(float DeltaSeconds);
	void ApplySweep();  // testing: -BlSweep= (light settings in steps during one run)
	void ApplyTrace();  // testing: -BlTrace= (the exposure logged, and pictures saved, at a fixed interval)
	// features in files of their own (BveFeatures.h)
	FBveFeatureState FeatureState;
	bool bFeaturesReady = false;
	float SunHeightNow = 1.f, SunElevationNow = 45.f;
	bool bSunByTimeNow = false;
	void FillFeatureState(float DeltaSeconds);
	float FogKey[8] = {-1, -1, -1, -1, -1, -1, -1, -1};  // on, start, end, colour, kind (1 exp, 2 exp squared, 3 linear), density
	// What FogKey asks for (both fog paths use these; bFog, the look's switch, is tested by the caller):
	bool FogKeyExp() const { return (FogKey[6] == 1.f || FogKey[6] == 2.f) && FogKey[7] > 0.f; }  // an exponential kind with a density
	bool FogKeyOn() const { return FogKey[0] > 0.f && (FogKeyExp() || (FogKey[2] > FogKey[1] && FogKey[2] > 1.f)); }
	// The game's fog as a post-process (M_Bve_Fog); the engine's exponential fog with -BlExpFog
	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> FogMaterial;
	bool bExpFog = false;
	bool bRealLook = false;  // -BlLook=real
	void ApplyLensEffects(struct FPostProcessSettings& PP);  // optional filmed-look effects (-BlBloom=, -BlGrade=, -BlCine= ...)
	float FogDisplayScale = 1.f;  // -BlFogK=: scene colour times this is about what is shown
	void UpdateFogMaterial();
	float SunWarm = 0.f;          // sun by time of day: 1 when the sun is on the horizon (orange), 0 high up
	float WeatherSun = 1.f;       // weather (engine sky): share of the sun that gets through the clouds
	float DayScale = 1.f;         // sun by time of day: how much of the route's daylight is left (1 by day)
	// The fog with the engine's sky (docs/LIGHTING_REDESIGN.md 4.4, mode 1 of M_Bve_Fog): how much fog is the
	// route's; its colour is the atmosphere's, the sky in the direction looked at, so what is far away fades
	// into the sky behind it at any hour and heading and goes dark with the sun. The author's fog colour is
	// used for one thing: where it is black (the tunnels - the game's fog is not shadowed either, so authors
	// turn it black there) the fog is black; FogDarkAt is the grey (linear) from which on it counts as light.
	// The colour arrives every frame as the game blends it between two statements, so this is a ramp, not a
	// switch. -BlFogMode=0|1 (default: 1 with the engine's sky in the real look), -BlFogDarkAt=.
	// And the air must see the sky to be lit by it (bFogSkyOpen, -BlFogSkyOpen=0: off): authors turn the fog
	// light again - and the background back - some hundred metres before a tunnel's end, and a route without any such statement has light fog underground all the
	// way. Lit by the sky there, the fog filled the tunnel with a bright haze for the camera that is open for
	// the dark (the whole picture several times brighter than it should be). The share of the sky the camera's
	// place is open to (SkyOpen) says whether the air around it is lit; the same ramp the route-colour fog had.
	int32 FogModeArg = -1;
	float FogDarkAt = 0.2f;
	// The colour of thick fog (2026-12-02, the user: at sunset the fog dyed the whole scenery orange). The sky in
	// the direction looked at is right for haze that takes tens of kilometres; fog that closes within a few
	// hundred metres is lit from all sides and has the colour of the light that falls into it (the material's
	// Amb). How thick: by how far the route's fog reaches - all "thick" up to FogThickM, none from ten times
	// that. -BlFogThick=0..1 fixes the share (0: the sky's colour always, as before).
	float FogThickM = 3000.f, FogThickArg = -1.f;
	bool bFogSkyOpen = true;
	// The daylight gate has two signs, the two ways route authors mark a tunnel (docs/LIGHTING_REDESIGN.md 4.3):
	// the background black (SkyCut's first reason), and - by day only - the fog black (bBlackFogCut,
	// -BlBlackFogCut=0: off). Some routes mark their tunnels by black fog alone; by night it is left alone
	// (a night route may use dark fog outdoors, and the moon must stay).
	bool bBlackFogCut = true;
	float BlackFogLum = 0.02f;   // the fog counts as black below this share of the route's own light (linear, brightest channel)
	int32 SkyCutReason = 0;      // what holds the gate shut now: 0 nothing, 1 background, 2 fog
	// The sky light's own factor on top of the capture going dark with the sun (-BlSkyLightFade=0: the capture alone)
	bool bSkyLightFade = true;
	// ---- the engine's own automatic exposure (2026-12-02, docs/LIGHTING_REDESIGN.md 4.5): the law that
	// CurveStops holds is handed over as the engine's exposure compensation curve, the engine meters, follows
	// (speed up / down in stops a second) and exposes; what it used comes back through the view extension.
	// -BlEngineAe=0: the exposure worked out here and pinned, as before.
	bool bEngineAe = true;
	float AeCloseSpeed = 0.f, AeOpenSpeed = 0.f;   // stops a second (-BlAeClose=, -BlAeOpen=); 0: from CloseSeconds / OpenSeconds
	float ExposureComp = 0.f;                      // -BlExposureComp=: stops on top of everything (the look)
	float EngineEV100 = 0.f;                       // what the engine exposed the last frame with
	bool bEngineEVValid = false;
	UPROPERTY(Transient)
	TObjectPtr<class UCurveFloat> ExposureBiasCurve;
	void BuildEngineExposure(struct FPostProcessSettings& PP);  // the engine's settings for ExposureCurve
	bool bEngineCurveDirty = false;
	// A new world as a camera cut for the engine (exposure and histories start anew): -BlCutOnJump=1. Off by
	// default: the cut snaps the engine's exposure at once, but what it used comes back to this side a few frames
	// late, and for those frames the surfaces drawn "as they are" would be scaled for the last place's exposure
	// (the review of 2026-12-02). Without the cut the exposure follows as it does on a ride, and so do they.
	bool bCutOnJump = false;
	// The start of a session or of a scenario: for this long (FPlatformTime seconds) every picture is a cut for the
	// engine and the daylight gate takes its state at once. The scene arrives over the first second or two (the
	// meshes, the background that tells a tunnel, the dome fading in); one cut at the first frame set the exposure
	// for the empty scene, and the start was white for a second outdoors.
	double StartUntil = 0.0;
	bool bSeenFrame = false;  // (not LastWorld: a scene file's world stays 0)
	bool bSnapSkyCut = true;     // a new world (and the session's first frame): the daylight gate takes the state of the place at once
	// ---- measuring: white discs in front of the camera (-BlCard=1), docs/LIGHTING_REDESIGN.md stage 0
	UPROPERTY(Transient)
	TArray<TObjectPtr<UStaticMeshComponent>> Cards;
	bool bCards = false;
	FVector2f CardScreen[3] = {FVector2f::ZeroVector, FVector2f::ZeroVector, FVector2f::ZeroVector};
	float CardProj[4] = {1.f, 1.f, 0.f, 0.f};  // BVE's projection terms (x scale, y scale, x and y off-centre)
	void PlaceCards();
	float AppliedSkyScale = 1.f;
	float AppliedFogScale = -1.f;  // below 0: UpdateFogMaterial sets everything again on its next call
	// what UpdateFogMaterial last applied, each input on its own (terms it does not use stay 0)
	struct FFogInputs
	{
		float Dim = 0.f, ExposureStops = 0.f, TunnelFog = 0.f, DayGainStops = 0.f, Dark = 0.f, LightFadeStops = 0.f, Thick = 0.f;
		float SkyFadeStops = 0.f;  // the daylight gate on the route's dome, which its fog colour follows
		bool bAtmosphere = false;
	};
	FFogInputs AppliedFog;
	TArray<FLinearColor> SkyBaseTints;  // parallel to SkyMaterials
	TMap<uint32, FLinearColor> TextureMean;          // average colour of each texture
	// ---- the colour of surfaces as a reflectance (2026-12-02, docs/LIGHTING_REDESIGN.md 4.1). The game has no light
	// that falls off, so route authors paint the dark of a tunnel into its textures and material colours: tunnel
	// walls often come out at 0.001 - 0.01, where concrete is 0.25 - 0.4 and nothing real is darker
	// than about 0.04 (charcoal, fresh asphalt - the lower end of the range the engine's materials are made for).
	// Lit by lamps such a wall stays black, the camera opens far too wide for it, and the daylight beyond the
	// portal burns out. One rule for every lit material, wherever it is: its mean colour (texture x material
	// colour) is brought up to AlbedoMin by one factor for the whole material - the pattern stays. Black on purpose
	// (below AlbedoBlack: boards that hide what must not be seen) is left alone, and so are the black texels of
	// any texture: the mean is taken of the rest (TextureSurface). -BlAlbedoMin= (0 = off)
	float AlbedoMin = 0.f;
	float AlbedoBlack = 0.0005f;
	int32 AlbedoLifted = 0;      // materials the rule changed (for the log)
	// mean colour of what shows of each texture (linear; weighted by alpha, A = the share that shows) and of all of it
	// (TextureCut: of the texels a cut-out material draws at all, alpha 0.5 and more)
	TMap<uint32, FLinearColor> TextureShown;
	TMap<uint32, FLinearColor> TextureAll;
	TMap<uint32, FLinearColor> TextureCut;
	// mean colour of each texture's surface: as TextureAll / TextureShown / TextureCut, without the texels below
	// AlbedoBlack (black on purpose); b* = there is such a surface at all. What the reflectance rule reads.
	struct FSurfaceMean
	{
		FLinearColor All = FLinearColor::Black, Shown = FLinearColor::Black, Cut = FLinearColor::Black;
		bool bAll = false, bShown = false, bCut = false;
	};
	TMap<uint32, FSurfaceMean> TextureSurface;
	float AlbedoGainFor(const blf::Material& M) const;
	FLinearColor TintFor(const blf::Material& M) const;
	// ---- the sun as it is (docs/LIGHTING_REDESIGN.md 4.2): with the engine's sky its strength is one number and its
	// colour white - the atmosphere makes the colour of the hour - not what the route's Light.Diffuse / Ambient say
	// (they are colours on the game's screen, often dimmed and sometimes tinted all day).
	// -BlSunPhysical=0|1
	bool bSunPhysical = false;
	float SunShareFixed = 0.876f;   // what the usual setting (ambient 0.55, sun 0.55) came to: about 115,000 lux
	// the exposure law as one line (docs/LIGHTING_REDESIGN.md 4.5): -BlExpK= (slope), -BlExpKnee= (meter where daylight's
	// fixed exposure starts), -BlExpMax= (the most the camera opens); 0 = the nodes
	float ExpK = 0.f, ExpKnee = 6.f, ExpMax = 2.3f;
	float MeterLowPercent = -1.f, MeterHighPercent = -1.f;  // histogram metering: -BlMeterLow=, -BlMeterHigh= (the engine's own if not given)
	FLinearColor SkyMeanSum = FLinearColor(0, 0, 0, 0);  // sum of the average colours of the sky dome's parts; A counts them
	float SkyInside = 0.55f;          // strength of the sky light in enclosed places (-BlSkyInside=)
	float AppliedSkyIntensity = -1.f;
	float SkyColorGain = 1.f;         // the part of the sky light's tint above 1 (an 8-bit colour cannot hold it)
	float SkyOutside = 0.55f;         // strength of the sky light in the open (the look's SkyIntensity, -BlSky=)
	float SkyNeutral = 1.0f;  // 1: shade keeps some of the blue of the sky, as it has under a clear sky (user, 2026-11-29); 3 makes it colourless like the game                          // how strongly the sky light is tinted against the dome's colour (-BlSkyNeutral=, 0 = not)
	void UpdateSkyLightColor();
	void ApplyEngineSkyTint();  // SkyMeanSum from the weather's assumed engine-sky colour (start and live weather change)

	// lights of the route (docs/LIGHTS.md): a fixed pool, filled with the nearest ones every frame
	UPROPERTY(Transient)
	TArray<TObjectPtr<class USpotLightComponent>> RouteSpots;

	UPROPERTY(Transient)
	TArray<TObjectPtr<class UPointLightComponent>> RoutePoints;
	UPROPERTY(Transient)
	TArray<TObjectPtr<class URectLightComponent>> RouteRects;  // lamps with a shape (tubes, strips)

	float RouteLightGain = 1.f;  // -BlLights= (0 = off)
	float LampGain = 1.f;        // lamps found by their looks, on top of RouteLightGain (-BlLampGain=)
	float LampBarnDeg = 88.f;    // barn doors of lamps painted into a wall texture: angle (88 = the engine's, barely any) and length (-BlLampBarnDeg=, -BlLampBarnCm=)
	float LampBarnCm = 20.f;
	float PaintedMinCm = 60.f;   // lamps painted into a texture shine from a surface at least this wide (-BlPaintedMinCm=)
	float PaintedGain = 1.f;     // lamps painted into a texture only, on top of LampGain (-BlPaintedGain=, 0 = off)
	float SignalGain = 1.f;      // the lit lamps of signals (-BlSignalGain=, 0 = off)
	float PaintedGlow = 3.f;     // how much the nearly white texels of a texture with a painted lamp shine (-BlPaintedGlow=)
	bool bRouteShadows = false;  // -BlRouteShadows: every lamp of the route casts shadows (trial)
	int32 RouteLightsShown = 0;
	int32 RouteShadowsShown = 0;      // of them, casting shadows
	bool bLampShadows = true;         // shadows of the lamps near the train while it is dark (-BlLampShadows=0: off)
	float LampShadowAheadM = 200.f;   // in front of the cab (-BlLampShadowAhead=)
	float LampShadowBehindM = 30.f;   // behind it (-BlLampShadowBehind=)
	// Each lamp of the route keeps its light component for as long as it is among the nearest: the
	// list arrives sorted by distance, and handing the components out in that order gave every one
	// of them another lamp each frame of a run (all lights set up anew, at a cost of milliseconds a frame).
	// Pools: 0 = point, 1 = spot, 2 = rect.
	struct FRouteSlot
	{
		uint64 Key = 0;       // 0: free
		uint32 SeenFrame = 0;
		float Intensity = -1.f;
		uint32 Look = 0;      // what the lamp looked like when it was set up
	};
	TArray<FRouteSlot> RouteSlots[3];
	TMap<uint64, int32> RouteSlotOf[3];
	uint32 RouteLightFrame = 0;
	class ULocalLightComponent* RouteLight(int32 Pool, int32 Index) const;
	void PlaceRouteLights(const blf::Light* Lights, uint32 Count);

	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInstanceDynamic>> SkyMaterials;

	UPROPERTY(Transient)
	TObjectPtr<class AExponentialHeightFog> Fog;

	UPROPERTY(Transient)
	TObjectPtr<class USpotLightComponent> Headlight;       // the left lamp
	TObjectPtr<class USpotLightComponent> HeadlightRight;  // the right lamp
	// The engine's sky drawn by a sphere around the camera (M_Bve_EngineSky): sky below the horizon too,
	// instead of the planet's ground (2026-12-02). -BlSkySphere=0: the atmosphere draws the sky itself.
	TObjectPtr<class UStaticMeshComponent> SkySphere;
	float HeadSepCm = 120.f;      // between the two lamps (-BlHeadSep=)
	float HeadLampShare = 0.75f;  // each lamp's strength against the beam's Candela (-BlHeadShare=)
	UPROPERTY()
	TObjectPtr<class USpotLightComponent> HeadSpill;
	UPROPERTY(Transient)
	TObjectPtr<class UTexture2D> MeterMask;  // where the exposure is metered (the upper part of the picture)
	float HeadSpillShare = 0.1f;  // strength of the stray light, as a share of the low beam (-BlHeadSpill=, 0 = none)

	UPROPERTY(Transient)
	TObjectPtr<class USkyLightComponent> SkyLightComp;
	FLinearColor EmissiveFor(const blf::Material& M) const;
	FLinearColor AmbientFloor = FLinearColor(0, 0, 0, 1);
	float AmbientScale = 0.7f;  // share of the game's ambient light added as a floor (-BlAmbient=)
	float SunLuxBase = 8.f;
	bool bEnvironmentReady = false;

	// statistics and automated runs
	FString ShotPath;
	bool bQuitAfterShot = false;
	bool bShotRequested = false;
	int32 SettledFrames = 0;
	int32 TotalFrames = 0;
	double MeasureStart = 0;
	int32 MeasureFrames = 0;
	FString LoadSummary;
	int64 Triangles = 0;
	int32 PlacedInstances = 0;
	int32 UpdatedGroups = 0;
	double RecordSeconds = 0;
	double LastLog = 0;
	float SmoothedFrameMs = 0;

	// ---- settings while BVE runs (BveSettings.cpp; blformat.h "Settings while BVE runs"). The settings
	// are the -Bl... arguments: BVE hands over the arguments as they are now, what the engine can change
	// while it runs is applied here (the command line is replaced, then the parts are set up again),
	// otherwise BVE is asked to start the application again.
	void CheckSettings();
	/** Quality preset, DLSS, FSR and render size (-BlQuality / -BlDlss / -BlFsr / -BlScreenPercent / -BlTsrHistory): at the start and when they change. */
	void ApplyScaling();
	FString SettingsArgs;              // the arguments in force, as BVE sent them
	bool bSettingsBase = false;        // SettingsArgs holds the arguments the application started with
	uint32 SettingsDone = 0;
	TMap<FString, FString> ScalingDefaults;  // the engine's values of what ApplyScaling sets, from before it first did
	bool bDlssOn = false;
	bool bFsrOn = false;               // AMD FSR switched on by ApplyScaling ([UE] Fsr)
	TMap<FString, float> LiveDefaults;  // values settings changed live had when their argument was not given at the start
};
