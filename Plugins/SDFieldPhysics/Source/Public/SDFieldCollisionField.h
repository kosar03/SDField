#pragma once

#include "CoreMinimal.h"
#include "HAL/CriticalSection.h"

class USDFieldMeshAsset;

/**
 * 不依赖 UObject 的规则 CPU 距离网格，位置和距离单位为模型局部厘米。
 * 格点位于 Origin + (X,Y,Z) × Spacing，不是 Cell 中心；Size 表示各轴格点数，Cell 数比它少一。
 * 数组按 X 最快排列：X + Size.X × (Y + Size.Y × Z)。实体内部为负、外部为正、表面为零。
 * 发布后视为不可变数据，同一烘焙资产的所有建筑实例共享该网格。
 */
class SDFIELDPHYSICS_API FSDFieldGrid
{
public:
	/**
	 * 接管 Values 并验证网格：样本数量需匹配 Size，数据必须有限，且需有负值内部和正值外边界。
	 * 成功返回网格；失败返回空指针并填写 OutError。Values 即使在验证失败时也可能已被移动。
	 */
	static TSharedPtr<FSDFieldGrid, ESPMode::ThreadSafe> Create(
		const FVector& Origin, double Spacing, const FIntVector& Size,
		TArray<float>&& Values, FString& OutError);

	/** 返回第一到最后一个采样点覆盖的本地空间包围盒，包含 Padding，不是实体表面的包围盒。 */
	FBox GetBounds() const;
	/** 六个网格边界面上最小的正距离，用于检查实例缩放后是否足以覆盖目标场的 DistanceBand。 */
	double GetBoundaryDistance() const { return BoundaryDistance; }
	double GetSpacing() const { return Spacing; }
	const FIntVector& GetSize() const { return Size; }

	/**
	 * 按模型局部厘米坐标进行三线性插值，成功将有符号距离写入 OutDistance。
	 * 坐标无效或超出网格时返回 false，不修改 OutDistance；不把外部坐标夹到边缘，也不外推距离。
	 */
	bool Sample(const FVector& LocalPosition, float& OutDistance) const;

private:
	bool Validate(FString& OutError);
	void Serialize(FArchive& Ar);

	FVector Origin = FVector::ZeroVector;
	// 相邻采样点之间的间距
	double Spacing = 0.0;
	// 每个轴上的采样点个数（格点数）
	FIntVector Size = FIntVector::ZeroValue;
	// 长度等于 Size.X * Size.Y * Size.Z，对应格点处的有符号距离，Values[X + Size.X * (Y + Size.Y * Z)]
	TArray<float> Values;
	double BoundaryDistance = 0.0;

	friend class USDFieldMeshAsset;
};

struct SDFIELDPHYSICS_API FSDFieldInstance
{
	/** 与其他实例共享的只读本地距离网格。 */
	TSharedPtr<const FSDFieldGrid, ESPMode::ThreadSafe> Grid;
	/** 对应 Mesh 组件的完整世界变换，包含平移、旋转和缩放；变换改变后需要重新提交实例。 */
	FTransform LocalToWorld = FTransform::Identity;
};

/**
 * 通过空间哈希管理建筑实例的原生 CPU 碰撞场，不访问 UObject、不创建 Chaos 对象，也不修改地形或 Mesh。
 * 新增、替换、移除按注册源增量更新；读写锁保证单次批量查询不会看到更新到一半的数据。
 * 输出为世界厘米距离，并截断到 [-Band,+Band]；工作线程可以持有共享字段并查询。
 * 非均匀缩放保留采样零等值面，但距离大小使用最小绝对缩放换算，不是精确的世界空间 SDF。
 */
class SDFIELDPHYSICS_API FSDFieldCollisionField
{
public:
	/** InBand 为世界距离截断值，InIndexCellSize 为空间哈希格边长，单位均为厘米且必须为有限正数；创建后不可修改。 */
	FSDFieldCollisionField(double InBand, double InIndexCellSize);

	/**
	 * 用有效且稳定的 Source ID 整体新增或替换一组建筑实例；同一建筑更新时应沿用相同 ID。
	 * 检查网格、变换、边界距离和空间哈希覆盖量；失败返回 false 并填写 OutError，旧贡献保持不变。
	 */
	bool SetSource(const FGuid& Source, const TArray<FSDFieldInstance>& Instances, FString& OutError);
	/** 移除该 Source ID 对应的全部实例和索引；ID 不存在时不做修改。 */
	void RemoveSource(const FGuid& Source);

	/**
	 * 在 Positions 的世界厘米坐标处查询建筑，并与 BaseDistances 指定的基础距离场取并集。
	 * BaseDistances 需为空或与位置数量一致；为空视为无基础实体，没有建筑贡献时返回 +Band。
	 * 每点输出 clamp(min(基础距离, 各建筑距离), -Band, +Band)，内部为负，输出顺序与位置一致。
	 * 失败返回 false、填写 OutError，且保留 OutDistances；原生接口不自行写日志，由调用方处理错误。
	 * 每次调用中的数据一致，但多次调用之间可以发生更新；结果不能直接当作保证安全的球面追踪步长。
	 */
	bool Compose(
		TConstArrayView<FVector> Positions, TConstArrayView<float> BaseDistances,
		TArray<float>& OutDistances, FString& OutError) const;

	double GetBand() const { return Band; }
	double GetIndexCellSize() const { return IndexCellSize; }

private:
	struct FInstance
	{
		FSDFieldInstance Data;
		FBox WorldBounds = FBox(ForceInit);
		double DistanceScale = 1.f;
	};
	struct FSource
	{
		TArray<FInstance> Instances;
		TSet<FIntVector> Cells;
	};

	bool GetCell(const FVector& Position, FIntVector& OutCell) const;
	void RemoveSourceLocked(const FGuid& Source);

	const double Band;
	const double IndexCellSize;
	mutable FRWLock Lock;
	TMap<FGuid, FSource> Sources;
	TMap<FIntVector, TArray<FGuid>> Cells;
};
