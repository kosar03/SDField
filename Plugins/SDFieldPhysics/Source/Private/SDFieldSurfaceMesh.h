#pragma once

#include "CoreMinimal.h"

struct FSDFieldSurfaceMesh
{
	TArray<FVector> Vertices;
	TArray<int32> Triangles;
	TArray<FVector> Normals;
	FBox Bounds = FBox(ForceInit);
};

namespace SDFieldSurface
{
	bool BuildMesh(
		const FVector& Origin, double Spacing, const FIntVector& Size,
		TFunctionRef<bool(const FVector&, float&)> Sample,
		FSDFieldSurfaceMesh& OutMesh, FString& OutError);

	// 允许采样盒边界穿过实体，生成局部截面，而不是要求像可注册建筑网格那样具有全正值外边界。
	bool SampleRegion(
		const FBox& Bounds, double Spacing, int32 MaxSamples,
		TFunctionRef<bool(const TArray<FVector>&, TArray<float>&, FString&)> Sample,
		FSDFieldSurfaceMesh& OutMesh, FIntVector& OutSize, FString& OutError);
}
