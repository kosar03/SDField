#pragma once

#include "CoreMinimal.h"
#include "Components/PrimitiveComponent.h"
#include "GameFramework/Actor.h"
#include "SDFieldScene.h"
#include "SDFieldDebugActor.generated.h"

class FSDFieldGpuScene;
struct FSDFieldGpuSettings;
class USDFieldCollisionComponent;
class UPrimitiveComponent;

struct FSDFieldDebugBox
{
	FBox 		Bounds;
	FColor 		Color;
};

UCLASS(ClassGroup = (SDField), HideCategories = (Collision, Physics, Rendering))
class SDFIELDPHYSICS_API USDFieldDebugComponent : public UPrimitiveComponent
{
	GENERATED_BODY()

public:
	USDFieldDebugComponent();
	virtual ~USDFieldDebugComponent() override;
	bool BuildPreview(const TArray<FSDFieldEdit>& Edits, const FVector& Extent, int32 Resolution);
	const TArray<FVector>& GetSurfacePoints() const { return SurfacePoints; }
	void SetGpuScene(const FSDFieldScene& Scene, const FSDFieldGpuSettings& Settings);
	void UpdateGpuEdits(const TArray<FSDFieldEdit>& Edits, const TArray<int32>& ChangedIndices);
	void DisableGpuScene();
	void UpdateSpatialDebug(const FSDFieldScene& Scene, bool bShowNodes, bool bShowRay,
		const FVector& RayOrigin, const FVector& RayDirection, double RayLength);
	const TArray<FSDFieldDebugBox>& GetDebugBoxes() const { return DebugBoxes; }
	bool HasDebugRay() const { return bHasDebugRay; }
	FVector GetDebugRayStart() const { return DebugRayStart; }
	FVector GetDebugRayEnd() const { return DebugRayEnd; }

	virtual FPrimitiveSceneProxy* CreateSceneProxy() override;
	virtual FBoxSphereBounds CalcBounds(const FTransform& LocalToWorld) const override;
	virtual void OnRegister() override;
	virtual void OnUnregister() override;
	virtual void OnUpdateTransform(EUpdateTransformFlags UpdateTransformFlags, ETeleportType Teleport) override;

private:
	TArray<FVector> 			SurfacePoints;
	FVector 					PreviewExtent = FVector(150.0);
	TArray<FSDFieldDebugBox> 	DebugBoxes;
	FVector 					DebugRayStart = FVector::ZeroVector;
	FVector 					DebugRayEnd = FVector::ZeroVector;
	bool 						bHasDebugRay = false;
	TSharedPtr<FSDFieldGpuScene, ESPMode::ThreadSafe> GpuScene;
	TSharedPtr<FSDFieldGpuSettings> GpuSettings;
	FSDFieldScene 				GpuSceneData;
};

UCLASS()
class SDFIELDPHYSICS_API ASDFieldDebugActor : public AActor
{
	GENERATED_BODY()

public:
	ASDFieldDebugActor();
	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	// Call after modifying preview properties at runtime.
	UFUNCTION(CallInEditor, Category = "SDF")
	void RebuildPreview();

	UFUNCTION(BlueprintCallable, Category = "SDF|Physics")
	UPrimitiveComponent* GetDynamicBody(int32 EditIndex) const;

	/** SDF primitives and boolean operations applied in array order. */
	UPROPERTY(EditAnywhere, Category = "SDF")
	TArray<FSDFieldEdit> 			Edits;

	/** Local-space half extent (cm) of the debug point cloud; the grey box only indicates this range and does not limit GPU render distance. */
	UPROPERTY(EditAnywhere, Category = "SDF", meta = (ClampMin = "1.0"))
	FVector 						PreviewExtent = FVector(150.0);

	/** Number of sample cells per axis for the debug point cloud; higher is finer but slower, and does not affect GPU voxel resolution. */
	UPROPERTY(EditAnywhere, Category = "SDF", meta = (ClampMin = "2", ClampMax = "64"))
	int32 							Resolution = 32;

	/** Render the surface using the GPU distance field. */
	UPROPERTY(EditAnywhere, Category = "SDF|Rendering")
	bool 							bRenderSDF = true;

	/** Show the CPU-sampled debug point cloud; enabling this increases sampling and draw cost. */
	UPROPERTY(EditAnywhere, Category = "SDF|Rendering")
	bool 							bShowDebugPoints = false;

	/** Local-space voxel edge length (cm) of the finest clipmap level. Increase to expand coverage, but detail is reduced. */
	UPROPERTY(EditAnywhere, Category = "SDF|Rendering", meta = (ClampMin = "0.01"))
	double	 						CellSize = 10.0;

	/** Number of bricks per axis for each clipmap level. Increase to expand range while preserving per-level precision, at the cost of more memory and update cost. */
	UPROPERTY(EditAnywhere, Category = "SDF|Rendering", meta = (ClampMin = "2", ClampMax = "32"))
	int32 							BricksPerAxis = 16;

	/** Number of camera-following LOD levels; each additional level roughly doubles coverage, but distant voxels are coarser. The outermost level's half extent per axis is approximately Cell Size × 4 × Bricks Per Axis × 2^(Levels-1) / 2 (local cm). */
	UPROPERTY(EditAnywhere, Category = "SDF|Rendering", meta = (ClampMin = "1", ClampMax = "6"))
	int32 							ClipmapLevels = 4;

	/** Upper limit of GPU surface bricks per view. Insufficient capacity logs a warning, regions may be missing, and retries occur when capacity becomes available. */
	UPROPERTY(EditAnywhere, Category = "SDF|Rendering", meta = (ClampMin = "1", ClampMax = "4096"))
	int32 							MaxResidentBricks = 2048;

	/** Maximum number of GPU bricks rebuilt per view per frame. Increase to recover changed regions faster, at the cost of higher per-frame cost. */
	UPROPERTY(EditAnywhere, Category = "SDF|Rendering", meta = (ClampMin = "1", ClampMax = "4096"))
	int32 							MaxBrickUpdatesPerFrame = 128;

	/** Maximum marching steps allowed per render ray. Too low may miss surfaces; too high increases GPU cost. */
	UPROPERTY(EditAnywhere, Category = "SDF|Rendering", meta = (ClampMin = "8", ClampMax = "2048"))
	int32 							MaxRaySteps = 256;

	/** Color of the GPU distance field surface. */
	UPROPERTY(EditAnywhere, Category = "SDF|Rendering")
	FLinearColor 					SurfaceColor = FLinearColor(0.0f, 0.8f, 1.0f);

	/** Show the BVH bounding boxes of the SDF edit spatial index; a large number of nodes increases debug draw cost. */
	UPROPERTY(EditAnywhere, Category = "SDF|Debug")
	bool 							bShowBVH = false;

	/** Show the debug ray and the BVH nodes it traverses; a yellow leaf box means the ray hits a single primitive. */
	UPROPERTY(EditAnywhere, Category = "SDF|Debug")
	bool 							bShowBVHRay = false;

	/** Start point of the debug ray in actor local space (cm). */
	UPROPERTY(EditAnywhere, Category = "SDF|Debug", meta = (EditCondition = "bShowBVHRay"))
	FVector 						DebugRayOrigin = FVector(-300, 0, 0);

	/** Local-space direction of the debug ray; normalized when used and must not be a zero vector. */
	UPROPERTY(EditAnywhere, Category = "SDF|Debug", meta = (EditCondition = "bShowBVHRay"))
	FVector 						DebugRayDirection = FVector(1, 0, 0);

	/** Length of the debug ray in actor local space (cm). */
	UPROPERTY(EditAnywhere, Category = "SDF|Debug", meta = (EditCondition = "bShowBVHRay", ClampMin = "0.0"))
	double 							DebugRayLength = 600.0;

	/** Generate Chaos chunked collision for the static SDF scene at runtime; does not affect GPU rendering. */
	UPROPERTY(EditAnywhere, Category = "SDF|Physics")
	bool 							bGenerateCollision = true;

	/** Wait for nearby collision to be ready before simulating dynamic Edits; pause simulation when leaving collision coverage to avoid tunneling. */
	UPROPERTY(EditAnywhere, Category = "SDF|Physics")
	bool 							bWaitForCollisionBeforeSimulating = true;

	/** Local-space voxel edge length (cm) of the collision mesh; smaller is finer but more expensive to generate. Independent of the render Cell Size. */
	UPROPERTY(EditAnywhere, Category = "SDF|Physics", meta = (ClampMin = "0.01"))
	double 							CollisionCellSize = 25.0;

	/** Number of cells per axis for each collision chunk; the chunk's local-space edge length is this value multiplied by Collision Cell Size. */
	UPROPERTY(EditAnywhere, Category = "SDF|Physics", meta = (ClampMin = "2", ClampMax = "64"))
	int32 							CollisionCellsPerChunk = 16;

	/** Collision maintenance radius near the first player camera (world-space cm), not a render distance. Default 5000 cm = 50 m. */
	UPROPERTY(EditAnywhere, Category = "SDF|Physics", meta = (ClampMin = "1.0"))
	double 							CollisionRadius = 5000.0;

	/** Upper limit of collision chunks maintained simultaneously; when insufficient, chunks near the camera are kept first and a warning is logged. */
	UPROPERTY(EditAnywhere, Category = "SDF|Physics", meta = (ClampMin = "1", ClampMax = "8192"))
	int32 							MaxCollisionChunks = 1024;

	/** Upper limit of collision chunks generated simultaneously on worker threads. */
	UPROPERTY(EditAnywhere, Category = "SDF|Physics", meta = (ClampMin = "1", ClampMax = "32"))
	int32 							MaxConcurrentCollisionBuilds = 2;

	/** Maximum number of collision chunk build tasks launched per frame; increase to update faster, at the cost of more resource usage. */
	UPROPERTY(EditAnywhere, Category = "SDF|Physics", meta = (ClampMin = "1", ClampMax = "32"))
	int32 							MaxCollisionBuildsPerFrame = 2;

private:
	void SynchronizeDynamicBodies();
	void DestroyDynamicBody(int32 Index);

	UPROPERTY(VisibleAnywhere, Category = "SDF")
	TObjectPtr<USDFieldDebugComponent> 		Preview;
	UPROPERTY(VisibleAnywhere, Category = "SDF|Physics")
	TObjectPtr<USDFieldCollisionComponent> 	Collision;
	UPROPERTY(Transient)
	TArray<TObjectPtr<AActor>> 				DynamicActors;
	TArray<FSDFieldEdit> 					DynamicDefinitions;
	TArray<uint8> 							DynamicAwaitingCollision;
	TArray<FVector> 						DynamicLinearVelocity;
	TArray<FVector> 						DynamicAngularVelocity;
	TArray<FVector> 						DynamicBakedScale;
	bool 									bDynamicScaleSuspended = false;
};