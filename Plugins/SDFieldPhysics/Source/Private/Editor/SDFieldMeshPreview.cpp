#include "Editor/SDFieldMeshPreview.h"

#if WITH_EDITOR

#include "AdvancedPreviewScene.h"
#include "Components/StaticMeshComponent.h"
#include "EditorViewportClient.h"
#include "Engine/StaticMesh.h"
#include "Framework/Application/SlateApplication.h"
#include "Misc/MessageDialog.h"
#include "Misc/ScopedSlowTask.h"
#include "ProceduralMeshComponent.h"
#include "SDFieldCollisionField.h"
#include "SDFieldMeshAsset.h"
#include "SEditorViewport.h"
#include "UObject/StrongObjectPtr.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SNullWidget.h"
#include "Widgets/SWindow.h"
#include "Widgets/Text/STextBlock.h"

DEFINE_LOG_CATEGORY_STATIC(LogSDFieldPreview, Log, All);

#define LOCTEXT_NAMESPACE "SDFieldMeshPreview"

bool SDFieldPreview::BuildMesh(const FSDFieldGrid& Grid, FSDFieldPreviewMesh& OutMesh, FString& OutError)
{
	FSDFieldPreviewMesh Mesh;
	if (!SDFieldSurface::BuildMesh(
		Grid.GetBounds().Min, Grid.GetSpacing(), Grid.GetSize(),
		[&Grid](const FVector& Position, float& Value) { return Grid.Sample(Position, Value); }, Mesh, OutError))
	{
		return false;
	}
	if (Mesh.Triangles.IsEmpty())
	{
		OutError = TEXT("The baked grid contains no previewable zero isosurface.");
		return false;
	}
	OutMesh = MoveTemp(Mesh);
	OutError.Reset();
	return true;
}

namespace
{
	bool BuildAssetMesh(USDFieldMeshAsset* Asset, FSDFieldPreviewMesh& OutMesh, FString& OutError)
	{
		const TSharedPtr<const FSDFieldGrid, ESPMode::ThreadSafe> Grid = Asset->GetGrid();
		if (!Grid)
		{
			OutError = TEXT("No baked SDF is available. Click Bake first.");
			return false;
		}
		FScopedSlowTask Task(1.f, LOCTEXT("Extracting", "Extracting the baked SDF surface..."));
		Task.MakeDialog();
		Task.EnterProgressFrame();
		return SDFieldPreview::BuildMesh(*Grid, OutMesh, OutError);
	}

	class SSDFieldMeshViewport final : public SEditorViewport
	{
	public:
		SLATE_BEGIN_ARGS(SSDFieldMeshViewport) {}
		SLATE_END_ARGS()

		void Construct(const FArguments&, USDFieldMeshAsset* InAsset, const FSDFieldPreviewMesh& Mesh)
		{
			Asset.Reset(InAsset);
			Scene = MakeUnique<FAdvancedPreviewScene>(
				FPreviewScene::ConstructionValues().SetCreatePhysicsScene(false).SetTransactional(false));
			Scene->SetFloorVisibility(false, true);
			Scene->SetEnvironmentVisibility(false, true);

			Source = NewObject<UStaticMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
			Source->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Scene->AddComponent(Source, FTransform::Identity);
			Surface = NewObject<UProceduralMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
			Surface->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Scene->AddComponent(Surface, FTransform::Identity);
			ApplyMesh(Mesh);
			SEditorViewport::Construct(SEditorViewport::FArguments());
			Focus();
		}

		virtual ~SSDFieldMeshViewport() override
		{
			if (Client)
			{
				Client->Viewport = nullptr;
				Client.Reset();
			}
		}

		void Refresh()
		{
			FSDFieldPreviewMesh Mesh;
			FString Error;
			if (!BuildAssetMesh(Asset.Get(), Mesh, Error))
			{
				UE_LOG(LogSDFieldPreview, Error, TEXT("%s: %s"), *Asset->GetPathName(), *Error);
				Status = FText::Format(LOCTEXT("RefreshError", "{0} Previous preview retained."), FText::FromString(Error));
				return;
			}
			ApplyMesh(Mesh);
			Invalidate();
		}

	protected:
		virtual TSharedRef<FEditorViewportClient> MakeEditorViewportClient() override
		{
			TSharedRef<FEditorViewportClient> ViewClient =
				MakeShared<FEditorViewportClient>(nullptr, Scene.Get(), SharedThis(this));
			ViewClient->SetViewportType(LVT_Perspective);
			ViewClient->SetViewMode(VMI_Lit);
			ViewClient->SetViewRotation(FRotator(-20.f, -135.f, 0.f));
			ViewClient->SetRealtime(true);
			ViewClient->OverrideNearClipPlane(1.f);
			ViewClient->EngineShowFlags.SetGrid(false);
			ViewClient->EngineShowFlags.SetSelectionOutline(false);
			return ViewClient;
		}

		virtual TSharedPtr<SWidget> BuildViewportToolbar() override
		{
			return SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().Padding(6.f)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth().Padding(4.f, 0.f)
					[
						SNew(SCheckBox)
						.IsChecked_Lambda([this] { return bShowSource ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
						.IsEnabled_Lambda([this] { return Source->GetStaticMesh() != nullptr; })
						.OnCheckStateChanged_Lambda([this](const ECheckBoxState State)
						{
							bShowSource = State == ECheckBoxState::Checked;
							UpdateVisibility();
							Invalidate();
						})
						[SNew(STextBlock).Text(LOCTEXT("Source", "Show source mesh"))]
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(4.f, 0.f)
					[
						SNew(SCheckBox)
						.OnCheckStateChanged_Lambda([this](const ECheckBoxState State)
						{
							Client->SetViewMode(State == ECheckBoxState::Checked ? VMI_Wireframe : VMI_Lit);
							Invalidate();
						})
						[SNew(STextBlock).Text(LOCTEXT("Wireframe", "Wireframe"))]
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(4.f, 0.f)
					[
						SNew(SButton).Text(LOCTEXT("Focus", "Focus (F)"))
						.OnClicked_Lambda([this] { Focus(); return FReply::Handled(); })
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(4.f, 0.f)
					[
						SNew(SButton).Text(LOCTEXT("Refresh", "Refresh baked data"))
						.OnClicked_Lambda([this] { Refresh(); return FReply::Handled(); })
					]
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(6.f, 0.f, 6.f, 6.f)
				[
					SNew(STextBlock).Text_Lambda([this] { return Status; })
				];
		}

		virtual void OnFocusViewportToSelection() override { Focus(); }

	private:
		void ApplyMesh(const FSDFieldPreviewMesh& Mesh)
		{
			Surface->CreateMeshSection_LinearColor(
				0, Mesh.Vertices, Mesh.Triangles, Mesh.Normals, {}, {}, {}, false);
			Source->SetStaticMesh(Asset->SourceMesh);
			MeshBounds = Mesh.Bounds;
			const TSharedPtr<const FSDFieldGrid, ESPMode::ThreadSafe> Grid = Asset->GetGrid();
			const FIntVector Size = Grid->GetSize();
			Status = FText::Format(
				LOCTEXT("Stats", "Baked SDF: {0} x {1} x {2}, {3} cm | {4} vertices, {5} triangles{6}"),
				FText::AsNumber(Size.X), FText::AsNumber(Size.Y), FText::AsNumber(Size.Z),
				FText::AsNumber(Grid->GetSpacing()), FText::AsNumber(Mesh.Vertices.Num()),
				FText::AsNumber(Mesh.Triangles.Num() / 3),
				Asset->IsBakeCurrent() ? FText::GetEmpty() : LOCTEXT("Stale", " | Settings changed: showing last bake"));
			UpdateVisibility();
		}

		void UpdateVisibility()
		{
			Source->SetVisibility(bShowSource);
			Surface->SetVisibility(!bShowSource);
		}

		void Focus()
		{
			FBox Bounds = MeshBounds;
			if (Source->GetStaticMesh())
			{
				Bounds += Source->Bounds.GetBox();
			}
			Client->FocusViewportOnBox(Bounds, true);
			Invalidate();
		}

		TStrongObjectPtr<USDFieldMeshAsset> Asset;
		TUniquePtr<FAdvancedPreviewScene> Scene;
		UStaticMeshComponent* Source = nullptr;
		UProceduralMeshComponent* Surface = nullptr;
		FBox MeshBounds = FBox(ForceInit);
		FText Status;
		bool bShowSource = false;
	};

	struct FPreviewWindow
	{
		TWeakPtr<SWindow> Window;
		TWeakPtr<SSDFieldMeshViewport> Viewport;
	};
	TMap<TWeakObjectPtr<USDFieldMeshAsset>, FPreviewWindow> PreviewWindows;
}

TSharedRef<SEditorViewport> SDFieldPreview::MakeViewport(USDFieldMeshAsset* Asset, const FSDFieldPreviewMesh& Mesh)
{
	return SNew(SSDFieldMeshViewport, Asset, Mesh);
}

void SDFieldPreview::Open(USDFieldMeshAsset* Asset)
{
	check(IsInGameThread());
	if (!FSlateApplication::IsInitialized())
	{
		UE_LOG(LogSDFieldPreview, Error, TEXT("A running Slate editor is required to open the baked SDF preview."));
		return;
	}
	if (FPreviewWindow* Existing = PreviewWindows.Find(Asset))
	{
		const TSharedPtr<SWindow> Window = Existing->Window.Pin();
		const TSharedPtr<SSDFieldMeshViewport> Viewport = Existing->Viewport.Pin();
		if (Window && Viewport)
		{
			Viewport->Refresh();
			Window->BringToFront();
			return;
		}
	}
	for (auto It = PreviewWindows.CreateIterator(); It; ++It)
	{
		if (!It.Value().Window.IsValid())
		{
			It.RemoveCurrent();
		}
	}
	FSDFieldPreviewMesh Mesh;
	FString Error;
	if (!BuildAssetMesh(Asset, Mesh, Error))
	{
		UE_LOG(LogSDFieldPreview, Error, TEXT("%s: %s"), *Asset->GetPathName(), *Error);
		FMessageDialog::Open(EAppMsgType::Ok, FText::FromString(Error));
		return;
	}
	const TSharedRef<SSDFieldMeshViewport> Viewport = SNew(SSDFieldMeshViewport, Asset, Mesh);
	const TSharedRef<SWindow> Window = SNew(SWindow)
		.Title(FText::Format(LOCTEXT("Title", "Baked SDF Preview - {0}"), FText::FromString(Asset->GetName())))
		.ClientSize(FVector2D(1000, 750))
		[Viewport];
	PreviewWindows.Add(Asset, {Window, Viewport});
	FSlateApplication::Get().AddWindow(Window);
}

void SDFieldPreview::CloseAll()
{
	for (const auto& Entry : PreviewWindows)
	{
		if (const TSharedPtr<SWindow> Window = Entry.Value.Window.Pin())
		{
			Window->SetContent(SNullWidget::NullWidget);
			if (FSlateApplication::IsInitialized())
			{
				Window->RequestDestroyWindow();
			}
		}
	}
	PreviewWindows.Empty();
}

#undef LOCTEXT_NAMESPACE

#endif
