// Copyright Epic Games, Inc. All Rights Reserved.

#include "SDFieldPhysics.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/Paths.h"
#include "ShaderCore.h"

#define LOCTEXT_NAMESPACE "FSDFieldPhysicsModule"

void FSDFieldPhysicsModule::StartupModule()
{
	const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("SDFieldPhysics"));
	check(Plugin.IsValid());
	AddShaderSourceDirectoryMapping(TEXT("/Plugin/SDFieldPhysics"), FPaths::Combine(Plugin->GetBaseDir(), TEXT("Shaders")));
}

void FSDFieldPhysicsModule::ShutdownModule()
{
}

#undef LOCTEXT_NAMESPACE
	
IMPLEMENT_MODULE(FSDFieldPhysicsModule, SDFieldPhysics)