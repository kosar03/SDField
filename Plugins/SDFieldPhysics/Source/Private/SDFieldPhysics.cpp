// Copyright Epic Games, Inc. All Rights Reserved.

#include "SDFieldPhysics.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/Paths.h"
#include "ShaderCore.h"

DEFINE_LOG_CATEGORY_STATIC(LogSDFieldPhysics, Log, All);

#define LOCTEXT_NAMESPACE "FSDFieldPhysicsModule"

void FSDFieldPhysicsModule::StartupModule()
{
	const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("SDFieldPhysics"));
	check(Plugin.IsValid());
	const FString ShaderDirectory = FPaths::Combine(Plugin->GetBaseDir(), TEXT("Shaders"));
	if (FPaths::DirectoryExists(ShaderDirectory))
	{
		AddShaderSourceDirectoryMapping(TEXT("/Plugin/SDFieldPhysics"), ShaderDirectory);
	}
	else
	{
		UE_LOG(LogSDFieldPhysics, Log, TEXT("No Shaders directory; loading CPU SDF functionality only."));
	}
}

void FSDFieldPhysicsModule::ShutdownModule()
{
}

#undef LOCTEXT_NAMESPACE
	
IMPLEMENT_MODULE(FSDFieldPhysicsModule, SDFieldPhysics)