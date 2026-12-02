#pragma once

#include "CoreMinimal.h"
#include "SceneViewExtension.h"
#include "SDFieldClipmap.h"

struct FSDFieldGpuSettings
{
	FSDFieldClipmapSettings Clipmap;
	int32 					MaxBricks = 2048;
	int32 					MaxUpdatesPerFrame = 128;
	int32 					MaxRaySteps = 256;
	FLinearColor 			Color = FLinearColor(0.0f, 0.8f, 1.0f);
};

class FSDFieldGpuScene final : public FWorldSceneViewExtension
{
public:
	FSDFieldGpuScene(const FAutoRegister& AutoRegister, UWorld* World);
	~FSDFieldGpuScene();

	void Update(const FSDFieldScene& Scene, const FTransform& Transform, const FSDFieldGpuSettings& Settings);
	void Disable();
	virtual void PrePostProcessPass_RenderThread(FRDGBuilder& GraphBuilder, const FSceneView& View,
		const FPostProcessingInputs& Inputs) override;

private:
	struct 				FViewCache;
	void SetState_RenderThread(FSDFieldScene&& NewScene, const FTransform& NewTransform,
		const FSDFieldGpuSettings& NewSettings);

	FSDFieldScene 		Scene;
	FTransform 			ActorTransform = FTransform::Identity;
	FSDFieldGpuSettings Settings;
	bool 				bEnabled = false;
	bool 				bReportedUnsupported = false;
	TMap<uint32, TSharedPtr<FViewCache, ESPMode::ThreadSafe>> Views;
};
