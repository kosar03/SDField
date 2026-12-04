#include "SDFieldMeshAsset.h"

#include "Engine/StaticMesh.h"
#include "SDFieldCollisionField.h"

#if WITH_EDITOR
#include "Editor/SDFieldMeshPreview.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "DynamicMesh/Operations/MergeCoincidentMeshEdges.h"
#include "Implicit/SweepingMeshSDF.h"
#include "MeshDescriptionToDynamicMesh.h"
#include "MeshQueries.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogSDFieldMesh, Log, All);

void USDFieldMeshAsset::Serialize(FArchive& Ar)
{
	Super::Serialize(Ar);
	int32 Version = 1;
	Ar << Version;
	if (Version != 1)
	{
		UE_LOG(LogSDFieldMesh, Error, TEXT("%s: unsupported CPU SDF format %d."), *GetPathName(), Version);
		Ar.SetError();
		return;
	}
	bool bHasGrid = Grid.IsValid();
	Ar << bHasGrid;
	if (Ar.IsLoading())
	{
		Grid.Reset();
		if (bHasGrid)
		{
			Grid = MakeShared<FSDFieldGrid, ESPMode::ThreadSafe>();
		}
	}
	if (bHasGrid)
	{
		Grid->Serialize(Ar);
		if (Ar.IsLoading())
		{
			FString Error;
			if (Ar.IsError() || !Grid->Validate(Error))
			{
				UE_LOG(LogSDFieldMesh, Error, TEXT("%s: invalid CPU SDF data: %s"), *GetPathName(), *Error);
				Grid.Reset();
				Ar.SetError();
			}
		}
	}
}

bool USDFieldMeshAsset::IsBakeCurrent() const
{
	return Grid && SourceMesh && SourceMesh == BakedSourceMesh &&
		VoxelSize == BakedVoxelSize && Padding == BakedPadding;
}

#if WITH_EDITOR
void USDFieldMeshAsset::Bake()
{
	BakeMesh();
}

void USDFieldMeshAsset::PreviewBakedMesh()
{
	SDFieldPreview::Open(this);
}

bool USDFieldMeshAsset::BakeMesh()
{
	using namespace UE::Geometry;
	const auto Fail = [this](const FString& Error)
	{
		UE_LOG(LogSDFieldMesh, Error, TEXT("%s: %s"), *GetPathName(), *Error);
		return false;
	};
	if (!SourceMesh || !FMath::IsFinite(VoxelSize) || VoxelSize < 0.1f ||
		!FMath::IsFinite(Padding) || Padding < 0.f || MaxSamples < 8 || MaxSamples > 67108864)
	{
		return Fail(TEXT("Choose a mesh and valid spacing, padding, and sample budget."));
	}
	const FMeshDescription* Description = SourceMesh->GetMeshDescription(0);
	if (!Description || Description->Triangles().Num() == 0)
	{
		return Fail(TEXT("Source mesh has no readable LOD0 MeshDescription."));
	}
	FDynamicMesh3 Mesh;
	FMeshDescriptionToDynamicMesh Converter;
	Converter.bDisableAttributes = true;
	Converter.Convert(Description, Mesh);
	const FVector BuildScale = SourceMesh->GetSourceModel(0).BuildSettings.BuildScale3D;
	if (BuildScale.ContainsNaN() || BuildScale.GetAbs().GetMin() <= UE_SMALL_NUMBER)
	{
		return Fail(TEXT("Source mesh has an invalid LOD0 build scale."));
	}
	for (const int32 Vertex : Mesh.VertexIndicesItr())
	{
		const FVector Position = FVector(Mesh.GetVertex(Vertex)) * BuildScale;
		if (Position.ContainsNaN())
		{
			return Fail(TEXT("Source mesh contains invalid vertices."));
		}
		Mesh.SetVertex(Vertex, Position);
	}
	if (!Mesh.IsClosed())
	{
		FMergeCoincidentMeshEdges Weld(&Mesh);
		Weld.OnlyUniquePairs = true;
		if (!Weld.Apply() || !Mesh.IsClosed())
		{
			return Fail(TEXT("SDF sign requires closed geometry. Close the mesh or provide a closed collision proxy mesh."));
		}
	}
	if (TMeshQueries<FDynamicMesh3>::GetVolumeNonWatertight(Mesh) < 0.0)
	{
		Mesh.ReverseOrientation(false);
	}

	const FAxisAlignedBox3d Bounds = Mesh.GetBounds();
	const FVector Origin = FVector(Bounds.Min) - FVector(double(Padding) + VoxelSize);
	const FVector Extent = FVector(Bounds.Max) + FVector(double(Padding) + VoxelSize) - Origin;
	const FVector Counts = Extent / double(VoxelSize);
	if (Counts.ContainsNaN() || Counts.GetMin() < 1.0 || Counts.GetMax() > 4094.0)
	{
		return Fail(TEXT("SDF dimensions exceed supported limits. Increase VoxelSize."));
	}
	const FIntVector Size(
		FMath::CeilToInt(Counts.X) + 1,
		FMath::CeilToInt(Counts.Y) + 1,
		FMath::CeilToInt(Counts.Z) + 1);
	const int64 Count = int64(Size.X) * Size.Y * Size.Z;
	if (Count > MaxSamples)
	{
		return Fail(FString::Printf(TEXT("Bake requires %lld samples (budget %d). Increase VoxelSize or reduce Padding."), Count, MaxSamples));
	}

	TSweepingMeshSDF<FDynamicMesh3> SDF(&Mesh, VoxelSize);
	SDF.ComputeMode = TSweepingMeshSDF<FDynamicMesh3>::EComputeModes::FullGrid;
	if (!SDF.Compute(FVector3f(Origin), FVector3i(Size.X, Size.Y, Size.Z)))
	{
		return Fail(TEXT("GeometryCore SDF computation failed."));
	}
	FString Error;
	TSharedPtr<FSDFieldGrid, ESPMode::ThreadSafe> NewGrid = FSDFieldGrid::Create(
		FVector(SDF.GridOrigin), SDF.CellSize, Size, MoveTemp(SDF.Grid.GridValues()), Error);
	if (!NewGrid)
	{
		return Fail(Error);
	}
	Modify();
	Grid = MoveTemp(NewGrid);
	BakedSourceMesh = SourceMesh;
	BakedVoxelSize = VoxelSize;
	BakedPadding = Padding;
	MarkPackageDirty();
	UE_LOG(LogSDFieldMesh, Log, TEXT("%s: baked %lld CPU SDF samples; empty boundary %.2f cm. Save the asset."),
		*GetPathName(), Count, Grid->GetBoundaryDistance());
	return true;
}
#endif
