#pragma once

#include "CoreMinimal.h"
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
	Union,
	Intersection,
	Difference
};

USTRUCT()
struct SDFIELDPHYSICS_API FSDFieldEdit
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = "SDF")
	ESDFieldShape 			Shape = ESDFieldShape::Sphere;
	UPROPERTY(EditAnywhere, Category = "SDF")
	ESDFieldOperation 		Operation = ESDFieldOperation::Union;
	UPROPERTY(EditAnywhere, Category = "SDF")
	FTransform 				Transform = FTransform::Identity;
	// Sphere: radius X. Box: half-extents XYZ. Capsule: radius X, total half-height Z.
	UPROPERTY(EditAnywhere, Category = "SDF")
	FVector 				Dimensions = FVector(100.0);
	UPROPERTY(EditAnywhere, Category = "SDF|Physics")
	bool bSimulatePhysics = false;
	UPROPERTY(EditAnywhere, Category = "SDF|Physics", meta = (EditCondition = "bSimulatePhysics", ClampMin = "0.001"))
	float MassInKg = 10.0f;
};

struct SDFIELDPHYSICS_API FSDFieldRayHit
{
	FVector 				Position = FVector::ZeroVector;
	FVector 				Normal = FVector::ZeroVector;
	double Distance = 0.0;
};

struct SDFIELDPHYSICS_API FSDFieldSpatialNode
{
	FBox Bounds = FBox(ForceInit);
	double MinDistanceScale = 0.0;
	int32 Parent = INDEX_NONE;
	int32 Left = INDEX_NONE;
	int32 Right = INDEX_NONE;
	int32 EditIndex = INDEX_NONE;
	int32 Escape = INDEX_NONE;
	bool bBoundsUsable = false;
	bool bUnionOnly = false;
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

	// Returns false for an empty scene or invalid input.
	bool Evaluate(const FVector& Position, double& OutDistance) const;
	bool EvaluateNormal(const FVector& Position, double Step, FVector& OutNormal) const;
	bool Raycast(const FVector& Origin, const FVector& Direction, double MaxDistance,
		double HitTolerance, int32 MaxSteps, FSDFieldRayHit& OutHit) const;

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
	static FVector GetLocalHalfExtent(const FSDFieldEdit& Edit);
	void RebuildSpatialIndex();
	int32 BuildSpatialNode(int32 First, int32 Count, int32 Parent);
	void RefitSpatialNode(int32 NodeIndex);
	void InvalidateCache();
	void InvalidateCacheForLastUnion(const FSDFieldEdit* OldEdit, const FSDFieldEdit* NewEdit);

	TArray<FSDFieldEdit> 			Edits;
	TArray<FSDFieldSpatialNode> SpatialNodes;
	TArray<int32> EditLeafNodes;
	double 							CacheCellSize = 10.0;
	int32 							CacheMaxBricks = 128;
	mutable 						TMap<FIntVector, FBrick> Bricks;
};
