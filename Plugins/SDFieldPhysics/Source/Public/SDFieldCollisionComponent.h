#pragma once

#include "CoreMinimal.h"
#include "Components/SceneComponent.h"
#include "SDFieldScene.h"
#include "SDFieldCollisionComponent.generated.h"

class UProceduralMeshComponent;
struct FSDFieldCollisionMesh;

struct FSDFieldCollisionSettings
{
	double 		CellSize = 25.0;
	int32 		CellsPerChunk = 16;
	double 		Radius = 5000.0;
	int32 		MaxChunks = 1024;
	int32 		MaxConcurrentBuilds = 2;
	int32 		MaxBuildsPerFrame = 2;
};

UCLASS(ClassGroup = (SDField), HideCategories = (Rendering, Collision))
class SDFIELDPHYSICS_API USDFieldCollisionComponent : public USceneComponent
{
	GENERATED_BODY()

public:
	USDFieldCollisionComponent();
	virtual ~USDFieldCollisionComponent() override;

	bool Configure(const FSDFieldScene& Scene, const FSDFieldCollisionSettings& Settings);
	void Disable();
	int32 GetChunkCount() const;
	int32 GetPendingChunkCount() const;
	bool IsWithinCoverage(const FVector& WorldPosition, double Radius) const;
	bool IsReadyAround(const FVector& WorldPosition, double Radius) const;
	FString GetStatusDescription() const;

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;
	virtual void OnUnregister() override;

private:
	struct 								FState;
	void CompleteChunk(FIntVector Chunk, uint64 Version, bool bSuccess, FSDFieldCollisionMesh&& Mesh, FString&& Error);
	void RemoveChunk(const FIntVector& Chunk);

	TSharedPtr<FState> 					State;
	UPROPERTY(Transient)
	TArray<TObjectPtr<UProceduralMeshComponent>> CollisionMeshes;
};
