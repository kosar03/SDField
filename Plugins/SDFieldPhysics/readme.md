# SDFieldPhysics

可复用的 CPU 碰撞距离场插件：在编辑器中将 StaticMesh 烘焙为 SDF，运行时共享烘焙数据，通过独立碰撞场将建筑与给定的距离场取并集。

插件不引用游戏项目模块，不自动修改建筑或星球的业务代码。当前不接管 Chaos，不创建 Voxel Stamp，也不触发星球重网格或碰撞网格重建。**尚未接入 RayCast / ShapeCast 和刚体解算；仅安装组件不会降低原有物理系统的开销。**

历史问题与回答按主题整理在 [星球与建筑 SDF 问答](SDF_FAQ.md)，包含参数、空间哈希、采样、复杂度及后续 Cast 接入方案。

## 依赖与安装

- Unreal Engine 5.6，C++20。
- Voxel 插件：需要提供 `VoxelStackLayer.h` 和 `VoxelLayersBlueprintLibrary.h` 接口，用于可选调用的 `SampleVoxelVolume`。目前模块直接依赖 Voxel，因此即使只调用通用融合接口，也必须安装此插件。
- 既有模块依赖还包括引擎的 GeometryCore、ProceduralMeshComponent、RenderCore、Renderer、RHI、Projects。
- MeshConversion、MeshDescription 仅在 Editor 构建中依赖；Dedicated Server 不编译网格烘焙代码，不需要读取 MeshDescription 或 GPU 距离场。
- 预览视口的 UnrealEd、Slate、SlateCore、AdvancedPreviewScene、InputCore 依赖及实现同样只用于 Editor。
- Editor 中的真实 Voxel 体积层集成测试还直接依赖 VoxelCore；运行时调试绘制不依赖 UnrealEd 或 Slate。

如果使用仅提供预编译二进制的 Voxel，需同时提供匹配引擎、平台、配置和宿主 Target 的二进制及 `.precompiled` 清单。Editor 可用不代表任意 Server Target 都已有对应清单；遇到 `Missing precompiled manifest for VoxelCore` 时，需要兼容的 Voxel Server 构建产物或完整源码，不能仅修改本插件的依赖声明解决。

将整个 `SDFieldPhysics` 文件夹放入宿主工程的 Plugins 目录，在插件管理器启用并编译。插件描述文件已声明 Voxel 和 ProceduralMeshComponent 插件依赖。

使用这些 C++ 类型的宿主模块只需添加 `SDFieldPhysics` 模块依赖：

```csharp
PrivateDependencyModuleNames.Add("SDFieldPhysics");
```

如果宿主模块的公共头文件暴露插件类型，应改用 `PublicDependencyModuleNames`。插件自身没有对任何游戏项目模块的依赖。

## 主要类型

| 类型 | 作用 |
| --- | --- |
| [USDFieldMeshAsset](Source/Public/SDFieldMeshAsset.h) | 保存单个 StaticMesh 的本地空间 CPU SDF，并提供编辑器烘焙入口 |
| [USDFieldActorComponent](Source/Public/SDFieldActorComponent.h) | 收集 Actor 的 StaticMeshComponent，捕获世界变换并注册到碰撞场 |
| [USDFieldCollisionComponent](Source/Public/SDFieldCollisionComponent.h) | 管理独立碰撞场，提供蓝图批量融合和 Voxel 体积层采样入口 |
| [USDFieldDebugComponent](Source/Public/SDFieldDebugComponent.h) | 在 PIE 中定时显示指定建筑周围的星球与建筑融合 SDF 线框 |
| [FSDFieldGrid / FSDFieldInstance / FSDFieldCollisionField](Source/Public/SDFieldCollisionField.h) | 不访问 UObject 的原生数据、实例及线程安全查询实现 |

## 使用流程

### 1. 编辑器预烘焙

1. 在 Content Browser 创建 Data Asset，选择 `SDFieldMeshAsset` 类型。
2. 设置 `SourceMesh`、`VoxelSize`、`Padding` 和 `MaxSamples`。
3. 点击资产 Details 面板中的 **Bake**，检查日志，然后保存资产。
4. 每种不同的 StaticMesh 准备一份烘焙资产；多个建筑实例引用同一份资产，不复制体素数组。

烘焙采用 LOD0 MeshDescription，应用 LOD0 BuildScale3D，并使用引擎 GeometryCore 的网格 SDF 生成能力。网格需要闭合且法线方向一致；工具会尝试焊接唯一匹配的重合边，但不会替开放网格自动补洞。失败会记录错误并保留上一次成功的烘焙。

源 Mesh 内容、构建设置或烘焙参数改变后应重新烘焙并保存。`IsBakeCurrent` 检查资产引用及烘焙参数，不会自动识别同一 Mesh 资产内部几何内容的修改。

#### 预览烘焙结果

烘焙完成后，在资产 Details 面板点击 **Preview Baked Mesh**，打开独立 3D 预览窗口。

- 默认显示从**已烘焙 SDF** 按原采样步长提取的零等值面，不是原始 StaticMesh；表面使用预览材质，不保留原 Mesh 的 UV 和材质。
- 零值格点按实体边界处理，避免格点对齐的立方体在预览中被额外削角；不通过偏移距离值或放大模型补偿。非对齐棱角、曲面和薄结构仍有离散误差，需要减小 `VoxelSize` 并重新 Bake 来提高采样精度。
- 勾选 **Show source mesh** 切换到原始 Mesh，在相同坐标和视角下对比碰撞形状。
- **Wireframe** 切换线框；**Focus (F)** 或键盘 F 聚焦模型。视口支持编辑器常规相机导航。
- 修改参数并重新 Bake 后，点击 **Refresh baked data** 更新预览。刷新本身不会触发重新烘焙。
- 如果只修改参数而没有 Bake，窗口会提示正在显示上一次烘焙结果。重复点击同一资产的预览按钮会刷新并聚焦已有窗口。

预览组件只存在于临时 Preview Scene，关闭后销毁，不往当前关卡添加 Actor、不创建碰撞，也不将预览三角形写入烘焙资产。预览是采样场的三角形近似，用于检查精度损失、孔洞和薄壁；不代表已接入物理解算。

### 2. 配置组件

- 在建筑 Actor 上添加 **SDFieldActorComponent**，为 `MeshSDFAssets` 配置每种 Mesh 对应的烘焙资产。
- 在星球或独立管理 Actor 上添加 **SDFieldCollisionComponent**。
- 在首次注册前设置碰撞场的 `DistanceBand` 和 `IndexCellSize`。
- 建筑最终放置完成后，调用建筑组件的 `RegisterWithField`，传入目标碰撞场组件。预览阶段不需要注册。

同一个建筑上的多个普通 StaticMeshComponent 会分别使用各自的世界变换。存在未配置烘焙数据的 Mesh、重复资产、无效变换、零缩放或不受支持的组件时，注册失败并明确报错，不会发布一半数据。

建筑移动、旋转、缩放、组件 Mesh 改变或世界原点重定位后，调用 `RefreshField`。移除建筑时可主动调用 `RemoveFromField`；组件注销时也会移除其贡献。无效的刷新保留旧贡献，调用方必须检查返回值并处理失败。

目标碰撞场组件注销、重建或参数改变后，应重新获取碰撞场并注册建筑；不要继续使用旧的原生字段引用。

### 3. 与给定 SDF 融合

通用接口：

```cpp
#include "SDFieldCollisionComponent.h"

bool ComposeCollisionSamples(
    USDFieldCollisionComponent* CollisionField,
    const TArray<FVector>& PositionsCm,
    const TArray<float>& TerrainDistancesCm,
    TArray<float>& OutDistancesCm)
{
    if (!IsValid(CollisionField))
    {
        UE_LOG(LogTemp, Error, TEXT("A valid collision field is required."));
        return false;
    }
    return CollisionField->ComposeSamples(
        PositionsCm, TerrainDistancesCm, OutDistancesCm);
}
```

`BaseDistances` 必须为空或与位置数量一致，并与位置一一对应。为空时仅采样建筑。输出与输入位置保持相同顺序；失败不修改已有输出。

融合语义是硬并集：

```text
Result(P) = clamp(min(Base(P), Building1(P), Building2(P), ...), -DistanceBand, DistanceBand)
```

空间哈希只查位置附近的建筑，不遍历整颗星球上的所有 Actor。新增、刷新、移除只更新相关源的索引；不修改基础星球距离场。

对于 Voxel 星球，可以调用 `SampleVoxelVolume`，显式传入最终的 **Volume Layer**、世界坐标位置和 LOD。该入口先批量查询 Voxel 层，再与已注册建筑融合。它不会自动寻找当前星球，也不依赖任何游戏项目的星球类。

### 4. 在星球上查看融合结果（PIE 定时刷新）

这与资产的独立预览窗口不同：这里采样的是**运行世界中的星球 Volume Layer 与当前碰撞场全部已注册建筑的并集**，不是把建筑预览 Mesh 叠在星球上。

1. 在已有 `SDFieldCollisionComponent` 的星球或管理 Actor 上，添加 **SDFieldDebugComponent**。该 Actor 上只能有一个碰撞场组件，以免取错字段。
2. 在调试组件的 **TargetBuilding** 中选择要观察的建筑实例。建筑需要有且仅有一个 `SDFieldActorComponent`，并已成功注册到上述碰撞场。
3. 明确设置 **VolumeLayer** 的 Stack/最终 Volume 层，选择与星球实际使用一致的层。未设置或查询失败会报错，不会偷偷回退成仅建筑预览。
4. 开始 PIE。首次调试 Tick 后生成局部线框，默认每 **1 秒**刷新一次。
5. **绿色线框**是融合 SDF 的零等值面，**黄色盒子**是实际采样范围。建筑与地形相交处的内部表面不会作为并集表面显示；盒子边缘是局部截断，不会封口。

| 参数 | 含义与建议 |
| --- | --- |
| `bEnabled` | 开关自动刷新；关闭后清除自动生成的线框 |
| `SampleSpacing` | 调试采样步长，世界厘米，默认 25；应足够小以保留建筑细节，不会改变烘焙数据 |
| `RegionMargin` | 在建筑当前 Mesh 世界包围盒每侧额外观察多少厘米，默认 100；与烘焙 Padding 无关 |
| `RefreshInterval` | 自动刷新间隔，秒，默认 1，最小 0.1；不要误设成每帧重建 |
| `MaxSamples` | 单次样本预算，默认 262144，硬上限 1048576；超预算明确报错，不自动降低精度 |
| `VoxelLOD` | 传给星球 Voxel 查询的 LOD，默认 0，不是建筑烘焙分辨率 |
| `bDrawOnTop` | 默认开启，穿透原场景显示线框，方便看接缝；关闭后按场景深度遮挡 |
| `SurfaceColor` | 融合表面线框颜色，默认绿色；不区分表面来自哪一个源 |
| `Status` | PIE 中查看最近一次采样尺寸、三角形数或错误原因 |

运行时也可通过蓝图调用 `RefreshDebugPreview` 手动刷新，或调用 `ClearDebugPreview` 清除并关闭自动刷新。关闭自动刷新时，手动生成的线框会保留到下次刷新或清除。

注意事项：

- **调试工具不替你注册建筑或调用 RefreshField。** 建筑移动、缩放、更换 Mesh 或重新 Bake 后，业务侧仍需更新注册；这里只定时读取当前注册状态，并跟随目标建筑的当前包围盒。
- 区域内其他已注册建筑也会参与并集；TargetBuilding 只用于确定观察范围，不是排除其他源的过滤器。
- 可视化使用本组件独占的临时线批组件，不创建物理碰撞或碰撞三角网格，不触发地形重网格，也不清除其他工具的调试线。停止 PIE 或注销调试组件时释放。
- 采样和表面提取同步运行在游戏线程，会增加调试开销；原始三角形超过 100000 个时拒绝绘制。卡顿或超预算时先增大 `SampleSpacing`、减少 `RegionMargin`，再考虑降低刷新频率。
- 失败会移除旧线框并填写 `Status`，相同调试错误只记录一次；Voxel 返回非有限距离时，碰撞组件日志会记录具体样本坐标，不用空气值掩盖错误。
- Shipping 和 Dedicated Server 不绘制。在 PIE 客户端查看时，该客户端也必须具备对应的建筑注册数据；字段本身不会从服务器自动复制到客户端。

## 数据与精度约定

- 坐标和距离单位均为 **UE 厘米**；内部为负，外部为正，零为表面。
- 烘焙格点位于 `Origin + (X, Y, Z) * Spacing`，不是 Cell 中心。
- 距离以 `float` 保存，线性索引为 `X + Size.X * (Y + Size.Y * Z)`，采样采用三线性插值。
- 世界变换使用 `FTransform`，每个实例共享不可变网格数据。
- 网格外不外推、不把坐标夹到网格边缘；此源在网格外不贡献实体。
- 每个源的实际最小边界距离乘以实例最小绝对缩放，必须不小于碰撞场的 `DistanceBand`。否则注册失败；增加烘焙 Padding、减少 DistanceBand 或调整缩放后重试。
- 非均匀缩放保留采样零等值面，但距离大小按最小绝对缩放换算，**不是精确的世界空间 SDF**。
- 薄墙、狭缝和小物件可能被采样分辨率丢失。应根据最薄碰撞结构选取 VoxelSize 和目标采样网格分辨率。

烘焙网格通过资产自定义序列化保留在 Cook / Server 数据中，不依赖渲染 Mesh Distance Field，也不要求运行时开启 StaticMesh 的 CPU 几何访问。需要确保烘焙资产被硬引用或纳入 Cook；仅有磁盘上未被引用的资产，不保证被打包。

`MaxSamples` 限制单次烘焙的样本数；距离数组约占 `4 * 样本数` 字节，烘焙过程还需要额外工作内存。空间哈希每个注册源最多覆盖 65536 个索引 Cell；跨度过大时应增大 IndexCellSize 或拆分建筑。过大的 IndexCellSize 则会增加每次查询的候选数量。

## 线程与生命周期

- 组件、资产和 Voxel 蓝图适配器 API 在游戏线程调用。
- 在游戏线程通过 `GetField()` 获取 `TSharedPtr<FSDFieldCollisionField, ESPMode::ThreadSafe>` 后，可在工作线程调用原生 `Compose`，不访问 UObject。
- 单次批量查询持有读锁；源替换、移除持有写锁。一次查询不会看到半更新的源。
- 多次查询之间可能发生建筑变化；当前没有冻结整个场的版本快照接口。需要多批次同版本数据的调用方，应在外层协调更新与查询。
- 查询不是实时刚体接触解算器，也不是可直接用于 sphere tracing 的严格保守步长。

## 接入已有 fieldRay / fieldSweep

当前组件提供的是距离采样和并集，不包含外部 Cast 实现。

如果 Cast 接口操作的是三线性 Chunk / Cell：

1. 在目标网格的角点位置采样基础场和建筑并集。
2. 按 Cast 使用的数据结构写入角点距离。
3. 更新受影响 Chunk 的表面/实体 Cell 标记、表面包围盒和缓存版本。
4. 迁移物理查询后，再由业务层决定哪些原有 Mesh 碰撞可以关闭。

角点先取并集再插值，与 Cell 内逐点对各源取并集不完全等价，应验证薄墙、重叠建筑和接缝。若外部实现使用米，需要同时转换位置和距离，不能只转换坐标。这里没有自动替换引擎 BVH Cast，也没有关闭原始建筑碰撞。

## 构建与测试

首次集成时，先正常构建宿主 Editor Target，生成插件加载所需的 `.modules` 清单。之后可只增量编译此模块，不需要修改宿主业务代码：

```powershell
& "$EngineRoot\Engine\Build\BatchFiles\Build.bat" HostEditor Win64 Development `
    "-Project=$HostProject" -Module=SDFieldPhysics -NoHotReloadFromIDE
```

将 `HostEditor` 替换为宿主的 Editor Target；`$EngineRoot` 为引擎根目录，`$HostProject` 为完整 `.uproject` 路径。Dedicated Server 使用宿主 Server Target 验证 Runtime 部分，烘焙入口仅在 Editor 中存在。

自动化测试位于 [SDFieldCollisionTests.cpp](Source/Private/Tests/SDFieldCollisionTests.cpp)，测试前需要已编译带有此插件的 Editor：

```powershell
& "$EngineRoot\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "$HostProject" `
    /Engine/Maps/Entry -unattended -nop4 -NullRHI -nosound -nosplash `
    "-ExecCmds=Automation RunTests SDFieldPhysics.CollisionSDF" `
    "-TestExit=Automation Test Queue Empty"
```

测试覆盖网格采样和边界、并集及实例变换、注册/刷新/移除、无效输入，以及真实 StaticMesh 烘焙、CPU 数据序列化和 Actor 组件注册流程。测试使用引擎基础 Cube 资产，不引用游戏项目资产或类型。

预览专项测试使用 `Automation RunTests SDFieldPhysics.Preview`，检查零等值面位置、与引擎源 Mesh 渲染索引一致的正面绕序、朝外的着色法线、格点对齐立方体的表面和体积，以及临时视口中的烘焙几何、原 Mesh 对比组件和无碰撞配置。

运行世界调试测试使用 `Automation RunTests SDFieldPhysics.Debug`，检查开放边界的局部地形/建筑并集、采样预算和输出校验，以及真实 Voxel 体积层采样、定时刷新、目标移动、独占线框清理、无碰撞配置与错误后的过期预览移除。
