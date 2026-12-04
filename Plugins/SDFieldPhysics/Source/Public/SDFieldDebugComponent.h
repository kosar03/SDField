#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "VoxelStackLayer.h"
#include "SDFieldDebugComponent.generated.h"

class AActor;
class ULineBatchComponent;

/**
 * 局部融合 SDF 的运行时调试线框。挂在具有且仅具有一个 SDFieldCollisionComponent 的 Actor 上。
 * 指定 TargetBuilding 和星球最终 VolumeLayer，PIE 中定时采样建筑包围盒附近并绘制融合零等值面。
 * 只显示当前已注册的数据，不会替建筑注册、RefreshField、关闭碰撞或修改星球。
 * 同步采样与提取发生在游戏线程，属于有开销的调试工具；Shipping 和 Dedicated Server 不执行。
 */
UCLASS(ClassGroup = (Collision), meta = (BlueprintSpawnableComponent))
class SDFIELDPHYSICS_API USDFieldDebugComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	USDFieldDebugComponent();

	/** 开启 PIE 定时刷新。关闭后在下一次调试 Tick 清除本组件的线框，不影响其他调试绘制。 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "SDF Debug")
	bool bEnabled = true;

	/** 要观察的建筑实例，必须在同一世界，并已通过它的 SDFieldActorComponent 注册到本 Actor 的碰撞场。 */
	UPROPERTY(EditInstanceOnly, BlueprintReadWrite, Category = "SDF Debug")
	TObjectPtr<AActor> TargetBuilding;

	/** 显式选择星球的最终 Volume 层，包括需要观察的雕刻等修改；不会自动查找星球或回退成仅建筑预览。 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "SDF Debug")
	FVoxelStackLayer VolumeLayer;

	/** 传给 Voxel 查询的 LOD，范围 0..30；不是建筑烘焙的分辨率。 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "SDF Debug", meta = (ClampMin = "0", ClampMax = "30"))
	int32 VoxelLOD = 0;

	/**
	 * 调试网格的世界采样间距，单位厘米。越小越清晰，也越耗时；不会改变已烘焙的建筑数据。
	 * 例如步长 25 表示每隔 25 cm 采样一次融合距离，再从这些采样点生成线框。
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "SDF Debug", meta = (ClampMin = "0.1", Units = "cm"))
	float SampleSpacing = 25.f;

	/** 建筑当前 Mesh 世界包围盒每侧额外观察的范围，单位厘米；不是烘焙 Padding，不会改变注册数据。 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "SDF Debug", meta = (ClampMin = "0.0", Units = "cm"))
	float RegionMargin = 100.f;

	/** 自动刷新间隔，单位秒，最小 0.1；默认每秒采样一次，不是每帧重建。 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "SDF Debug", meta = (ClampMin = "0.1", Units = "s"))
	float RefreshInterval = 1.f;

	/**
	 * 一次预览的样本数上限，包含建筑周围观察范围；默认 262144，硬上限 1048576。
	 * 超限明确报错，不偷偷降低精度；应增大 SampleSpacing 或缩小 RegionMargin。
	 * 仅距离数组约占 4 × 样本数个字节，世界坐标、Voxel 查询和提取还需要额外内存与时间。
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "SDF Debug", meta = (ClampMin = "8", ClampMax = "1048576"))
	int32 MaxSamples = 262144;

	/** 勾选时穿透原星球和建筑显示线框，便于观察接缝；关闭则按场景深度遮挡。只影响绘制，不改变 SDF。 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "SDF Debug")
	bool bDrawOnTop = true;

	/** 融合表面线框颜色；黄色盒子标出实际采样范围，边界处的表面会被盒子截断，不会自动封口。 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "SDF Debug")
	FColor SurfaceColor = FColor::Green;

	/** 最近一次结果或错误。失败会移除旧线框，避免把过期数据误当作当前融合结果；相同错误只记录一次。 */
	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Transient, Category = "SDF Debug")
	FString Status = TEXT("Not sampled.");

	/** 在运行世界的游戏线程立即刷新一次；返回 false 时查看 Status 和日志。可在关闭自动刷新后手动调用。 */
	UFUNCTION(BlueprintCallable, Category = "SDF Debug")
	bool RefreshDebugPreview();

	/** 清除本组件创建的可视化并关闭自动刷新；不会清除世界中其他工具的调试线。 */
	UFUNCTION(BlueprintCallable, Category = "SDF Debug")
	void ClearDebugPreview();

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;
	virtual void OnUnregister() override;

private:
	bool Fail(const FString& Error);
	void DestroyVisualization();

	UPROPERTY(Transient)
	TObjectPtr<ULineBatchComponent> Visualization;

	float TimeSinceRefresh = 0.f;
	bool bInitialRefresh = true;
	bool bWasEnabled = true;
	FString LastError;
};
