# 星球与建筑 SDF：历史问答整理

本文整理此前关于 Voxel 星球、建筑 SDF、融合、空间索引、预览和物理 Cast 接入的讨论。内容按主题合并，不是逐字聊天记录。

**状态截至 2026-12-04：建筑烘焙、注册、批量融合和调试预览已实现；fieldRay / fieldSweep、物理 Chunk 缓存和业务碰撞替换尚未实现。** 后文接入方案不代表已有功能。

具体安装和操作步骤见 [readme.md](readme.md)。

## 1. 为什么考虑用 SDF 做建筑碰撞？

需求是星球上存在大量建筑 Actor，希望避免建筑放置导致传统三角形碰撞结构频繁更新，改由已有的 SDF Ray / ShapeCast 检测。

方案分两部分：

1. 编辑器中从建筑 StaticMesh 烘焙 CPU SDF，运行时共享同一份数据。
2. 运行时将建筑场与星球场取并集，供后续物理查询使用。

当前插件不修改星球渲染、不生成 Voxel Stamp、不自动接管 Chaos，也不关闭已有建筑碰撞。因此，仅添加组件不会自动消除原物理系统的开销。

## 2. 生成体素星球时有 SDF 吗？可以读取吗？

体积地形可以通过 Voxel 的层查询接口获取指定位置的距离值。

但不能理解为“生成星球后，默认就有一份可以直接拿走的整颗星球稠密 float 数组”。查询可能涉及程序图、Stamp、层组合和内部缓存。

本插件使用 Voxel 的 Volume Layer 查询接口，不依赖游戏项目中的星球业务类。

## 3. 查询星球 SDF 的接口和返回结构是什么？

Voxel 提供：

```cpp
UVoxelLayersBlueprintLibrary::QueryVoxelLayer(...);
UVoxelLayersBlueprintLibrary::MultiQueryVoxelLayer(...);
```

分别查询一个位置和一批位置。需要提供世界上下文、Stack/Layer、世界坐标、LOD，以及是否查询表面类型和元数据等选项。

每个位置返回 `FVoxelQueryResult`，主要字段为：

| 字段 | 含义 |
| --- | --- |
| `Value` | 所选层的查询值；在这里要求所选层是 Volume，读取其距离值 |
| `SurfaceType` | 按请求查询的表面类型 |
| `Metadata` | 按请求查询的浮点元数据映射 |

本插件的 [SampleVoxelVolume](Source/Public/SDFieldCollisionComponent.h) 只请求距离，不请求表面类型或元数据，然后与建筑场融合，最终返回按输入位置顺序排列的 `TArray<float>`。

约定：世界坐标和距离均为厘米，负数表示内部，正数表示外部，零表示表面。当前组件入口只能在游戏线程调用；失败会记录错误，不修改已有输出，不用空气值掩盖无效查询。

## 4. Volume Layer 是什么？

Volume Layer 是体积地形组合过程中的层，用于组织体积形状及其距离结果。

它不是材质层、Mesh，也不是“一个 Cell 的数据”。查询哪一个层，会影响得到哪一阶段的地形结果。

要与实际星球融合，应选择星球正在使用的 Stack 和需要的最终 Volume Layer，而不是为了调试随意新建一个层。

## 5. Stamp 是什么？

Stamp 可以理解为放入地形组合流程中的一个有空间位置的形状或程序化修改。

它被分配到某个 Layer，按相应混合模式贡献结果，例如添加、挖除、相交或覆盖。具体行为取决于 Stamp 类型和设置。

**注册建筑到本插件不会创建 Stamp。** 建筑只参与独立 CPU 碰撞场，不会自动出现在 Voxel 地形渲染中。

## 6. Stack 和 Layer 有什么区别？

- **Stack**：选择整套层的组织和组合上下文。
- **Layer**：选择该 Stack 中要查询的层结果，涉及层之间的前序组合关系。

`FVoxelStackLayer` 保存这两个对象引用。

Layer 为空、Stack 有效时，Voxel 可以使用 Stack 的最后一层；本插件仍要求最终解析出来的是有效 Volume 层。不要把默认构造的 `FVoxelStackLayer` 一概当成无效值，它可能选择默认配置。

## 7. 功能为什么都放在 SDFieldPhysics？

目标是可复用，不依赖项目游戏模块。当前插件包含：

| 类型 | 职责 |
| --- | --- |
| [USDFieldMeshAsset](Source/Public/SDFieldMeshAsset.h) | 保存烘焙网格，提供 Bake 和独立预览入口 |
| [USDFieldActorComponent](Source/Public/SDFieldActorComponent.h) | 收集建筑 Mesh 实例并注册、刷新、移除 |
| [USDFieldCollisionComponent](Source/Public/SDFieldCollisionComponent.h) | 管理字段，提供融合和 Voxel 适配入口 |
| [FSDFieldCollisionField](Source/Public/SDFieldCollisionField.h) | 原生空间索引与查询 |
| [USDFieldDebugComponent](Source/Public/SDFieldDebugComponent.h) | PIE 中显示局部融合结果 |

可以依赖相关插件。目前直接依赖 Voxel，预览还使用 ProceduralMeshComponent；烘焙和独立视口的 Editor 依赖按构建条件隔离。

## 8. 建筑 Mesh 怎么提取成 SDF？保存什么？

当前是编辑器预烘焙，不是每次放置时现场计算：

1. 读取 StaticMesh 的 LOD0 MeshDescription。
2. 转为 DynamicMesh，应用 BuildScale3D。
3. 尝试焊接唯一匹配的重合边，要求最终几何闭合；不自动补洞。
4. 对整体方向反转的网格尝试修正朝向。
5. 使用 GeometryCore 的 `TSweepingMeshSDF`，按 `FullGrid` 模式生成距离数组。
6. 保存到资产，运行时多个建筑共享不可变网格。

主要数据是：

```text
Origin    本地网格起点
Spacing   格点间距
Size      X/Y/Z 三轴格点数量
Values    float 距离数组
```

格点位置与数组布局：

```cpp
LocalPosition = Origin + FVector(X, Y, Z) * Spacing;
Index = X + Size.X * (Y + Size.Y * Z);
```

这不是原始三角形数组，也不依赖运行时 GPU Mesh Distance Field。Bake 后需要保存资产，并确保资产被引用或纳入 Cook。

## 9. VoxelSize、Padding、MaxSamples 分别是什么？

| 参数 | 含义 |
| --- | --- |
| `VoxelSize` | 建筑本地空间的格点间距，厘米；越小越能保留细节，数据量和烘焙成本越大 |
| `Padding` | 在 Mesh 外保留的空白距离采样范围，不是把实体膨胀 |
| `MaxSamples` | 单次烘焙允许的最大格点数量，超出就失败，不会自动降低精度 |

当前网格每侧实际额外加入 `Padding + VoxelSize` 的范围，并向上取整确定尺寸：

```text
Origin = MeshBounds.Min - (Padding + VoxelSize)
SizeAxis = ceil((MeshExtentAxis + 2 * (Padding + VoxelSize)) / VoxelSize) + 1
```

固定空间范围下，步长减半，样本数量约增加到 8 倍。距离数组约占 `4 * 样本数` 字节，烘焙还有额外工作内存。

例如 87³ = 658503 个样本，float 距离数组约 2.51 MiB。

## 10. DistanceBand 是什么？

`DistanceBand` 是融合输出保留的最大距离幅值，单位为世界厘米：

```cpp
Result = clamp(Distance, -DistanceBand, DistanceBand);
```

例如 Band 为 100 cm，外部距离 500 cm 输出 100，内部距离 -300 cm 输出 -100；零表面不因此改变。

它不是格子尺寸、墙厚、Ray 长度，也不是烘焙范围。

注册时要求：

```text
网格边界实际最小正距离 × 实例最小绝对缩放 >= DistanceBand
```

所以 Padding 不足或建筑缩得太小时会注册失败。不能只根据 Padding 的配置值判断，实际检查的是烘焙边界距离。

## 11. IndexCellSize 和 VoxelSize 有什么区别？会互相影响吗？

| 对比 | `VoxelSize` | `IndexCellSize` |
| --- | --- | --- |
| 用途 | 保存建筑形状的采样分辨率 | 筛选附近建筑的空间哈希分区尺寸 |
| 单位 | 本地厘米，受实例缩放影响 | 世界厘米 |
| 保存内容 | 格点距离 | 候选建筑注册源 ID |
| 是否影响形状精度 | 会 | 正确索引下不会 |
| 调小的代价 | 更多距离数据和烘焙工作 | 更多索引格子和注册/移除工作 |
| 调大的代价 | 丢失细节 | 单次查询可能遇到更多候选 |

二者不需要相等，也不要求整数倍。例如建筑用 10 cm 采样，空间索引用 10000 cm 分区是允许的。

间接关系是：空间索引覆盖包含 Padding 的 SDF 世界包围盒；Padding、缩放、旋转或网格离散范围改变，可能改变覆盖格子数量。

## 12. SweepingMeshSDF 三种 ComputeMode 有什么区别？

首先区分“内外符号正确”和“距离幅值已有效计算”。全网格有符号，不代表全网格都有可用的真实距离大小。

| 模式 | 距离计算范围 | 特点 |
| --- | --- | --- |
| `FullGrid` | 表面附近直接计算，再通过 Fast Sweeping 补全远处 | 全范围可采样；远处不承诺逐点最近三角形距离绝对精确 |
| `NarrowBandOnly` | 主要计算三角形包围盒附近的窄带 | 带外幅值可能是初始化占位值，不能当作有效度量距离 |
| `NarrowBand_SpatialFloodFill` | 借助 AABB 空间树，从表面附近扩展指定物理距离带 | 需要 Spatial 和有效的 NarrowBandMaxDistance，带外仍不补全真实距离 |

补充说明：

- `ExactBandWidth` 按格数控制普通窄带计算范围；基于三角形包围盒，不是严格均匀的等距带。大而斜的三角形可能导致额外计算。
- `NarrowBandMaxDistance` 用于 SpatialFloodFill，单位与输入几何坐标相同；扩展边缘可能存在额外计算的一圈格点，不是硬裁剪。
- 这些模式仍使用完整稠密网格存储，窄带并不自动变成稀疏内存。
- 全网格符号计算以 `bComputeSigns=true` 为前提。
- “不能并行”主要指这里的 Sweeping 阶段，不是整个烘焙都串行；当前引擎实现还将 Sweeping 放在符号计算分支内。

插件使用 `FullGrid`，因为现有查询和边界验证按完整距离场工作。不能只改成窄带枚举就认为兼容；还需设计带外语义、截断和插值邻域保障。

## 13. 为什么预览比原 Mesh 三角形多？为什么曾出现削角和反面？

预览过程是：

```text
原 Mesh → 离散 SDF → Marching Cubes 零等值面
```

这是重建表面，不是简化原始三角形，所以预览面数可能更多。预览三角形是临时可视化数据，不写入烘焙距离数组，也不是当前运行时碰撞几何。

此前两个已修复问题：

1. **格点对齐的立方体被削角**：严格负值分类对零值角点处理不合适。现在提取时使用互补场并规范化极小的零值误差，避免额外削角；没有用整体膨胀补偿。
2. **外面看到内表面**：UE 渲染器的正面绕序与此前采用的数学叉积判断不一致。现在索引绕序和朝外着色法线分别验证。

这两项属于预览提取问题，不要求重新 Bake。一般曲面、斜棱和薄墙仍有采样误差，应减小 VoxelSize 并重新烘焙。

## 14. 如何与星球 SDF 融合？

1. 为每种 StaticMesh 创建并保存烘焙资产。
2. 在建筑上添加 Actor 组件，配置 Mesh 与烘焙资产映射。
3. 在星球或管理 Actor 上添加 Collision 组件。
4. 设置 DistanceBand、IndexCellSize，再注册建筑。
5. 查询时调用：
   - `ComposeSamples`：传入位置和已有基础距离；基础数组为空时只查询建筑。
   - `SampleVoxelVolume`：查询所选 Voxel Volume Layer，再融合建筑。

融合是查询时硬并集：

```cpp
Result(P) = clamp(min(Planet(P), Building1(P), Building2(P), ...), -Band, Band);
```

不会把建筑距离写回原来的星球数据，也不会改变地形渲染。建筑移动、旋转、缩放或 Mesh 改变后，需要显式 `RefreshField`；组件注销会移除注册。

## 15. 调试组件和 Collision 组件要放同一个 Actor 吗？

是，当前调试组件要求它们在同一个 Actor 上，并且该 Actor 上只有一个 Collision 组件。

建筑自己的 Actor 上放 Actor 组件，注册到上述 Collision 组件。

```text
星球/管理 Actor
  SDFieldCollisionComponent
  SDFieldDebugComponent

建筑 Actor
  StaticMeshComponent...
  SDFieldActorComponent
```

## 16. 怎么在真实星球上看融合结果？

在 Debug 组件中选择：

- `TargetBuilding`：确定观察区域的建筑，必须已注册。
- `VolumeLayer`：实际星球使用的 Stack 和最终 Volume 层。
- `SampleSpacing`、`RegionMargin`、`RefreshInterval`：局部采样精度、范围和刷新间隔。

PIE 中默认定时刷新：

- 绿色线框：融合场零等值面。
- 黄色盒子：局部采样范围。
- 区域边缘允许截断，不强行封口。

TargetBuilding 只决定观察范围，不会排除区域内其他已注册建筑。调试工具不自动注册或刷新建筑贡献。

可视化同步采样和提取，有样本及面数预算；Shipping 和 Dedicated Server 不绘制。客户端查看时需要本地注册数据，字段不会自动网络复制。

## 17. 建筑 Mesh 怎么加入空间哈希？

当前登记的是建筑注册源 ID，不是三角形，也不是把 SDF 数组复制到每个桶：

1. 收集建筑的普通 StaticMeshComponent。
2. 为每个 Mesh 实例记录共享网格引用和组件世界变换。
3. 将包含 Padding 的本地 SDF 包围盒变换为世界 AABB。
4. 计算覆盖的最小、最大格坐标：

   ```cpp
   Cell = floor(WorldPosition / IndexCellSize);
   ```

5. 遍历覆盖格子，将该建筑源 ID 加入每个桶。

数据关系：

```text
格子坐标 → 建筑源 ID 列表
建筑源 ID → Mesh 实例列表（网格引用、变换、世界包围盒）
```

同一建筑的多个 Mesh 覆盖同一格时，建筑 ID 只登记一次。查询到一个建筑后，当前仍遍历该源全部 Mesh 实例，再做包围盒筛选。

每个注册源最多覆盖 65536 个格子；超过会明确失败。刷新先准备、验证新数据，成功后在写锁内替换旧登记；失败保留旧数据。

## 18. 建筑 SDF 具体怎么采样？

运行时不再计算点到原始三角形的距离：

1. 根据查询点所在哈希格查候选建筑。
2. 检查 Mesh 实例世界包围盒。
3. 用实例逆变换将世界点转为本地点。
4. 计算网格坐标：

   ```cpp
   P = (LocalPosition - Origin) / Spacing;
   ```

5. 找到点所在 Cell，读取周围 8 个格点的距离，三线性插值。
6. 将本地距离乘以实例最小绝对缩放，再与基础场和其他建筑取最小值。

例如 P=(10.2, 5.6, 3.4)，读取 X=10/11、Y=5/6、Z=3/4 组合成的 8 个角点，以 (0.2, 0.6, 0.4) 为插值权重。

等比缩放可以按比例换算距离；非等比缩放下当前数值不是严格世界距离。网格外不外推，此实例不贡献实体。

详见 [FSDFieldGrid::Sample 与 Compose](Source/Private/SDFieldCollisionField.cpp)。

## 19. 查询和融合有没有 Cell 参与？

需要区分三种完全不同的格子：

| 类型 | 当前用途 |
| --- | --- |
| 建筑 SDF 的采样 Cell | 取 8 个角点做三线性插值 |
| 空间哈希索引 Cell | 筛选候选建筑，不保存距离形状 |
| fieldRay/Sweep 的物理 Cell | 供求交算法使用的三线性场及加速结构，尚未接入 |

`SampleVoxelVolume` 返回一批距离值，不返回外部 Cast 所需的 Chunk/Cell，也不会自动创建它们。Voxel 内部可以有自己的分块实现，不能将其与外部物理 Cell 等同。

## 20. 各部分时间复杂度和运行时成本如何？

设 N 为查询点数，V 为一个烘焙网格的样本数，K_i 为第 i 个点桶内候选建筑源所包含的 Mesh 实例总数。

| 操作 | 成本 |
| --- | --- |
| 已驻留建筑网格的单点采样 | O(1)，读取 8 个值并插值 |
| 同一网格 N 点采样 | O(N) |
| 网格加载/完整验证 | O(V)，距离数组约 4V 字节 |
| 建筑批量筛选和融合 | 在哈希平均常数访问假设下，约 O(N + ΣK_i) |
| 完整星球与建筑查询 | Tplanet(N) + O(N + ΣK_i) |

K_i 包括后来被包围盒拒绝的实例。候选退化时，建筑部分可能接近 O(NB)，B 为全部 Mesh 实例数。

星球查询不能简单称为 O(1)，其成本与图、层、相关 Stamp、空间查找、批处理和缓存有关。

注册主要与实例数及覆盖的索引格子数有关，而非原始三角形数；重复使用烘焙资产不复制整个距离数组。

**结论：单次建筑采样很轻，但完整碰撞不等于零成本。** Cast 会访问多个 Cell，未来还会有物理网格局部更新成本，需要实际测量候选数量、查询频率和局部构建耗时。这里不把调试重建计入正式运行时成本。

## 21. 后续怎么接入 fieldRay / fieldSweep？

现有外部算法接受准备好的 Chunks，而不是通用距离采样回调，因此需要增加物理网格适配与缓存：

```text
确定局部物理 Chunk
  → 生成全部角点世界坐标
  → 批量 SampleVoxelVolume
  → 写入融合距离数组
  → 构建表面/实心 Cell 索引和 surfaceBounds
  → 更新 revision 等缓存信息
  → 发布只读快照
  → fieldRay / fieldSweep
```

每轴 C 个 Cell 通常需要 (C+1)³ 个角点。无需提取碰撞三角形或重建三角形 BVH，但 Cell 加速索引仍必须正确构建。

### 局部失效

| 变化 | 需要更新的区域 |
| --- | --- |
| 新增建筑 | 新 SDF 世界包围盒涉及的物理 Chunk |
| 移动建筑 | 旧、新包围盒涉及的物理 Chunk |
| 删除建筑 | 旧包围盒涉及的物理 Chunk |
| 修改地形 | 相应地形区域 |

共享角点涉及的相邻 Chunk 也要保持一致。删除或移动不能只在旧值上继续取 min，否则旧实体不会消失；应从基础场和当前剩余建筑重新合成受影响区域。基础星球采样可以单独缓存。

### 单位与线程

- 外部实现使用米，UE 使用厘米；位置、Spacing、距离和 Shape 尺寸全部乘 0.01，命中位置返回时再乘 100。
- 大世界应明确局部物理原点及其转换。
- 当前在游戏线程批量采样，再由工作线程处理普通数据并构建索引；完成后发布只读快照，避免查询半更新数据。
- 缺失或过期 Chunk 的处理策略需要在接入时明确，不能静默视为空气。

### 结果语义

外部 Hit 区分 Miss、Contact、Unresolved，并包含 fraction、position、normal 和 initial。

Unresolved 不能当作未命中；初始重叠语义要明确。原始 Hit 不携带建筑 Actor 身份，若需要命中对象，需要额外来源查询或归属设计。

自定义查询不会自动替换 Chaos；业务查询切换和原碰撞关闭应分阶段进行。

### 精度与验证

角点先取并集再插值，不等价于任意点分别采样各源后取并集。物理网格过粗会丢失薄墙，即使建筑 Bake 很细也无法避免。

建议顺序：固定局部 Chunk 的 Ray → Sphere/Capsule/Box Sweep → 局部缓存失效 → 业务路由。验证薄墙、接缝、重叠建筑、初始重叠、缩放和移动/删除后的旧区域清理。

## 22. 要把 VoxelWorld-Dev 全部改成 UE，还是直接使用？

建议提取最小碰撞核心放入插件，而不是链接整个外部工程，也不是把全部标准 C++ 重写为 UE 风格。

```text
SDFieldPhysics
  独立 C++ 碰撞核心
    fieldRay / fieldSweep
    求根、三线性运算、Shape、Hit
    必需的 Chunk/Cell 和遍历

  UE 适配层
    融合采样、物理 Chunk 缓存和局部更新
    FVector、单位及结果转换
    UObject 生命周期和线程协调
```

- 已验证的求交数学尽量保留。
- std::vector、std::array、std::map 等可以在 UE 模块使用，不必为了形式统一全部替换。
- 内部 Vec、Box 等可保留，只在边界转换。
- 不引入原来的星球生成、渲染和演示程序。
- 仅接 Ray/Sweep 不需要引入 Bullet 刚体部分，但需要从当前混合实现中剥离对应依赖。
- 两个 Cast 函数不能孤立复制，要沿依赖提取辅助算法、数据访问及遍历的最小闭包。
- 不依赖开发机上的外部工程绝对路径；提取前确认源代码及依赖的使用许可。

这是一项后续实施建议，当前尚未完成移植。
