# UE_LOD · NIBS 批量 LOD 工具（T-06）

NIBS（UE 5.4）的编辑器侧批量 LOD 插件 `NibsLODBatch`。在内容浏览器或关卡中一次选中多个静态模型，统一生成 LOD、设置各级减面比例与 LOD Group，并输出扫描与执行 CSV。

## 功能

- 两种读取入口：内容浏览器选中（含文件夹递归）或关卡中选中 Actor 的 StaticMeshComponent。
- 列表展示：资产路径、当前 LOD 数、各级屏幕尺寸、各级三角形数、贴图流送风险（只读）、材质槽数、可处理状态。
- 批量设置：LOD 数 1–8、LOD1/2/3 的 `PercentTriangles`（LOD4 起固定 10%）、LOD Group。
- 预设：小道具 2 级 50%、普通 3 级 50/20、硬表面 3 级 60/30、主角 4 级 60/30/15。
- 可选执行后保存资产；不勾选时只改内存中的资产并标脏，由编辑器统一保存。
- 已有自定义 LOD、Nanite 开启的模型自动跳过，避免覆盖美术手工 LOD 或做无效生成。
- 贴图侧只读审计：列出 `NeverStream` / 无 mip / 非 2 的幂 / VirtualTexture 数量，不改贴图。
- 整批执行放在一个事务里，可用编辑器 Undo 整批撤销。
- 执行后若改动的网格在当前关卡，自动执行 Build Texture Streaming，避免纹理流送数据与新 LOD 错位。

## 使用

菜单 **Tools > NIBS > NIBS 批量 LOD（T-06）**，或 Window 菜单打开「NIBS 批量 LOD」标签页。

1. 点「读取内容浏览器选中」或「读取关卡选中物体」。
2. 在列表中确认资产；已有自定义 LOD 的行显示「跳过」。
3. 设置 LOD 数、各级百分比、LOD Group（常用：`Props` / `SmallProp` / `Foliage` / `Architecture`），或直接点预设。
4. 勾选目标行，点「执行勾选」。可选「执行后保存资产」。

默认值：LOD 数 3，LOD1/2/3 为 50 / 20 / 10%，LOD Group 为 `Props`。

## 处理规则

| 条件 | 结果 |
|---|---|
| 不是 StaticMesh | 不进入列表 |
| 已有自定义 LOD（LOD1 以上存在有效 MeshDescription） | 跳过，不覆盖 |
| Nanite 开启 | 跳过（LOD 不参与 Nanite 渲染） |
| LOD 数不在 1–8 | 跳过 |
| 资产已卸载 / 没有源模型 | 跳过 |
| LOD Group 不在引擎可选组内 | 不修改 LOD Group，其余照常 |

写入内容：`SetNumSourceModels` 设置级数，逐级写入 `ReductionSettings.PercentTriangles` 与 `BaseLODModel=0`，开启 `bAutoComputeLODScreenSize`，最后 `PostEditChange` + `MarkPackageDirty`。整批执行包在一个事务里，可用编辑器 Undo 整批撤销；不提供按 CSV 日志的批次回退，需要长期还原时依赖源码管理。

## 与纹理流送对齐

网格 LOD 的屏幕尺寸和各级 UV 密度会参与组件的纹理流送数据（`BuildTextureStreamingDataImpl`）。只改 LOD 不重建流送，贴图 mip 会与新 LOD 错位，表现为远处糊或显存异常。

- 执行后，如果改动的网格被当前关卡引用，工具自动执行 Build > Build Texture Streaming，并提示保存关卡。
- 改动的网格不在当前关卡时，状态栏会提示打开其所在关卡后手动执行 Build Texture Streaming。
- 工具不写任何贴图属性；贴图侧的 `NeverStream` / mip / 2 的幂 / 压缩修复仍由 T-03「NIBS 纹理流送」面板负责，两个工具互不覆盖。

## 与光照构建的关系

LOD 变更（尤其修改 LOD Group 或 LOD0）可能使静态光照的烘焙结果失效。若关卡使用烘焙光照（Allow Static Lighting），执行批量 LOD 后建议检查并按需执行 Build > Build Lighting Only；使用 Lumen 或全动态光照时无需此步。

不重建不会删除已有光照贴图，但可能出现光照过期或接缝，最终打包前建议重建。修改 LOD Group 时，引擎会同时应用该组的默认 LightMapResolution，可能加剧光照过期；只想保留原光照时，保持 LOD Group 不变（工具在组未变化时会跳过设置）。只增加或修改 LOD1+、LOD0 与 LightMapResolution 不变时，烘焙光照通常仍然有效，可以先跳过。

## 产物

输出目录：`Saved/NibsLODBatch/`。

| 文件 | 产生时机 | 主要字段 |
|---|---|---|
| `lod_scan_<时间戳>.csv` | 每次读取后 | asset、lod_count、tris_lod0…lod7、material_slots、eligible、status |
| `lod_apply_<时间戳>.csv` | 执行后 | asset、old_lod_count、new_lod_count、old_tris_lod0、new_tris_lod0、status |

## 安装

1. 把本目录整体放到项目 `Plugins/NibsLODBatch`。
2. 在 `.uproject` 中启用 `NibsLODBatch` 插件（默认 `EnabledByDefault=true`）。
3. 重新生成工程并编译；Editor 模块，仅在编辑器内可用。

## 已知限制

- 只处理 `UStaticMesh`，不处理 SkeletalMesh 或世界分区 Actor 的特殊情况；Nanite 网格跳过。
- 不覆盖已有自定义 LOD；如需重做，请先在静态网格编辑器中清除 LOD。
- 自动 LOD 按几何误差减面，`PercentTriangles` 是目标比例而非精确结果。
- 无预览与按日志的批量回退，执行前请确认选中范围并保证资产已纳入源码管理。
- 用编辑器 Ctrl+Z 撤销 LOD 修改后不会自动重建流送；撤销后需要手动执行 Build > Build Texture Streaming。
- 纹理流送重建只覆盖当前关卡；同一网格被其他关卡引用时，需要分别在那些关卡执行 Build Texture Streaming。
