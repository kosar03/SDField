#include "SDFieldCollisionComponent.h"

#include "SDFieldChanges.h"
#include "SDFieldCollisionMesh.h"

#include "Async/Async.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "PhysicsEngine/BodySetup.h"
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
	struct FChunk
	{
		uint64 Version = 0;
		uint64 RunningVersion = 0;
		bool bDirty = true;
		bool bInFlight = false;
		bool bFailed = false;
		bool bHasResult = false;
		TWeakObjectPtr<UProceduralMeshComponent> Mesh;
		TWeakObjectPtr<UBodySetup> PreviousBodySetup;
		double CookStart = 0.0;
		bool bAwaitingCook = false;
		bool bCookWarning = false;
	};

	FSDFieldCollisionSettings Settings;
	TSharedPtr<const FSDFieldScene, ESPMode::ThreadSafe> Scene;
	TMap<FIntVector, FChunk> Chunks;
	TSet<FIntVector> MissingChunks;
	TArray<FBox> DirtyBounds;
	FVector LastFocus = FVector::ZeroVector;
	FTransform LastTransform = FTransform::Identity;
	uint64 NextVersion = 0;
	int32 InFlightCount = 0;
	bool bEnabled = false;
	bool bFullRefresh = true;
	bool bHasFocus = false;
	bool bReportedSearchLimit = false;
	bool bReportedChunkLimit = false;
	bool bReportedMissingFocus = false;
	bool bSceneHasUnion = false;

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
		if (!Chunk.Mesh.IsValid())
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
		if (!bSceneHasUnion)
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
		double Distance = 0.0;
		if (!Scene->Evaluate(LocalBox.GetCenter(), Distance))
		{
			return false;
		}
		bOutPotential = FMath::Abs(Distance) <= ChunkWidth() * FMath::Sqrt(3.0) * 0.5 + UE_KINDA_SMALL_NUMBER;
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
		|| State->Settings.CellsPerChunk != Settings.CellsPerChunk;
	const bool bCoverageChanged = bGeometryChanged || State->Settings.Radius != Settings.Radius
		|| State->Settings.MaxChunks != Settings.MaxChunks;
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
	else if (State->Scene)
	{
		TArray<FBox> Dirty;
		const double Band = 2.0 * FMath::Sqrt(3.0) * Settings.CellSize;
		if (!SDFieldChanges::FindDirtyBounds(State->Scene->GetEdits(), Scene.GetEdits(), Band, Dirty))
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
	State->bEnabled = true;
	State->bFullRefresh |= bCoverageChanged;
	State->bReportedChunkLimit = false;
	SetComponentTickEnabled(true);
	return true;
}

void USDFieldCollisionComponent::RemoveChunk(const FIntVector& Chunk)
{
	if (FState::FChunk* Existing = State->Chunks.Find(Chunk))
	{
		if (UProceduralMeshComponent* Mesh = Existing->Mesh.Get())
		{
			CollisionMeshes.Remove(Mesh);
			Mesh->DestroyComponent();
		}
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

void USDFieldCollisionComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (!State->bEnabled || !State->Scene || !GetWorld() || !GetWorld()->IsGameWorld())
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
		if (State->bSceneHasUnion && (!State->Scene->FindOverlappingEdits(LocalSearch, Nearby)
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
		if (Chunk.bAwaitingCook && Chunk.Mesh.IsValid())
		{
			if (Chunk.Mesh->ProcMeshBodySetup != Chunk.PreviousBodySetup.Get())
			{
				UE_LOG(LogSDFieldCollision, Verbose, TEXT("Collision chunk %s finished cooking."), *Pair.Key.ToString());
				Chunk.bAwaitingCook = false;
				Chunk.bHasResult = true;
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
	if (!State->bEnabled)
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
		if (UProceduralMeshComponent* Existing = Chunk->Mesh.Get())
		{
			CollisionMeshes.Remove(Existing);
			Existing->DestroyComponent();
			Chunk->Mesh.Reset();
		}
		Chunk->bAwaitingCook = false;
		Chunk->bHasResult = true;
		return;
	}
	UProceduralMeshComponent* Component = Chunk->Mesh.Get();
	if (!Component)
	{
		Component = NewObject<UProceduralMeshComponent>(GetOwner(), NAME_None, RF_Transient);
		if (!Component)
		{
			Chunk->bFailed = true;
			UE_LOG(LogSDFieldCollision, Error, TEXT("Could not allocate SDF collision component for chunk %s."), *Key.ToString());
			return;
		}
		Component->SetupAttachment(this);
		Component->SetMobility(EComponentMobility::Movable);
		Component->SetVisibility(false);
		Component->SetHiddenInGame(true);
		Component->SetCollisionProfileName(TEXT("BlockAll"));
		Component->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
		Component->bUseComplexAsSimpleCollision = true;
		Component->bUseAsyncCooking = true;
		CollisionMeshes.Add(Component);
		Component->RegisterComponent();
		Chunk->Mesh = Component;
	}
	Chunk->PreviousBodySetup = Component->GetBodySetup();
	Chunk->CookStart = FPlatformTime::Seconds();
	Chunk->bAwaitingCook = true;
	Chunk->bCookWarning = false;
	UE_LOG(LogSDFieldCollision, Verbose, TEXT("Cooking collision chunk %s with %d triangles."), *Key.ToString(), Mesh.Indices.Num() / 3);
	// ProceduralMeshComponent flips input winding again when cooking Chaos triangles.
	for (int32 Index = 0; Index < Mesh.Indices.Num(); Index += 3)
	{
		Swap(Mesh.Indices[Index], Mesh.Indices[Index + 1]);
	}
	Component->CreateMeshSection(0, Mesh.Vertices, Mesh.Indices, {}, {}, {}, {}, true);
}
