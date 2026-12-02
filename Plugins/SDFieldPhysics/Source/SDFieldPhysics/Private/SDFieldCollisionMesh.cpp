#include "SDFieldCollisionMesh.h"

#include "Generators/MarchingCubes.h"

namespace SDFieldCollisionMesh
{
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
		if (!Scene.GetEdits().ContainsByPredicate([](const FSDFieldEdit& Edit)
			{ return Edit.Operation == ESDFieldOperation::Union; }))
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
		bool bFailedEvaluation = false;
		const double Band = 2.0 * FMath::Sqrt(3.0) * CellSize;
		UE::Geometry::FMarchingCubes Marching;
		Marching.Bounds = UE::Geometry::FAxisAlignedBox3d(Origin, Upper);
		Marching.CubeSize = CellSize;
		Marching.SafetyMaxDimension = CellsPerAxis;
		Marching.bParallelCompute = false;
		Marching.bEnableValueCaching = true;
		Marching.Implicit = [&Scene, Band, &bFailedEvaluation](const FVector3d& Point)
		{
			double Distance = 0.0;
			if (!Scene.Evaluate(Point, Distance))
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
		OutMesh.Vertices = MoveTemp(Marching.Vertices);
		OutMesh.Indices.Reserve(Marching.Triangles.Num() * 3);
		for (const UE::Geometry::FIndex3i& Triangle : Marching.Triangles)
		{
			const FVector A = OutMesh.Vertices[Triangle.A];
			const FVector B = OutMesh.Vertices[Triangle.B];
			const FVector C = OutMesh.Vertices[Triangle.C];
			if (Triangle.A != Triangle.B && Triangle.A != Triangle.C && Triangle.B != Triangle.C
				&& FVector::CrossProduct(B - A, C - A).SizeSquared() > UE_DOUBLE_SMALL_NUMBER)
			{
				OutMesh.Indices.Add(Triangle.A);
				OutMesh.Indices.Add(Triangle.B);
				OutMesh.Indices.Add(Triangle.C);
			}
		}
		return true;
	}
}
