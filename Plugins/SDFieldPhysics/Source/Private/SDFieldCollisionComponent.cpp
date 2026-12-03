#include "SDFieldCollisionComponent.h"

#include "SDFieldChanges.h"
#include "SDFieldCollisionMesh.h"

#include "Async/Async.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "PhysicsEngine/BodySetup.h"
#include "PhysicsEngine/PhysicsConstraintComponent.h"
#include "ProceduralMeshComponent.h"

DEFINE_LOG_CATEGORY_STATIC(LogSDFieldCollision, Log, All);

namespace SDFieldCollision
{
	constexpr int64 MaxSearchChunks = 300000;

	bool IsFiniteVector(const FVector& V)
	{
		return FMath::IsFinite(V.X) && FMath::IsFinite(V.Y) && FMath::IsFinite(V.Z);
	}

	bool ValidSettings(const FSDFieldCollisionSettings& S)
	{
		return FMath::IsFinite(S.CellSize) && S.CellSize >= 0.01 && S.CellSize <= 1.0e12
			&& S.CellsPerChunk >= 2 && S.CellsPerChunk <= 64
			&& FMath::IsFinite(S.Radius) && S.Radius > 0.0 && S.Radius <= 1.0e12
			&& S.MaxChunks >= 1 && S.MaxChunks <= 8192
			&& S.MaxConcurrentBuilds >= 1 && S.MaxConcurrentBuilds <= 32
			&& S.MaxBuildsPerFrame >= 1 && S.MaxBuildsPerFrame <= 32;
	}
}

struct USDFieldCollisionComponent::FState
{
	struct FSection
	{
		TWeakObjectPtr<UProceduralMeshComponent> Mesh;
		TWeakObjectPtr<UBodySetup> PreviousBodySetup;
		TMap<int32, TWeakObjectPtr<UPhysicsConstraintComponent>> DigFilters;
		TMap<int32, TWeakObjectPtr<UPrimitiveComponent>> FilteredBodies;
	};

	struct FChunk
	{
		uint64 Version = 0;
		uint64 RunningVersion = 0;
		uint64 RunningStructureVersion = 0;
		bool bDirty = true;
		bool bInFlight = false;
		bool bFailed = false;
		bool bHasResult = false;
		TArray<FSection> ActiveSections;
		TArray<FSection> PendingSections;
		double CookStart = 0.0;
		bool bAwaitingCook = false;
		bool bCookWarning = false;
		bool bFilterWarning = false;
	};
	struct FBodyPair
	{
		TWeakObjectPtr<UPrimitiveComponent> Dig;
		TWeakObjectPtr<UPrimitiveComponent> Obstacle;
		TWeakObjectPtr<UPhysicsConstraintComponent> Filter;
	};

	FSDFieldCollisionSettings Settings;
	TSharedPtr<const FSDFieldScene, ESPMode::ThreadSafe> Scene;
	TMap<FIntVector, FChunk> Chunks;
	TSet<FIntVector> MissingChunks;
	TArray<TWeakObjectPtr<UPrimitiveComponent>> DynamicBodies;
	TArray<TWeakObjectPtr<UPrimitiveComponent>> ObstacleBodies;
	TMap<uint64, FBodyPair> DigObstacleFilters;
	TArray<FBox> DirtyBounds;
	FVector LastFocus = FVector::ZeroVector;
	FTransform LastTransform = FTransform::Identity;
	uint64 NextVersion = 0;
	uint64 StructureVersion = 0;
	int32 InFlightCount = 0;
	bool bEnabled = false;
	bool bFullRefresh = true;
	bool bHasFocus = false;
	bool bReportedSearchLimit = false;
	bool bReportedChunkLimit = false;
	bool bReportedMissingFocus = false;
	bool bSceneHasUnion = false;
	bool bSceneHasStaticObstacle = false;

	double ChunkWidth() const { return Settings.CellSize * Settings.CellsPerChunk; }

	FBox ChunkBounds(const FIntVector& Chunk) const
	{
		const FVector Min = FVector(Chunk) * ChunkWidth();
		return FBox(Min, Min + FVector(ChunkWidth()));
	}

	void MarkDirty(FChunk& Chunk)
	{
		Chunk.bDirty = true;
		Chunk.bFailed = false;
		if (Chunk.ActiveSections.IsEmpty())
		{
			Chunk.bHasResult = false;
		}
		Chunk.Version = ++NextVersion;
	}

	bool SearchBounds(const FTransform& Transform, const FVector& Focus, FBox& OutLocalBounds, double& OutRadius)
	{
		const FVector Scale = Transform.GetScale3D().GetAbs();
		if (!Transform.IsValid() || Scale.GetMin() <= UE_SMALL_NUMBER)
		{
			UE_LOG(LogSDFieldCollision, Error, TEXT("SDF collision actor transform is invalid or has zero scale."));
			return false;
		}
		OutRadius = Settings.Radius + ChunkWidth() * Scale.GetMax();
		const FBox WorldBounds(Focus - FVector(OutRadius), Focus + FVector(OutRadius));
		OutLocalBounds = WorldBounds.InverseTransformBy(Transform);
		if (!SDFieldCollision::IsFiniteVector(OutLocalBounds.Min) || !SDFieldCollision::IsFiniteVector(OutLocalBounds.Max))
		{
			UE_LOG(LogSDFieldCollision, Error, TEXT("SDF collision search bounds exceed the numeric range."));
			return false;
		}
		return true;
	}

	bool GetChunkRange(const FBox& SearchBox, FIntVector& OutMin, FIntVector& OutMax)
	{
		const FVector Min = SearchBox.Min / ChunkWidth();
		const FVector Max = SearchBox.Max / ChunkWidth();
		const double Limit = static_cast<double>(MAX_int32 - 2);
		if (!SDFieldCollision::IsFiniteVector(Min) || !SDFieldCollision::IsFiniteVector(Max)
			|| Min.GetAbs().GetMax() > Limit || Max.GetAbs().GetMax() > Limit)
		{
			return false;
		}
		OutMin = FIntVector(FMath::FloorToInt(Min.X), FMath::FloorToInt(Min.Y), FMath::FloorToInt(Min.Z));
		OutMax = FIntVector(FMath::FloorToInt(Max.X), FMath::FloorToInt(Max.Y), FMath::FloorToInt(Max.Z));
		const int64 X = static_cast<int64>(OutMax.X) - OutMin.X + 1;
		const int64 Y = static_cast<int64>(OutMax.Y) - OutMin.Y + 1;
		const int64 Z = static_cast<int64>(OutMax.Z) - OutMin.Z + 1;
		return X > 0 && Y > 0 && Z > 0 && X <= SDFieldCollision::MaxSearchChunks
			&& Y <= SDFieldCollision::MaxSearchChunks / X && Z <= SDFieldCollision::MaxSearchChunks / (X * Y);
	}

	bool HasSurfacePotential(const FIntVector& Chunk, const FTransform& Transform, const FVector& Focus,
		double Radius, TArray<int32>& Scratch, bool& bOutPotential)
	{
		if (!bSceneHasUnion && !bSceneHasStaticObstacle)
		{
			bOutPotential = false;
			return true;
		}
		const FBox LocalBox = ChunkBounds(Chunk);
		const FBox WorldBox = LocalBox.TransformBy(Transform);
		if (WorldBox.ComputeSquaredDistanceToPoint(Focus) > Radius * Radius)
		{
			bOutPotential = false;
			return true;
		}
		if (!Scene->FindOverlappingEdits(LocalBox, Scratch))
		{
			return false;
		}
		if (Scratch.IsEmpty())
		{
			bOutPotential = false;
			return true;
		}
		const double Limit = ChunkWidth() * FMath::Sqrt(3.0) * 0.5 + UE_KINDA_SMALL_NUMBER;
		double Distance = 0.0;
		if (bSceneHasUnion && !Scene->EvaluateTerrain(LocalBox.GetCenter(), Distance))
		{
			return false;
		}
		bOutPotential = bSceneHasUnion && FMath::Abs(Distance) <= Limit;
		for (int32 Index : Scratch)
		{
			const FSDFieldEdit& Edit = Scene->GetEdits()[Index];
			if (!bOutPotential && Edit.Operation == ESDFieldOperation::Obstacle && !Edit.bSimulatePhysics)
			{
				if (!Scene->EvaluateObstacle(Index, LocalBox.GetCenter(), Distance))
				{
					return false;
				}
				bOutPotential = FMath::Abs(Distance) <= Limit;
			}
		}
		return true;
	}

	bool Gather(const FBox& LocalBounds, const FTransform& Transform, const FVector& Focus, double Radius,
		TSet<FIntVector>& Out)
	{
		FIntVector Min, Max;
		if (!GetChunkRange(LocalBounds, Min, Max))
		{
			if (!bReportedSearchLimit)
			{
				UE_LOG(LogSDFieldCollision, Error, TEXT("SDF collision search exceeds %lld chunks or the coordinate range; increase collision cell size or reduce radius."),
					SDFieldCollision::MaxSearchChunks);
				bReportedSearchLimit = true;
			}
			return false;
		}
		TArray<int32> Scratch;
		for (int32 Z = Min.Z; Z <= Max.Z; ++Z)
		{
			for (int32 Y = Min.Y; Y <= Max.Y; ++Y)
			{
				for (int32 X = Min.X; X <= Max.X; ++X)
				{
					const FIntVector Key(X, Y, Z);
					if (Out.Contains(Key))
					{
						continue;
					}
					bool bPotential = false;
					if (!HasSurfacePotential(Key, Transform, Focus, Radius, Scratch, bPotential))
					{
						UE_LOG(LogSDFieldCollision, Error, TEXT("SDF collision field evaluation failed for chunk %s."), *Key.ToString());
						return false;
					}
					if (bPotential)
					{
						Out.Add(Key);
					}
				}
			}
		}
		bReportedSearchLimit = false;
		return true;
	}

	void AddChunk(const FIntVector& Key)
	{
		FChunk& Chunk = Chunks.Add(Key);
		MarkDirty(Chunk);
	}
};

USDFieldCollisionComponent::USDFieldCollisionComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = false;
	PrimaryComponentTick.TickGroup = TG_PrePhysics;
	State = MakeShared<FState>();
}

USDFieldCollisionComponent::~USDFieldCollisionComponent() = default;

bool USDFieldCollisionComponent::Configure(const FSDFieldScene& Scene, const FSDFieldCollisionSettings& Settings)
{
	check(IsInGameThread());
	if (!SDFieldCollision::ValidSettings(Settings))
	{
		UE_LOG(LogSDFieldCollision, Error, TEXT("Invalid SDF collision settings; collision disabled."));
		Disable();
		return false;
	}
	const bool bGeometryChanged = !State->bEnabled || State->Settings.CellSize != Settings.CellSize
		|| State->Settings.CellsPerChunk != Settings.CellsPerChunk
		|| State->Settings.bGenerateChunks != Settings.bGenerateChunks;
	const bool bCoverageChanged = bGeometryChanged || State->Settings.Radius != Settings.Radius
		|| State->Settings.MaxChunks != Settings.MaxChunks;
	bool bStructureChanged = !State->Scene || State->Scene->GetEdits().Num() > Scene.GetEdits().Num();
	if (!bStructureChanged)
	{
		for (int32 Index = 0; Index < State->Scene->GetEdits().Num(); ++Index)
		{
			const FSDFieldEdit& Old = State->Scene->GetEdits()[Index];
			const FSDFieldEdit& New = Scene.GetEdits()[Index];
			if (Old.Operation != New.Operation
				|| (New.Operation == ESDFieldOperation::Obstacle && Old.bSimulatePhysics != New.bSimulatePhysics)
				|| (New.Operation == ESDFieldOperation::Obstacle && !New.bSimulatePhysics
					&& !(Old.CollisionResponses == New.CollisionResponses)))
			{
				bStructureChanged = true;
				break;
			}
		}
	}
	if (bGeometryChanged || bStructureChanged)
	{
		++State->StructureVersion;
	}
	if (bGeometryChanged)
	{
		TArray<FIntVector> Keys;
		State->Chunks.GetKeys(Keys);
		for (const FIntVector& Key : Keys)
		{
			RemoveChunk(Key);
		}
		State->DirtyBounds.Reset();
		State->MissingChunks.Reset();
	}
	else if (bStructureChanged)
	{
		State->bFullRefresh = true;
		TArray<FIntVector> Keys;
		State->Chunks.GetKeys(Keys);
		for (const FIntVector& Key : Keys)
		{
			DiscardChunkSections(Key, true);
			FState::FChunk& Chunk = State->Chunks.FindChecked(Key);
			Chunk.bAwaitingCook = false;
			State->MarkDirty(Chunk);
		}
	}
	else if (State->Scene)
	{
		TArray<FBox> Dirty;
		TArray<FSDFieldEdit> Previous = State->Scene->GetEdits();
		for (int32 Index = 0; Index < Previous.Num(); ++Index)
		{
			if (Previous[Index].Operation == ESDFieldOperation::Obstacle && Previous[Index].bSimulatePhysics
				&& Scene.GetEdits()[Index].Operation == ESDFieldOperation::Obstacle && Scene.GetEdits()[Index].bSimulatePhysics)
			{
				Previous[Index] = Scene.GetEdits()[Index];
			}
		}
		const double Band = 2.0 * FMath::Sqrt(3.0) * Settings.CellSize;
		if (!SDFieldChanges::FindDirtyBounds(Previous, Scene.GetEdits(), Band, Dirty))
		{
			State->bFullRefresh = true;
			for (auto& Pair : State->Chunks)
			{
				State->MarkDirty(Pair.Value);
			}
		}
		else if (!Dirty.IsEmpty())
		{
			if (!State->MissingChunks.IsEmpty())
			{
				State->bFullRefresh = true;
			}
			for (auto& Pair : State->Chunks)
			{
				const FBox ChunkBox = State->ChunkBounds(Pair.Key);
				if (Dirty.ContainsByPredicate([&ChunkBox](const FBox& DirtyBox) { return ChunkBox.Intersect(DirtyBox); }))
				{
					State->MarkDirty(Pair.Value);
				}
			}
			State->DirtyBounds.Append(Dirty);
		}
	}
	State->Settings = Settings;
	State->Scene = MakeShared<FSDFieldScene, ESPMode::ThreadSafe>(Scene);
	State->bSceneHasUnion = Scene.GetEdits().ContainsByPredicate([](const FSDFieldEdit& Edit)
		{ return Edit.Operation == ESDFieldOperation::Union; });
	State->bSceneHasStaticObstacle = Scene.GetEdits().ContainsByPredicate([](const FSDFieldEdit& Edit)
		{ return Edit.Operation == ESDFieldOperation::Obstacle && !Edit.bSimulatePhysics; });
	State->bEnabled = true;
	State->bFullRefresh |= bCoverageChanged;
	State->bReportedChunkLimit = false;
	SetComponentTickEnabled(true);
	return true;
}

bool USDFieldCollisionComponent::UpdateEdits(const TArray<FSDFieldEdit>& Edits, const TArray<int32>& ChangedIndices)
{
	check(IsInGameThread());
	if (!State->bEnabled || !State->Scene || Edits.Num() > State->Scene->GetEdits().Num())
	{
		return false;
	}
	FSDFieldScene Updated = *State->Scene;
	for (int32 Index : ChangedIndices)
	{
		if (!Edits.IsValidIndex(Index) || !Updated.UpdateEdit(Index, Edits[Index]))
		{
			return false;
		}
	}
	return Configure(Updated, State->Settings);
}

bool USDFieldCollisionComponent::UpdateScene(const FSDFieldScene& Scene)
{
	check(IsInGameThread());
	return State->bEnabled && Configure(Scene, State->Settings);
}

void USDFieldCollisionComponent::SetDynamicBody(int32 EditIndex, UPrimitiveComponent* Body)
{
	check(IsInGameThread());
	if (EditIndex < 0)
	{
		return;
	}
	if (State->DynamicBodies.Num() <= EditIndex)
	{
		State->DynamicBodies.SetNum(EditIndex + 1);
	}
	if (State->DynamicBodies[EditIndex].Get() == Body)
	{
		return;
	}
	for (auto It = State->DigObstacleFilters.CreateIterator(); It; ++It)
	{
		if (static_cast<int32>(It.Key() >> 32) == EditIndex)
		{
			RemoveSelfFilter(It.Value().Filter.Get());
			It.RemoveCurrent();
		}
	}
	for (auto& Pair : State->Chunks)
	{
		TArray<FState::FSection>* SectionSets[] = { &Pair.Value.ActiveSections, &Pair.Value.PendingSections };
		for (TArray<FState::FSection>* Sections : SectionSets)
		{
			for (FState::FSection& Section : *Sections)
			{
				if (TWeakObjectPtr<UPhysicsConstraintComponent>* Filter = Section.DigFilters.Find(EditIndex))
				{
					RemoveSelfFilter(Filter->Get());
					Section.DigFilters.Remove(EditIndex);
					Section.FilteredBodies.Remove(EditIndex);
				}
			}
		}
	}
	State->DynamicBodies[EditIndex] = Body;
}

void USDFieldCollisionComponent::SetObstacleBody(int32 EditIndex, UPrimitiveComponent* Body)
{
	check(IsInGameThread());
	if (EditIndex < 0)
	{
		return;
	}
	if (State->ObstacleBodies.Num() <= EditIndex)
	{
		State->ObstacleBodies.SetNum(EditIndex + 1);
	}
	if (State->ObstacleBodies[EditIndex].Get() == Body)
	{
		return;
	}
	for (auto It = State->DigObstacleFilters.CreateIterator(); It; ++It)
	{
		if (static_cast<int32>(It.Key() & MAX_uint32) == EditIndex)
		{
			RemoveSelfFilter(It.Value().Filter.Get());
			It.RemoveCurrent();
		}
	}
	State->ObstacleBodies[EditIndex] = Body;
}

void USDFieldCollisionComponent::RemoveSelfFilter(UPhysicsConstraintComponent* Constraint)
{
	if (IsValid(Constraint))
	{
		Constraint->BreakConstraint();
		SelfCollisionFilters.Remove(Constraint);
		Constraint->DestroyComponent();
	}
}

UPhysicsConstraintComponent* USDFieldCollisionComponent::CreateSelfFilter(UPrimitiveComponent* Body, UPrimitiveComponent* Mesh)
{
	if (!IsValid(Body) || !IsValid(Mesh))
	{
		return nullptr;
	}
	UPhysicsConstraintComponent* Constraint = NewObject<UPhysicsConstraintComponent>(GetOwner(), NAME_None, RF_Transient);
	if (!Constraint)
	{
		return nullptr;
	}
	Constraint->SetupAttachment(this);
	Constraint->SetLinearXLimit(LCM_Free, 0.0f);
	Constraint->SetLinearYLimit(LCM_Free, 0.0f);
	Constraint->SetLinearZLimit(LCM_Free, 0.0f);
	Constraint->SetAngularSwing1Limit(ACM_Free, 0.0f);
	Constraint->SetAngularSwing2Limit(ACM_Free, 0.0f);
	Constraint->SetAngularTwistLimit(ACM_Free, 0.0f);
	Constraint->SetDisableCollision(true);
	Constraint->RegisterComponent();
	Constraint->SetConstrainedComponents(Body, NAME_None, Mesh, NAME_None);
	if (!Constraint->ConstraintInstance.IsValidConstraintInstance())
	{
		Constraint->DestroyComponent();
		return nullptr;
	}
	SelfCollisionFilters.Add(Constraint);
	return Constraint;
}

void USDFieldCollisionComponent::DiscardChunkSections(const FIntVector& Chunk, bool bPending)
{
	FState::FChunk* Existing = State->Chunks.Find(Chunk);
	if (!Existing)
	{
		return;
	}
	TArray<FState::FSection>& Sections = bPending ? Existing->PendingSections : Existing->ActiveSections;
	for (FState::FSection& Section : Sections)
	{
		for (auto& Filter : Section.DigFilters)
		{
			RemoveSelfFilter(Filter.Value.Get());
		}
		if (UProceduralMeshComponent* Mesh = Section.Mesh.Get())
		{
			CollisionMeshes.Remove(Mesh);
			Mesh->DestroyComponent();
		}
	}
	Sections.Reset();
}

void USDFieldCollisionComponent::RemoveChunk(const FIntVector& Chunk)
{
	if (State->Chunks.Contains(Chunk))
	{
		DiscardChunkSections(Chunk, true);
		DiscardChunkSections(Chunk, false);
		State->Chunks.Remove(Chunk);
	}
}

void USDFieldCollisionComponent::Disable()
{
	check(IsInGameThread());
	State->bEnabled = false;
	State->Scene.Reset();
	State->DirtyBounds.Reset();
	State->MissingChunks.Reset();
	for (auto& Pair : State->DigObstacleFilters)
	{
		RemoveSelfFilter(Pair.Value.Filter.Get());
	}
	State->DigObstacleFilters.Reset();
	TArray<FIntVector> Keys;
	State->Chunks.GetKeys(Keys);
	for (const FIntVector& Key : Keys)
	{
		RemoveChunk(Key);
	}
	State->bHasFocus = false;
	SetComponentTickEnabled(false);
}

void USDFieldCollisionComponent::OnUnregister()
{
	Disable();
	Super::OnUnregister();
}

int32 USDFieldCollisionComponent::GetChunkCount() const
{
	return State->Chunks.Num();
}

int32 USDFieldCollisionComponent::GetPendingChunkCount() const
{
	int32 Count = State->MissingChunks.Num();
	for (const auto& Pair : State->Chunks)
	{
		Count += Pair.Value.bDirty || Pair.Value.bInFlight || Pair.Value.bAwaitingCook || Pair.Value.bFailed ? 1 : 0;
	}
	return Count;
}

FString USDFieldCollisionComponent::GetStatusDescription() const
{
	int32 Dirty = 0, Building = 0, Cooking = 0, Failed = 0;
	for (const auto& Pair : State->Chunks)
	{
		Dirty += Pair.Value.bDirty ? 1 : 0;
		Building += Pair.Value.bInFlight ? 1 : 0;
		Cooking += Pair.Value.bAwaitingCook ? 1 : 0;
		Failed += Pair.Value.bFailed ? 1 : 0;
	}
	return FString::Printf(TEXT("chunks=%d dirty=%d building=%d cooking=%d failed=%d missing=%d"),
		State->Chunks.Num(), Dirty, Building, Cooking, Failed, State->MissingChunks.Num());
}

bool USDFieldCollisionComponent::IsWithinCoverage(const FVector& WorldPosition, double Radius) const
{
	if (!State->bEnabled || !State->bHasFocus
		|| !SDFieldCollision::IsFiniteVector(WorldPosition) || !FMath::IsFinite(Radius) || Radius < 0.0)
	{
		return false;
	}
	const double CoveredDistance = FMath::Max(0.0, State->Settings.Radius - Radius);
	if (FVector::DistSquared(WorldPosition, State->LastFocus) > CoveredDistance * CoveredDistance)
	{
		return false;
	}
	const FBox LocalBox = FBox(WorldPosition - FVector(Radius), WorldPosition + FVector(Radius))
		.InverseTransformBy(GetComponentTransform());
	for (const FIntVector& Key : State->MissingChunks)
	{
		if (State->ChunkBounds(Key).Intersect(LocalBox))
		{
			return false;
		}
	}
	return true;
}

bool USDFieldCollisionComponent::IsReadyAround(const FVector& WorldPosition, double Radius) const
{
	if (!IsWithinCoverage(WorldPosition, Radius) || State->bFullRefresh || !State->DirtyBounds.IsEmpty())
	{
		return false;
	}
	const FBox LocalBox = FBox(WorldPosition - FVector(Radius), WorldPosition + FVector(Radius))
		.InverseTransformBy(GetComponentTransform());
	for (const auto& Pair : State->Chunks)
	{
		const FState::FChunk& Chunk = Pair.Value;
		if (!Chunk.bHasResult && (Chunk.bDirty || Chunk.bInFlight || Chunk.bAwaitingCook || Chunk.bFailed)
			&& State->ChunkBounds(Pair.Key).Intersect(LocalBox))
		{
			return false;
		}
	}
	return true;
}

bool USDFieldCollisionComponent::AreSelfCollisionFiltersReady(int32 EditIndex) const
{
	if (!State->bEnabled || !State->DynamicBodies.IsValidIndex(EditIndex))
	{
		return false;
	}
	const UPrimitiveComponent* Body = State->DynamicBodies[EditIndex].Get();
	if (!Body)
	{
		return false;
	}
	for (int32 Index = 0; Index < State->ObstacleBodies.Num(); ++Index)
	{
		UPrimitiveComponent* Obstacle = State->ObstacleBodies[Index].Get();
		if (!Obstacle)
		{
			continue;
		}
		const uint64 Key = (static_cast<uint64>(static_cast<uint32>(EditIndex)) << 32) | static_cast<uint32>(Index);
		const FState::FBodyPair* Pair = State->DigObstacleFilters.Find(Key);
		if (!Pair || Pair->Dig.Get() != Body || Pair->Obstacle.Get() != Obstacle || !Pair->Filter.IsValid()
			|| !Pair->Filter->ConstraintInstance.IsValidConstraintInstance())
		{
			return false;
		}
	}
	for (const auto& Pair : State->Chunks)
	{
		for (const FState::FSection& Section : Pair.Value.ActiveSections)
		{
			const TWeakObjectPtr<UPhysicsConstraintComponent>* Filter = Section.DigFilters.Find(EditIndex);
			const TWeakObjectPtr<UPrimitiveComponent>* FilteredBody = Section.FilteredBodies.Find(EditIndex);
			if (!Filter || !Filter->IsValid() || !FilteredBody || FilteredBody->Get() != Body
				|| !(*Filter)->ConstraintInstance.IsValidConstraintInstance())
			{
				return false;
			}
		}
	}
	return true;
}

bool USDFieldCollisionComponent::AreObstacleCollisionFiltersReady(int32 EditIndex) const
{
	if (!State->bEnabled || !State->ObstacleBodies.IsValidIndex(EditIndex))
	{
		return false;
	}
	const UPrimitiveComponent* Obstacle = State->ObstacleBodies[EditIndex].Get();
	if (!Obstacle)
	{
		return false;
	}
	for (int32 Index = 0; Index < State->DynamicBodies.Num(); ++Index)
	{
		UPrimitiveComponent* Dig = State->DynamicBodies[Index].Get();
		if (!Dig)
		{
			continue;
		}
		const uint64 Key = (static_cast<uint64>(static_cast<uint32>(Index)) << 32) | static_cast<uint32>(EditIndex);
		const FState::FBodyPair* Pair = State->DigObstacleFilters.Find(Key);
		if (!Pair || Pair->Dig.Get() != Dig || Pair->Obstacle.Get() != Obstacle || !Pair->Filter.IsValid()
			|| !Pair->Filter->ConstraintInstance.IsValidConstraintInstance())
		{
			return false;
		}
	}
	return true;
}

void USDFieldCollisionComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (!State->bEnabled || !State->Scene || !GetWorld() || !GetWorld()->IsGameWorld())
	{
		return;
	}
	for (int32 DigIndex = 0; DigIndex < State->DynamicBodies.Num(); ++DigIndex)
	{
		UPrimitiveComponent* Dig = State->DynamicBodies[DigIndex].Get();
		if (!Dig)
		{
			continue;
		}
		for (int32 ObstacleIndex = 0; ObstacleIndex < State->ObstacleBodies.Num(); ++ObstacleIndex)
		{
			UPrimitiveComponent* Obstacle = State->ObstacleBodies[ObstacleIndex].Get();
			if (!Obstacle)
			{
				continue;
			}
			const uint64 Key = (static_cast<uint64>(static_cast<uint32>(DigIndex)) << 32) | static_cast<uint32>(ObstacleIndex);
			FState::FBodyPair* Existing = State->DigObstacleFilters.Find(Key);
			if (Existing && Existing->Dig.Get() == Dig && Existing->Obstacle.Get() == Obstacle
				&& Existing->Filter.IsValid() && Existing->Filter->ConstraintInstance.IsValidConstraintInstance())
			{
				continue;
			}
			if (Existing)
			{
				RemoveSelfFilter(Existing->Filter.Get());
				State->DigObstacleFilters.Remove(Key);
			}
			UPhysicsConstraintComponent* Filter = CreateSelfFilter(Dig, Obstacle);
			if (Filter)
			{
				FState::FBodyPair& Pair = State->DigObstacleFilters.Add(Key);
				Pair.Dig = Dig;
				Pair.Obstacle = Obstacle;
				Pair.Filter = Filter;
			}
			else
			{
				UE_LOG(LogSDFieldCollision, Error, TEXT("Failed to filter Dig edit %d and Obstacle %d."), DigIndex, ObstacleIndex);
			}
		}
	}
	if (!State->Settings.bGenerateChunks)
	{
		return;
	}
	APlayerController* Controller = GetWorld()->GetFirstPlayerController();
	if (!Controller)
	{
		if (!State->bReportedMissingFocus)
		{
			UE_LOG(LogSDFieldCollision, Warning, TEXT("SDF collision requires a local player controller to determine its streaming focus."));
			State->bReportedMissingFocus = true;
		}
		return;
	}
	State->bReportedMissingFocus = false;
	const FVector Focus = Controller->PlayerCameraManager ? Controller->PlayerCameraManager->GetCameraLocation()
		: Controller->GetFocalLocation();
	const FTransform Transform = GetComponentTransform();
	const double MovementThreshold = State->ChunkWidth() * Transform.GetScale3D().GetAbs().GetMin() * 0.5;
	if (!State->bHasFocus || !Transform.Equals(State->LastTransform, 0.0)
		|| FVector::DistSquared(Focus, State->LastFocus) > MovementThreshold * MovementThreshold)
	{
		State->bFullRefresh = true;
	}
	FBox LocalSearch;
	double EffectiveRadius = 0.0;
	if (!State->SearchBounds(Transform, Focus, LocalSearch, EffectiveRadius))
	{
		return;
	}
	if (State->bFullRefresh)
	{
		TSet<FIntVector> DesiredSet;
		TArray<int32> Nearby;
		if ((State->bSceneHasUnion || State->bSceneHasStaticObstacle) && (!State->Scene->FindOverlappingEdits(LocalSearch, Nearby)
			|| (!Nearby.IsEmpty() && !State->Gather(LocalSearch, Transform, Focus, EffectiveRadius, DesiredSet))))
		{
			return;
		}
		TArray<FIntVector> Desired = DesiredSet.Array();
		Desired.Sort([this, &Transform, &Focus](const FIntVector& A, const FIntVector& B)
		{
			return FVector::DistSquared(Transform.TransformPosition(State->ChunkBounds(A).GetCenter()), Focus)
				< FVector::DistSquared(Transform.TransformPosition(State->ChunkBounds(B).GetCenter()), Focus);
		});
		State->MissingChunks.Reset();
		if (Desired.Num() > State->Settings.MaxChunks)
		{
			if (!State->bReportedChunkLimit)
			{
				UE_LOG(LogSDFieldCollision, Warning, TEXT("SDF collision chunk budget reached (%d of %d); increase Max Collision Chunks for complete coverage."),
					State->Settings.MaxChunks, Desired.Num());
				State->bReportedChunkLimit = true;
			}
			for (int32 Index = State->Settings.MaxChunks; Index < Desired.Num(); ++Index)
			{
				State->MissingChunks.Add(Desired[Index]);
			}
			Desired.SetNum(State->Settings.MaxChunks);
		}
		DesiredSet = TSet<FIntVector>(Desired);
		TArray<FIntVector> Existing;
		State->Chunks.GetKeys(Existing);
		for (const FIntVector& Key : Existing)
		{
			if (!DesiredSet.Contains(Key))
			{
				RemoveChunk(Key);
			}
		}
		for (const FIntVector& Key : Desired)
		{
			if (!State->Chunks.Contains(Key))
			{
				State->AddChunk(Key);
			}
		}
		State->DirtyBounds.Reset();
		State->bFullRefresh = false;
		State->bHasFocus = true;
		State->LastFocus = Focus;
		State->LastTransform = Transform;
	}
	else if (!State->DirtyBounds.IsEmpty())
	{
		TSet<FIntVector> NewCandidates;
		TSet<FIntVector> Visited;
		bool bTooLarge = false;
		for (const FBox& Dirty : State->DirtyBounds)
		{
			if (!Dirty.Intersect(LocalSearch))
			{
				continue;
			}
			const FBox Region = Dirty.Overlap(LocalSearch);
			FIntVector Min, Max;
			if (!State->GetChunkRange(Region, Min, Max))
			{
				bTooLarge = true;
				break;
			}
			for (int32 Z = Min.Z; Z <= Max.Z; ++Z)
			{
				for (int32 Y = Min.Y; Y <= Max.Y; ++Y)
				{
					for (int32 X = Min.X; X <= Max.X; ++X)
					{
						Visited.Add(FIntVector(X, Y, Z));
					}
				}
			}
			if (!State->Gather(Region, Transform, Focus, EffectiveRadius, NewCandidates))
			{
				bTooLarge = true;
				break;
			}
		}
		if (bTooLarge)
		{
			State->bFullRefresh = true;
			return;
		}
		for (const FIntVector& Key : Visited)
		{
			if (FState::FChunk* Chunk = State->Chunks.Find(Key))
			{
				if (!NewCandidates.Contains(Key))
				{
					RemoveChunk(Key);
				}
				else
				{
					State->MarkDirty(*Chunk);
				}
			}
		}
		for (const FIntVector& Key : NewCandidates)
		{
			if (!State->Chunks.Contains(Key))
			{
				if (State->Chunks.Num() >= State->Settings.MaxChunks)
				{
					State->bFullRefresh = true;
					break;
				}
				State->AddChunk(Key);
			}
		}
		State->DirtyBounds.Reset();
	}

	const double Now = FPlatformTime::Seconds();
	TArray<FIntVector> Pending;
	for (auto& Pair : State->Chunks)
	{
		FState::FChunk& Chunk = Pair.Value;
		for (FState::FSection& Section : Chunk.ActiveSections)
		{
			for (int32 Index = 0; Index < State->DynamicBodies.Num(); ++Index)
			{
				UPrimitiveComponent* Body = State->DynamicBodies[Index].Get();
				if (!Body)
				{
					continue;
				}
				TWeakObjectPtr<UPhysicsConstraintComponent>* Existing = Section.DigFilters.Find(Index);
				const TWeakObjectPtr<UPrimitiveComponent>* Filtered = Section.FilteredBodies.Find(Index);
				if (Existing && Existing->IsValid() && Filtered && Filtered->Get() == Body
					&& (*Existing)->ConstraintInstance.IsValidConstraintInstance())
				{
					continue;
				}
				if (Existing)
				{
					RemoveSelfFilter(Existing->Get());
				}
				UPhysicsConstraintComponent* Filter = CreateSelfFilter(Body, Section.Mesh.Get());
				if (Filter)
				{
					Section.DigFilters.Add(Index, Filter);
					Section.FilteredBodies.Add(Index, Body);
				}
				else if (!Chunk.bFilterWarning)
				{
					UE_LOG(LogSDFieldCollision, Error, TEXT("Failed to filter Dig edit %d in chunk %s."), Index, *Pair.Key.ToString());
					Chunk.bFilterWarning = true;
				}
			}
		}
		if (Chunk.bAwaitingCook)
		{
			bool bAllCooked = true;
			for (const FState::FSection& Section : Chunk.PendingSections)
			{
				const UProceduralMeshComponent* Mesh = Section.Mesh.Get();
				if (!Mesh || Mesh->ProcMeshBodySetup == Section.PreviousBodySetup.Get())
				{
					bAllCooked = false;
				}
			}
			if (bAllCooked)
			{
				bool bAllFiltered = true;
				for (FState::FSection& Section : Chunk.PendingSections)
				{
					UProceduralMeshComponent* Mesh = Section.Mesh.Get();
					Mesh->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
					for (int32 Index = 0; Index < State->DynamicBodies.Num(); ++Index)
					{
						UPrimitiveComponent* Body = State->DynamicBodies[Index].Get();
						if (Body)
						{
							UPhysicsConstraintComponent* Filter = CreateSelfFilter(Body, Mesh);
							if (Filter)
							{
								Section.DigFilters.Add(Index, Filter);
								Section.FilteredBodies.Add(Index, Body);
							}
							else
							{
								bAllFiltered = false;
							}
						}
					}
				}
				if (bAllFiltered)
				{
					DiscardChunkSections(Pair.Key, false);
					Chunk.ActiveSections = MoveTemp(Chunk.PendingSections);
					Chunk.bAwaitingCook = false;
					Chunk.bHasResult = true;
					Chunk.bFilterWarning = false;
				}
				else
				{
					for (FState::FSection& Section : Chunk.PendingSections)
					{
						for (auto& Filter : Section.DigFilters)
						{
							RemoveSelfFilter(Filter.Value.Get());
						}
						Section.DigFilters.Reset();
						Section.FilteredBodies.Reset();
						Section.Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
					}
					if (!Chunk.bFilterWarning)
					{
						UE_LOG(LogSDFieldCollision, Error, TEXT("Failed to install self-collision filters for chunk %s."),
							*Pair.Key.ToString());
						Chunk.bFilterWarning = true;
					}
				}
			}
			else if (!Chunk.bCookWarning && Now - Chunk.CookStart > 10.0)
			{
				UE_LOG(LogSDFieldCollision, Warning, TEXT("Chaos collision cooking has not completed for SDF chunk %s."), *Pair.Key.ToString());
				Chunk.bCookWarning = true;
			}
		}
		if (Chunk.bDirty && !Chunk.bInFlight && !Chunk.bAwaitingCook)
		{
			Pending.Add(Pair.Key);
		}
	}
	Pending.Sort([this, &Transform, &Focus](const FIntVector& A, const FIntVector& B)
	{
		return FVector::DistSquared(Transform.TransformPosition(State->ChunkBounds(A).GetCenter()), Focus)
			< FVector::DistSquared(Transform.TransformPosition(State->ChunkBounds(B).GetCenter()), Focus);
	});
	int32 Started = 0;
	for (const FIntVector& Key : Pending)
	{
		if (Started >= State->Settings.MaxBuildsPerFrame || State->InFlightCount >= State->Settings.MaxConcurrentBuilds)
		{
			break;
		}
		FState::FChunk& Chunk = State->Chunks.FindChecked(Key);
		Chunk.bDirty = false;
		Chunk.bInFlight = true;
		Chunk.RunningVersion = Chunk.Version;
		Chunk.RunningStructureVersion = State->StructureVersion;
		++State->InFlightCount;
		++Started;
		const uint64 Version = Chunk.Version;
		const int32 Cells = State->Settings.CellsPerChunk;
		const double CellSize = State->Settings.CellSize;
		const TSharedPtr<const FSDFieldScene, ESPMode::ThreadSafe> Snapshot = State->Scene;
		const TWeakObjectPtr<USDFieldCollisionComponent> WeakThis(this);
		Async(EAsyncExecution::ThreadPool, [WeakThis, Snapshot, Key, Version, Cells, CellSize]()
		{
			FSDFieldCollisionMesh Mesh;
			FString Error;
			const bool bSuccess = SDFieldCollisionMesh::Build(*Snapshot, Key, Cells, CellSize, Mesh, Error);
			AsyncTask(ENamedThreads::GameThread, [WeakThis, Key, Version, bSuccess,
				Mesh = MoveTemp(Mesh), Error = MoveTemp(Error)]() mutable
			{
				if (USDFieldCollisionComponent* Component = WeakThis.Get())
				{
					Component->CompleteChunk(Key, Version, bSuccess, MoveTemp(Mesh), MoveTemp(Error));
				}
			});
		});
	}
}

void USDFieldCollisionComponent::CompleteChunk(FIntVector Key, uint64 Version, bool bSuccess,
	FSDFieldCollisionMesh&& Mesh, FString&& Error)
{
	check(IsInGameThread());
	State->InFlightCount = FMath::Max(0, State->InFlightCount - 1);
	FState::FChunk* Chunk = State->Chunks.Find(Key);
	if (!Chunk || !Chunk->bInFlight || Chunk->RunningVersion != Version)
	{
		return;
	}
	Chunk->bInFlight = false;
	if (!State->bEnabled || Chunk->RunningStructureVersion != State->StructureVersion)
	{
		return;
	}
	if (!bSuccess)
	{
		Chunk->bFailed = Chunk->Version == Version;
		UE_LOG(LogSDFieldCollision, Error, TEXT("Failed to build SDF collision chunk %s: %s"), *Key.ToString(), *Error);
		return;
	}
	if (Mesh.Indices.IsEmpty())
	{
		if (Chunk->Version != Version)
		{
			return;
		}
		DiscardChunkSections(Key, false);
		Chunk->bAwaitingCook = false;
		Chunk->bHasResult = true;
		return;
	}
	if (Mesh.Indices.Num() % 3 != 0 || Mesh.SurfaceEditIndices.Num() != Mesh.Indices.Num() / 3)
	{
		Chunk->bFailed = true;
		UE_LOG(LogSDFieldCollision, Error, TEXT("Invalid SDF collision triangle provenance for chunk %s."), *Key.ToString());
		return;
	}
	struct FSectionMesh
	{
		TArray<FVector> Vertices;
		TArray<int32> Indices;
		TMap<int32, int32> VertexMap;
	};
	TMap<int32, FSectionMesh> Groups;
	for (int32 Triangle = 0; Triangle < Mesh.SurfaceEditIndices.Num(); ++Triangle)
	{
		const int32 Owner = Mesh.SurfaceEditIndices[Triangle];
		FSectionMesh& Group = Groups.FindOrAdd(Owner);
		for (int32 Corner = 0; Corner < 3; ++Corner)
		{
			const int32 OldIndex = Mesh.Indices[Triangle * 3 + Corner];
			if (!Mesh.Vertices.IsValidIndex(OldIndex))
			{
				Chunk->bFailed = true;
				UE_LOG(LogSDFieldCollision, Error, TEXT("Invalid SDF collision vertex in chunk %s."), *Key.ToString());
				return;
			}
			int32* NewIndex = Group.VertexMap.Find(OldIndex);
			if (!NewIndex)
			{
				const int32 Added = Group.Vertices.Add(Mesh.Vertices[OldIndex]);
				NewIndex = &Group.VertexMap.Add(OldIndex, Added);
			}
			Group.Indices.Add(*NewIndex);
		}
	}
	for (auto& Pair : Groups)
	{
		UProceduralMeshComponent* Component = NewObject<UProceduralMeshComponent>(GetOwner(), NAME_None, RF_Transient);
		if (!Component)
		{
			Chunk->bFailed = true;
			DiscardChunkSections(Key, true);
			UE_LOG(LogSDFieldCollision, Error, TEXT("Could not allocate SDF collision component for chunk %s."), *Key.ToString());
			return;
		}
		Component->SetupAttachment(this);
		Component->SetMobility(EComponentMobility::Movable);
		Component->SetVisibility(false);
		Component->SetHiddenInGame(true);
		Component->SetCollisionProfileName(TEXT("BlockAll"));
		Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		if (State->Scene->GetEdits().IsValidIndex(Pair.Key)
			&& State->Scene->GetEdits()[Pair.Key].Operation == ESDFieldOperation::Obstacle)
		{
			Component->SetCollisionResponseToChannels(State->Scene->GetEdits()[Pair.Key].CollisionResponses);
			Component->SetGenerateOverlapEvents(true);
		}
		Component->bUseComplexAsSimpleCollision = true;
		Component->bUseAsyncCooking = true;
		CollisionMeshes.Add(Component);
		Component->RegisterComponent();
		FState::FSection& Section = Chunk->PendingSections.AddDefaulted_GetRef();
		Section.Mesh = Component;
		Section.PreviousBodySetup = Component->GetBodySetup();
		// ProceduralMeshComponent flips input winding again when cooking Chaos triangles.
		for (int32 Index = 0; Index < Pair.Value.Indices.Num(); Index += 3)
		{
			Swap(Pair.Value.Indices[Index], Pair.Value.Indices[Index + 1]);
		}
		Component->CreateMeshSection(0, Pair.Value.Vertices, Pair.Value.Indices, {}, {}, {}, {}, true);
	}
	Chunk->CookStart = FPlatformTime::Seconds();
	Chunk->bAwaitingCook = true;
	Chunk->bCookWarning = false;
	Chunk->bFilterWarning = false;
	UE_LOG(LogSDFieldCollision, Verbose, TEXT("Cooking collision chunk %s with %d triangles and %d sections."),
		*Key.ToString(), Mesh.Indices.Num() / 3, Chunk->PendingSections.Num());
}
