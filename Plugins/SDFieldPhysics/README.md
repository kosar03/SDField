# SDFieldPhysics

基于有序 SDF 编辑列表的 Unreal 5.6 运行时原型。坐标和距离使用 Unreal 单位（cm）。球体、盒体、胶囊体支持按顺序进行并集、交集和差集；第一个并集之前的交集和差集作用于空场景。

## 在编辑器中使用

编译并重启编辑器，在“放置 Actor”中搜索 `SDField Debug Actor` 并拖入关卡。默认显示胶囊体的 GPU SDF 表面，不需要运行游戏；在细节面板的 `SDF` 分类中编辑 `Edits`。图元的 `Transform` 相对于 Actor。

- 球体：`Dimensions.X` 为半径。
- 盒体：`Dimensions.X/Y/Z` 为局部半尺寸。
- 胶囊体：沿局部 Z 轴，`Dimensions.X` 为半径、`Dimensions.Z` 为包含半球端部的半高；半高必须不小于半径。`Dimensions.Y` 不使用。
- `SDF|Rendering` 控制渲染、颜色、体素大小、Clipmap 层数、每轴 brick 数、GPU brick 容量和每帧更新预算。调小 `Cell Size` 可增加细节，也会增加计算与显存成本。
- 鼠标悬停在细节面板的 SDF 参数上，可以查看对应的中文作用说明和单位。
- 默认的灰框仅是点云调试采样范围，不是 GPU 渲染边界。需要旧的点云时启用 `Show Debug Points`；它会增加 CPU 和绘制成本。
- `SDF|Debug` 中启用 `Show BVH` 显示包围盒。启用 `Show BVHRay` 后，红线是 Actor 局部空间射线，青色框为遍历到的 BVH 节点，黄色叶子框表示射线实际命中了该图元。图元命中不代表最终 CSG 表面命中。

## 物理

启用 `Generate Collision` 后，游戏运行时在第一个玩家相机附近生成碰撞；默认半径为 5000 cm。`SDF|Physics` 中可配置半径、碰撞体素大小、每块单元数、块数量和后台任务预算。碰撞网格仅供 Chaos 使用，不用于渲染。

要查看动态物理效果，可以添加一个静态盒体作为地面，再添加位于其上方的球体并勾选该 Edit 的 `Simulate Physics`，然后运行游戏。`Mass In Kg` 可设置质量。动态球体、盒体和胶囊体各自创建独立 Chaos 刚体；非均匀缩放的球体和胶囊体使用碰撞凸体近似，盒体及均匀缩放球体/胶囊体使用引擎图元。动态物体参与视觉 CSG，但**不会并入静态场景碰撞网格**：例如动态差集在视觉上挖出的洞不会同步挖穿静态碰撞。

为避免失去碰撞后穿透，默认 `Wait For Collision Before Simulating` 会在附近碰撞尚未准备好或刚体离开碰撞覆盖范围时暂停其模拟；关闭后，覆盖范围外的物体可能穿透场景。动态刚体要求 Actor 自身为正的均匀缩放，以避免不可表示的剪切；Edit 自身可使用非零非均匀或负缩放。动态刚体在游戏中独立运动，C++ 或蓝图可通过 `GetDynamicBody(EditIndex)` 获取其碰撞组件。运行时手动更改 `Edits` 或配置后调用 `RebuildPreview()`。

静态场景使用 Unreal `FMarchingCubes` 在工作线程生成分块，再由 `ProceduralMeshComponent` 异步烹饪 Chaos 碰撞。变化区域增量重建，已有碰撞可在新结果完成前继续使用，因此碰撞可能短暂滞后；碰撞和渲染使用各自的体素尺寸，表面也可能有近似误差。块预算或搜索范围不足、无玩家相机、无效参数及烹饪超时会写入输出日志；超出覆盖范围的碰撞不予保证。默认仅跟随第一个玩家，不提供多人或服务端权威同步。

## 缓存和限制

- CPU 与 GPU 使用同一按 Edit 顺序排列的扁平 BVH；距离计算仅在可保序的并集节点上保守剪枝。`FindOverlappingEdits` 是包围盒候选查询，`TraceSpatialRay` 返回遍历节点和图元精确相交结果。
- GPU 按相机维护多级 Clipmap：密集索引指向稀疏分配的 4×4×4 单元 brick，距离在 GPU 上计算并存入 3D 纹理，单次三线性纹理采样获得插值。没有符号变化的 brick 不占用图集槽位。编辑变化和相机滚动只调度相关区域；操作类型变化等无法局部证明安全的情况会整体失效。更新有每帧预算，尚未完成的区域可能暂时不可见；图集耗尽时会在输出日志警告并重试。
- 默认 4 层、每轴 16 个 brick、基础单元 10 cm 的最粗层半径约为 2560 cm；更远区域不显示，可提高层数或每轴 brick 数。每个视图拥有独立缓存，内存随视图和预算增加。
- 表面是有限分辨率的近似，可能漏掉小于体素的细节或在 LOD 边界出现误差；缓存插值不是保守距离，不能用于精确碰撞或 CPU 球面追踪。非均匀缩放的 `Evaluate` 使用最小绝对缩放，返回保守距离估计而非精确欧氏距离。CPU 场景及缓存访问需要调用方同步。
- 渲染是无三角网格的简易单色光照，在不透明场景深度上测试并写入深度。它尚未接入 Unreal 材质、阴影、Lumen、运动矢量或完整透明物体排序，也不支持 Scene Capture/反射捕获；使用了 UE 5.6 Renderer 内部接口。当前在 Windows DX12/SM6 验证，其他渲染路径及独立打包/Shipping 尚未验证。
- Clipmap 限制的是驻留缓存，不是无限世界存储：所有 Edit 仍保存在内存中，并会上传到 GPU。超大数量、多个视口及复杂场景尚无性能保证。

## C++ 查询

在调用模块中依赖 `SDFieldPhysics` 并包含 `SDFieldScene.h`：

```cpp
FSDFieldScene Scene;
FSDFieldEdit Sphere;
Sphere.Dimensions = FVector(100.0);
if (Scene.AddEdit(Sphere))
{
    double Distance;
    if (Scene.Evaluate(FVector(150, 0, 0), Distance))
    {
        // Distance is 50 cm.
    }
}
```

`EvaluateNormal` 使用中心差分；`Raycast` 使用未缓存的场景进行球面追踪。`FSDFieldRayHit` 继承 `FHitResult`，用 `Location`/`ImpactPoint`、`Normal`/`ImpactNormal`、`Distance`、`Time`、`TraceStart` 和 `TraceEnd` 表示射线命中，成功时 `bBlockingHit` 为 true。原有的 `Position` 字段请改用 `Location` 或 `ImpactPoint`。位置、方向和距离均使用传入场景的坐标系：如果场景来自 Actor 的 `Edits`，它们是 Actor 局部空间数据，并非自动转换到世界空间。起点在内部时 `bStartPenetrating` 为 true，但不计算穿透深度（`PenetrationDepth` 为 0）；场景没有对应的碰撞对象、材质或三角面，因此 Actor、Component、物理材质为空，`FaceIndex` 和 `Item` 为 `INDEX_NONE`。`Distance` 与 Unreal 一样使用 float，超出其表示范围时查询失败。

查询或修改失败返回 false，输出参数保持不变。`EvaluateCached` 是独立的 CPU 近表面近似缓存，不参与 GPU 渲染。

## 验证与性能

已验证 Development 和 DebugGame Editor 编译、CPU 场景测试、GPU 数值与视口遮挡测试，以及 Chaos 静态/动态碰撞和连续更新测试。

在 RTX 3060、UE 5.6.1 Development、空白 Entry 地图离屏测试中，以 1920×1080、关闭垂直同步/抗锯齿/自动曝光，50 个可见球体、每帧移动一个静态 Edit、50 m 碰撞半径，测得动态阶段平均约 **211 FPS**（4.74 ms，P95 6.07 ms，GPU 平均 3.31 ms）。测试末尾仍有碰撞块在更新；这不是对复杂游戏场景、DebugGame 或所有硬件的帧率保证。
