#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "SDFieldMeshAsset.generated.h"

class FSDFieldGrid;
class UStaticMesh;

/**
 * 保存一个 StaticMesh 的本地空间 CPU 距离场，供多个建筑实例共享。
 * 在编辑器中创建此类型的 Data Asset，选择 SourceMesh，设置采样参数，点击 Bake 后保存资产。
 * 烘焙使用应用构建缩放后的 LOD0 几何，要求网格闭合且面朝向一致。
 * 数据保存的是距离数组，不是预览三角形；Cook/Server 可直接读取，不依赖 GPU 渲染距离场。
 * 源 Mesh 几何、构建设置或烘焙参数改变后，需要重新 Bake 并保存。
 */
UCLASS(BlueprintType)
class SDFIELDPHYSICS_API USDFieldMeshAsset : public UDataAsset
{
	GENERATED_BODY()

public:
	/** 要烘焙的 StaticMesh。读取其 LOD0 MeshDescription，不使用关卡中某个 Actor 的缩放或材质变形。 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "SDF")
	TObjectPtr<UStaticMesh> SourceMesh;

	/**
	 * 建筑 SDF 相邻采样点的间距，单位为模型局部厘米，不需要与星球或世界体素尺寸一致。
	 * 例如 100 cm 的模型使用 25 cm 步长时，每个方向约有 4 格跨越模型，另加外围 Padding 区域。
	 * 越小越能保留薄墙和棱角；三轴步长都减半时，同一范围的样本数通常约增至 8 倍。
	 * 实例缩放会同时缩放世界中的采样间距；若之后重采样到更粗的物理网格，细节仍可能丢失。
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "SDF", meta = (ClampMin = "0.1", Units = "cm"))
	float VoxelSize = 25.f;

	/**
	 * 在模型包围盒每一侧额外保存的外部距离场范围，单位为模型局部厘米；实现还会额外留一格边距。
	 * 它不会把建筑加厚，只用于在模型外部保存正距离。值越大，采样数组和烘焙开销越大。
	 * 注册时要求：实际最小边界正距离 × 实例最小绝对缩放 >= 目标碰撞场的 DistanceBand。
	 * 例如 DistanceBand=500、实例缩放=0.5，可按 Padding 至少 1000 准备，最终以边界检测为准。
	 * 范围不足会导致建筑注册失败，需要增加 Padding 并重新 Bake，或降低目标场的 DistanceBand。
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "SDF", meta = (ClampMin = "0.0", Units = "cm"))
	float Padding = 1000.f;

	/**
	 * 本资产一次烘焙允许的最大样本总数，即 SizeX × SizeY × SizeZ，包含外围 Padding。
	 * 超过上限会报错并保留旧烘焙，不会自动加大 VoxelSize 或降低精度。
	 * 每个距离样本占 4 字节；默认上限 4194304 对应约 16 MiB 距离数组，烘焙工作内存另算。
	 * 多个建筑实例共享这份数组，不会每放一个建筑就复制一份。
	 */
	UPROPERTY(EditAnywhere, Category = "SDF", meta = (ClampMin = "8", ClampMax = "67108864"))
	int32 MaxSamples = 4194304;

#if WITH_EDITOR
	/** 仅编辑器：按当前源 Mesh 和参数重建 CPU 距离场。失败会记录错误并保留旧数据；成功后需保存资产。 */
	UFUNCTION(CallInEditor, Category = "SDF")
	void Bake();

	/** 仅编辑器：打开已烘焙零等值面的独立 3D 预览，可切换原 Mesh 对比；不会自动 Bake 或修改当前关卡。 */
	UFUNCTION(CallInEditor, Category = "SDF")
	void PreviewBakedMesh();

	/** Bake 的原生接口：成功返回 true，失败返回 false 并记录原因；只在编辑器中使用。 */
	bool BakeMesh();
#endif

	virtual void Serialize(FArchive& Ar) override;
	/** 返回共享只读的烘焙网格；尚无有效烘焙时为空。重新 Bake 后，旧引用仍指向旧数据。 */
	TSharedPtr<const FSDFieldGrid, ESPMode::ThreadSafe> GetGrid() const { return Grid; }
	/** 检查是否已有烘焙且源资产引用、VoxelSize、Padding 未改变；不检测同一源 Mesh 内部的几何或构建设置修改。 */
	bool IsBakeCurrent() const;

private:
	UPROPERTY()
	TObjectPtr<UStaticMesh> BakedSourceMesh;

	UPROPERTY()
	float BakedVoxelSize = 0.f;

	UPROPERTY()
	float BakedPadding = 0.f;

	TSharedPtr<FSDFieldGrid, ESPMode::ThreadSafe> Grid;
};
