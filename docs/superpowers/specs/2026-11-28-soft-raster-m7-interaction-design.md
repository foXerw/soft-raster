# M7 设计：交互打磨 + 阶段可视化 + 计时 HUD

**里程碑**：M7（spec `2026-11-21-soft-raster-design.md:324` 定义的"终态可演示版本"）
**日期**：2026-11-28　**分支**：`feat/m7-interaction`（待建）　**依赖**：M6 已落地（HEAD `574b53a`）

---

## 1. 意图与为什么

spec 把 M7 定义为"轨道相机 + 交互打磨 + 阶段可视化（wireframe/normal/overdraw/tile bin 图）+ 阶段计时 HUD"，
验收是"**导入模型、转视角、切视图、看统计**"。

但 M7 的大半在 M5/M6 已经顺带落地了。开工前对代码做了一次盘点，真实缺口比 spec 字面小：

| spec 列的 | 现状（实跑代码核实） | 本里程碑 |
|---|---|---|
| 轨道相机 | `OrbitCamera` 有 `orbit`(yaw/pitch)+`dolly`(滚轮)，自动转台也有（`camera.h:15-47`） | **补 pan** |
| normal 视图 | `ViewMode::Normal` 已做（`view_mode.cpp:10-13`，FS 覆写） | 无 |
| wireframe | `W` 键字段叫 `toggleWireframe`，却被挪用成"显示背面"演示（`main.cpp:403`→`g_showBackfaces`，`main.cpp:64` 注释自己写着"M7 会做成正式的视图选项"） | **补真线框 + 理清 W 键** |
| overdraw | 无 | **补** |
| tile bin 图 | 无，且 tile 分箱本身是 M8 才建的东西 | **推到 M8**（范围裁定 A） |
| 阶段计时 HUD | `msVertex/msClip/msSetup/msRaster/msTotal` 已算出（`stats.h:39-43`，M6.7/D21），但只在 `--bench` 打印（`main.cpp:343`）；实时 HUD 第一行只有 FPS/总 ms/相机（`main.cpp:494-496`） | **补：分阶段耗时上实时 HUD** |

**为什么现在做**：M6 之后渲染管线在功能上已经完整（几何→裁剪→插值→深度→纹理→光照），
但没有一个"看得见的调试面"。M7 把已有的内部状态（分阶段耗时、逐像素写入次数、网格边）暴露到屏幕上，
让产品方能**用眼睛**判断管线在干什么——这也是 M8/M9 性能工作的前提（没有可视化和分阶段计时，
无法判断 tile/SIMD 到底优化了哪一段）。

---

## 2. 目标 / 非目标 / 反目标

**目标**
1. 相机 **pan**：右键拖拽在相机 right/up 平面内平移 `target`，速度随 distance 缩放（远近手感一致）。
2. **真线框**（W1：屏幕空间画线）：`W` 键切换，把每个裁剪后多边形的边用投影后的屏幕顶点画成 1px 线，叠在着色结果之上。
3. **overdraw 视图**：新增第 5 个 `ViewMode`，逐像素统计"通过覆盖判定的片元数（含被深度拒绝的）"，帧末用色阶可视化。
4. **分阶段计时 HUD**：`T` 键切换第 4 行 HUD，显示 `V/C/S/R/Total` 五段 ms。
5. **理清 `W` 键**：`W`=真线框；M2 的"显示背面"穿帮演示挪到 `B`（保留教学价值，不删）。

**非目标**
- tile bin 可视化（依赖 M8 的 tile 分箱，范围裁定 A 明确推后）。
- 线框的抗锯齿 / 可调粗细（保持 1px；W1 的取舍，见 §4）。
- 键盘 pan（只做鼠标右键；键盘留空）。
- M8/M9 的任何性能工作（tile 后端、SIMD）。
- 新的 golden 参考图（本里程碑不改任何既有渲染输出，见反目标）。

**反目标（即使技术上跑通也算失败）**
- **破坏任何既有 golden 的逐字节一致性**：overdraw/wireframe 关闭时，color 与 depth 路径必须与 M6 逐字节相同。这是硬验收（§7）。
- **动 `Varyings` 的 12-float 无填充不变量**：W1 的全部意义就是不碰它（`vertex.h` 的 `static_assert`，05/09 章钉过）。W2 会碰，故否决。
- **引入每像素虚派发**（C5）：overdraw 累加与线框画点都必须是内联的分支/直写，不是虚调用。
- **关闭时仍有成本**：overdraw 关闭时热路径只多一个恒假分支；线框关闭时零额外遍历。
- **假注释**：任何"某键做某事""某缓冲存某值"的注释必须与落地代码一致（本项目已因此扫掉 27+ 处）。

---

## 3. 约束（继承自 spec §5 与既有裁决）

- **C4**：`<windows.h>` 只出现在 `src/app/`；新视图/相机逻辑进 `core`（`src/render/`、`src/scene/`），可被 tests 链接。
- **C5**：光栅内层无虚派发；overdraw 累加、线框画点都走内联路径。
- **C8**：core 输出一律 top-down（第 0 行=顶部）；pan 的屏幕→世界换算、线框的 y 坐标都遵守这条，翻转只在既有 viewport/DIB 点发生。
- **golden 纪律**：参考图只能在产品方肉眼验收后重生成；本里程碑**不重生成任何 golden**，只证明既有 golden 不变。
- **数字纪律**（本轮血泪）：设计/计划里每个数字要么带产生命令，要么标"待验证"；行号引用落地前重核。
- **行数中性**：改既有注释/文档时尽量保持行数，避免 `docs/guide` 的 `file:line` 引用漂移（本会话已因此返工多次）。

---

## 4. 方案（Approaches）

### 4.1 线框怎么画 —— 唯一的产品方决策，已选 W1

- **W1｜屏幕空间画线（选定）**：线框模式下，对每个裁剪后的多边形 `clipped[0..n-1]`，把相邻顶点（含闭合边）
  用投影后的屏幕坐标跑一个整数 DDA/Bresenham 画成 1px 线，写进 color target。
  - 挂点：`render_backend.cpp` 的三角形循环，`rasterOne(clipped[0],clipped[t],clipped[t+1])`（`:152`）之后，
    或对整个 clipped 多边形单独描边一次（避免扇形内部对角线被画出来——**描多边形外轮廓，不是描每个子三角形**）。
  - 代价：1px、无 AA；共享边画两次（调试视图无所谓）。
  - **关键取舍**：不动 `Varyings`，是一条独立的线光栅路径，尊重"屏幕上不出现一个不是我们算出来的像素"。
- **W2｜片元里用重心坐标算到边距离（否决）**：能出可调粗细/AA 线框，但要新增插值重心坐标 ⇒
  **撞碎 `Varyings` 12-float 不变量**，每像素更贵，屏幕空间阈值麻烦。与现有架构对着干，否决。

**线框的两个子决策（builder 可定，此处给默认）**：
- **隐藏线 vs 透视**：默认**深度测试开**（hidden-line，只画可见边，读起来像实体网格）；
  线**只写 color、不写 depth**（避免污染后续三角形的深度）。若 builder check 认为透视（see-through）更有用，可改，但要在文档记为偏离。
- **线色**：固定白色（`0xFFFFFF`）叠在着色上；若与亮背景分不清，builder 可换一个高对比色，属 minor。

### 4.2 overdraw 计数语义 —— 已定

统计**通过覆盖判定、进入深度测试之前**的片元数（即 `fragmentsCovered` 的逐像素版，含随后被深度拒绝的）。
理由：这才是"overdraw"的本义（被浪费的光栅化量），且复用现有 `fragmentsCovered` 的语义（`stats.h:24`），
不引入新定义。若只数"写入的"（`fragmentsWritten`），半透明/深度遮挡的浪费就看不见了。

### 4.3 overdraw 怎么进架构 —— 沿 depth 的既有形状

- `RenderTarget` 新增 `OverdrawTarget overdraw;`（`render_target.h:52-54` 旁），一个逐像素计数缓冲
  （`uint8_t`，饱和到 255；或 `uint16_t` 若 builder 认为 255 不够——默认 `uint8_t`，overdraw>255 的场景不现实）。
- 与 depth 一样**每帧清零**（在既有 clear 处一起清）。
- 累加发生在 `rasterOne` 的覆盖判定通过处（`render_backend.cpp` 深度测试之前），**由一个每帧 flag 门控**：
  flag 关时是一个恒假分支（near-zero cost），flag 开时 `++overdraw[y*stride+x]`。
  flag 来自当前 `ViewMode==Overdraw`，经 `planView` 解析后传入 draw（与 FS/sink 选择同一条路）。
- 可视化：`DebugViewSink::View` 加第 4 个枚举 `Overdraw`（`sink.h:30`），`present()` 里把计数映射成色阶
  （0=黑，低=冷色，高=暖色；具体 ramp 由 builder 定，属 minor）。
- `ViewMode` 加 `Overdraw`（`view_mode.h`），`planView` 路由 `Overdraw → {defaultFS 透传, View::Overdraw, "OVERDRW"}`
  （`view_mode.cpp:10-22` 加一行；名字用 ASCII ≤8 字符，位图字体只有 ASCII 字形）。
- `main.cpp:407` 的视图循环 `% 4` → `% 5`。

### 4.4 相机 pan —— 沿 orbit/dolly 的既有形状

- `OrbitCamera` 加 `pan(float dxPixels, float dyPixels)`（`camera.h`，与 `orbit`/`dolly` 并列）。
- 平移方向 = 相机的 right/up 平面（由 yaw/pitch 导出，与 `eye()` 同源），位移量 ∝ `distance`
  （远时同样的像素拖拽对应更大的世界位移，手感一致）。符号约定要**实跑验证**：
  "抓住表面"——光标下的点应跟着光标走（与 `orbit` 注释 `camera.h:20-26` 同一套推理，但 pan 的两轴符号需各自验证）。
- 触发：`main.cpp:480-487` 现在有 `dragging = input.leftPressed; if(dragging) orbit(dx,dy); if(wheel) dolly(wheel)`。
  加 `if (input.rightPressed) camera.pan(dx, dy);`（`rightPressed` 已在 `input.h:48`，当前空闲）。
  左键 orbit / 右键 pan / 滚轮 dolly，三者互不干扰。

### 4.5 计时 HUD —— 沿 shadeHudLine 的纯函数范式

- 新增纯函数 `timingHudLine(const FrameStats&) -> std::string`（`scene.h/.cpp`，与 `shadeHudLine` 并列，
  `scene.h:144`/`scene.cpp:204`），**可单测**（给定 FrameStats 断言输出串）。main.cpp 只负责画。
- 格式（默认，builder 可微调对齐）：`V %.3f  C %.3f  S %.3f  R %.3f  T %.3f ms`，读 `stats.msVertex/msClip/msSetup/msRaster/msTotal`。
- 第 4 行 Y 偏移：`line4Y = line3Y + kGlyphHeightPx + 4`（`main.cpp:225/244` 的既有递进，`kGlyphHeightPx=8`，
  `overlay_font.h:21`）⇒ `4 → 24 → 36 → 48`。
- `T` 键切换 `g_showTiming`（默认**关**，免得糊屏）；关时不画第 4 行、`timingHudLine` 不被调用。

### 4.6 键位重映射 —— W 归还线框，背面演示挪 B

- `input.h`：`toggleWireframe` 保留（现在真的触发线框），**新增** `toggleBackfaces`。
- `win32_window.cpp`：`case 'W'` 仍置 `toggleWireframe`（绑定不变、语义变正）；**新增** `case 'B': toggleBackfaces`
  （`B` 空闲，已核 `win32_window.cpp:231-257` 全键表无冲突）。
- `main.cpp:403`：`if (toggleWireframe) g_wireframe = !g_wireframe;`（新增 `g_wireframe` 全局，驱动 §4.1 的线框 flag）；
  **新增** `if (toggleBackfaces) g_showBackfaces = !g_showBackfaces;`（`g_showBackfaces` 与 `:175` 的消费点不动）。
- HUD 第一行（`main.cpp:494-496`）可顺带显示 `WIRE`/`BACK` 状态位，便于产品方知道当前开关（minor，builder 定）。

---

## 5. 触及的文件（落地清单，供 writing-plans 展开）

**core（可被 tests 链接，无 Win32）**
- `src/scene/camera.h`：加 `pan()`。
- `src/render/render_target.h`：加 `OverdrawTarget`（新 struct 或复用 DepthTarget 的形状）。
- `src/render/render_backend.cpp`：覆盖判定处加 overdraw 累加（flag 门控）；三角形循环加线框描边（flag 门控）。
- `src/render/sink.h` + sink 实现：`DebugViewSink::View` 加 `Overdraw` + 色阶 `present`。
- `src/render/`（新文件，建议 `wireframe.h/.cpp`）：屏幕空间整数线步进器（DDA/Bresenham），core 内、可单测。
- `src/render/stats.h`：若 overdraw 需要新计数则加；否则复用 `fragmentsCovered`。

**app（可含 Win32）**
- `src/app/view_mode.h/.cpp`：`ViewMode` 加 `Overdraw`；`planView` 加路由；`% 4`→`% 5` 在 main.cpp。
- `src/app/scene.h/.cpp`：加 `timingHudLine()` 纯函数。
- `src/app/input.h`：加 `toggleBackfaces`、`toggleTiming`（`toggleWireframe` 复用）。
- `src/app/win32_window.cpp`：加 `case 'B'`、`case 'T'`。
- `src/app/main.cpp`：`g_wireframe`/`g_showTiming` 全局；右键 pan；第 4 行 HUD；W/B 键消费改写。

**tests**
- `test_camera`（或新）：pan 的方向/缩放断言（含符号验证）。
- `test_wireframe`（新）：线步进器的端点、对角线、裁剪、退化（零长边）断言。
- `test_view_mode`：路由表加 Overdraw 一行（既有逐条断言要扩）。
- `test_scene`（或新）：`timingHudLine` 给定 FrameStats 的输出串断言。
- overdraw：一个已知 overdraw 的场景（两个重叠三角形），断言计数缓冲的逐像素值与色阶端点。
- **回归**：既有全部 golden（M3/M4/M6-lit）逐字节不变——overdraw/wireframe 关闭时 color+depth 路径零改动。

---

## 6. 留给 builder 的（minor，不必回产品方）

- overdraw 色阶的具体映射（0→黑，单调升到暖色即可）。
- 线框线色（默认白；对比不足可换）。
- 隐藏线 vs 透视的默认（本设计选隐藏线；改则记偏离）。
- `OverdrawTarget` 用 `uint8_t` 还是 `uint16_t`（默认 `uint8_t` 饱和）。
- HUD 第一行是否加 `WIRE`/`BACK`/`TIME` 状态位。
- `timingHudLine` 的对齐/精度（默认 `%.3f`）。

## 7. 验收（产品方肉眼 + 自动）

1. **自动**：MSVC Debug 与 g++ 各 468+ 用例全绿、零警告；既有 golden（M3/M4/M6-lit）md5/逐字节不变。
2. **肉眼门（产品方）**：导入一个外部 OBJ ⇒ 左键转、右键平移、滚轮推拉都跟手；`V` 能循环到 overdraw
   视图并看到重叠处的暖色；`W` 看到白色线框叠在模型上；`T` 看到第 4 行分阶段 ms；`B` 仍能看到背面穿帮演示。
3. **反目标自检**：`Varyings` 的 `static_assert` 未改；overdraw/wireframe 关闭时无新增每像素成本（code review 判）。

---

## 8. 待产品方拍板的（"theirs"  pile）

目前**没有**——范围（A）、线框方案（W1）、overdraw 语义、pan 触发、W/B/T 键位都已在对话里定了。
若 builder check 翻出新的"只有产品方能答"的问题，会带回来一次性问。
