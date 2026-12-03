#pragma once

#include "CoreMinimal.h"
#include "Engine/EngineTypes.h"
#include "Engine/HitResult.h"
#include "SDFieldScene.generated.h"

UENUM()
enum class ESDFieldShape : uint8
{
	Sphere,
	Box,
	Capsule
};

UENUM()
enum class ESDFieldOperation : uint8
{
	/** Add to the ordered fused field. */
	Union,
	/** Keep the intersection with the preceding fused field. */
	Intersection,
	/** Subtract from the preceding fused field. */
	Difference,
	/** An independent solid with its own collision responses. */
	Obstacle,
	/** Subtract from all fused solids and Obstacles, regardless of edit order. */
	Dig
};

USTRUCT()
struct SDFIELDPHYSICS_API FSDFieldEdit
{
	GENERATED_BODY()

	/** Primitive type: sphere, box, or capsule along the local Z axis. */
	UPROPERTY(EditAnywhere, Category = "SDF")
	ESDFieldShape 			Shape = ESDFieldShape::Sphere;
	/** Union/Intersection/Difference are ordered; Obstacle is independent; Dig subtracts from all solids after those operations. */
	UPROPERTY(EditAnywhere, Category = "SDF")
	ESDFieldOperation 		Operation = ESDFieldOperation::Obstacle;
	/** Position, rotation, and non-zero scale of the primitive relative to the SDF Actor. */
	UPROPERTY(EditAnywhere, Category = "SDF")
	FTransform 				Transform = FTransform::Identity;
	/** Local dimensions (cm): for sphere X is radius; for box XYZ are half extents; for capsule X is radius and Z is half height including end caps. */
	UPROPERTY(EditAnywhere, Category = "SDF")
	FVector 				Dimensions = FVector(100.0);
	/** Simulate an Obstacle or Dig tool as a separate Chaos rigid body; fused operations do not create independent bodies. */
	UPROPERTY(EditAnywhere, Category = "SDF|Physics", meta = (EditCondition = "Operation == ESDFieldOperation::Obstacle || Operation == ESDFieldOperation::Dig"))
	bool					bSimulatePhysics = false;
	/** Mass of the dynamic rigid body (kg). */
	UPROPERTY(EditAnywhere, Category = "SDF|Physics", meta = (EditCondition = "bSimulatePhysics", ClampMin = "0.001"))
	float					MassInKg = 10.0f;
	/** Collision responses for an independent Obstacle or simulated Dig tool. Dig tools always pass through SDF solids while carving them. */
	UPROPERTY(EditAnywhere, Category = "SDF|Physics", meta = (EditCondition = "Operation == ESDFieldOperation::Obstacle || Operation == ESDFieldOperation::Dig"))
	FCollisionResponseContainer CollisionResponses = FCollisionResponseContainer(ECR_Block);
	/** Leave sampled subtraction stamps behind as this Dig moves; stamps last only for the current game session. */
	UPROPERTY(EditAnywhere, Category = "SDF|Dig", meta = (EditCondition = "Operation == ESDFieldOperation::Dig"))
	bool					bPersistentDig = false;
};

// Geometric fields use scene coordinates; there is no associated collision object.
struct SDFIELDPHYSICS_API FSDFieldRayHit : public FHitResult
{
};

struct SDFIELDPHYSICS_API FSDFieldSpatialNode
{
	FBox		Bounds = FBox(ForceInit);
	double		MinDistanceScale = 0.0;
	int32 		Parent = INDEX_NONE;
	int32 		Left = INDEX_NONE;
	int32 		Right = INDEX_NONE;
	int32 		EditIndex = INDEX_NONE;
	int32 		Escape = INDEX_NONE;
	bool 		bBoundsUsable = false;
	bool	 	bUnionOnly = false;
	bool 		bDigOnly = false;
	bool 		bContainsDig = false;
};

// CPU-side scene. All methods, including cached queries, require external synchronization.
class SDFIELDPHYSICS_API FSDFieldScene
{
public:
	bool AddEdit(const FSDFieldEdit& Edit);
	bool UpdateEdit(int32 Index, const FSDFieldEdit& Edit);
	bool RemoveEdit(int32 Index);
	bool SetEdits(const TArray<FSDFieldEdit>& InEdits);
	void Clear();
	const TArray<FSDFieldEdit>& GetEdits() const { return Edits; }

	static bool TryGetEditBounds(const FSDFieldEdit& Edit, FBox& OutBounds);
	// Returns candidate indices in edit order. Bounds are conservative, not exact intersections.
	bool FindOverlappingEdits(const FBox& Bounds, TArray<int32>& OutIndices) const;
	const TArray<FSDFieldSpatialNode>& GetSpatialNodes() const { return SpatialNodes; }
	// Traversed BVH nodes and exact individual primitive hits, independent of CSG visibility.
	bool TraceSpatialRay(const FVector& Origin, const FVector& Direction, double MaxDistance,
		TArray<int32>& OutNodes, TArray<int32>& OutEditHits) const;

	// Returns false for an empty scene or invalid input.
	bool Evaluate(const FVector& Position, double& OutDistance) const;
	// Returns the edit whose value determines the ordered CSG result at this point.
	bool EvaluateWithSource(const FVector& Position, double& OutDistance, int32& OutEditIndex) const;
	bool EvaluateTerrain(const FVector& Position, double& OutDistance) const;
	bool EvaluateTerrainWithSource(const FVector& Position, double& OutDistance, int32& OutEditIndex) const;
	bool EvaluateObstacle(int32 EditIndex, const FVector& Position, double& OutDistance) const;
	bool EvaluateNormal(const FVector& Position, double Step, FVector& OutNormal) const;
	// Returns false for a miss, invalid input, an unrepresentable distance, or an undefined normal; OutHit is unchanged.
	bool Raycast(const FVector& Origin, const FVector& Direction, double MaxDistance, double HitTolerance, int32 MaxSteps, FSDFieldRayHit& OutHit) const;

	// Opt-in approximate query. Only sign-changing cells are interpolated.
	// Other cells and coordinates outside the cache's index range use Evaluate().
	bool ConfigureCache(double CellSize, int32 MaxBricks);
	bool EvaluateCached(const FVector& Position, double& OutDistance) const;
	int32 GetCachedBrickCount() const { return Bricks.Num(); }

private:
	static constexpr int32 			BrickCells = 4;
	static constexpr int32 			BrickSamples = BrickCells + 1;
	struct FBrick
	{
		double Samples[BrickSamples * BrickSamples * BrickSamples];
	};

	static bool IsValidEdit(const FSDFieldEdit& Edit);
	static double EvaluateEdit(const FSDFieldEdit& Edit, const FVector& Position);
	bool EvaluateInternal(const FVector& Position, double& OutDistance, int32* OutEditIndex, bool bIncludeObstacles) const;
	static FVector GetLocalHalfExtent(const FSDFieldEdit& Edit);
	void RebuildSpatialIndex();
	int32 BuildSpatialNode(int32 First, int32 Count, int32 Parent);
	void RefitSpatialNode(int32 NodeIndex);
	void InvalidateCache();
	void InvalidateCacheForLastUnion(const FSDFieldEdit* OldEdit, const FSDFieldEdit* NewEdit);

	TArray<FSDFieldEdit> 			Edits;
	TArray<FSDFieldSpatialNode> 	SpatialNodes;
	TArray<int32> 					EditLeafNodes;
	double 							CacheCellSize = 10.0;
	int32 							CacheMaxBricks = 128;
	mutable 						TMap<FIntVector, FBrick> Bricks;
};