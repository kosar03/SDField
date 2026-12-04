#pragma once

#if WITH_EDITOR

#include "CoreMinimal.h"
#include "SDFieldSurfaceMesh.h"

class FSDFieldGrid;
class SEditorViewport;
class USDFieldMeshAsset;

using FSDFieldPreviewMesh = FSDFieldSurfaceMesh;

namespace SDFieldPreview
{
	bool BuildMesh(const FSDFieldGrid& Grid, FSDFieldPreviewMesh& OutMesh, FString& OutError);
	TSharedRef<SEditorViewport> MakeViewport(USDFieldMeshAsset* Asset, const FSDFieldPreviewMesh& Mesh);
	void Open(USDFieldMeshAsset* Asset);
	void CloseAll();
}

#endif
