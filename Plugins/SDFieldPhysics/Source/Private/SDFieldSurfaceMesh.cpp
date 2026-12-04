#include "SDFieldSurfaceMesh.h"

#include "Generators/MarchingCubes.h"

#include <atomic>

bool SDFieldSurface::BuildMesh(
	const FVector& Origin, const double Spacing, const FIntVector& Size,
	TFunctionRef<bool(const FVector&, float&)> Sample,
	FSDFieldSurfaceMesh& OutMesh, FString& OutError)
{
	using namespace UE::Geometry;
	if (Origin.ContainsNaN() || !FMath::IsFinite(Spacing) || Spacing <= 0.0 ||
		Size.GetMin() < 2 || Size.GetMax() > 4096 || int64(Size.X) * Size.Y * Size.Z > 67108864)
	{
		OutError = TEXT("Invalid surface sampling origin, spacing, or dimensions.");
		return false;
	}
	const FVector Max = Origin + FVector(Size - FIntVector(1)) * Spacing;
	if (Max.ContainsNaN())
	{
		OutError = TEXT("Surface sampling bounds are nonfinite.");
		return false;
	}

	FMarchingCubes Marching;
	Marching.CubeSize = Spacing;
	// MC 多生成一格；减去半格后，恰好遍历 Size - 1 个 Cell，不越过最后一个采样点。
	Marching.Bounds = FAxisAlignedBox3d(Origin, Max - FVector(Spacing * 0.5));
	Marching.bEnableValueCaching = false;
	Marching.RootMode = ERootfindingModes::SingleLerp;
	std::atomic<bool> bInvalidSample{false};
	Marching.Implicit = [&Sample, &bInvalidSample](const FVector3d Position)
	{
		float Value;
		if (!Sample(Position, Value) || !FMath::IsFinite(Value))
		{
			bInvalidSample.store(true, std::memory_order_relaxed);
			return 0.0;
		}
		// 补场使零值格点属于实体边界；消除距离计算的微小舍入误差，避免对齐格点的棱角被削掉。
		return FMath::IsNearlyZero(Value, UE_SMALL_NUMBER) ? 0.0 : -double(Value);
	};
	Marching.Generate();
	if (bInvalidSample.load(std::memory_order_relaxed))
	{
		OutError = TEXT("Surface extraction received invalid or out-of-domain samples.");
		return false;
	}

	FSDFieldSurfaceMesh Mesh;
	Mesh.Vertices = MoveTemp(Marching.Vertices);
	Mesh.Normals.Init(FVector::ZeroVector, Mesh.Vertices.Num());
	for (const FVector& Vertex : Mesh.Vertices)
	{
		Mesh.Bounds += Vertex;
	}
	for (const FIndex3i& Triangle : Marching.Triangles)
	{
		// 补场索引符合 UE 正面绕序；着色法线用反向叉积，保持朝向实体外侧。
		const int32 A = Triangle.A, B = Triangle.B, C = Triangle.C;
		const FVector Normal = FVector::CrossProduct(Mesh.Vertices[C] - Mesh.Vertices[A], Mesh.Vertices[B] - Mesh.Vertices[A]);
		if (Normal.IsNearlyZero())
		{
			continue;
		}
		Mesh.Triangles.Append({A, B, C});
		Mesh.Normals[A] += Normal;
		Mesh.Normals[B] += Normal;
		Mesh.Normals[C] += Normal;
	}
	for (FVector& Normal : Mesh.Normals)
	{
		Normal = Normal.GetSafeNormal();
	}
	OutMesh = MoveTemp(Mesh);
	OutError.Reset();
	return true;
}

bool SDFieldSurface::SampleRegion(
	const FBox& Bounds, const double Spacing, const int32 MaxSamples,
	TFunctionRef<bool(const TArray<FVector>&, TArray<float>&, FString&)> Sample,
	FSDFieldSurfaceMesh& OutMesh, FIntVector& OutSize, FString& OutError)
{
	if (!Bounds.IsValid || Bounds.Min.ContainsNaN() || Bounds.Max.ContainsNaN() ||
		Bounds.GetSize().GetMin() <= 0.0 || !FMath::IsFinite(Spacing) || Spacing < 0.1 ||
		MaxSamples < 8 || MaxSamples > 1048576)
	{
		OutError = TEXT("Invalid debug region, spacing (minimum 0.1 cm), or sample budget (8..1048576).");
		return false;
	}
	const FVector Counts = Bounds.GetSize() / Spacing;
	if (Counts.ContainsNaN() || Counts.GetMax() > 4095.0)
	{
		OutError = TEXT("Debug region exceeds 4096 samples per axis. Increase SampleSpacing.");
		return false;
	}
	const FIntVector Size(FMath::CeilToInt(Counts.X) + 1, FMath::CeilToInt(Counts.Y) + 1, FMath::CeilToInt(Counts.Z) + 1);
	const int64 Count = int64(Size.X) * Size.Y * Size.Z;
	if (Count > MaxSamples)
	{
		OutError = FString::Printf(TEXT("Debug region needs %lld samples (budget %d). Increase SampleSpacing or reduce RegionMargin."),
			Count, MaxSamples);
		return false;
	}

	TArray<FVector> Positions;
	Positions.Reserve(int32(Count));
	for (int32 Z = 0; Z < Size.Z; ++Z)
	{
		for (int32 Y = 0; Y < Size.Y; ++Y)
		{
			for (int32 X = 0; X < Size.X; ++X)
			{
				Positions.Add(Bounds.Min + FVector(X, Y, Z) * Spacing);
			}
		}
	}
	TArray<float> Values;
	if (!Sample(Positions, Values, OutError))
	{
		if (OutError.IsEmpty())
		{
			OutError = TEXT("Debug distance sampling failed.");
		}
		return false;
	}
	if (Values.Num() != Count)
	{
		OutError = TEXT("Debug distance sampling returned an unexpected sample count.");
		return false;
	}
	const auto SampleLattice = [&](const FVector& Position, float& Value)
	{
		// SingleLerp 只求值格点，不在边上迭代采样；检查对齐，避免未来改提取方式时误用最近点。
		const FVector P = (Position - Bounds.Min) / Spacing;
		const FIntVector I(FMath::RoundToInt(P.X), FMath::RoundToInt(P.Y), FMath::RoundToInt(P.Z));
		if (!P.Equals(FVector(I), 1.e-4) || I.GetMin() < 0 || I.X >= Size.X || I.Y >= Size.Y || I.Z >= Size.Z)
		{
			return false;
		}
		Value = Values[I.X + Size.X * (I.Y + Size.Y * I.Z)];
		return true;
	};
	if (!BuildMesh(Bounds.Min, Spacing, Size, SampleLattice, OutMesh, OutError))
	{
		return false;
	}
	OutSize = Size;
	return true;
}
