# SDFieldPhysics CPU 查询原型

`FSDFieldScene` 是独立的 C++ SDF 场景，不生成三角网格。将 `SDFieldPhysics` 加入调用模块的依赖后包含 `SDFieldScene.h`。坐标和距离使用 Unreal 世界单位。

## 在关卡中查看

编译插件并重启编辑器，在“放置 Actor”中搜索 `SDFieldDebugActor`（也可能显示为 `SDField Debug Actor`），拖入关卡。默认会显示一个青色胶囊体表面点云及灰色采样范围框，不需要运行游戏。选择 Actor 后，在细节面板的 `SDF` 分类中编辑有序 `Edits`、`Preview Extent` 和 `Resolution`；图元变换相对于 Actor，Actor 自身的变换会移动、旋转或缩放整个预览。可增加图元并改变 Operation 查看组合结果。运行时通过 C++ 修改这些属性后调用 `RebuildPreview()`。

点云是对实际组合距离场在有限范围内采样得到的调试近似，不是实体表面或碰撞体；范围外或小于网格尺度的细节可能不可见。提高 Resolution（2–64）可以增加细节，但重建和绘制成本也会增加。无效参数会清空点云并在输出日志中报告错误。

```cpp
FSDFieldScene Scene;
FSDFieldEdit Sphere;
Sphere.Dimensions = FVector(100.0);
if (Scene.AddEdit(Sphere))
{
    double Distance;
    if (Scene.Evaluate(FVector(150, 0, 0), Distance))
    {
        // Distance is 50 world units.
    }
}
```

- 按添加顺序应用球体、盒体和胶囊体的并集、交集和差集。球体使用 `Dimensions.X` 作为局部半径，盒体使用 `Dimensions` 作为局部半尺寸；胶囊体沿局部 Z 轴，`Dimensions.X` 为半径，`Dimensions.Z` 为包含半球端部的总半高，必须不小于半径，`Dimensions.Y` 不使用。半高等于半径时胶囊体退化为球体。变换包含平移、旋转及非零缩放。首次并集之前的交集和差集作用于空场景，因此被忽略。
- `Evaluate` 返回组合距离；非均匀缩放时使用最小绝对缩放，结果是保守距离估计，不保证真实欧氏距离。`EvaluateNormal` 使用中心差分，梯度无法确定时返回 false。修改或查询失败均返回 false，不修改输出值。
- `Raycast` 使用未缓存的场景进行球面追踪，方向会归一化。起点在内部或容差范围内时返回距离为零的命中，但法线无法确定、超过步数限制或无命中时返回 false。差分法线和容差需要按场景尺度选择。
- `EvaluateCached` 是可选的近表面**近似**查询：CPU 按需采样 4×4×4 单元的 brick，仅保留网格顶点有正负值的 brick，在同样有正负值的单元中三线性插值。其他位置回退到 `Evaluate`。有限采样可能漏掉小于网格尺度的表面；插值不保证保守距离，不应用于球面追踪或需要精确距离的碰撞。`ConfigureCache` 设置单元尺寸和 brick 上限；满时清空缓存。对于末尾并集的添加、更新和删除，缓存会保留可证明不受影响的 brick；其他编辑变更仍清空全部缓存。调用者必须对场景及缓存访问进行线程同步。

此版本不包含 BVH、通用的局部增量失效、Clipmap/LOD、GPU 纹理或渲染、Chaos 碰撞/刚体响应。特别是有序 CSG 的距离影响不一定局限于图元包围盒，不能简单地只按包围盒失效而保持查询结果正确。
