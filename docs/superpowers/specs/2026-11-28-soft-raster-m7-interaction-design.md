# M7 设计：交互打磨 + 阶段可视化 + 计时 HUD

**里程碑**：M7（spec `2026-11-21-soft-raster-design.md:332` 定义的"终态可演示版本"）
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

- **W1｜屏幕空间画线 + 延迟描边（选定）**：线框模式下，对每个裁剪后的多边形 `clipped[0..n-1]`，
  把相邻顶点（含闭合边）的**投影后屏幕坐标**收集成一组线段，跑整数 DDA/Bresenham 画成 1px 线写进 color target。
  - **为什么必须延迟（builder check 查出、我核对代码确认）**：就地"扇形填完后立即描边"是错的——
    填充是逐三角形即时写 color 的（`render_backend.cpp:84-100` 覆盖判定 + `:152` 扇形循环），
    任何**后续**覆盖该像素的三角形都会把刚描的线抹掉（不止共面邻居；深度 `<=` 只是其中一个子情形）。
    任何**内部**覆盖到该像素的后续三角形都会擦掉它 ⇒ 得到**被啃断的虚线**，达不到 §7.2 "白线框叠在模型上"。
    **（M7.2 实施时对本句机制的实测更正：原先写的理由是"mesh 的边大多被两三角形共享"，那是错的——
    共边的情况下后画那片三角形自己也会重描同一条边，线反而活得下来。真正的破坏来自**不共边**的
    后画三角形覆盖前一条边的中段。结论不变（延迟描边仍然必需：既保证线在所有填充之上，也保证它在
    sink 之后），但锚必须按 `wireframe_edge_survives_a_later_non_adjacent_overlap` 那样摆第三片三角形才杀得掉变异。）
  - **架构**：`drawRange` 期间把裁剪后多边形的边追加进一个**每帧的边收集缓冲**（新 core 类型 `WireframeBuffer`，
    存屏幕空间线段；仅当线框 flag 开时追加，关时零成本）；**所有三角形画完、且帧末 sink 之后、HUD 之前**
    统一描边（`strokeWireframe(target, wireBuf, color)`）。放在 sink 之后，是因为 Depth/Gray/Overdraw sink
    本就用整张缓冲覆写 color（`sink.h`），只有在其后描线才能叠在深度/灰度/overdraw 可视化之上——线框因此在**每种视图下都可见**。
  - **描边仍做 hidden-line**：描线时读**真实深度缓冲**（sinks 不碰 depth）做深度测试，只画可见边。
  - 代价：1px、无 AA；共享边画两次（调试视图无所谓）；新增边缓冲 + 一次描边遍历。
  - **关键取舍**：不动 `Varyings`，是一条独立的线光栅路径，尊重"屏幕上不出现一个不是我们算出来的像素"。
- **W2｜片元里用重心坐标算到边距离（否决）**：能出可调粗细/AA 线框，但要新增插值重心坐标 ⇒
  **撞碎 `Varyings` 12-float 不变量**，每像素更贵，屏幕空间阈值麻烦。与现有架构对着干，否决。

**线框的子决策**：
- **隐藏线 vs 透视（已定：隐藏线）**：描线时深度测试开，只画可见边，读起来像实体网格；
  线**只写 color、不写 depth**（描边在 sink 后、HUD 前，不该污染深度）。透视（see-through）作备选记录，不默认。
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

> **对 D23 那句预言的更正（builder check 查出）**：`view_mode.h:15` 与 `sink.h` 的分界注释都写着
> "以后的 **overdraw 计数**走普通 FS"。这句预言本身是错的——overdraw 要跨所有片元累加到同一像素，
> 而 FS 只看得到自己那一个片元（那两句注释后半段自己就论证了"FS 看不见别的像素的深度/颜色"）。
> 本设计把 overdraw 归到 **sink 侧**（计数缓冲 + 帧末色阶），与深度/灰度同类。
> D23 的**规则**（逐像素→FS / 整张缓冲→sink）不变，只是把"overdraw"从被误挂的 FS 侧移到 sink 侧。
> 落地时按**行数中性**规则改这两句注释，并跟改引用该预言的 guide 章节（05/09）；ledger 记为对 D23 示例的更正，非推翻 D23。

### 4.4 相机 pan —— 沿 orbit/dolly 的既有形状

- `OrbitCamera` 加 `pan(...)`（`camera.h`，与 `orbit`/`dolly` 并列）。
  **落地签名是四个参数** `pan(float dxPixels, float dyPixels, float fovYRadians, int viewportHeightPx)`
  ——原写的两参数形态只能靠 `distance × 常数` 猜世界/像素比（默认 1280×720 + 60° + distance 5 下差约 2 倍），
  四参数才让"跟手"成为可断言的投影性质（计划 M7.4 的 `pan_keeps_the_cursor_point_under_the_cursor`）。
  本节其余内容（right/up 平面、位移 ∝ distance、符号要实证）不受影响。
- 平移方向 = 相机的 right/up 平面（由 yaw/pitch 导出，与 `eye()` 同源），位移量 ∝ `distance`
  （远时同样的像素拖拽对应更大的世界位移，手感一致）。符号约定要**实跑验证**：
  "抓住表面"——光标下的点应跟着光标走（与 `orbit` 注释 `camera.h:34-40` 同一套推理，但 pan 的两轴符号需各自验证）。
- 触发：`main.cpp:480-487` 现在是 `dragging = input.leftPressed; if(dragging) orbit; else yaw += 转台; if(wheel) dolly`。
  加 `if (input.rightPressed) camera.pan(dx, dy);`（`rightPressed` 已在 `input.h:48`）。
- **转台门控（builder check 查出）**：现状是"左键未按住就自转"，右键拖拽时 `leftPressed` 为假，转台照转——
  平移一个自转的模型不可能跟手（直接违背 §7.2）。改成**按住左键或右键时暂停自转**：`if(!leftPressed && !rightPressed) yaw += 转台`。
- **右键 SetCapture（builder check 查出）**：`win32_window.cpp` 的 `WM_RBUTTONDOWN` 现状不像左键那样 `SetCapture`
  （左键 `:161-166` 有、右键 `:174-178` 无），右键拖出窗口就会丢事件。补 `SetCapture/ReleaseCapture` 与左键对称。
- 左键 orbit / 右键 pan / 滚轮 dolly；按住任一键转台暂停。HUD 拖拽指示现状按左键显示 `DRAG`（`main.cpp:500`），
  右键平移时显示 `PAN`（minor，builder 定；至少别在平移时误显示 `DRAG`）。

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

> **`B` 的作用域（builder check 查出、Q2 裁定①）**：核对确认 `g_showBackfaces` 只在 fallback-cube 的
> `renderFrame`（`main.cpp:175`）被消费；`drawModel`（`loader/model.cpp:223-232`）自建 PipelineState、
> 用默认 `backfaceCull=true`、根本不读 `g_showBackfaces`。所以 `B` 的背面穿帮演示**天然只作用于程序立方体**
> （它本来就是 M2 为程序立方体准备的教学件）。裁定：`B` 保持 fallback-cube-only，**不**把 cull 覆写穿过
> `drawModel`（那是给一个教学件加未界的签名改动）。§7.2 验收措辞据此改掉——别再承诺它在导入模型上生效。
> （若将来想让 `B` 也作用于导入 OBJ，是一个独立小需求：给 `drawModel`/`FramePlan` 穿一个 cull 覆写。）

---

## 5. 触及的文件（落地清单，供 writing-plans 展开）

**core（可被 tests 链接，无 Win32）**
- `src/scene/camera.h`：加 `pan()`。
- `src/render/render_target.h`：加 `OverdrawTarget`（新 struct 或复用 DepthTarget 的形状）。
- `src/render/render_backend.cpp`：覆盖判定处加 overdraw 累加（flag 门控）；线框 flag 开时，把裁剪后多边形的边
  **收集**进 `WireframeBuffer`（不就地描，见 §4.1 延迟描边）。
- `src/render/sink.h` + sink 实现：`DebugViewSink::View` 加 `Overdraw` + 色阶 `present`；**修正 D23 注释**
  （把"以后的 overdraw 计数"从 FS 侧移到 sink 侧，行数中性）。
- `src/render/wireframe.h/.cpp`（新）：① 屏幕空间整数线步进器（DDA/Bresenham）；② `WireframeBuffer` 类型；
  ③ `strokeWireframe(target, buf, color)`（读真实 depth 做 hidden-line、只写 color）。均 core 内、可单测。
- `src/render/stats.h`：若 overdraw 需要新计数则加；否则复用 `fragmentsCovered`。

**app（可含 Win32）**
- `src/app/view_mode.h/.cpp`：`ViewMode` 加 `Overdraw`；`planView` 加路由；**修正 view_mode.h:15 的 D23 预言注释**（行数中性）。
- `src/app/scene.h/.cpp`：加 `timingHudLine()` 纯函数。
- `src/app/input.h`：加 `toggleBackfaces`、`toggleTiming`（`toggleWireframe` 复用）。
- `src/app/win32_window.cpp`：加 `case 'B'`、`case 'T'`；`WM_RBUTTONDOWN/UP` 补 `SetCapture/ReleaseCapture`（与左键对称）。
- `src/app/main.cpp`：`g_wireframe`/`g_showTiming` 全局；右键 pan + 转台门控（按住任一键暂停自转）；
  **帧末 sink 之后、HUD 之前调用 `strokeWireframe`**（所以线框叠在每种视图之上）；第 4 行 HUD；W/B 键消费改写；视图循环 `% 4`→`% 5`。

**tests**
- `test_camera`（或新）：pan 的方向/缩放断言（含符号验证）。
- `test_wireframe`（新）：线步进器端点、对角线、裁剪、退化（零长边）；`strokeWireframe` 的 hidden-line（被遮边不画）。
- `test_view_mode`：路由表加 Overdraw 一行（既有逐条断言要扩）。
- `test_scene`（或新）：`timingHudLine` 给定 FrameStats 的输出串断言。
- overdraw：一个已知 overdraw 的场景（两个重叠三角形），断言计数缓冲逐像素值与色阶端点。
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
2. **肉眼门（产品方）**：
   - 导入一个外部 OBJ ⇒ 左键转、右键平移、滚轮推拉都跟手（**按住任一键时自转暂停**，否则平移不跟手）。
   - `V` 循环到 overdraw 视图，重叠处显暖色。
   - `W` 看到**完整**的白色线框叠在模型上（延迟描边，不被后画三角形啃断）；且在 color/depth/gray/normal/overdraw
     **每种视图下线框都叠得上**（描边在 sink 之后）。
   - `T` 看到第 4 行分阶段 ms。
   - `B` 背面穿帮演示：**在程序立方体（fallback-cube）下验证**（它本来就只作用于程序立方体，见 §4.6 Q2 裁定）——
     **不**在导入 OBJ 上承诺。
3. **反目标自检**：`Varyings` 的 `static_assert` 未改；overdraw/wireframe 关闭时无新增每像素成本（code review 判）；
   D23 分界注释改后仍说清"逐像素→FS / 整张缓冲→sink"，且不再把 overdraw 误挂 FS 侧。

---

## 8. 决策来源（已全部落定）

**产品方定的**：范围裁定 A（只做 M7 自身缺口，tile bin 推 M8）；线框方案 W1；overdraw 语义；
pan 右键触发；W=线框 / B=背面演示 / T=计时键位。以及本轮 builder check 带回的两问，均按推荐选定：
- **Q1 线框延迟描边**（选项①）：延迟收集边 + sink 后统一描边，保证线框完整叠在每种视图之上。
- **Q2 背面演示保持 fallback-cube-only**（选项①）：不把 cull 覆写穿过 drawModel，§7.2 验收据此改。

**主控定的（证据在手，见 §4.3/§4.4）**：
- 转台门控：按住左键**或**右键时暂停自转（否则平移不跟手）。
- 右键 `SetCapture/ReleaseCapture`（与左键对称）。
- overdraw 归 sink 侧是对 **D23 那句"以后 overdraw 走 FS"预言的更正**；按行数中性规则改注释、跟改 guide 05/09、ledger 记录，非推翻 D23 规则。
- orbit 符号注释行号漂移修正（`camera.h:20-26`→`:34-40`）。

**隐藏线 vs 透视**：定隐藏线（depth-tested），透视作备选记录。

没有遗留的"只有产品方能答"的问题。

---

## 9. 交接状态（2026-11-29 写入，供清上下文后的新会话接续）

**已完成**
- 设计文档定稿并**已获产品方批准**（本节之上的 §1–§8 就是批准内容）。提交：`d43e0ec`（初稿）、
  `47e515e`（builder check + 两问裁定后定稿）。工作区干净。
- 前提："从零实现"系列 00–11 已全部落地（`574b53a`），本会话的文档工作已结束。

**下一步（2026-11-29 更新：第 1、2 步与肉眼门均已完成；2026-12-13 收口：第 3 步合并/推送也已完成，M7 已随主线交付）**
1. ✅ 计划已写：`docs/superpowers/plans/2026-11-29-soft-raster-m7-interaction.md`（11 个任务，
   提交 `56e9e79`）。**写计划时对本文档做了三处偏离，均经产品方"三处全认"批准，理由与后果记在
   计划的"本会话复核"一节，实施时以计划为准而不是以本文档 §4.4/§9 的字面为准**：
   ① 开关做成 `RenderTarget` 上的指针（不是 `PipelineState` 的新 bool）⇒ `pipeline.h`/`model.*`/
   `surface.cpp`/`stats.h` 一字不动；② overdraw 内存由 `main.cpp` 持有——**§9 那句"在 resize 时清零"
   没有对应代码路径**（上游 spec:245 窗口不可缩放、无 `WM_SIZE` 处理、`windowResized` 从不赋值）；
   ③ `pan` 取四参数 `(dx, dy, fovY, viewportHeightPx)`，因为两参数只能猜世界/像素比（默认分辨率下
   差约 2 倍），四参数才能让 §7.2 的"跟手"变成可断言的投影性质。
   另：§7.1 的"468+ 用例"**口径是测试二进制打印的执行条数**，基线实测确认为 468。
   `grep -rho "SR_TEST(" tests/ | wc -l` 会得 476（恒多 8：`harness.h:5` 与 `:65` 的字面量 +
   `test_golden_lit.cpp` 的 `#else` skip 桩），别拿它当验收数——本节先前那句"实测基线 476"
   是我把两个口径混了，已改（M7.0 实跑复现：加 4 条后打印 472、grep 480）。
2. ✅ 执行方式已由产品方选定：**subagent-driven + 不开 worktree + 分支 `feat/m7-interaction`**。
3. 里程碑收尾惯例：合并回 `main` 后推送（注意本机 GitHub push 偶发连接重置，失败就重试）。
4. ✅ 肉眼门（§7.2）：2026-11-29 产品方实跑通过（原话"验证没啥问题"）；六项明细、机器证据与
   已接受的已知限制（左右键共用单条 `SetCapture`，根治归 M8）见 `docs/notes/M7-交互打磨与调试视图.md` 末节 Gate record。

**写计划时已核实的事实**（避免新会话重复摸索）
- `PipelineState`（`src/render/pipeline.h:113-122`）字段为 `target/vertexShader/fragmentShader/vu/fu/cull/depthTest/depthWrite/stats`
  ⇒ overdraw 与线框两个 flag 按 `depthTest` 先例加**默认 false 的新字段**，这样所有既有调用点不动、
  golden 天然不变（这是"关闭时零改动"验收的关键设计性质）。
- `RenderTarget` 只有 `color` + `depth` 两个**视图**（`render_target.h:52-55`）；真正的 backing 在
  `src/app/surface.cpp` 的 `m_color`/`m_depth`（offscreen `:18-22`、window `:60-64`）。
  ~~⇒ overdraw 计数缓冲要在**这两处各加一块** `m_overdraw` 并在 resize 时清零。~~
  **【本条已被计划 M7.0/M7.9 取代，见上面"下一步"①②：缓冲由 `main.cpp` 持有，且"resize 时清零"
  无对应代码路径（窗口不可缩放）。事实部分（backing 在哪）仍成立，推论部分作废。】**
- 开关不进 `PipelineState`：原设想"按 `depthTest` 先例加默认 false 的新字段"改为**门 = 指针非空**
  ⇒ 于是 `drawModel` 不必加第 9、10 个参数，`pipeline.h` 也不必动。
- `drawModel(...)` 签名已有 `fsOverride/vsOverride` 尾参（`src/loader/model.h:123`、`model.cpp:209-211`）
  ⇒ 新 flag 沿同一方式透传。
- 帧循环顺序：fills → `g_sink.view = plan.sink; g_sink.present(...)` → HUD 文字（`src/app/main.cpp:205-216`）
  ⇒ 线框描边必须插在 **present 之后、HUD 之前**，否则会被 Depth/Gray/Overdraw sink 覆写掉。
- 键位现状：`ESC P O S V W R F 1 2 3 A 0 [ ] - =` 已占用，**`B`/`T` 空闲**（`win32_window.cpp:231-257`）；
  `WM_RBUTTONDOWN`（`:174-178`）缺 `SetCapture/ReleaseCapture`，左键（`:161-172`）有。
- 视图循环 `% 4` 在 `main.cpp:407`；HUD 行距递进 `line2Y=4+2*8+4`（`:225`）、`line3Y`（`:244`），
  `kGlyphHeightPx=8`（`overlay_font.h:21`）⇒ 第 4 行 `line4Y = line3Y + 8 + 4`。
- `shadeHudLine` 是既有的"纯函数产 HUD 文本"范式（`scene.h:144`、`scene.cpp:204`），`timingHudLine` 照它写并进同一测试文件。
- 新测试文件**必须显式列进** `CMakeLists.txt` 的 `add_executable(soft_raster_tests ...)` 源列表
  （`:92-147`，`:86` 有注释解释为什么）——漏列会让整个 TU 被链接器丢掉、一条用例都不跑且不报错。

**本会话踩过的坑，写计划/实现时务必避开**
- 设计/计划里凡是"某文件第几行说什么"的句子，**落地前先 grep 复核**（本会话因此返工多次；
  已知一处漂移：orbit 符号注释在 `camera.h:34-40` 而非 `:20-26`）。
- 改既有注释时保持**行数中性**，否则会顶偏 `docs/guide/` 里大量 `file:line` 引用。
- 每个"已验证"的断言都要能指到原始工件（命令 + 输出）。
- 同一文件同一时刻只允许一个代理写；代理声称交付时先 `wc -l` 确认文件真在盘上。

**M7.11 指针（2026-11-30 追加，本节之外的 §1–§8 批准内容一字未动）**：本篇的三条开启路径
（`V` 视图、`W` 线框、`T` 计时，含 `B` 背面）已获命令行入口 `--view/--wireframe/--timing/--backfaces`，
设计与 W1 裁定见 [`2026-11-29-soft-raster-m7.11-cli-flags-design.md`](2026-11-29-soft-raster-m7.11-cli-flags-design.md)（§5.4 经 Task 3 实测更正），
落地记录见 `docs/notes/M7-交互打磨与调试视图.md` 的"⑦ M7.11 补的 CLI 入口"一节。
