#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "SDFieldActorComponent.generated.h"

class FSDFieldCollisionField;
struct FSDFieldInstance;
class USDFieldMeshAsset;
class USDFieldCollisionComponent;

/** Put on a building actor and assign one baked asset per distinct StaticMesh.
 * Call RegisterWithField only after placement is finalized; call RefreshField after any component
 * transform/mesh change or world-origin rebase. Unregistering/destroying the component removes it.
 * Multiple regular StaticMeshComponents are supported; ISM/HISM and deformed meshes are rejected.
 * This component does not disable existing collision or automatically migrate physical simulation.
 */
UCLASS(ClassGroup = (Collision), meta = (BlueprintSpawnableComponent))
class SDFIELDPHYSICS_API USDFieldActorComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "SDF")
	TArray<TObjectPtr<USDFieldMeshAsset>> MeshSDFAssets;

#if WITH_EDITOR
	/** Bake assigned data assets; save those assets afterwards. No runtime mesh reads are required. */
	UFUNCTION(CallInEditor, Category = "SDF")
	void BakeAssignedMeshes();
#endif

	UFUNCTION(BlueprintCallable, Category = "SDF")
	bool RegisterWithField(USDFieldCollisionComponent* Target);

	UFUNCTION(BlueprintCallable, Category = "SDF")
	bool RefreshField();

	UFUNCTION(BlueprintCallable, Category = "SDF")
	void RemoveFromField();

	/** Captures the owner's actual mesh-component world transforms, sharing baked grid storage. */
	bool CaptureInstances(TArray<FSDFieldInstance>& OutInstances, FString& OutError) const;

	virtual void OnUnregister() override;

private:
	FGuid SourceID;
	TWeakObjectPtr<USDFieldCollisionComponent> TargetField;
	TSharedPtr<FSDFieldCollisionField, ESPMode::ThreadSafe> RegisteredField;
};
