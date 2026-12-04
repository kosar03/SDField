#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "VoxelStackLayer.h"
#include "SDFieldCollisionComponent.generated.h"

class FSDFieldCollisionField;
class USDFieldActorComponent;

/**
 * 独立的建筑碰撞 SDF 管理组件，可挂在星球或专门的管理 Actor 上。
 * 建筑放置完成后，通过建筑上的 USDFieldActorComponent 注册到这里，再按世界坐标查询距离。
 * 所有位置和距离均使用厘米，实体内部为负、外部为正、表面为零；组件接口只在游戏线程调用。
 * 本组件只管理数据和采样，不修改星球外观、不重建 Mesh，也不会自动关闭或替换 Chaos 碰撞。
 * DistanceBand 和 IndexCellSize 必须在首次创建原生字段前设置；字段创建后修改会报错。
 * 如需改变配置，应重建字段并重新注册所有建筑，不能继续使用旧字段引用。
 *
 * 当前尚未接入 fieldRay/fieldSweep。对接基于 Chunk/Cell 的 Cast 时，需要在目标格点采样融合结果，
 * 再更新 Cell 实体标记和表面包围盒；目标网格过粗仍会丢失建筑薄墙等细节。
 * 格点取并集再插值不等于任意位置直接取并集；外部 Cast 若使用米，位置和距离都必须换算单位。
 */
UCLASS(ClassGroup = (Collision), meta = (BlueprintSpawnableComponent))
class SDFIELDPHYSICS_API USDFieldCollisionComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	/**
	 * 融合查询的距离截断值，单位为世界厘米，输出限制在 [-DistanceBand, +DistanceBand]。
	 * 例如设为 500：表面外 20 cm 返回 +20，外 800 cm 返回 +500，内 900 cm 返回 -500。
	 * 它不是体素尺寸、碰撞厚度或射线最大长度，不会改变表面位置，也不控制采样精度。
	 * 每份建筑 SDF 的实际最小边界正距离乘以实例最小绝对缩放，必须不小于此值，否则注册失败。
	 * 值越大，通常需要更大的烘焙 Padding；应按后续查询需要的距离范围选择，而不是按建筑大小选择。
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "SDF", meta = (ClampMin = "0.1", Units = "cm"))
	float DistanceBand = 500.f;

	/**
	 * 查找附近建筑所用空间哈希格子的边长，单位为世界厘米；默认 10000 即 100 米。
	 * 它只影响查询候选数量和注册索引开销，不是 SDF 采样间距，不改变碰撞形状。
	 * 格子太大时单次查询要检查更多建筑；太小时大建筑会占用更多格子，增加索引内存和更新开销。
	 * 单个注册源最多覆盖 65536 个格子；超过时需要增大此值或拆分建筑。
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "SDF", meta = (ClampMin = "1.0", Units = "cm"))
	double IndexCellSize = 10000.0;

	/**
	 * 在 WorldPositions 给定的世界坐标处，将基础场与已注册建筑取并集。
	 * BaseDistances 是同一批位置的基础场距离，例如星球 SDF；单位为厘米，内部为负。
	 * BaseDistances 必须为空或与位置数量一致；为空表示只查询建筑，没有建筑贡献时返回 +DistanceBand。
	 * 每点输出为 clamp(min(基础场距离, 各建筑距离), -DistanceBand, +DistanceBand)，顺序与输入一致。
	 * 成功返回 true；失败记录日志、返回 false，且不修改 OutDistances。仅在游戏线程调用。
	 */
	UFUNCTION(BlueprintCallable, Category = "SDF")
	bool ComposeSamples(const TArray<FVector>& WorldPositions, const TArray<float>& BaseDistances, TArray<float>& OutDistances);

	/**
	 * 先查询指定的 Voxel 体积层，再将查询结果与已注册建筑取并集。
	 * Layer 必须显式指定为要查询的有效 Volume 层；要包含雕刻等修改，应传入对应的最终体积层。
	 * WorldPositions 为世界厘米坐标；LOD 是传给 Voxel 查询的级别，范围 0..30，不是建筑烘焙分辨率。
	 * 不会自动寻找星球，也不创建 Stamp 或修改地形。输出单位和顺序与 ComposeSamples 相同。
	 * 成功返回 true；失败记录日志、返回 false，且不修改 OutDistances。仅在游戏线程调用。
	 */
	UFUNCTION(BlueprintCallable, Category = "SDF")
	bool SampleVoxelVolume(
		const FVoxelStackLayer& Layer, const TArray<FVector>& WorldPositions,
		TArray<float>& OutDistances, int32 LOD = 0);

	/**
	 * 在游戏线程获取共享的原生字段；首次调用会按当前参数创建一个尚未注册建筑的空字段。
	 * 参数无效，或字段创建后修改了 DistanceBand/IndexCellSize 时，记录错误并返回空指针，调用方必须检查。
	 * 获取成功后，可在工作线程通过原生字段的 Compose 查询，不要在工作线程访问本组件等 UObject。
	 * 单次 Compose 不会看到更新到一半的建筑，但多次调用之间可能已有建筑新增、移动或移除。
	 * 本组件注销会释放其字段引用；外部持有的旧字段不会自动切换到重建后的字段。
	 */
	TSharedPtr<FSDFieldCollisionField, ESPMode::ThreadSafe> GetField();

	virtual void OnUnregister() override;

private:
	TSharedPtr<FSDFieldCollisionField, ESPMode::ThreadSafe> Field;
};
