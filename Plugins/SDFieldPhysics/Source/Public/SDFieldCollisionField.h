#pragma once

#include "CoreMinimal.h"
#include "HAL/CriticalSection.h"

class USDFieldMeshAsset;

/** CPU grid in mesh-local centimeters. Samples are vertex-centered, X + Size.X * (Y + Size.Y * Z).
 * Negative is solid. Published grids are immutable and shared by every instance of the asset.
 */
class SDFIELDPHYSICS_API FSDFieldGrid
{
public:
	static TSharedPtr<FSDFieldGrid, ESPMode::ThreadSafe> Create(
		const FVector& Origin, double Spacing, const FIntVector& Size,
		TArray<float>&& Values, FString& OutError);

	FBox GetBounds() const;
	double GetBoundaryDistance() const { return BoundaryDistance; }
	double GetSpacing() const { return Spacing; }
	const FIntVector& GetSize() const { return Size; }

	/** Returns false outside the sampled domain; never extrapolates or invents solid geometry. */
	bool Sample(const FVector& LocalPosition, float& OutDistance) const;

private:
	bool Validate(FString& OutError);
	void Serialize(FArchive& Ar);

	FVector Origin = FVector::ZeroVector;
	double Spacing = 0.0;
	FIntVector Size = FIntVector::ZeroValue;
	TArray<float> Values;
	double BoundaryDistance = 0.0;

	friend class USDFieldMeshAsset;
};

struct SDFIELDPHYSICS_API FSDFieldInstance
{
	TSharedPtr<const FSDFieldGrid, ESPMode::ThreadSafe> Grid;
	FTransform LocalToWorld = FTransform::Identity;
};

/** Incremental, CPU-only collision field. No Chaos objects, voxel stamps, mesh rebuilds, or UObject
 * access. Source updates and batched reads are synchronized; workers may retain a shared field.
 * Distances are truncated to +/- Band in world centimeters. Nonuniform scales preserve the zero
 * surface but use the smallest absolute scale for distance magnitudes, not an exact world SDF.
 */
class SDFIELDPHYSICS_API FSDFieldCollisionField
{
public:
	FSDFieldCollisionField(double InBand, double InIndexCellSize);

	/** Atomically replaces one actor's contribution. Failure preserves the previous contribution. */
	bool SetSource(const FGuid& Source, const TArray<FSDFieldInstance>& Instances, FString& OutError);
	void RemoveSource(const FGuid& Source);

	/** Union with any supplied field using min(Base, Building). Empty Base means empty space.
	 * Inputs and output use the same positions/order; failure leaves OutDistances unchanged.
	 * This is a sampled implicit field, not a certified sphere-tracing step length.
	 */
	bool Compose(
		TConstArrayView<FVector> Positions, TConstArrayView<float> BaseDistances,
		TArray<float>& OutDistances, FString& OutError) const;

	double GetBand() const { return Band; }
	double GetIndexCellSize() const { return IndexCellSize; }

private:
	struct FInstance
	{
		FSDFieldInstance Data;
		FBox WorldBounds = FBox(ForceInit);
		double DistanceScale = 1.0;
	};
	struct FSource
	{
		TArray<FInstance> Instances;
		TSet<FIntVector> Cells;
	};

	bool GetCell(const FVector& Position, FIntVector& OutCell) const;
	void RemoveSourceLocked(const FGuid& Source);

	const double Band;
	const double IndexCellSize;
	mutable FRWLock Lock;
	TMap<FGuid, FSource> Sources;
	TMap<FIntVector, TArray<FGuid>> Cells;
};
