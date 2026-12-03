#include "SDFieldCollisionMesh.h"

#include "Generators/MarchingCubes.h"

namespace SDFieldCollisionMesh
{
	bool BuildDynamicObstacle(const FSDFieldScene& Scene, int32 ObstacleIndex, double CellSize,
		FSDFieldDynamicCollision& OutCollision, FString& OutError)
	{
		OutCollision = {};
		OutError.Reset();
		if (!Scene.GetEdits().IsValidIndex(ObstacleIndex)
			|| Scene.GetEdits()[ObstacleIndex].Operation != ESDFieldOperation::Obstacle
			|| !FMath::IsFinite(CellSize) || CellSize < 0.01)
		{
			OutError = TEXT("Invalid dynamic obstacle or collision cell size.");
			return false;
		}
		const FSDFieldEdit& Obstacle = Scene.GetEdits()[ObstacleIndex];
		const FVector Scale = Obstacle.Transform.GetScale3D().GetAbs();
		const FVector HalfExtent = (Obstacle.Shape == ESDFieldShape::Sphere ? FVector(Obstacle.Dimensions.X)
			: Obstacle.Shape == ESDFieldShape::Capsule
				? FVector(Obstacle.Dimensions.X, Obstacle.Dimensions.X, Obstacle.Dimensions.Z)
				: Obstacle.Dimensions) * Scale;
		if (!FMath::IsFinite(HalfExtent.X) || !FMath::IsFinite(HalfExtent.Y) || !FMath::IsFinite(HalfExtent.Z)
			|| HalfExtent.GetMin() <= UE_SMALL_NUMBER || Scale.GetMin() <= UE_SMALL_NUMBER)
		{
			OutError = TEXT("Dynamic obstacle dimensions exceed the supported numeric range.");
			return false;
		}
		constexpr int32 MaxCellsPerAxis = 32;
		constexpr int32 MaxConvexes = 1024;
		FIntVector Counts;
		for (int32 Axis = 0; Axis < 3; ++Axis)
		{
			const double Requested = FMath::CeilToDouble(2.0 * HalfExtent[Axis] / CellSize);
			OutCollision.bResolutionClamped |= Requested > MaxCellsPerAxis;
			Counts[Axis] = FMath::Clamp(static_cast<int32>(FMath::Min(Requested, static_cast<double>(MaxCellsPerAxis))), 4, MaxCellsPerAxis);
		}
		const FVector Step = HalfExtent * 2.0 / FVector(Counts);
		auto IndexOf = [&Counts](int32 X, int32 Y, int32 Z)
		{
			return X + Counts.X * (Y + Counts.Y * Z);
		};
		TArray<uint8> Occupied;
		Occupied.SetNumZeroed(Counts.X * Counts.Y * Counts.Z);
		// Chaos needs convex shapes for simulated bodies; merge occupied cells into boxes.
		for (int32 Z = 0; Z < Counts.Z; ++Z)
		{
			for (int32 Y = 0; Y < Counts.Y; ++Y)
			{
				for (int32 X = 0; X < Counts.X; ++X)
				{
					const FVector Local = -HalfExtent + (FVector(X, Y, Z) + FVector(0.5)) * Step;
					const FVector Position = Obstacle.Transform.TransformPosition(Local / Scale);
					double Distance = 0.0;
					if (!Scene.EvaluateObstacle(ObstacleIndex, Position, Distance))
					{
						OutCollision = {};
						OutError = TEXT("Failed to evaluate a dynamic obstacle collision cell.");
						return false;
					}
					Occupied[IndexOf(X, Y, Z)] = Distance < 0.0 ? 1 : 0;
				}
			}
		}
		for (int32 Z = 0; Z < Counts.Z; ++Z)
		{
			for (int32 Y = 0; Y < Counts.Y; ++Y)
			{
				for (int32 X = 0; X < Counts.X; ++X)
				{
					if (!Occupied[IndexOf(X, Y, Z)])
					{
						continue;
					}
					int32 EndX = X + 1;
					while (EndX < Counts.X && Occupied[IndexOf(EndX, Y, Z)])
					{
						++EndX;
					}
					int32 EndY = Y + 1;
					for (; EndY < Counts.Y; ++EndY)
					{
						bool bFull = true;
						for (int32 CX = X; CX < EndX; ++CX)
						{
							bFull &= Occupied[IndexOf(CX, EndY, Z)] != 0;
						}
						if (!bFull) break;
					}
					int32 EndZ = Z + 1;
					for (; EndZ < Counts.Z; ++EndZ)
					{
						bool bFull = true;
						for (int32 CY = Y; CY < EndY && bFull; ++CY)
						{
							for (int32 CX = X; CX < EndX; ++CX)
							{
								bFull &= Occupied[IndexOf(CX, CY, EndZ)] != 0;
							}
						}
						if (!bFull) break;
					}
					for (int32 CZ = Z; CZ < EndZ; ++CZ)
					{
						for (int32 CY = Y; CY < EndY; ++CY)
						{
							for (int32 CX = X; CX < EndX; ++CX)
							{
								Occupied[IndexOf(CX, CY, CZ)] = 0;
							}
						}
					}
					if (OutCollision.Convexes.Num() >= MaxConvexes)
					{
						OutCollision = {};
						OutError = TEXT("Dynamic obstacle collision exceeds 1024 convex parts; increase collision cell size.");
						return false;
					}
					const FVector Min = -HalfExtent + FVector(X, Y, Z) * Step;
					const FVector Max = -HalfExtent + FVector(EndX, EndY, EndZ) * Step;
					TArray<FVector>& Vertices = OutCollision.Convexes.AddDefaulted_GetRef();
					Vertices.Reserve(8);
					for (int32 Corner = 0; Corner < 8; ++Corner)
					{
						Vertices.Add(FVector((Corner & 1) ? Max.X : Min.X,
							(Corner & 2) ? Max.Y : Min.Y, (Corner & 4) ? Max.Z : Min.Z));
					}
				}
			}
		}
		return true;
	}

	bool Build(const FSDFieldScene& Scene, const FIntVector& Chunk, int32 CellsPerAxis, double CellSize,
		FSDFieldCollisionMesh& OutMesh, FString& OutError)
	{
		OutMesh = {};
		OutError.Reset();
		if (CellsPerAxis < 2 || CellsPerAxis > 64 || !FMath::IsFinite(CellSize) || CellSize <= 0.0)
		{
			OutError = TEXT("Invalid collision chunk resolution or cell size.");
			return false;
		}
		const bool bHasTerrain = Scene.GetEdits().ContainsByPredicate([](const FSDFieldEdit& Edit)
			{ return Edit.Operation == ESDFieldOperation::Union; });
		const bool bHasStaticObstacles = Scene.GetEdits().ContainsByPredicate([](const FSDFieldEdit& Edit)
			{ return Edit.Operation == ESDFieldOperation::Obstacle && !Edit.bSimulatePhysics; });
		if (!bHasTerrain && !bHasStaticObstacles)
		{
			return true;
		}
		const double Width = CellsPerAxis * CellSize;
		const FVector Origin = FVector(Chunk) * Width;
		const FVector Upper = Origin + FVector((CellsPerAxis - 0.5) * CellSize);
		if (!FMath::IsFinite(Width) || !FMath::IsFinite(Origin.X) || !FMath::IsFinite(Origin.Y)
			|| !FMath::IsFinite(Origin.Z) || !FMath::IsFinite(Upper.X) || !FMath::IsFinite(Upper.Y)
			|| !FMath::IsFinite(Upper.Z) || Upper.X <= Origin.X || Upper.Y <= Origin.Y || Upper.Z <= Origin.Z)
		{
			OutError = TEXT("Collision chunk coordinates exceed the supported numeric range.");
			return false;
		}
		const double Band = 2.0 * FMath::Sqrt(3.0) * CellSize;
		auto BuildLayer = [&](int32 ObstacleIndex)
		{
			bool bFailedEvaluation = false;
			UE::Geometry::FMarchingCubes Marching;
			Marching.Bounds = UE::Geometry::FAxisAlignedBox3d(Origin, Upper);
			Marching.CubeSize = CellSize;
			Marching.SafetyMaxDimension = CellsPerAxis;
			Marching.bParallelCompute = false;
			Marching.bEnableValueCaching = true;
			Marching.Implicit = [&Scene, Band, ObstacleIndex, &bFailedEvaluation](const FVector3d& Point)
			{
				double Distance = 0.0;
				const bool bValid = ObstacleIndex == INDEX_NONE ? Scene.EvaluateTerrain(Point, Distance)
					: Scene.EvaluateObstacle(ObstacleIndex, Point, Distance);
				if (!bValid)
				{
					bFailedEvaluation = true;
					return Band;
				}
				return FMath::Clamp(Distance, -Band, Band);
			};
			Marching.Generate();
			if (bFailedEvaluation)
			{
				OutError = TEXT("SDF evaluation failed while building collision.");
				return false;
			}
			const int32 VertexOffset = OutMesh.Vertices.Num();
			OutMesh.Vertices.Append(Marching.Vertices);
			for (const UE::Geometry::FIndex3i& Triangle : Marching.Triangles)
			{
				const FVector A = Marching.Vertices[Triangle.A];
				const FVector B = Marching.Vertices[Triangle.B];
				const FVector C = Marching.Vertices[Triangle.C];
				if (Triangle.A == Triangle.B || Triangle.A == Triangle.C || Triangle.B == Triangle.C
					|| FVector::CrossProduct(B - A, C - A).SizeSquared() <= UE_DOUBLE_SMALL_NUMBER)
				{
					continue;
				}
				OutMesh.Indices.Add(VertexOffset + Triangle.A);
				OutMesh.Indices.Add(VertexOffset + Triangle.B);
				OutMesh.Indices.Add(VertexOffset + Triangle.C);
				OutMesh.SurfaceEditIndices.Add(ObstacleIndex);
			}
			return true;
		};
		if (bHasTerrain && !BuildLayer(INDEX_NONE))
		{
			OutMesh = {};
			return false;
		}
		if (bHasStaticObstacles)
		{
			TArray<int32> Candidates;
			if (!Scene.FindOverlappingEdits(FBox(Origin, Origin + FVector(Width)), Candidates))
			{
				OutMesh = {};
				OutError = TEXT("Failed to find SDF obstacle collision candidates.");
				return false;
			}
			for (int32 Index : Candidates)
			{
				const FSDFieldEdit& Edit = Scene.GetEdits()[Index];
				if (Edit.Operation == ESDFieldOperation::Obstacle && !Edit.bSimulatePhysics && !BuildLayer(Index))
				{
					OutMesh = {};
					return false;
				}
			}
		}
		return true;
	}
}
