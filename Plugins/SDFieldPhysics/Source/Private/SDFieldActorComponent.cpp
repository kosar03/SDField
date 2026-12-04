#include "SDFieldActorComponent.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SplineMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "GameFramework/Actor.h"
#include "SDFieldMeshAsset.h"
#include "SDFieldCollisionComponent.h"
#include "SDFieldCollisionField.h"

DEFINE_LOG_CATEGORY_STATIC(LogSDFieldActor, Log, All);

#if WITH_EDITOR
void USDFieldActorComponent::BakeAssignedMeshes()
{
	if (MeshSDFAssets.IsEmpty())
	{
		UE_LOG(LogSDFieldActor, Error, TEXT("%s: assign mesh SDF data assets before baking."), *GetPathName());
		return;
	}
	for (USDFieldMeshAsset* Asset : MeshSDFAssets)
	{
		if (!Asset)
		{
			UE_LOG(LogSDFieldActor, Error, TEXT("%s: null mesh SDF asset in bake list."), *GetPathName());
			return;
		}
		if (!Asset->BakeMesh())
		{
			return;
		}
	}
}
#endif

bool USDFieldActorComponent::CaptureInstances(TArray<FSDFieldInstance>& OutInstances, FString& OutError) const
{
	check(IsInGameThread());
	if (!GetOwner())
	{
		OutError = TEXT("SDF component has no owner.");
		return false;
	}
	TMap<UStaticMesh*, USDFieldMeshAsset*> MeshToAsset;
	for (USDFieldMeshAsset* Asset : MeshSDFAssets)
	{
		if (!Asset || !Asset->IsBakeCurrent() || MeshToAsset.Contains(Asset->SourceMesh))
		{
			OutError = TEXT("Assign exactly one current baked SDF asset per mesh. Null, unbaked, changed-settings, and duplicate assets are not supported.");
			return false;
		}
		MeshToAsset.Add(Asset->SourceMesh, Asset);
	}

	TInlineComponentArray<UStaticMeshComponent*> Components;
	GetOwner()->GetComponents(Components);
	TArray<FSDFieldInstance> Instances;
	for (const UStaticMeshComponent* Component : Components)
	{
		if (!Component->GetStaticMesh())
		{
			continue;
		}
		if (Component->IsA<UInstancedStaticMeshComponent>() || Component->IsA<USplineMeshComponent>())
		{
			OutError = FString::Printf(TEXT("%s: instanced or deformed mesh requires a dedicated SDF adapter."), *Component->GetPathName());
			return false;
		}
		USDFieldMeshAsset* const* Asset = MeshToAsset.Find(Component->GetStaticMesh());
		if (!Asset)
		{
			OutError = FString::Printf(TEXT("%s: no baked SDF for mesh %s."), *Component->GetPathName(), *Component->GetStaticMesh()->GetPathName());
			return false;
		}
		FSDFieldInstance& Instance = Instances.AddDefaulted_GetRef();
		Instance.Grid = (*Asset)->GetGrid();
		Instance.LocalToWorld = Component->GetComponentTransform();
	}
	if (Instances.IsEmpty())
	{
		OutError = TEXT("Actor has no supported static mesh components.");
		return false;
	}
	OutInstances = MoveTemp(Instances);
	OutError.Reset();
	return true;
}

bool USDFieldActorComponent::RegisterWithField(AActor* Target)
{
	USDFieldCollisionComponent* CollisionComponent = IsValid(Target) ? Target->FindComponentByClass<USDFieldCollisionComponent>() : nullptr;
	return RegisterWithField(CollisionComponent);
}

bool USDFieldActorComponent::RegisterWithField(USDFieldCollisionComponent* Target)
{
	check(IsInGameThread());
	if (!IsRegistered() || !IsValid(Target) || !Target->IsRegistered() ||
		!GetWorld() || Target->GetWorld() != GetWorld())
	{
		UE_LOG(LogSDFieldActor, Error, TEXT("%s: source and target must be registered components in the same live world."), *GetPathName());
		return false;
	}
	TArray<FSDFieldInstance> Instances;
	FString Error;
	if (!CaptureInstances(Instances, Error))
	{
		UE_LOG(LogSDFieldActor, Error, TEXT("%s: %s"), *GetPathName(), *Error);
		return false;
	}
	const TSharedPtr<FSDFieldCollisionField, ESPMode::ThreadSafe> NewField = Target->GetField();
	if (!NewField)
	{
		return false;
	}
	if (!SourceID.IsValid())
	{
		SourceID = FGuid::NewGuid();
	}
	if (!NewField->SetSource(SourceID, Instances, Error))
	{
		UE_LOG(LogSDFieldActor, Error, TEXT("%s: %s"), *GetPathName(), *Error);
		return false;
	}
	if (RegisteredField && RegisteredField != NewField)
	{
		RegisteredField->RemoveSource(SourceID);
	}
	RegisteredField = NewField;
	TargetField = Target;
	return true;
}

bool USDFieldActorComponent::IsRegisteredWithField(USDFieldCollisionComponent* Target) const
{
	check(IsInGameThread());
	return IsValid(Target) && Target->IsRegistered() && TargetField.Get() == Target &&
		RegisteredField && RegisteredField == Target->GetField();
}

bool USDFieldActorComponent::RefreshField()
{
	return RegisterWithField(TargetField.Get());
}

void USDFieldActorComponent::RemoveFromField()
{
	check(IsInGameThread());
	if (RegisteredField)
	{
		RegisteredField->RemoveSource(SourceID);
		RegisteredField.Reset();
	}
	TargetField.Reset();
}

void USDFieldActorComponent::OnUnregister()
{
	RemoveFromField();
	Super::OnUnregister();
}
