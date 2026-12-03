#pragma once

#include "CoreMinimal.h"
#include "Components/SceneComponent.h"
#include "SDFieldScene.h"
#include "SDFieldCollisionComponent.generated.h"

class UProceduralMeshComponent;
class UPhysicsConstraintComponent;
class UPrimitiveComponent;
struct FSDFieldCollisionMesh;

struct FSDFieldCollisionSettings
{
	double 		CellSize = 25.0;
	int32 		CellsPerChunk = 16;
	double 		Radius = 5000.0;
	int32 		MaxChunks = 1024;
	int32 		MaxConcurrentBuilds = 2;
	int32 		MaxBuildsPerFrame = 2;
	bool 		bGenerateChunks = true;
};

UCLASS(ClassGroup = (SDField), HideCategories = (Rendering, Collision))
class SDFIELDPHYSICS_API USDFieldCollisionComponent : public USceneComponent
{
	GENERATED_BODY()

public:
	USDFieldCollisionComponent();
	virtual ~USDFieldCollisionComponent() override;

	bool Configure(const FSDFieldScene& Scene, const FSDFieldCollisionSettings& Settings);
	bool UpdateScene(const FSDFieldScene& Scene);
	bool UpdateEdits(const TArray<FSDFieldEdit>& Edits, const TArray<int32>& ChangedIndices);
	void SetDynamicBody(int32 EditIndex, UPrimitiveComponent* Body);
	void SetObstacleBody(int32 EditIndex, UPrimitiveComponent* Body);
	void Disable();
	int32 GetChunkCount() const;
	int32 GetPendingChunkCount() const;
	int32 GetSelfCollisionFilterCount() const { return SelfCollisionFilters.Num(); }
	bool IsWithinCoverage(const FVector& WorldPosition, double Radius) const;
	bool IsReadyAround(const FVector& WorldPosition, double Radius) const;
	bool AreSelfCollisionFiltersReady(int32 EditIndex) const;
	bool AreObstacleCollisionFiltersReady(int32 EditIndex) const;
	FString GetStatusDescription() const;

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;
	virtual void OnUnregister() override;

private:
	struct 								FState;
	void CompleteChunk(FIntVector Chunk, uint64 Version, bool bSuccess, FSDFieldCollisionMesh&& Mesh, FString&& Error);
	void RemoveChunk(const FIntVector& Chunk);
	void DiscardChunkSections(const FIntVector& Chunk, bool bPending);
	void RemoveSelfFilter(UPhysicsConstraintComponent* Constraint);
	UPhysicsConstraintComponent* CreateSelfFilter(UPrimitiveComponent* Body, UPrimitiveComponent* Mesh);

	TSharedPtr<FState> 					State;
	UPROPERTY(Transient)
	TArray<TObjectPtr<UProceduralMeshComponent>> CollisionMeshes;
	UPROPERTY(Transient)
	TArray<TObjectPtr<UPhysicsConstraintComponent>> SelfCollisionFilters;
};
