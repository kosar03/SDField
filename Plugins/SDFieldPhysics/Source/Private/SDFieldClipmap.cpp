#include "SDFieldClipmap.h"
#include "SDFieldChanges.h"

namespace
{
	constexpr int32 BrickCells = 4;

	bool IsFiniteClipmapVector(const FVector& Value)
	{
		return FMath::IsFinite(Value.X) && FMath::IsFinite(Value.Y) && FMath::IsFinite(Value.Z);
	}

}

bool FSDFieldClipmap::Initialize(const FSDFieldClipmapSettings& Settings)
{
	if (!FMath::IsFinite(Settings.CellSize) || Settings.CellSize <= 0.0
		|| Settings.BricksPerAxis < 2 || Settings.BricksPerAxis > 32
		|| Settings.Levels < 1 || Settings.Levels > 6
		|| !FMath::IsFinite(Settings.CellSize * BrickCells * (1 << (Settings.Levels - 1))))
	{
		return false;
	}
	Config = Settings;
	Slots.Reset();
	Slots.SetNum(Config.Levels);
	const int32 SlotCount = Config.BricksPerAxis * Config.BricksPerAxis * Config.BricksPerAxis;
	for (TArray<FSlot>& LevelSlots : Slots)
	{
		LevelSlots.SetNum(SlotCount);
	}
	Origins.Init(FIntVector::ZeroValue, Config.Levels);
	bHasOrigin.Init(false, Config.Levels);
	return true;
}

double FSDFieldClipmap::GetCellSize(int32 Level) const
{
	check(Slots.IsValidIndex(Level));
	return Config.CellSize * (1 << Level);
}

FIntVector FSDFieldClipmap::GetOrigin(int32 Level) const
{
	check(Origins.IsValidIndex(Level));
	return Origins[Level];
}

int32 FSDFieldClipmap::GetSlotIndex(const FIntVector& Brick) const
{
	const int32 N = Config.BricksPerAxis;
	auto Wrap = [N](int32 Value) { const int32 Result = Value % N; return Result < 0 ? Result + N : Result; };
	return Wrap(Brick.X) + N * (Wrap(Brick.Y) + N * Wrap(Brick.Z));
}

FIntVector FSDFieldClipmap::GetSlotCoordinates(int32 Index) const
{
	const int32 N = Config.BricksPerAxis;
	return FIntVector(Index % N, (Index / N) % N, Index / (N * N));
}

FBox FSDFieldClipmap::GetBrickBounds(const FIntVector& Brick, int32 Level) const
{
	const double Width = GetCellSize(Level) * BrickCells;
	const FVector Min = FVector(Brick) * Width;
	return FBox(Min, Min + FVector(Width));
}

bool FSDFieldClipmap::MoveCenter(const FVector& Center)
{
	if (Slots.IsEmpty() || !IsFiniteClipmapVector(Center))
	{
		return false;
	}
	TArray<FIntVector, TInlineAllocator<6>> NewOrigins;
	for (int32 Level = 0; Level < Config.Levels; ++Level)
	{
		const FVector Grid = Center / (GetCellSize(Level) * BrickCells);
		const double Limit = static_cast<double>(MAX_int32 - Config.BricksPerAxis * 2);
		if (!IsFiniteClipmapVector(Grid) || Grid.GetAbs().GetMax() > Limit)
		{
			return false;
		}
		NewOrigins.Add(FIntVector(FMath::FloorToInt(Grid.X), FMath::FloorToInt(Grid.Y), FMath::FloorToInt(Grid.Z))
			- FIntVector(Config.BricksPerAxis / 2));
	}
	const int32 N = Config.BricksPerAxis;
	for (int32 Level = 0; Level < Config.Levels; ++Level)
	{
		if (bHasOrigin[Level] && NewOrigins[Level] == Origins[Level])
		{
			continue;
		}
		Origins[Level] = NewOrigins[Level];
		bHasOrigin[Level] = true;
		for (int32 Z = 0; Z < N; ++Z)
		{
			for (int32 Y = 0; Y < N; ++Y)
			{
				for (int32 X = 0; X < N; ++X)
				{
					const FIntVector Brick = Origins[Level] + FIntVector(X, Y, Z);
					FSlot& Slot = Slots[Level][GetSlotIndex(Brick)];
					if (!Slot.bAssigned || Slot.Brick != Brick)
					{
						Slot.Brick = Brick;
						Slot.bAssigned = true;
						Slot.bNeedsClear = true;
						Slot.bNeedsBuild = true;
						++Slot.Version;
					}
				}
			}
		}
	}
	return true;
}

void FSDFieldClipmap::MarkAllDirty()
{
	for (TArray<FSlot>& LevelSlots : Slots)
	{
		for (FSlot& Slot : LevelSlots)
		{
			if (Slot.bAssigned)
			{
				Slot.bNeedsClear = true;
				Slot.bNeedsBuild = true;
				++Slot.Version;
			}
		}
	}
}

void FSDFieldClipmap::MarkSceneChanges(const TArray<FSDFieldEdit>& OldEdits, const TArray<FSDFieldEdit>& NewEdits)
{
	for (int32 Level = 0; Level < Slots.Num(); ++Level)
	{
		TArray<FBox> DirtyBounds;
		const double Band = 2.0 * FMath::Sqrt(3.0) * GetCellSize(Level);
		if (!SDFieldChanges::FindDirtyBounds(OldEdits, NewEdits, Band, DirtyBounds))
		{
			MarkAllDirty();
			return;
		}
		for (FSlot& Slot : Slots[Level])
		{
			if (Slot.bAssigned && DirtyBounds.ContainsByPredicate([this, &Slot, Level](const FBox& Bounds)
				{ return GetBrickBounds(Slot.Brick, Level).Intersect(Bounds); }))
			{
				Slot.bNeedsClear = true;
				Slot.bNeedsBuild = true;
				++Slot.Version;
			}
		}
	}
}

bool FSDFieldClipmap::TakeUpdates(const FSDFieldScene& Scene, int32 MaxBuilds,
	TArray<FSDFieldClipmapRequest>& OutClears, TArray<FSDFieldClipmapRequest>& OutBuilds)
{
	if (Slots.IsEmpty() || MaxBuilds < 0)
	{
		return false;
	}
	OutClears.Reset();
	OutBuilds.Reset();
	TArray<int32> Candidates;
	for (int32 Level = 0; Level < Slots.Num(); ++Level)
	{
		for (int32 Index = 0; Index < Slots[Level].Num(); ++Index)
		{
			FSlot& Slot = Slots[Level][Index];
			if (!Slot.bAssigned)
			{
				continue;
			}
			const FSDFieldClipmapRequest Request{Slot.Brick, GetSlotCoordinates(Index), Level, Slot.Version};
			if (Slot.bNeedsClear)
			{
				OutClears.Add(Request);
				Slot.bNeedsClear = false;
			}
			if (!Slot.bNeedsBuild)
			{
				continue;
			}
			if (!Scene.FindOverlappingEdits(GetBrickBounds(Slot.Brick, Level), Candidates))
			{
				MarkAllDirty();
				return false;
			}
			if (Candidates.IsEmpty())
			{
				Slot.bNeedsBuild = false;
			}
			else if (OutBuilds.Num() < MaxBuilds)
			{
				OutBuilds.Add(Request);
				Slot.bNeedsBuild = false;
			}
		}
	}
	return true;
}

void FSDFieldClipmap::Retry(const FSDFieldClipmapRequest& Request)
{
	if (!Slots.IsValidIndex(Request.Level))
	{
		return;
	}
	FSlot& Slot = Slots[Request.Level][GetSlotIndex(Request.Brick)];
	if (Slot.bAssigned && Slot.Brick == Request.Brick && Slot.Version == Request.Version)
	{
		Slot.bNeedsClear = true;
		Slot.bNeedsBuild = true;
	}
}

int32 FSDFieldClipmap::GetPendingBuildCount() const
{
	int32 Count = 0;
	for (const TArray<FSlot>& LevelSlots : Slots)
	{
		for (const FSlot& Slot : LevelSlots)
		{
			Count += Slot.bNeedsBuild ? 1 : 0;
		}
	}
	return Count;
}
