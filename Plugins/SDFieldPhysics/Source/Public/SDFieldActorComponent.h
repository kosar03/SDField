#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "SDFieldActorComponent.generated.h"

class FSDFieldCollisionField;
struct FSDFieldInstance;
class USDFieldMeshAsset;
class USDFieldCollisionComponent;

/**
 * 建筑侧的 SDF 注册组件：收集所属 Actor 的普通 StaticMeshComponent，使用各自世界变换放置共享烘焙数据。
 * 建筑最终放置后调用 RegisterWithField；移动、旋转、缩放、更换 Mesh 或世界原点重定位后调用 RefreshField。
 * 不会逐帧跟踪变换，也不会自动关闭原有碰撞或迁移物理解算；注销或销毁本组件时会移除其注册贡献。
 * 支持一个 Actor 上的多个普通 StaticMeshComponent；不支持 ISM/HISM 或 SplineMesh 变形网格。
 */
UCLASS(ClassGroup = (Collision), meta = (BlueprintSpawnableComponent))
class SDFIELDPHYSICS_API USDFieldActorComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	/**
	 * 为所属 Actor 上每种用到的 StaticMesh 指定且只指定一份已烘焙资产，按资产的 SourceMesh 匹配而非数组顺序。
	 * 同一种 Mesh 的多个组件或多个建筑可复用同一资产，不需要重复 Bake。
	 * 空资产、重复的源 Mesh、缺少匹配资产或烘焙参数已改变都会导致注册失败。
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "SDF")
	TArray<TObjectPtr<USDFieldMeshAsset>> MeshSDFAssets;

#if WITH_EDITOR
	/** 仅编辑器：依次烘焙列表中的资产，遇到失败停止；已完成的资产不会回滚，烘焙后需分别保存资产。 */
	UFUNCTION(CallInEditor, Category = "SDF")
	void BakeAssignedMeshes();
#endif

	/**
	 * 在游戏线程将当前建筑注册到 Target。双方组件必须已注册，且处于同一个有效世界。
	 * 捕获当前 Mesh 和世界变换后整体提交；失败记录错误并保留旧贡献，不会发布一半数据。
	 * 重复调用会替换本建筑的旧数据；切换目标时，先成功注册新场，再移除旧场中的贡献。
	 */
	UFUNCTION(BlueprintCallable, Category = "SDF")
	bool RegisterWithField(AActor* Target);
	UFUNCTION(BlueprintCallable, Category = "SDF")
	bool RegisterWithField(USDFieldCollisionComponent* Target);

	/** 在游戏线程检查本建筑是否仍注册到 Target 当前的原生字段；不会替建筑注册或刷新变换。 */
	bool IsRegisteredWithField(USDFieldCollisionComponent* Target) const;

	/**
	 * 在游戏线程重新采集 Mesh 和变换，更新到上次成功注册的目标场。
	 * 建筑变换、Mesh 或烘焙数据改变后应主动调用；失败保留旧贡献。
	 * 尚未注册、目标已失效或已调用 RemoveFromField 时会报错，应先重新 RegisterWithField。
	 */
	UFUNCTION(BlueprintCallable, Category = "SDF")
	bool RefreshField();

	/** 在游戏线程移除本建筑的 SDF 贡献并清除目标引用；重复调用安全，不影响其他建筑或原有 Chaos 碰撞。 */
	UFUNCTION(BlueprintCallable, Category = "SDF")
	void RemoveFromField();

	/**
	 * 在游戏线程生成当前建筑的实例快照，每项包含共享烘焙网格和对应 Mesh 组件的世界变换，不执行注册。
	 * 不复制距离数组；失败将原因写入 OutError，并保留调用方原有的 OutInstances。
	 */
	bool CaptureInstances(TArray<FSDFieldInstance>& OutInstances, FString& OutError) const;

	virtual void OnUnregister() override;

private:
	FGuid SourceID;
	TWeakObjectPtr<USDFieldCollisionComponent> TargetField;
	TSharedPtr<FSDFieldCollisionField, ESPMode::ThreadSafe> RegisteredField;
};
