#include "SDFieldCollisionField.h"

#include "Misc/ScopeRWLock.h"

namespace
{
	constexpr int64 MaxGridSamples = 64 * 1024 * 1024;
	constexpr int64 MaxSourceCells = 65536;

	bool IsFiniteVector(const FVector& Value)
	{
		return FMath::IsFinite(Value.X) && FMath::IsFinite(Value.Y) && FMath::IsFinite(Value.Z);
	}
}

TSharedPtr<FSDFieldGrid, ESPMode::ThreadSafe> FSDFieldGrid::Create(
	const FVector& InOrigin, const double InSpacing, const FIntVector& InSize,
	TArray<float>&& InValues, FString& OutError)
{
	TSharedRef<FSDFieldGrid, ESPMode::ThreadSafe> Grid = MakeShared<FSDFieldGrid, ESPMode::ThreadSafe>();
	Grid->Origin = InOrigin;
	Grid->Spacing = InSpacing;
	Grid->Size = InSize;
	Grid->Values = MoveTemp(InValues);
	if (!Grid->Validate(OutError))
	{
		return nullptr;
	}
	return Grid;
}

bool FSDFieldGrid::Validate(FString& OutError)
{
	if (!IsFiniteVector(Origin) || !FMath::IsFinite(Spacing) || Spacing <= 0.0 ||
		Size.X < 2 || Size.Y < 2 || Size.Z < 2 ||
		Size.X > 4096 || Size.Y > 4096 || Size.Z > 4096 ||
		int64(Size.X) * Size.Y * Size.Z > MaxGridSamples ||
		int64(Size.X) * Size.Y * Size.Z != Values.Num() ||
		!IsFiniteVector(GetBounds().Max))
	{
		OutError = TEXT("Invalid SDF origin, spacing, dimensions, or sample count.");
		return false;
	}

	BoundaryDistance = TNumericLimits<double>::Max();
	bool bHasInterior = false;
	for (int32 Z = 0; Z < Size.Z; ++Z)
	{
		for (int32 Y = 0; Y < Size.Y; ++Y)
		{
			for (int32 X = 0; X < Size.X; ++X)
			{
				const float Value = Values[X + Size.X * (Y + Size.Y * Z)];
				if (!FMath::IsFinite(Value))
				{
					OutError = TEXT("SDF contains nonfinite distances.");
					return false;
				}
				bHasInterior |= Value < 0.f;
				if (X == 0 || Y == 0 || Z == 0 || X == Size.X - 1 || Y == Size.Y - 1 || Z == Size.Z - 1)
				{
					BoundaryDistance = FMath::Min(BoundaryDistance, double(Value));
				}
			}
		}
	}
	if (!bHasInterior || BoundaryDistance <= 0.0)
	{
		OutError = TEXT("SDF needs sampled solid interior and a positive empty boundary. Use a closed mesh, finer spacing, or more padding.");
		return false;
	}
	OutError.Reset();
	return true;
}

void FSDFieldGrid::Serialize(FArchive& Ar)
{
	Ar << Origin << Spacing << Size << Values;
}

FBox FSDFieldGrid::GetBounds() const
{
	return FBox(Origin, Origin + FVector(Size.X - 1, Size.Y - 1, Size.Z - 1) * Spacing);
}

bool FSDFieldGrid::Sample(const FVector& LocalPosition, float& OutDistance) const
{
	if (!IsFiniteVector(LocalPosition) || !GetBounds().IsInsideOrOn(LocalPosition))
	{
		return false;
	}
	const FVector P = (LocalPosition - Origin) / Spacing;
	const FIntVector I(
		FMath::Clamp(FMath::FloorToInt(P.X), 0, Size.X - 2),
		FMath::Clamp(FMath::FloorToInt(P.Y), 0, Size.Y - 2),
		FMath::Clamp(FMath::FloorToInt(P.Z), 0, Size.Z - 2));
	const FVector Alpha = P - FVector(I);
	const auto At = [&](const int32 X, const int32 Y, const int32 Z)
	{
		return double(Values[X + Size.X * (Y + Size.Y * Z)]);
	};
	const auto XY = [&](const int32 Z)
	{
		return FMath::Lerp(
			FMath::Lerp(At(I.X, I.Y, Z), At(I.X + 1, I.Y, Z), Alpha.X),
			FMath::Lerp(At(I.X, I.Y + 1, Z), At(I.X + 1, I.Y + 1, Z), Alpha.X), Alpha.Y);
	};
	OutDistance = float(FMath::Lerp(XY(I.Z), XY(I.Z + 1), Alpha.Z));
	return true;
}

FSDFieldCollisionField::FSDFieldCollisionField(const double InBand, const double InIndexCellSize)
	: Band(InBand), IndexCellSize(InIndexCellSize)
{
	check(FMath::IsFinite(Band) && Band > 0.0 && Band <= TNumericLimits<float>::Max());
	check(FMath::IsFinite(IndexCellSize) && IndexCellSize > 0.0);
}

bool FSDFieldCollisionField::GetCell(const FVector& Position, FIntVector& OutCell) const
{
	const FVector Index = Position / IndexCellSize;
	if (!IsFiniteVector(Index) || Index.GetMin() < double(MIN_int32) + 1.0 ||
		Index.GetMax() > double(MAX_int32) - 1.0)
	{
		return false;
	}
	OutCell = FIntVector(FMath::FloorToInt(Index.X), FMath::FloorToInt(Index.Y), FMath::FloorToInt(Index.Z));
	return true;
}

bool FSDFieldCollisionField::SetSource(
	const FGuid& Source, const TArray<FSDFieldInstance>& Instances, FString& OutError)
{
	if (!Source.IsValid() || Instances.IsEmpty())
	{
		OutError = TEXT("A valid source ID and at least one baked mesh instance are required.");
		return false;
	}
	FSource NewSource;
	for (const FSDFieldInstance& Instance : Instances)
	{
		const FVector Scale = Instance.LocalToWorld.GetScale3D().GetAbs();
		const double DistanceScale = Scale.GetMin();
		if (!Instance.Grid || Instance.LocalToWorld.ContainsNaN() ||
			!Instance.LocalToWorld.GetRotation().IsNormalized() ||
			!IsFiniteVector(Scale) || DistanceScale <= UE_SMALL_NUMBER ||
			!IsFiniteVector(Instance.LocalToWorld.GetTranslation()) ||
			!FMath::IsFinite(Instance.Grid->GetBoundaryDistance() * DistanceScale) ||
			Instance.Grid->GetBoundaryDistance() * DistanceScale < Band)
		{
			OutError = TEXT("Missing grid, invalid transform, zero scale, or insufficient SDF padding for this field's world-space distance band.");
			return false;
		}
		FInstance Prepared;
		Prepared.Data = Instance;
		Prepared.DistanceScale = DistanceScale;
		Prepared.WorldBounds = Instance.Grid->GetBounds().TransformBy(Instance.LocalToWorld);
		FIntVector MinCell, MaxCell;
		if (!GetCell(Prepared.WorldBounds.Min, MinCell) || !GetCell(Prepared.WorldBounds.Max, MaxCell))
		{
			OutError = TEXT("SDF instance lies outside the supported spatial index coordinates.");
			return false;
		}
		const FVector CellCounts = FVector(MaxCell) - FVector(MinCell) + FVector::OneVector;
		if (CellCounts.X * CellCounts.Y * CellCounts.Z > MaxSourceCells)
		{
			OutError = TEXT("SDF instance spans too many spatial hash cells. Increase IndexCellSize.");
			return false;
		}
		for (int32 Z = MinCell.Z; Z <= MaxCell.Z; ++Z)
		{
			for (int32 Y = MinCell.Y; Y <= MaxCell.Y; ++Y)
			{
				for (int32 X = MinCell.X; X <= MaxCell.X; ++X)
				{
					NewSource.Cells.Add(FIntVector(X, Y, Z));
				}
			}
		}
		if (NewSource.Cells.Num() > MaxSourceCells)
		{
			OutError = TEXT("SDF actor spans too many spatial hash cells. Split it or increase IndexCellSize.");
			return false;
		}
		NewSource.Instances.Add(MoveTemp(Prepared));
	}

	FWriteScopeLock Scope(Lock);
	RemoveSourceLocked(Source);
	for (const FIntVector& Cell : NewSource.Cells)
	{
		Cells.FindOrAdd(Cell).Add(Source);
	}
	Sources.Add(Source, MoveTemp(NewSource));
	OutError.Reset();
	return true;
}

void FSDFieldCollisionField::RemoveSourceLocked(const FGuid& Source)
{
	const FSource* Existing = Sources.Find(Source);
	if (!Existing)
	{
		return;
	}
	for (const FIntVector& Cell : Existing->Cells)
	{
		TArray<FGuid>& Bucket = Cells.FindChecked(Cell);
		Bucket.RemoveSingleSwap(Source);
		if (Bucket.IsEmpty())
		{
			Cells.Remove(Cell);
		}
	}
	Sources.Remove(Source);
}

void FSDFieldCollisionField::RemoveSource(const FGuid& Source)
{
	FWriteScopeLock Scope(Lock);
	RemoveSourceLocked(Source);
}

bool FSDFieldCollisionField::Compose(
	const TConstArrayView<FVector> Positions, const TConstArrayView<float> BaseDistances,
	TArray<float>& OutDistances, FString& OutError) const
{
	if (!BaseDistances.IsEmpty() && BaseDistances.Num() != Positions.Num())
	{
		OutError = TEXT("Base distances must be empty or match the position count.");
		return false;
	}
	TArray<FIntVector> PositionCells;
	PositionCells.SetNumUninitialized(Positions.Num());
	for (int32 Index = 0; Index < Positions.Num(); ++Index)
	{
		if (!GetCell(Positions[Index], PositionCells[Index]) ||
			(!BaseDistances.IsEmpty() && !FMath::IsFinite(BaseDistances[Index])))
		{
			OutError = TEXT("SDF query contains invalid positions or nonfinite base distances.");
			return false;
		}
	}
	TArray<float> Result;
	Result.SetNumUninitialized(Positions.Num());
	FReadScopeLock Scope(Lock);
	for (int32 Index = 0; Index < Positions.Num(); ++Index)
	{
		double Distance = BaseDistances.IsEmpty() ? Band : FMath::Clamp(double(BaseDistances[Index]), -Band, Band);
		const TArray<FGuid>* Bucket = Cells.Find(PositionCells[Index]);
		if (Bucket)
		{
			for (const FGuid& ID : *Bucket)
			{
				for (const FInstance& Instance : Sources.FindChecked(ID).Instances)
				{
					if (!Instance.WorldBounds.IsInsideOrOn(Positions[Index]))
					{
						continue;
					}
					float LocalDistance;
					if (Instance.Data.Grid->Sample(
						Instance.Data.LocalToWorld.InverseTransformPosition(Positions[Index]), LocalDistance))
					{
						Distance = FMath::Min(Distance, double(LocalDistance) * Instance.DistanceScale);
					}
				}
			}
		}
		Result[Index] = float(FMath::Clamp(Distance, -Band, Band));
	}
	OutDistances = MoveTemp(Result);
	OutError.Reset();
	return true;
}
