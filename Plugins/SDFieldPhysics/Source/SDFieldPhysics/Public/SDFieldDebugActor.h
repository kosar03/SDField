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

	virtual FPrimitiveSceneProxy* CreateSceneProxy() override;
	virtual FBoxSphereBounds CalcBounds(const FTransform& LocalToWorld) const override;
	virtual void OnRegister() override;
	virtual void OnUnregister() override;
	virtual void OnUpdateTransform(EUpdateTransformFlags UpdateTransformFlags, ETeleportType Teleport) override;

private:
	TArray<FVector> 			SurfacePoints;
	FVector 					PreviewExtent = FVector(150.0);
	TSharedPtr<FSDFieldGpuScene, ESPMode::ThreadSafe> GpuScene;
	TSharedPtr<FSDFieldGpuSettings> GpuSettings;
	FSDFieldScene GpuSceneData;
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

	UPROPERTY(EditAnywhere, Category = "SDF")
	TArray<FSDFieldEdit> 			Edits;

	UPROPERTY(EditAnywhere, Category = "SDF", meta = (ClampMin = "1.0"))
	FVector 						PreviewExtent = FVector(150.0);

	UPROPERTY(EditAnywhere, Category = "SDF", meta = (ClampMin = "2", ClampMax = "64"))
	int32 							Resolution = 32;

	UPROPERTY(EditAnywhere, Category = "SDF|Rendering")
	bool bRenderSDF = true;

	UPROPERTY(EditAnywhere, Category = "SDF|Rendering")
	bool bShowDebugPoints = false;

	UPROPERTY(EditAnywhere, Category = "SDF|Rendering", meta = (ClampMin = "0.01"))
	double CellSize = 10.0;

	UPROPERTY(EditAnywhere, Category = "SDF|Rendering", meta = (ClampMin = "2", ClampMax = "32"))
	int32 BricksPerAxis = 16;

	UPROPERTY(EditAnywhere, Category = "SDF|Rendering", meta = (ClampMin = "1", ClampMax = "6"))
	int32 ClipmapLevels = 4;

	UPROPERTY(EditAnywhere, Category = "SDF|Rendering", meta = (ClampMin = "1", ClampMax = "4096"))
	int32 MaxResidentBricks = 2048;

	UPROPERTY(EditAnywhere, Category = "SDF|Rendering", meta = (ClampMin = "1", ClampMax = "4096"))
	int32 MaxBrickUpdatesPerFrame = 128;

	UPROPERTY(EditAnywhere, Category = "SDF|Rendering", meta = (ClampMin = "8", ClampMax = "2048"))
	int32 MaxRaySteps = 256;

	UPROPERTY(EditAnywhere, Category = "SDF|Rendering")
	FLinearColor SurfaceColor = FLinearColor(0.0f, 0.8f, 1.0f);

	UPROPERTY(EditAnywhere, Category = "SDF|Physics")
	bool bGenerateCollision = true;

	UPROPERTY(EditAnywhere, Category = "SDF|Physics", meta = (ClampMin = "0.01"))
	double CollisionCellSize = 25.0;

	UPROPERTY(EditAnywhere, Category = "SDF|Physics", meta = (ClampMin = "2", ClampMax = "64"))
	int32 CollisionCellsPerChunk = 16;

	UPROPERTY(EditAnywhere, Category = "SDF|Physics", meta = (ClampMin = "1.0"))
	double CollisionRadius = 5000.0;

	UPROPERTY(EditAnywhere, Category = "SDF|Physics", meta = (ClampMin = "1", ClampMax = "8192"))
	int32 MaxCollisionChunks = 1024;

	UPROPERTY(EditAnywhere, Category = "SDF|Physics", meta = (ClampMin = "1", ClampMax = "32"))
	int32 MaxConcurrentCollisionBuilds = 2;

	UPROPERTY(EditAnywhere, Category = "SDF|Physics", meta = (ClampMin = "1", ClampMax = "32"))
	int32 MaxCollisionBuildsPerFrame = 2;

private:
	void SynchronizeDynamicBodies();
	void DestroyDynamicBody(int32 Index);

	UPROPERTY(VisibleAnywhere, Category = "SDF")
	TObjectPtr<USDFieldDebugComponent> 	Preview;
	UPROPERTY(VisibleAnywhere, Category = "SDF|Physics")
	TObjectPtr<USDFieldCollisionComponent> Collision;
	UPROPERTY(Transient)
	TArray<TObjectPtr<AActor>> DynamicActors;
	TArray<FSDFieldEdit> DynamicDefinitions;
	TArray<uint8> DynamicAwaitingCollision;
	TArray<FVector> DynamicLinearVelocity;
	TArray<FVector> DynamicAngularVelocity;
	bool bDynamicScaleSuspended = false;
};
