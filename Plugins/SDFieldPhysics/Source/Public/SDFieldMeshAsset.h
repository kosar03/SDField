#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "SDFieldMeshAsset.generated.h"

class FSDFieldGrid;
class UStaticMesh;

/** Create a Data Asset of this type, choose SourceMesh, Bake, then save the asset.
 * CPU grid data is serialized in cooked/server builds independently of render distance fields.
 * Closed, consistently oriented LOD0 geometry is required. Mesh changes require a new bake.
 */
UCLASS(BlueprintType)
class SDFIELDPHYSICS_API USDFieldMeshAsset : public UDataAsset
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "SDF")
	TObjectPtr<UStaticMesh> SourceMesh;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "SDF", meta = (ClampMin = "0.1", Units = "cm"))
	float VoxelSize = 25.f;

	/** Must cover the collision field's DistanceBand divided by the smallest instance scale. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "SDF", meta = (ClampMin = "0.0", Units = "cm"))
	float Padding = 1000.f;

	UPROPERTY(EditAnywhere, Category = "SDF", meta = (ClampMin = "8", ClampMax = "67108864"))
	int32 MaxSamples = 4194304;

#if WITH_EDITOR
	/** Editor-only extraction. Keeps the last successful bake if extraction fails. Save after baking. */
	UFUNCTION(CallInEditor, Category = "SDF")
	void Bake();

	bool BakeMesh();
#endif

	virtual void Serialize(FArchive& Ar) override;
	TSharedPtr<const FSDFieldGrid, ESPMode::ThreadSafe> GetGrid() const { return Grid; }
	bool IsBakeCurrent() const;

private:
	UPROPERTY()
	TObjectPtr<UStaticMesh> BakedSourceMesh;

	UPROPERTY()
	float BakedVoxelSize = 0.f;

	UPROPERTY()
	float BakedPadding = 0.f;

	TSharedPtr<FSDFieldGrid, ESPMode::ThreadSafe> Grid;
};
