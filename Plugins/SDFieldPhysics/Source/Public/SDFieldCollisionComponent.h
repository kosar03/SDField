#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "VoxelStackLayer.h"
#include "SDFieldCollisionComponent.generated.h"

class FSDFieldCollisionField;
class USDFieldActorComponent;

/** Put on a planet or a dedicated field actor. Register finalized buildings through
 * USDFieldActorComponent. This field never changes rendering or Chaos collision.
 * Configure before registration; recreate/re-register sources to change these settings.
 *
 * VoxelWorld's fieldRay/fieldSweep consume trilinear Chunk/Cell data, not a sampler callback:
 * compose samples on the destination lattice, then update its cell masks and surface bounds.
 * Choose spacing fine enough to retain thin walls. Resampled corner unions can differ from the
 * pointwise union inside a cell. That project's meter-based positions/distances need conversion
 * to/from this centimeter-based API. Cast/physics routing is intentionally not installed here.
 */
UCLASS(ClassGroup = (Collision), meta = (BlueprintSpawnableComponent))
class SDFIELDPHYSICS_API USDFieldCollisionComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	/** Saturation distance in world cm. Every source's padded boundary must cover this distance. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "SDF", meta = (ClampMin = "0.1", Units = "cm"))
	float DistanceBand = 500.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "SDF", meta = (ClampMin = "1.0", Units = "cm"))
	double IndexCellSize = 10000.0;

	/** Supply negative-inside base distances in cm, in the same order as WorldPositions.
	 * Empty BaseDistances samples buildings only. All UObject-facing APIs are game-thread-only.
	 */
	UFUNCTION(BlueprintCallable, Category = "SDF")
	bool ComposeSamples(const TArray<FVector>& WorldPositions, const TArray<float>& BaseDistances, TArray<float>& OutDistances);

	/** Explicit adapter for the existing voxel volume layer. No stamps or terrain edits are made.
	 * Query the final terrain layer (including sculpting) and pass its distances to the union.
	 */
	UFUNCTION(BlueprintCallable, Category = "SDF")
	bool SampleVoxelVolume(
		FVoxelStackLayer Layer, const TArray<FVector>& WorldPositions,
		TArray<float>& OutDistances, int32 LOD = 0);

	/** Obtain on the game thread, then use Compose on workers without touching UObjects.
	 * Field reads see complete source updates, but separate reads need not share one revision.
	 */
	TSharedPtr<FSDFieldCollisionField, ESPMode::ThreadSafe> GetField();

	virtual void OnUnregister() override;

private:
	TSharedPtr<FSDFieldCollisionField, ESPMode::ThreadSafe> Field;
};
