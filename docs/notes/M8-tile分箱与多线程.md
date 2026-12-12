# M8 — tile 分箱与多线程（完成）

这一篇的每条数字都是**命令输出的粘贴**（M7 引用计数教训：数字是快照，判据是命令）。
§① 基线表的测量树 = `be6af55`（当时本文件随该树之后的第一个提交入库，其间无代码改动）；
R-P24 的背景整改重测与 ②③ 是同一分支上更晚的提交补入的，各自的数字都带复现命令，别混读成
一个树的快照。
②（分箱形状）与 ③（A/B 一致性）由计划（一）填入；④（观察者效应）与交接账销账由计划（二）
于 2026-12-12 补入。本文件不再有待补小节。

---

## ① 验收夹具与 Backend A 的基线

### 夹具是什么

`--dense <N>` 是 M8 的验收夹具（spec §10.1 的验收几何，实现与论证在
`src/scene/dense_scene.h` / `src/scene/dense_scene.cpp:19-110`）：

- **`sr::kDenseShells = 8` 层同心 UV 球壳**（`dense_scene.h:22`，当前值；它是构建期可调
  旋钮，真源以该头文件为准——`--help` 刻意不写死层数，M8.1 补波改正）。半径窄带
  `r_i = 1 − 0.02·(8−1−i)`（`dense_scene.h:25`），八层轮廓几乎重合 ⇒ 同一片屏幕像素被
  8 层各自着色，overdraw ≈ 壳层数。
- **`--dense` 的数是总三角形预算**（不是每层）：`makeDenseShells` 把它 ÷8 再整数反解成
  `(stacks, slices)`（`dense_scene.cpp:25-38`），两处 `lround` 决定实际提交数 ≠ 名义预算
  ——所以离屏路径用 `[dense]` 行打印**实测**提交数/帧（`src/app/main.cpp:447-451`），
  fps 表的分母用实测数（偏差是预算的锯齿函数，spec R-P15）。
- **提交顺序 = 半径升序**（内层先画，`dense_scene.cpp:41-47,107-109`）：深度测试是 `<=`，
  内层先画 ⇒ 每层外层片元都比缓冲里的更近 ⇒ 8 层**全部通过深度并被着色**
  （shading-dominated，这正是 §10.1 门要压的对象）。反过来外层先画会把 7 层内壳全被深度
  拒掉、夹具静默退化成"覆盖 8×、着色 1×"，而 overdraw 缓冲（覆盖口径）看不见这个退化
  （`dense_scene.h:66-71`，顺序锚测试钉的是 fragmentsDepthRejected/shaded，不是覆盖数）。
- **每层一个独立 draw call（DC=8）**而不是合成一个 mesh：Backend B 的并行边界是"每
  draw call 一次分箱 + 一次屏障"（D3），8 次 DC 让屏障成本被真实测出来（`dense_scene.h:61-64`）。
- 状态硬编码：transformVS + blinnPhongPerPixelFS + golden 棋盘/三线性/lit rig + fit 相机
  + 纯色背景。**背景的归属在 R-P24 改过一次**（Task 1.3 实测表见下面"双背景偏移"节，
  改后重测见"R-P24 整改"节）：改前夹具自铺 `goldenBackground` 渐变，每帧把
  `renderFrame` 刚 clear 过的整张 color 缓冲重写一遍；改后夹具只清深度，底色完全
  交给 `renderFrame` 既有的纯色 clear（R-P19 互斥旗标表把会被无声吞掉的旋钮全报错，
  `src/app/cmdline.cpp:97-121,440-483`）。相机对**最外层壳的包围盒**做 fit ⇒ 外层轮廓占屏
  ≈12%（R-P17 的推导在 `dense_scene.cpp:74-84`，本节实测会回头核对它）。

### 测量条件

- **构建标识原文**（程序自己打印的，非 `--version`——本程序没有该旗标；串来自
  `sr::buildInfoString()`，`src/version.cpp:30-37`，定义注入点 `CMakeLists.txt:59-62`，
  出现在每条离屏输出的 `[offscreen]` 第一行，`src/app/main.cpp:438`）：

  ```
  [offscreen] soft-raster 0.0.1 Release MSVC
  ```

- 构建：`cmake --build build --config Release --clean-first`，零诊断守卫（纪律③）：

  ```bash
  out=$(cmake --build build --config Release --clean-first 2>&1 | grep -E "warning|error"); if [ -n "$out" ]; then echo 作废; echo "$out"|head -20; else echo 零诊断; fi
  ```

  实际输出：`零诊断`。
- 机器：Intel Core Ultra 9 275HX / Windows 11（本次 `wmic cpu get name` 复核为
  `Intel(R) Core(TM) Ultra 9 275HX`；**与 M6 表①同机**，数字可直接对照 177 ns/片元那条）。
- 分辨率 1280×720（离屏默认），Backend **a**（`src/app/cmdline.h:19` 默认值；此刻
  `--backend b` 尚不存在，窗口路径会打"现在总是用标量后端 a"提示，`src/app/main.cpp:439-441`（历史行为；M8.4 起由真实后端选择取代，当前 `main.cpp:178-181`））。
- 每个预算 **`--bench 60` 跑两次**（`--bench N` 隐含离屏并令 frames=N，
  `src/app/cmdline.cpp:283-291`；不开窗口模式——前一任务实测窗口+overdraw 会超时）。

### 计时口径（先读真源再换算）

README `计时口径三行`（`README.md:56-59`，真源 `src/render/stats.h:29-60`）+ 两处打印点
（`[offscreen]` 平均 `src/app/main.cpp:439-441`，`[bench]` 表 :466-481`）：

- `[bench]` 的 `total` = **drawRange 时间**（VS/clip/setup/raster 四段划分它，不含别的）；
- `[offscreen]` 的 `平均 ms/帧` = **整帧时间**（`frameTimer` 包住整个 `renderFrame`：
  两次全屏底色 + HUD + sink + 夹具绘制，`src/app/main.cpp:160-338`）；
- **fps 一律用整帧口径换算**；drawRange 口径只用于阶段分解。写图（`out.bmp`）在
  `total.elapsedMs()` 取完之后才发生（`:427-429`），**两个口径都不含写图**。

### 原始命令与输出（四次跑，未删一行）

```
$ ./build/Release/soft-raster.exe --bench 60 --dense 40000     # 第 1 次
[screenshot] 已写出 out.bmp (1280x720)
[offscreen] soft-raster 0.0.1 Release MSVC
[offscreen] 1280x720, 60 帧, 平均 178.994 ms/帧 (最快 176.749 / 最慢 182.180), 总 10739.7 ms
[dense] 预算 40000 → 提交三角形/帧 39760  着色片元/帧 760773  DC/帧 8
[bench] ms/帧: VS 2.747  clip 4.748  setup 4.512  raster 126.730  total 138.737  |  三角形/帧 39760  着色片元/帧 760773  DC/帧 8

$ ./build/Release/soft-raster.exe --bench 60 --dense 40000     # 第 2 次
[screenshot] 已写出 out.bmp (1280x720)
[offscreen] soft-raster 0.0.1 Release MSVC
[offscreen] 1280x720, 60 帧, 平均 179.450 ms/帧 (最快 177.557 / 最慢 181.381), 总 10767.1 ms
[dense] 预算 40000 → 提交三角形/帧 39760  着色片元/帧 760773  DC/帧 8
[bench] ms/帧: VS 2.740  clip 4.757  setup 5.090  raster 126.693  total 139.281  |  三角形/帧 39760  着色片元/帧 760773  DC/帧 8

$ ./build/Release/soft-raster.exe --bench 60 --dense 100000    # 第 1 次
[screenshot] 已写出 out.bmp (1280x720)
[offscreen] soft-raster 0.0.1 Release MSVC
[offscreen] 1280x720, 60 帧, 平均 201.227 ms/帧 (最快 199.547 / 最慢 203.417), 总 12073.6 ms
[dense] 预算 100000 → 提交三角形/帧 100352  着色片元/帧 761595  DC/帧 8
[bench] ms/帧: VS 6.853  clip 11.820  setup 11.260  raster 129.493  total 159.427  |  三角形/帧 100352  着色片元/帧 761595  DC/帧 8

$ ./build/Release/soft-raster.exe --bench 60 --dense 100000    # 第 2 次
[screenshot] 已写出 out.bmp (1280x720)
[offscreen] soft-raster 0.0.1 Release MSVC
[offscreen] 1280x720, 60 帧, 平均 201.563 ms/帧 (最快 198.946 / 最慢 203.841), 总 12093.8 ms
[dense] 预算 100000 → 提交三角形/帧 100352  着色片元/帧 761595  DC/帧 8
[bench] ms/帧: VS 6.888  clip 11.153  setup 12.746  raster 128.598  total 159.385  |  三角形/帧 100352  着色片元/帧 761595  DC/帧 8
```

### fps 换算表

fps = 1000 ÷ ms。整帧口径分母 = `[offscreen] 平均`；drawRange 口径分母 = `[bench] total`。

| 预算 | 次 | VS/clip/setup/raster/**total** (ms/帧) | 整帧 ms/帧 | **fps（整帧口径）** | fps（drawRange 口径） | 三角形/帧 | 着色片元/帧 | DC/帧 |
|---|---|---|---|---|---|---|---|---|
| 40000 | 1 | 2.747 / 4.748 / 4.512 / 126.730 / **138.737** | 178.994 | **5.59** | 7.21 | 39760 | 760773 | 8 |
| 40000 | 2 | 2.740 / 4.757 / 5.090 / 126.693 / **139.281** | 179.450 | **5.57** | 7.18 | 39760 | 760773 | 8 |
| 100000 | 1 | 6.853 / 11.820 / 11.260 / 129.493 / **159.427** | 201.227 | **4.97** | 6.27 | 100352 | 761595 | 8 |
| 100000 | 2 | 6.888 / 11.153 / 12.746 / 128.598 / **159.385** | 201.563 | **4.96** | 6.27 | 100352 | 761595 | 8 |

两次跑的差值：40000 整帧 0.456 ms（0.25%）、drawRange 0.544 ms（0.39%）；100000 整帧
0.336 ms（0.17%）、drawRange 0.042 ms（0.03%）。全部落在 M6 实测的 ±3% 运行间抖动以内，
无需降帧（单次 60 帧跑 ≈11–12 s，未超 30 s）。

### 判据结论

**`--dense 100000` 下 A 实测整帧 4.97 / 4.96 fps < 15 fps——门成立**，且不是险胜：
余量 = 15/4.97 ≈ **3.0×**（整帧口径；drawRange 口径 15/6.27 ≈ 2.4×）。第一版夹具**够狠**，
不需要加壳数、不需要动门（spec §10.1 / brief Step 3 的"若 ≥15 改夹具不改门"分支未触发）。
40000 同样过不去（5.59/5.57 fps），说明门对预算取值不敏感——覆盖面积（片元数）才是主项，
三角形预算只挪动 VS/clip/setup 的 ~15 ms（见下），这把"分箱 + 屏障成本"的敏感性留给了
预算选择本身，A/B 表用 100000 那行即可。

### 推算 vs 实测（这条偏差本身就是教学内容）

R-P17 推算链（`dense_scene.cpp:74-84`、`dense_scene.h:11-21`）：fit 半对角线 ⇒ d=3.464r ⇒
外层轮廓占屏 ≈12% ⇒ 8 层加权 fragmentsCovered ≈ 7.6–7.7×10⁵ ⇒ ×177 ns/片元 ⇒ ≈135 ms ⇒
**A ≈ 7.4 fps**。实测 @100000：整帧 **201.2/201.6 ms = 4.97/4.96 fps**。逐项对账：

| 推算链环节 | 推算 | 实测 | 偏差 |
|---|---|---|---|
| 着色片元/帧 | ≈7.6–7.7×10⁵ | **761595** | +0.2%（覆盖率模型本身是对的） |
| 片元单价 | 177 ns（M6 表①） | msRaster÷片元 = **170.0 / 168.9 ns** | −4%（略便宜，见下注） |
| drawRange total | ≈135 ms | **159.4 / 159.4 ms** | **+18%**：推算把 total 全记成光栅，漏了前置阶段 VS+clip+setup = **29.9 / 30.8 ms**（10 万三角形预算翻倍时这段从 12.0 涨到 29.9，是预算的函数，不是常数） |
| 整帧 | 未估（135 ms 被直接当帧时间换算 fps） | **201.2 / 201.6 ms** | **+49%**：还漏了非 draw 开销 41.8/42.2 ms（见下节） |
| fps | 7.4 | **4.97** | **−33%** |

净账（第 1 次）：raster 129.5 + 前置 29.9 + 非 draw 41.8 = 201.2 ms ≡ 整帧实测 201.227，
分解闭合。结论方向不变（A 过不了门、余量反而从推算的 2× 涨到实测的 3×），但**教训与
M6 一样：把某一段的时间当成整帧时间，会系统性高估 fps**。注：170 vs 177 ns 不是 M6 数字
错——M6 的 177 是"整段 ÷ 片元"（含该场景的前置阶段摊销），这里 170 是纯 msRaster 段；
两个口径别混。

### 双背景偏移（非 draw 开销）的实测与口径

dense 帧每帧**两次全屏颜色写入**：`renderFrame` 先 `target.color.clear(...)`
（`src/app/main.cpp:144-155`），随后 `renderDenseScene` 自己再 `goldenBackground(target.color)`
（`dense_scene.cpp:55-56`）——后者是 `fillLinearGradient`（`golden_scene.cpp:30-32`，逐像素
encodeSRGB + writePacked），前者是纯色 memset 级填充；另有第二次 `depth.clear()`。默认
COLOR 视图的 `g_sink.present` 是恒等直返（`src/render/sink.cpp:19-20`），不贡献这段。

实测偏移 = 整帧 ms − total ms：

| 预算 | 次 | 非 draw 开销 |
|---|---|---|
| 40000 | 1 | 178.994 − 138.737 = **40.257 ms** |
| 40000 | 2 | 179.450 − 139.281 = **40.169 ms** |
| 100000 | 1 | 201.227 − 159.427 = **41.800 ms** |
| 100000 | 2 | 201.563 − 159.385 = **42.178 ms** |

**表注：非 draw 开销 ≈ 40.2–42.2 ms（1280×720），其中含一次冗余的全屏底色
（`renderDenseScene` 的 goldenBackground 覆盖了 `renderFrame` 刚 clear 过的整张 color 缓冲）。**
它不进 `msTotal` 但进墙钟。M8 **不优化它**：这段在 app 帧序里，Backend B 的地盘只是
drawRange；且 A/B 用同一夹具同一条帧序，两侧同额出现、在加速比对照里**对消**（对 B 的
绝对 fps 有贡献——15 fps 整帧门意味着 B 的 drawRange 必须 ≤ 1000/15 − 42 ≈ **24.7 ms**，
即 draw 部分 ~6.5× 加速；这条上限是 Backend B 设计时真要知道的约束，不是本任务的债）。

> **本节之后发生了 R-P24（Task 1.4）**：上面"M8 不优化它"的立场被产品方新加的验收任务
> 推翻——冗余底色被删，常数税实测从 ≈40.2–42.2 ms 降到 ≈2.1–3.3 ms。旧表照留（那是
> R-P24 的证据），改后的实测与换算见下一节。

### R-P24 整改：夹具背景改纯色 clear，重测 A 基线（Task 1.4）

**改了什么**：`src/scene/dense_scene.cpp` 的 `renderDenseScene` 删掉
`goldenBackground(target.color)`（改前的全屏渐变铺底 = `fillLinearGradient` 逐像素
floor/双折/三次 lerp + encodeSRGB + writePacked，921600 次/帧 @720p）。颜色底色从此
**只由 `renderFrame` 的纯色 clear 负责**（`src/app/main.cpp:155`——那是每帧必需、不是
冗余：不清底色则上一帧像素残留）。`target.depth.clear()` 保留（函数契约，直接调它的
测试不经过 renderFrame）。`renderGoldenScene*` 三张参考图的场景函数与 `obj_scene.cpp`
**一行未动**——三张 golden 仍依赖 goldenBackground（调用点清点见 Task 1.4 报告）。

**测量条件**：同上一节（Release MSVC / 1280×720 / 离屏 / `--bench 60` / 同一台机器）。
**改后树** = 随本提交入库的 scene 改动；**改前对照**本轮也重新实测了一遍（不是照抄
Task 1.3 的旧数——R-P24 纪律"凡标实测必须本轮跑过"）。零诊断守卫（纪律③）与构建标识：

```bash
out=$(cmake --build build --config Release --clean-first 2>&1 | grep -E "warning|error"); if [ -n "$out" ]; then echo 作废; echo "$out"|head -20; else echo 零诊断; fi
```

实际输出：`零诊断`（改前/改后各一次）。每条输出的第一行都打印
`[offscreen] soft-raster 0.0.1 Release MSVC`。

#### 改前（当前 HEAD 源码，本轮实测，原始输出）

```
$ ./build/Release/soft-raster.exe --bench 60 --dense 40000     # 第 1 次
[screenshot] 已写出 out.bmp (1280x720)
[offscreen] soft-raster 0.0.1 Release MSVC
[offscreen] 1280x720, 60 帧, 平均 178.097 ms/帧 (最快 176.105 / 最慢 179.819), 总 10685.8 ms
[dense] 预算 40000 → 提交三角形/帧 39760  着色片元/帧 760773  DC/帧 8
[bench] ms/帧: VS 2.761  clip 4.486  setup 4.522  raster 125.903  total 137.673  |  三角形/帧 39760  着色片元/帧 760773  DC/帧 8

$ ./build/Release/soft-raster.exe --bench 60 --dense 40000     # 第 2 次
[screenshot] 已写出 out.bmp (1280x720)
[offscreen] soft-raster 0.0.1 Release MSVC
[offscreen] 1280x720, 60 帧, 平均 178.687 ms/帧 (最快 177.033 / 最慢 180.980), 总 10721.3 ms
[dense] 预算 40000 → 提交三角形/帧 39760  着色片元/帧 760773  DC/帧 8
[bench] ms/帧: VS 3.228  clip 4.478  setup 4.517  raster 125.994  total 138.218  |  三角形/帧 39760  着色片元/帧 760773  DC/帧 8

$ ./build/Release/soft-raster.exe --bench 60 --dense 100000    # 第 1 次
[screenshot] 已写出 out.bmp (1280x720)
[offscreen] soft-raster 0.0.1 Release MSVC
[offscreen] 1280x720, 60 帧, 平均 204.360 ms/帧 (最快 202.477 / 最慢 206.554), 总 12261.6 ms
[dense] 预算 100000 → 提交三角形/帧 100352  着色片元/帧 761595  DC/帧 8
[bench] ms/帧: VS 6.889  clip 16.162  setup 11.197  raster 128.436  total 162.685  |  三角形/帧 100352  着色片元/帧 761595  DC/帧 8

$ ./build/Release/soft-raster.exe --bench 60 --dense 100000    # 第 2 次
[screenshot] 已写出 out.bmp (1280x720)
[offscreen] soft-raster 0.0.1 Release MSVC
[offscreen] 1280x720, 60 帧, 平均 200.400 ms/帧 (最快 197.697 / 最慢 203.207), 总 12024.0 ms
[dense] 预算 100000 → 提交三角形/帧 100352  着色片元/帧 761595  DC/帧 8
[bench] ms/帧: VS 6.910  clip 11.168  setup 11.251  raster 128.960  total 158.289  |  三角形/帧 100352  着色片元/帧 761595  DC/帧 8
```

与 Task 1.3 旧表逐项对照：整帧 201.2/201.6 vs 本轮 204.4/200.4，total 159.4/159.4 vs
162.7/158.3——全部在 M6 实测的 ±3% 运行间抖动内，**旧表没有被本轮数字推翻**，非 draw
开销本轮实测 40.42–42.11 ms（旧表 40.2–42.2，一致）。

#### 改后（本轮实测，原始输出）

```
$ ./build/Release/soft-raster.exe --bench 60 --dense 40000     # 第 1 次
[screenshot] 已写出 out.bmp (1280x720)
[offscreen] soft-raster 0.0.1 Release MSVC
[offscreen] 1280x720, 60 帧, 平均 140.723 ms/帧 (最快 139.790 / 最慢 142.292), 总 8443.4 ms
[dense] 预算 40000 → 提交三角形/帧 39760  着色片元/帧 760773  DC/帧 8
[bench] ms/帧: VS 2.732  clip 4.740  setup 4.694  raster 126.459  total 138.625  |  三角形/帧 39760  着色片元/帧 760773  DC/帧 8

$ ./build/Release/soft-raster.exe --bench 60 --dense 40000     # 第 2 次
[screenshot] 已写出 out.bmp (1280x720)
[offscreen] soft-raster 0.0.1 Release MSVC
[offscreen] 1280x720, 60 帧, 平均 139.765 ms/帧 (最快 138.225 / 最慢 142.058), 总 8385.9 ms
[dense] 预算 40000 → 提交三角形/帧 39760  着色片元/帧 760773  DC/帧 8
[bench] ms/帧: VS 2.761  clip 4.714  setup 4.499  raster 125.672  total 137.646  |  三角形/帧 39760  着色片元/帧 760773  DC/帧 8

$ ./build/Release/soft-raster.exe --bench 60 --dense 100000    # 第 1 次
[screenshot] 已写出 out.bmp (1280x720)
[offscreen] soft-raster 0.0.1 Release MSVC
[offscreen] 1280x720, 60 帧, 平均 162.488 ms/帧 (最快 160.042 / 最慢 165.358), 总 9749.3 ms
[dense] 预算 100000 → 提交三角形/帧 100352  着色片元/帧 761595  DC/帧 8
[bench] ms/帧: VS 6.890  clip 11.385  setup 12.657  raster 128.371  total 159.304  |  三角形/帧 100352  着色片元/帧 761595  DC/帧 8

$ ./build/Release/soft-raster.exe --bench 60 --dense 100000    # 第 2 次
[screenshot] 已写出 out.bmp (1280x720)
[offscreen] soft-raster 0.0.1 Release MSVC
[offscreen] 1280x720, 60 帧, 平均 161.277 ms/帧 (最快 158.766 / 最慢 169.246), 总 9676.7 ms
[dense] 预算 100000 → 提交三角形/帧 100352  着色片元/帧 761595  DC/帧 8
[bench] ms/帧: VS 6.895  clip 11.405  setup 11.215  raster 128.491  total 158.008  |  三角形/帧 100352  着色片元/帧 761595  DC/帧 8
```

#### 改后 fps 换算表

| 预算 | 次 | VS/clip/setup/raster/**total** (ms/帧) | 整帧 ms/帧 | **fps（整帧口径）** | fps（drawRange 口径） | 三角形/帧 | 着色片元/帧 | DC/帧 |
|---|---|---|---|---|---|---|---|---|
| 40000 | 1 | 2.732 / 4.740 / 4.694 / 126.459 / **138.625** | 140.723 | **7.11** | 7.21 | 39760 | 760773 | 8 |
| 40000 | 2 | 2.761 / 4.714 / 4.499 / 125.672 / **137.646** | 139.765 | **7.15** | 7.26 | 39760 | 760773 | 8 |
| 100000 | 1 | 6.890 / 11.385 / 12.657 / 128.371 / **159.304** | 162.488 | **6.15** | 6.28 | 100352 | 761595 | 8 |
| 100000 | 2 | 6.895 / 11.405 / 11.215 / 128.491 / **158.008** | 161.277 | **6.20** | 6.33 | 100352 | 761595 | 8 |

**判据：A @`--dense 100000` 整帧 6.15 / 6.20 fps < 15 fps——门仍然成立**，余量
15/6.15 ≈ 2.4×（整帧口径）。`40000` 同样过不去（7.11/7.15）。**"若改完 A 反而 ≥15
fps 就加壳数/预算、不改门"的分支没有触发**——渐变税 ≈38–39 ms/帧，删掉后 A 依然远在
门以下，不需要把夹具改得更狠。

#### 非 draw 开销：改前 vs 改后（`整帧 − total`，全部本轮实测）

| 预算 | 次 | 改前非 draw | 改后非 draw | 省下 |
|---|---|---|---|---|
| 40000 | 1 | 178.097 − 137.673 = **40.424** | 140.723 − 138.625 = **2.098** | **38.33 ms** |
| 40000 | 2 | 178.687 − 138.218 = **40.469** | 139.765 − 137.646 = **2.119** | **38.35 ms** |
| 100000 | 1 | 204.360 − 162.685 = **41.675** | 162.488 − 159.304 = **3.184** | **38.49 ms** |
| 100000 | 2 | 200.400 − 158.289 = **42.111** | 161.277 − 158.008 = **3.269** | **38.84 ms** |

**验收口径（G3 那条 15 fps 到底怎么判，这里一次说死）**：15 fps 按**整帧**判——分母是
`[offscreen] 平均 ms/帧`（`frameTimer` 包住整个 `renderFrame`）；`--bench` 表的 `total`
是 **drawRange 时间**（Backend B 的 `drawRange` 是唯一被并行的段）。两者之差就是表注里
那个常数：改前 ≈40.2–42.2 ms，改后 ≈2.1–3.3 ms（余下的是纯色 clear + `depth.clear`
——`renderFrame` 一次、`renderDenseScene` 内部再一次幂等重复；第二次是函数契约保留的
重复，不是遗漏——再加 HUD/统计这些每帧必需项，`renderFrame` 的 clear **仍在**、不是冗余）。
常数税对预算不敏感：
40k→100k 的整帧增量（改前 26.3/21.7、改后 21.8/21.5 ms）与 total 增量（25.0/20.1、
20.7/20.4 ms）只差 1.1–1.6 ms——与运行间抖动同量级，不再归因（改前侧非 draw 随预算
微涨 1.3/1.6 ms、改后侧 1.1/1.2 ms，成因未取证，写在这里供下一个人参考而不是当结论）。**背景税在整帧口径、
不在 total 口径**：改后 total（158.0–159.3 ms）与改前（158.3–162.7 ms）在噪声内相同，
这就是"删掉的写发生在 drawRange 之外"的直接证据。

#### 过门所需 drawRange 加速倍数（用实测 total 与实测常数换算，不用纸面推算）

15 fps 整帧 = 66.67 ms；Backend B 的 `drawRange` 上限 = 66.67 − 非 draw 常数；
所需倍数 = A 的实测 `total` ÷ 上限（预算 100000，逐次各算）：

| 态 | 次 | 非 draw | drawRange 上限 | A total | 所需倍数 |
|---|---|---|---|---|---|
| 改前 | 1 | 41.675 | 24.99 ms | 162.685 | **6.51×** |
| 改前 | 2 | 42.111 | 24.56 ms | 158.289 | **6.44×** |
| 改后 | 1 | 3.184 | 63.48 ms | 159.304 | **2.51×** |
| 改后 | 2 | 3.269 | 63.40 ms | 158.008 | **2.49×** |

**核对推算**：Task 1.4 任务书给出的控制器推算（改前 ≈6.5×、改后需 ≈63 ms ⇒ ≈2.5×）与
本轮实测吻合：改前 6.44–6.51×（推算 6.5×，差 ≤1%），改后 2.49–2.51×（推算 2.5×，
差 ≤1%）。这就是这次整改要买的东西：**验收门从"要 6.5× 才能过"（分箱+并行撑不起的
要求）回到"要 ≈2.5× 就能过"（M8 教的东西本身能回答的问题）**。

#### 像素级"只有背景变了"的取证（肉眼验收之外再加一道闸）

`--dense 4000` @320×180，同一台机器、同 MSVC Debug 配置，改前 exe（HEAD 源码重建）与
改后 exe 各渲一张，逐像素比对（工具为一次性脚本，非仓库文件；注意 BMP 行跨度必须按
`((宽·24+31)//32)*4` 字节算，写错这个公式会把好帧读成"空帧"——本轮就差点被它骗过）：

```
$ python -I /tmp/hist.py cmp /tmp/t14_dbg_new2.bmp /tmp/t14_ab_old.bmp
A=C:/Users/User/AppData/Local/Temp/t14_dbg_new2.bmp B=C:/Users/User/AppData/Local/Temp/t14_ab_old.bmp ndiff=42263 bbox x[0,319] y[0,179]
  diffs inside HUD rows(y<=44): 5888  diffs elsewhere: 36375
  elsewhere diffs where A==SOLID: 36375 / 36375
```

- **全量集合等式（不是抽样）**：差异像素数 **42263 = 改后帧中底色像素的精确计数**（直方图
  top `((60,63,75), 42263)`，命令 `python -I /tmp/hist.py h ...` 可见），且每个差异像素在
  改后帧里都等于纯色底 `(60,63,75)`、旧帧对应像素均不等于它（旧帧该色计数 = 0）
  ⇒ 差异集合 D **等于**改后背景集合 S，`D == S`；没有任何球面/文字像素被改动。
- 球体与 HUD 逐字节相同：中心像素两帧同为 `(158,159,162)`；`distinct=822`（改后）vs
  `1053`（改前），少的 231 色就是渐变的行颜色。
- 肉眼（纪律④，Read 工具实看两帧 PNG）：改后仍是"贴着棋盘的球"——黑白棋盘四象限、
  顶冠红环带、底环蓝带、左上高光、HUD 三行都在，背景从蓝→金渐变变成纯深蓝灰；
  球的轮廓/缺口无变化。`--view overdraw --dense 4000` 中心像素 `(255,225,0)` = 色阶
  顶档（8 层覆盖），覆盖计数链路无恙。

#### 锚（改后全部重验，原始输出略见 Task 1.4 报告）

- 默认离屏帧 md5 `4d988faaa4e2541e85ed5e6a2f7ee214` 不变（Debug+MSVC+640×360，命令
  `./build/Debug/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --out X.bmp`）。
- 三条 golden 参考图未重生成、md5 不变（`e3b881c1…`/`1f767a11…`/`7ffdeca7…`），
  ctest ±1 门禁两侧全绿；m3 仍只由 ±1 判、md5 非门禁（`assets/golden/README.md:28-30`）。
- 用例数 **535 → 535 不变**（本轮没有断言依赖背景像素，无需改正，见 Task 1.4 报告
  §断言排查）；三侧（MSVC Debug / MSVC Release `--clean-first` / g++ `build-gcc`）
  零警告、ctest 全绿。

---

## ② 分箱与 tile pass 的形状

本节与 ③ 写于树 `50e7f4a`（计划（一）的终态）。`file:line` 是这一轮**逐个读过文件**得到的
（计划里的行号是快照，判据是 `grep -n` 内容锚）；③ 的命令输出全部是任务报告的逐字粘贴。

> ① 里"此刻 `--backend b` 尚不存在"是 Task 1.3 时点的记录。Task 4.4 起
> `--backend b [--threads N]` 已生效（`src/app/main.cpp:392-394, 517-519`），默认仍是 A。

### 一句话

```
BackendB::drawRange（backend_b.cpp:37）
  ├─ 几何阶段（单线程）：geometryPass → onAccepted = bin_.push(setup) + 计数
  ├─ tile pass（并行）：pool_->parallelFor(tileCount, 每 tile 三个 view + 逐 slot pixelPass)
  ├─ 屏障：parallelFor 末尾 waitDone()（返回时所有 tile 已完成）
  └─ merge：按 tile 索引顺序 → 12 个计数 + msRasterCpu；msRaster = tile pass 墙钟
```

几何与像素两个阶段各只有**一份**实现，A 与 B 都调它；坐标永远全帧，tile 只限制循环范围
（spec D4）。

### tile 尺寸与网格

- **`kTileSizePx = 32`**（`src/render/triangle_setup.h:13`；8×8 微 tile 归 M9，不是 M8）。
- **`TileGrid::forTarget(w, h)`**（`triangle_setup.h:22-27`）向上取整：`tilesX = (w+31)/32`、
  `tilesY = (h+31)/32` ⇒ 1280×720 是 40×23 = 920 格、320×180 是 10×6 = 60 格、160×90 是 5×3
  = 15 格（末行高 26，**边界 tile 不满**）。
- **`rangeOf`**（`triangle_setup.h:29-42`）：像素闭区间 → tile 闭区间，`valid()` 时夹进网格。
- `setupTriangle` 只在 `grid.valid()` 时写 `out.tileRange`（`src/render/triangle_setup.cpp:87`），
  其余（投影、extent 夹取、平面方程、接受判定）全依赖**全帧** `color.width/height`
  （`triangle_setup.cpp:37`）。A 传 `TileGrid{}`（`src/render/render_backend.cpp:46`），B 传
  `TileGrid::forTarget(...)`（`backend_b.cpp:61`）⇒ 两侧 setup 除 `tileRange` 外逐位相同。

### 分箱：TileBin

- **`PreparedTriangle`**（`src/render/tile_bin.h:25-28`）= `TriangleSetup`（全帧坐标）+ 一个
  `const PipelineState*`（状态用指针不拷贝：一个 draw call 里所有三角形共享同一份）。
- **`TileBin`**（`tile_bin.h:32`）= arena `std::vector<PreparedTriangle>`（`tile_bin.h:69`）
  + 每 tile 一个 slot 列表 `std::vector<std::vector<uint32_t>>`（`tile_bin.h:85`）+ 逐 tile
  条目数 `counts_`（`tile_bin.h:86`）。
- **`push`**（`src/render/tile_bin.cpp:38-70`）：整结构体恰好拷一次进 arena（`:43-45`）→
  `grid_.rangeOf(setup.extent)`（`:51`）→ 对每个覆盖 tile **追加** slot（`:64`，只有
  `push_back` ⇒ 保序）。空 extent / 无效网格：进 arena、不进任何箱、不崩（`:47-48`）。
- **保序是语义载体、不是加速结构**（`tile_bin.h:4-11`）："A 与 B 逐字节相同"的成立条件正是
  同一个像素看到的深度测试序列与 A 完全一致（含 `<=` 的"后画者赢"）。保序 / 不漏 / 不重三条
  各有用例钉。
- **跨 draw call 复用**：`begin` 只清条目、保留已分配缓冲（`tile_bin.cpp:15-27`）。
- **不用 counting sort**（`tile_bin.h:82-84`）：spec §6 已把它（一遍计数 + 前缀和 + 一遍填充，
  40 万条目规模下更快）记为 M9 选项；M8 的 920 个 bin 不值得为它把分箱变成两遍，还要在填充时
  重造每个 bin 的提交顺序——错一处的代价就是 A/B 不齐字节。
- **`trianglesRasterized` 在接受时计一次**（`backend_b.cpp:66-70`），不在 tile pass 逐 slot 计：
  跨 k 个 tile 的三角形会在 k 个 tile 各光栅化一遍，逐 slot 计会数成 k 次。

### 屏障在哪

- **每个 `drawRange` 内部完成"分箱 + tile pass + 一次屏障"**（spec D3；
  `src/render/backend_b.h:16-17`）：`pool_->parallelFor(tileCount, ...)`（`backend_b.cpp:86`）
  末尾 `waitDone()`（`src/render/thread_pool.h:121`）⇒ 返回时所有 tile 已**完成**（不是已提交）。
- **没有 app 可见的 `flush()`**：`drawRange` 自包含 ⇒ app 侧一行不改，也就没有"忘了 flush"这个
  新故障类（`backend_b.h:16-17`）。跨 draw call 的顺序由调用顺序保证，与 A 同。
- 边界（spec §3.2 记为已知边界，不是 M8 的债）：draw call 数很大时每调用一个屏障会成瓶颈，那时
  改整帧延迟分箱。密集夹具 DC=8 ⇒ 8 次分箱 + 8 次屏障。

### 线程池契约（`src/render/thread_pool.h`）

- **静态切分**：`chunks = min(count, workerCount())`（`thread_pool.h:91-94`），第 k 块 =
  `[⌊k·count/chunks⌋, ⌊(k+1)·count/chunks⌋)`（`:97-99`），块大小恒为 q 或 q+1（类注释
  `:34-45`）；不做工作窃取（spec §6 的已知边界）。
- **调用者线程也干活**：前 `chunks−1` 块投给 worker，**最后一块调用者自己跑**（`:102-120`）。
- **`workerCount()==1` ⇒ 内联**：`chunks==1` ⇒ 一次都不入队（`:101`；契约 2 `:25-30`）⇒ B@1
  与 A 的差别**只有分箱与 tile 切分**、没有线程 hop。注：`ThreadPool(1)` 仍建 1 个 worker 线程，
  但它在 `parallelFor` 里从头到尾拿不到活（`src/render/thread_pool.cpp:15-22`）。
- **析构 join、绝不 detach**（`thread_pool.cpp:47-58`；契约 3 `thread_pool.h:31-32`）：置停止
  标志 + `notify_all` + join 全部 worker。池跨帧存活、懒建：`setThreads` 丢掉旧池（析构即
  join），新池在下次 `drawRange` 才建（`backend_b.cpp:13-17, 56`）。
- **不支持嵌套 `parallelFor`**（会死锁；`thread_pool.h:53-57`）——B 的用法是"每个 tile 一个任务、
  任务内不再 parallelFor"，天然不触发。
- **单调用者假定**（`thread_pool.h:59-64`）：`pending_` 全池共享 + `doneCv_` 用 `notify_one()`，
  两个调用者线程会丢唤醒。BackendB 独占一个实例、由渲染线程串行发起每个 tile pass。
- `fn` 不许抛异常（`thread_pool.h:66-68`）。

### D4：几何只跑一次、坐标永远全帧（含否决方案）

**现在的形状**：`setupTriangle` 收的是**全帧** `ColorTarget`——投影用
`Viewport::fromColorTarget(target.color)`、extent 用全帧宽高夹取
（`src/render/geometry_pass.h:48, 61`），`grid` 只写 `setup.tileRange`。tile pass **不重算任何
setup 数字**，只用 `extent ∩ tileRect` 限制循环范围（`backend_b.cpp:58-61`）。
`forEachCoveredPixelIn`（`src/render/triangle_geom.h:92-114`）里 scissor 只收窄循环界
（`:94-98`），覆盖判定的输入仍是**全帧**像素中心 `(x+0.5, y+0.5)`（`:105`），`paint` 收到的也是
全帧坐标；`forEachCoveredPixel` 就是 `forEachCoveredPixelIn(g, g.extent, …)`（`:123-126`）⇒ A
的调用点与代码生成不变。

**否决方案（spec §3.3；计划 Review Focus 1）**：给每个 tile 一个局部原点、在 tile 坐标系里
**重算** edge function 与平面方程——这是真 GPU 的做法（M9 的微 tile 也会需要）。否决理由：
`f(x,y) = a·x + b·y + c` 在 x 平移后 c 变了，大坐标下浮点舍入不同 ⇒ 边缘像素的覆盖判定可能与
A 差一个像素 ⇒ **逐字节相同的锚当场作废**，而症状是"偶尔一个像素不对"，最难归因
（`src/render/render_target.cpp:87-88` 的 `DepthTarget::view` 注释已经写过这个恐惧）。M9 真要做
这件事时，必须同时接受"A/B 一致性从逐字节放宽到 ±1"——那是 M9 的产品决定，不是 M8 的。

**什么测试会抓到它**：计划 Review Focus 1 点名的是 Task 4.3 的 parity 用例（当时叫
`backend_b_at_one_thread_matches_a_byte_for_byte`，4.4 起改名
`backend_b_matches_a_byte_for_byte_at_every_thread_count`，
`tests/unit/test_backend_parity.cpp:318`）+ 变异"把插值坐标改成 `lx/ly`"。该变异实测 14 处断言级
红（逐字输出见 ③ 的变异 ①）。**如实说明**：真正"按 tile 局部原点重算 setup"的那条变异**没有
跑过**，报告里没有它的输出；跑过的是它的近亲——setup 不动、只把 `interpolateAt` 的坐标换成
tile 局部坐标。它证明的是"局部坐标一旦进了插值/判定，parity 会红"，**不是**"平移后 c 的舍入
差"本身；后者没有实测。

### D6：tile 寻址

- 三个 `view()` 语义一致：**偏移指针 + 局部坐标 + 跨度继承父缓冲** + Debug 断言 + Release 夹取
  （复审 I2：只有 assert 等于没做）。
  - `ColorTarget::view`（`src/render/render_target.cpp:43-63`）：pitch 单位是**字节** ⇒ 偏移
    `y0*(pitch/4)+x0`（`:58`），`v.pitch = pitch`（`:61`）。
  - `DepthTarget::view`（`:86-105`）：偏移 `y0*stride+x0`（`:100`），`v.stride = stride`（`:103`）。
  - `OverdrawTarget::view`（`:118-141`）：`values == nullptr`（本帧不计数）⇒ 返回空 view、
    **先于**断言（`:122`）；否则同语义（`:136, 139`）。
- **跨度继承是 tile 无锁的前提**（`src/render/render_target.h:33-40, 44-47`）：并行安全建立在
  "每个 tile 拿到互不重叠的子矩形"之上，而不是"记得加锁"之上。
- **全仓像素路径上唯一一处减法**：`const int lx = x - originX, ly = y - originY;`
  （`src/render/pixel_pass.h:49`）。A 的原点是 (0,0) ⇒ `lx==x`、`ly==y`（逐位不变）；B 之后
  所有 `read/write/add` 都用局部坐标。覆盖判定与插值仍用全帧 `px/py`（`pixel_pass.h:54-56`）。
- 为什么不给 view 加 `originX/originY` 字段让调用方继续用全帧坐标（spec §3.4）：那要求
  `view()` 的 `values` 不再偏移（否则双重偏移），会改掉 `DepthTarget::view` 已被测试钉住的
  语义；减法只写一处、配一条 round-trip 测试，比改三个类型的寻址约定便宜得多。
- tile pass 的三个 view 是**局部变量**，`state` 里的 `target` 指针不换成 view（几何阶段已经
  用完它，`backend_b.cpp:91-96`）；边界 tile 不满由 `tw = min(32, width − tileX)`、
  `th = min(32, height − tileY)` 决定（`backend_b.cpp:87-90`）。

**C9 关闭（M8.6）**：Task 2.1 的压缩转写只存在于 gitignored 任务报告；本节改为当前树
`--only color_view` / `--only overdraw_target` 的逐字输出，用例名与条数可直接复核
（`[skip]` 是 Debug 下越界夹取取证的分支，证据按 Task 0.1 先例在 Release 取）：
```text
[run] 6/583 个用例（过滤: color_view）
[case] color_view_round_trips_into_the_parent_buffer
[case] color_view_inherits_pitch_not_width
[case] color_view_clamps_out_of_range_requests
[skip] 越界 view 的夹取在 Debug 下被 assert 先行拦截，证据在 Release 取（Task 0.1 先例）
[case] color_view_clear_only_touches_its_own_pixels
[case] color_view_is_the_identity
[case] planView_falls_back_to_the_default_FS_for_color_view
[done] 6 个用例，失败 0 个
```
```text
[run] 4/583 个用例（过滤: overdraw_target）
[case] overdraw_target_add_saturates_at_255_and_does_not_touch_neighbours
[case] overdraw_target_addresses_by_stride_not_width
[case] overdraw_target_with_null_values_is_a_noop_not_a_crash
[case] overdraw_target_clear_zeroes_the_view_rect_only
[done] 4 个用例，失败 0 个
```

### D8/D9：每 tile 一份 FrameStats，按 tile 索引顺序 merge

- `std::vector<FrameStats> perTile(tileCount)`（`backend_b.cpp:84`）：每格**只由它自己的 tile
  任务写**（`:78-83, 97`）⇒ 无锁、无原子。不用原子是 `src/render/stats.h:9-10` 的房风（逐像素
  路径上原子是实打实的损失，而 tile 之间本来就不共享状态）。
- **per-tile 而不是 per-chunk**：`parallelFor` 给的是 **tile 索引**，chunk 边界随线程数变 ⇒
  per-chunk 会让 merge 顺序随线程数漂；per-tile + 按索引顺序 merge 才能保证 `msRasterCpu` 的
  求和顺序恒定、跨线程数逐位相同（`backend_b.cpp:80-83, 114`）。代价：920 × 144 B =
  132 480 B ≈ 129 KiB（`:83`）。
- **merge**（`backend_b.cpp:113-124`）：按 tile 索引顺序；每格的 `msRaster` 先汇进
  `msRasterCpu`（`:116`）、**置零**再 `merge`（`:119-120`，否则 `msRaster` 会变成 Σ 线程时间，
  违反 D9 的墙钟口径）；最后 `stats->msRaster += rasterWall.elapsedMs()`（`:122`）与
  `stats->msTotal += total.elapsedMs()`（`:123`，含屏障等待）。
- **`msRaster` = tile pass 墙钟**（`rasterWall` 在 join 前后各读一次，`backend_b.cpp:85, 122`）；
  **`msRasterCpu` = Σ 各 tile raster 墙钟**（聚合 CPU 时间，N 线程下 ≈ N×`msRaster`）⇒
  `msRasterCpu / msRaster ≈ 有效并行度`（`stats.h:52-60`）。A 侧两者**逐位相同**（同一次 lap 的
  同一个 double 加进两个字段，`render_backend.cpp:58-62`）。
- 消费者：`--bench` 的 `rasterCpu` 列（`src/app/main.cpp:470-474`）；B 下另打末次 draw call 的
  `bin entries N / tiles M`（`main.cpp:475-481`）；**HUD 第 4 行也打印 `CPU` 字段**（M8.5 终审
  Important 3：`src/app/scene.cpp` 的 `timingHudLine`，与 `--bench` 的 `rasterCpu` 同口径——
  spec D9 要求它出现在窗口里，而不只在离屏表里）。

### 唯一一份：`geometry_pass.h` / `pixel_pass.h`

- **几何阶段**：`geometryPass`（`src/render/geometry_pass.h:43-114`，header-only 模板），A
  （`render_backend.cpp:46`）与 B（`backend_b.cpp:64`）都调它；差别**只在回调**——A = 调
  `pixelPass` 写整帧 + `trianglesRasterized` + raster 段 lap；B = `bin_.push(setup)` +
  `trianglesRasterized`。线框边表也在这里单线程收集（`geometry_pass.h:105`，D7）⇒ 无竞争。
- **像素阶段**：`pixelPass`（`src/render/pixel_pass.h:41-90`，inline），A
  （`render_backend.cpp:51`）与 B（`backend_b.cpp:108`）都调它；差别**只在参数**——A 传整帧三个
  target + 原点 (0,0) + scissor = `setup.geom.extent`；B 传三个 tile view + 原点
  `(tileX,tileY)` + scissor = `tileRect`。
- **为什么必须唯一一份**：M5 `lex.h` 判例——逐字重复的逻辑块会各自悄悄漂移
  （`geometry_pass.h:4-7`；`pixel_pass.h:4-9`）。R-P31 的起因是评审指出：两份副本里
  `depthTest=false` / `depthWrite=false` / `fragmentShader==nullptr` / discard /
  `stats==nullptr` / `overdraw==nullptr` 六条分支在 parity 夹具里一条都没跑到，副本在这些分支上
  各自漂移不会被任何用例抓到。
- **残留**（4.3 报告"遗留疑虑 1"）：那六条分支现在只有一份实现，但 B 下仍无用例覆盖——等价靠
  "同一份代码"而不是测试；5.1 的矩阵（`test_backend_parity.cpp:384-419`）里也没有这类变体夹具。

---

## ③ A/B 一致性的六个变异验证

**本节的命令输出全部是三份任务报告的逐字粘贴**（Task 4.3 修复轮 / Task 4.4 / Task 5.1 及其
修复轮，各自的任务树），收尾这一轮**没有重跑变异**；判据是报告里的命令与输出本身。

### parity 用例断的是什么

`expectParity`（`tests/unit/test_backend_parity.cpp:249-314`）：同一场景函数分别跑 A 与
B@threads，然后比 **color / depth / overdraw 三块缓冲的字节**（`:286-289`；depth 用 `memcmp`
而不是 `==`，抓 −0.0/NaN）+ **12 个计数字段全等**（`expectCountsEqual`，`:220-245`：7 个三角形
计数 + 4 个片元计数 + `interpClampedCount`；计时字段不参与）。牙齿：A、B 各自
`fragmentsWritten > 0`（B 全空必红）、B 的逐 tile 数组格数 == 网格 tile 数且条目和 > 0（分箱真
发生）（`:270-283`）。

### Task 4.3 的六条变异（修复轮终态 `fcc39c8`）

报告小节原文："六条变异（全部断言级红，无 abort；逐条还原后 `grep -rn MUTATION src tests`
为空并重跑绿）"。①–④ 是第一轮的四条，⑤⑥ 是按 spec §5.2 补跑的两条。还原后的复跑命令是
`./build/Debug/soft_raster_tests.exe --only backend_b`。

**① `interpolateAt` 用 tile 局部坐标 `lx/ly`**（`pixel_pass.h`）⇒ 14 处红：

```
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: cube color 首差像素 (x=164,y=57) 字节73616 A=0x80 B=0x00
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: cube depth 首差像素 (x=164,y=57) 字节73616 A=0x12 B=0xEB
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:171  sa.fragmentsWritten == sb.fragmentsWritten  实际 4239  期望 2403  (0x0000108F vs 0x00000963)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:172  sa.fragmentsDepthRejected == sb.fragmentsDepthRejected  实际 0  期望 1836  (0x00000000 vs 0x0000072C)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:173  sa.fragmentsShaded == sb.fragmentsShaded  实际 4239  期望 2403  (0x0000108F vs 0x00000963)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: cube color 首差像素 (x=77,y=29) 字节18868 A=0x7F B=0x00
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: cube depth 首差像素 (x=71,y=30) 字节19484 A=0xDA B=0xDB
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:171  sa.fragmentsWritten == sb.fragmentsWritten  实际 1057  期望 621  (0x00000421 vs 0x0000026D)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:172  sa.fragmentsDepthRejected == sb.fragmentsDepthRejected  实际 0  期望 436  (0x00000000 vs 0x000001B4)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:173  sa.fragmentsShaded == sb.fragmentsShaded  实际 1057  期望 621  (0x00000421 vs 0x0000026D)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: bigtri color 首差像素 (x=87,y=3) 字节2268 A=0xFD B=0xFF
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: bigtri depth 首差像素 (x=87,y=3) 字节2268 A=0x9D B=0xE5
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: bigtri color 首差像素 (x=54,y=2) 字节1016 A=0xFE B=0xFF
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: bigtri depth 首差像素 (x=54,y=2) 字节1016 A=0x5E B=0x97
FAIL backend_b_at_one_thread_matches_a_byte_for_byte  (14 处断言失败)
[done] 1 个用例，失败 1 个
```

错插值改变 depth ⇒ 深度测试结果也变 ⇒ written/rejected 计数分裂；tile(0,0) 因 `lx==x` 仍对，
首差落在其他 tile。共面夹具这条变异下仍绿（单色四边形只换颜色，插值对坐标不敏感）。

**② 反转 tile 内 slot 顺序**（`backend_b.cpp`：`for (size_t i = slots.size(); i-- > 0;)`）⇒
立方体 ×2、大三角形 ×2 **仍绿**，只有共面夹具红（2 处）：

```
[parity] cube 320x180 msRaster=0.887500 msRasterCpu=0.877400
[parity] cube 160x90 msRaster=0.231100 msRasterCpu=0.227600
[parity] bigtri 160x90 msRaster=1.338500 msRasterCpu=1.335500
[parity] bigtri 100x70 msRaster=0.647000 msRasterCpu=0.644500
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: coplanar color 首差像素 (x=16,y=9) 字节5825 A=0xFF B=0x00
[parity] coplanar 160x90 msRaster=2.776600 msRasterCpu=2.773400
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: coplanar color 首差像素 (x=32,y=18) 字节23169 A=0xFF B=0x00
[parity] coplanar 320x180 msRaster=11.175300 msRasterCpu=11.165400
FAIL backend_b_at_one_thread_matches_a_byte_for_byte  (2 处断言失败)
[done] 1 个用例，失败 1 个
```

立方体可见面互不重叠、大三角形单片 ⇒ 顺序无关；共面四边形深度相等 ⇒ `<=` 后画者赢，反转 ⇒
先画者（红）赢 ⇒ color 的 G 通道 A=0xFF vs B=0x00。**顺序变异必须靠共面夹具**——这条结论
4.4、5.1 复测都复现了。

**③ 漏掉 `ly` 减法**（`pixel_pass.h`：`ly = y`）⇒ 三块缓冲全红，18 处，无 abort：

```
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: cube color 首差像素 (x=164,y=57) 字节73616 A=0x80 B=0x00
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: cube depth 首差像素 (x=164,y=57) 字节73616 A=0x12 B=0x00
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: cube overdraw 首差像素 (x=164,y=57) 字节18404 A=0x01 B=0x00
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: cube color 首差像素 (x=62,y=32) 字节20728 A=0x85 B=0x00
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: cube depth 首差像素 (x=62,y=32) 字节20728 A=0x8D B=0x00
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: cube overdraw 首差像素 (x=62,y=32) 字节5182 A=0x01 B=0x00
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: bigtri color 首差像素 (x=58,y=32) 字节20712 A=0xD2 B=0x00
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: bigtri depth 首差像素 (x=58,y=32) 字节20712 A=0x95 B=0x00
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: bigtri overdraw 首差像素 (x=58,y=32) 字节5178 A=0x01 B=0x00
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: bigtri color 首差像素 (x=31,y=32) 字节12924 A=0xC2 B=0x00
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: bigtri depth 首差像素 (x=31,y=32) 字节12924 A=0xE8 B=0x00
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: bigtri overdraw 首差像素 (x=31,y=32) 字节3231 A=0x01 B=0x00
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: coplanar color 首差像素 (x=16,y=32) 字节20545 A=0xFF B=0x00
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: coplanar depth 首差像素 (x=16,y=32) 字节20546 A=0x40 B=0x80
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: coplanar overdraw 首差像素 (x=16,y=32) 字节5136 A=0x02 B=0x00
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: coplanar color 首差像素 (x=32,y=32) 字节41089 A=0xFF B=0x00
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: coplanar depth 首差像素 (x=32,y=32) 字节41090 A=0x40 B=0x80
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: coplanar overdraw 首差像素 (x=32,y=32) 字节10272 A=0x02 B=0x00
FAIL backend_b_at_one_thread_matches_a_byte_for_byte  (18 处断言失败)
[done] 1 个用例，失败 1 个
```

tileY>0 的 tile 用全帧 y 当局部行 ⇒ 越出 view 高 ⇒ `contains()` 静默丢弃 ⇒ 那块留背景
B=0x00。（这条变异的**构建**会出 2 条 C4100 `originY` 未引用警告——那是变异本身的产物，最终树
三侧零警告。）

**④ per-tile merge 少跑最后一个**（`backend_b.cpp`）⇒ 纯统计 bug，像素缓冲仍相等，6 处计数红：

```
[parity] cube 320x180 msRaster=0.898600 msRasterCpu=0.885400
[parity] cube 160x90 msRaster=0.228800 msRasterCpu=0.226000
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:170  sa.fragmentsCovered == sb.fragmentsCovered  实际 6215  期望 5846  (0x00001847 vs 0x000016D6)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:171  sa.fragmentsWritten == sb.fragmentsWritten  实际 6215  期望 5846  (0x00001847 vs 0x000016D6)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:173  sa.fragmentsShaded == sb.fragmentsShaded  实际 6215  期望 5846  (0x00001847 vs 0x000016D6)
[parity] bigtri 160x90 msRaster=1.408000 msRasterCpu=1.324100
[parity] bigtri 100x70 msRaster=0.656000 msRasterCpu=0.653400
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:170  sa.fragmentsCovered == sb.fragmentsCovered  实际 18432  期望 17888  (0x00004800 vs 0x000045E0)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:171  sa.fragmentsWritten == sb.fragmentsWritten  实际 18432  期望 17888  (0x00004800 vs 0x000045E0)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:173  sa.fragmentsShaded == sb.fragmentsShaded  实际 18432  期望 17888  (0x00004800 vs 0x000045E0)
[parity] coplanar 160x90 msRaster=2.850800 msRasterCpu=2.765100
[parity] coplanar 320x180 msRaster=11.387000 msRasterCpu=11.375200
FAIL backend_b_at_one_thread_matches_a_byte_for_byte  (6 处断言失败)
[done] 1 个用例，失败 1 个
```

差额恰为末 tile 的片元贡献；像素缓冲仍相等（tile pass 照跑、只是 merge 漏了末格）⇒ 由计数断言
而非 memcmp 抓。立方体末 tile 是空角 ⇒ 立方体仍绿。

**⑤ spec §5.2：去掉一个 tile 的深度写**（`pixelPass` 临时加 `bool skipDepthWrite` 形参，B 传
`tileX == 32 && tileY == 0`；A 走默认 `false`）⇒ 4 处 depth 红，首差全部落在该 tile 内
（x∈[32,63]、y∈[0,31]）：

```
[parity] cube 320x180 msRaster=0.910400 msRasterCpu=0.898900
[parity] cube 160x90 msRaster=0.229400 msRasterCpu=0.226900
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: bigtri depth 首差像素 (x=63,y=27) 字节17532 A=0x6A B=0x00
[parity] bigtri 160x90 msRaster=1.341800 msRasterCpu=1.338900
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: bigtri depth 首差像素 (x=54,y=2) 字节1016 A=0x5E B=0x00
[parity] bigtri 100x70 msRaster=0.653500 msRasterCpu=0.651000
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: coplanar depth 首差像素 (x=32,y=9) 字节5890 A=0x40 B=0x80
[parity] coplanar 160x90 msRaster=2.802200 msRasterCpu=2.798900
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:119  断言不成立: coplanar depth 首差像素 (x=32,y=18) 字节23170 A=0x40 B=0x80
[parity] coplanar 320x180 msRaster=11.144400 msRasterCpu=11.130200
FAIL backend_b_at_one_thread_matches_a_byte_for_byte  (4 处断言失败)
[done] 1 个用例，失败 1 个
```

**A 未受影响**的证据：同一条变异下跑全套 `557 个用例，失败 1 个`，唯一的 FAIL 就是 parity 这条。
立方体两个分辨率仍绿，因为 golden 姿态下 tile (1,0) 里没有片元。

**⑥ spec §5.2：scissor 换成 `extent`**（B 传 `p.setup.geom.extent` 而不是 `tileRect`）⇒ 18 处
计数红（像素缓冲**仍逐字节相等**）：

```
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:170  sa.fragmentsCovered == sb.fragmentsCovered  实际 4239  期望 36104  (0x0000108F vs 0x00008D08)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:171  sa.fragmentsWritten == sb.fragmentsWritten  实际 4239  期望 36104  (0x0000108F vs 0x00008D08)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:173  sa.fragmentsShaded == sb.fragmentsShaded  实际 4239  期望 36104  (0x0000108F vs 0x00008D08)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:170  sa.fragmentsCovered == sb.fragmentsCovered  实际 1057  期望 5240  (0x00000421 vs 0x00001478)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:171  sa.fragmentsWritten == sb.fragmentsWritten  实际 1057  期望 5240  (0x00000421 vs 0x00001478)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:173  sa.fragmentsShaded == sb.fragmentsShaded  实际 1057  期望 5240  (0x00000421 vs 0x00001478)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:170  sa.fragmentsCovered == sb.fragmentsCovered  实际 6215  期望 93225  (0x00001847 vs 0x00016C29)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:171  sa.fragmentsWritten == sb.fragmentsWritten  实际 6215  期望 93225  (0x00001847 vs 0x00016C29)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:173  sa.fragmentsShaded == sb.fragmentsShaded  实际 6215  期望 93225  (0x00001847 vs 0x00016C29)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:170  sa.fragmentsCovered == sb.fragmentsCovered  实际 3018  期望 36216  (0x00000BCA vs 0x00008D78)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:171  sa.fragmentsWritten == sb.fragmentsWritten  实际 3018  期望 36216  (0x00000BCA vs 0x00008D78)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:173  sa.fragmentsShaded == sb.fragmentsShaded  实际 3018  期望 36216  (0x00000BCA vs 0x00008D78)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:170  sa.fragmentsCovered == sb.fragmentsCovered  实际 18432  期望 276480  (0x00004800 vs 0x00043800)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:171  sa.fragmentsWritten == sb.fragmentsWritten  实际 18432  期望 276480  (0x00004800 vs 0x00043800)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:173  sa.fragmentsShaded == sb.fragmentsShaded  实际 18432  期望 276480  (0x00004800 vs 0x00043800)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:170  sa.fragmentsCovered == sb.fragmentsCovered  实际 73728  期望 4423680  (0x00012000 vs 0x00438000)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:171  sa.fragmentsWritten == sb.fragmentsWritten  实际 73728  期望 4423680  (0x00012000 vs 0x00438000)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:173  sa.fragmentsShaded == sb.fragmentsShaded  实际 73728  期望 4423680  (0x00012000 vs 0x00438000)
FAIL backend_b_at_one_thread_matches_a_byte_for_byte  (18 处断言失败)
[done] 1 个用例，失败 1 个
```

scissor 换成 extent 后每个 tile 都遍历整只三角形的 extent，计数按 tile 数放大；越出 view 的读写
被 `contains()` 丢弃，所以三块缓冲不变。⇒ **这条变异只有计数字段能抓**，别把它误读成"缓冲比较
也能抓 scissor 错"（4.3 报告"遗留疑虑 3"）。

六条合起来（处数取自上面各块末尾的 FAIL 汇总行）：

| # | 变异 | 红在哪 | 抓不到的夹具 |
|---|---|---|---|
| ① | 插值用 tile 局部坐标 | 14 处：8 行 color/depth 首差 + 6 行计数（3 个字段 × 2 夹具） | coplanar（插值对坐标不敏感） |
| ② | 反转 tile 内 slot 顺序 | 2 处：只有 coplanar 的 color | cube ×2、bigtri ×2 |
| ③ | 漏 `ly` 减法 | 18 处：三块缓冲全红 | 无 |
| ④ | 末 tile 的 stats 不 merge | 6 处：纯计数 | cube（末 tile 是空角） |
| ⑤ | 去掉一个 tile 的深度写 | 4 处：depth，首差全在该 tile 内 | cube ×2（tile (1,0) 无片元） |
| ⑥ | scissor 换成 extent | 18 处：纯计数（缓冲仍相等） | 无 |

### Task 4.4 补的九条（多线程落地后；终态 `a27ad34`）

报告的表（逐字）：

| # | 变异 | 期望 | 实际 |
|---|---|---|---|
| ① | `parallelFor` 把前 `chunks-1` 块包成**一个任务**投给单个 worker | parity 仍绿（抓不到） | **全绿**：parity 3 条绿、b_stage 绿、全套 `560 个用例，失败 0 个` |
| ② | 所有 tile 共享**一个** `FrameStats`（不加锁；merge 仍按原口径累加 msRasterCpu） | 计数偶发红 | Debug **10/10 红**（每轮 42–47 行 FAIL）、Release **10/10 红**（37–40 行）；N=1 永不红 |
| ③ | `msRaster` 写成 Σ per-tile（不置零、不加 `rasterWall`） | `stage_timers...` 在 B 下红 | `b_stage_timers_partition_the_total` **2 处红**（N=2、N=all；N=1 绿），Debug 与 Release 同；parity 绿 |
| ④（补） | tile 内 slot 顺序反转 | 只有 coplanar 红 | 6 处红，全部 coplanar（@1/@2/@all 各 2 处）；twomats、dense 绿 |
| ⑤（补） | `setThreads` 忘了 `pool_.reset()` | set_threads 用例红 | 4 处红 |
| ⑥（补） | `setThreads` 退回 4.3 的"立刻建池" | set_threads 用例红 | 1 处红（`setThreads(0)` 后、draw 前读到 12 而不是 0） |
| ⑦⑧⑨（补） | 三个快照访问器各自退回"直接读 bin_" | 快照用例红 | 各 2 处红 |

逐字输出（最终树，Debug）：

```
--- m1: all chunks to one worker ---
[run] 3/560 个用例（过滤: backend_b）
[case] backend_b_matches_a_byte_for_byte_at_every_thread_count
[case] backend_b_bin_snapshot_describes_the_last_draw_call
[case] backend_b_set_threads_rebuilds_the_pool_on_the_next_draw
[done] 3 个用例，失败 0 个
[case] b_stage_timers_partition_the_total
[done] 1 个用例，失败 0 个
[done] 560 个用例，失败 0 个
  [reverted] diff hash OK 51193151a216153a67acfeb7844fec7e

--- m9: reverse slot order within a tile ---
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:162  断言不成立: coplanar@1 color 首差像素 (x=16,y=9) 字节5825 A=0xFF B=0x00
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:162  断言不成立: coplanar@1 color 首差像素 (x=32,y=18) 字节23169 A=0xFF B=0x00
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:162  断言不成立: coplanar@2 color 首差像素 (x=16,y=9) 字节5825 A=0xFF B=0x00
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:162  断言不成立: coplanar@2 color 首差像素 (x=32,y=18) 字节23169 A=0xFF B=0x00
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:162  断言不成立: coplanar@all color 首差像素 (x=16,y=9) 字节5825 A=0xFF B=0x00
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:162  断言不成立: coplanar@all color 首差像素 (x=32,y=18) 字节23169 A=0xFF B=0x00
FAIL backend_b_matches_a_byte_for_byte_at_every_thread_count  (6 处断言失败)
[done] 3 个用例，失败 1 个
  [reverted] diff hash OK 51193151a216153a67acfeb7844fec7e

--- m3: msRaster = sum of per-tile ---
[run] 1/560 个用例（过滤: b_stage）
[case] b_stage_timers_partition_the_total
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:489  断言不成立: ratio <= 1.05
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:489  断言不成立: ratio <= 1.05
FAIL b_stage_timers_partition_the_total  (2 处断言失败)
[done] 1 个用例，失败 1 个
[done] 3 个用例，失败 0 个
[done] 560 个用例，失败 1 个
  [reverted] diff hash OK 51193151a216153a67acfeb7844fec7e

--- m4 ---
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:433  b.threads() == 2  实际 4  期望 2  (0x00000004 vs 0x00000002)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:435  b.threads() == 2  实际 4  期望 2  (0x00000004 vs 0x00000002)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:439  b.threads() == 0  实际 4  期望 0  (0x00000004 vs 0x00000000)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:441  b.threads() == std::max(1u, std::thread::hardware_concurrency())  实际 4  期望 12  (0x00000004 vs 0x0000000C)
FAIL backend_b_set_threads_rebuilds_the_pool_on_the_next_draw  (4 处断言失败)
[done] 3 个用例，失败 1 个

--- m5 ---
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:439  b.threads() == 0  实际 12  期望 0  (0x0000000C vs 0x00000000)
FAIL backend_b_set_threads_rebuilds_the_pool_on_the_next_draw  (1 处断言失败)
[done] 3 个用例，失败 1 个

--- m6 ---
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:398  b.lastBinEntryCount() == 0  实际 15  期望 0  (0x0000000F vs 0x00000000)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:404  b.lastBinEntryCount() == 0  实际 15  期望 0  (0x0000000F vs 0x00000000)
FAIL backend_b_bin_snapshot_describes_the_last_draw_call  (2 处断言失败)
[done] 3 个用例，失败 1 个

--- m7 ---
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:399  b.lastTileCount() == 0  实际 15  期望 0  (0x0000000F vs 0x00000000)
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:405  b.lastTileCount() == 0  实际 15  期望 0  (0x0000000F vs 0x00000000)
FAIL backend_b_bin_snapshot_describes_the_last_draw_call  (2 处断言失败)
[done] 3 个用例，失败 1 个

--- m8 ---
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:400  断言不成立: b.lastTileEntryCounts().empty()
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:406  断言不成立: b.lastTileEntryCounts().empty()
FAIL backend_b_bin_snapshot_describes_the_last_draw_call  (2 处断言失败)
[done] 3 个用例，失败 1 个

--- m2: one shared FrameStats for all tiles (Debug, 10 runs) ---
red 10 / 10
FAIL line counts: 43 42 43 46 44 43 47 45 46 43
[run] 3/560 个用例（过滤: backend_b）
[case] backend_b_matches_a_byte_for_byte_at_every_thread_count
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:195  断言不成立: cube@2 fragmentsCovered  实际 4239  期望 4232
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:195  断言不成立: cube@2 fragmentsWritten  实际 4239  期望 4231
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:195  断言不成立: cube@2 fragmentsShaded  实际 4239  期望 4233
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:195  断言不成立: cube@2 fragmentsCovered  实际 1057  期望 1054
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:195  断言不成立: cube@2 fragmentsWritten  实际 1057  期望 1046
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:195  断言不成立: cube@2 fragmentsShaded  实际 1057  期望 1055
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:195  断言不成立: bigtri@2 fragmentsCovered  实际 6215  期望 6202
labels:       6 bigtri@2;      6 bigtri@all;      6 coplanar@2;      6 coplanar@all;      6 cube@2;      6 cube@all;      3 dense@2;      3 dense@all;      1 FAIL backend_b_matches_a_byte_for_byte_at_every_thread_count  (45 处断言失败);      3 twomats@all;
  [reverted] diff hash OK 51193151a216153a67acfeb7844fec7e
```

Release（最终树）：

```
--- m3: msRaster = sum of per-tile ---
[run] 1/559 个用例（过滤: b_stage）
[case] b_stage_timers_partition_the_total
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:489  断言不成立: ratio <= 1.05
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:489  断言不成立: ratio <= 1.05
FAIL b_stage_timers_partition_the_total  (2 处断言失败)
[done] 1 个用例，失败 1 个
[done] 3 个用例，失败 0 个
  [reverted] diff hash OK 51193151a216153a67acfeb7844fec7e

--- m2: one shared FrameStats for all tiles (Release, 10 runs) ---
red 10 / 10
FAIL line counts: 37 37 37 40 37 37 37 37 40 40
  [reverted] diff hash OK 51193151a216153a67acfeb7844fec7e
```

- 输出块按报告原文的 `m` 编号粘贴。与表的对应**按内容读**是 m1=①、m2=②、m3=③、m9=④、
  m4=⑤、m5=⑥，m6/m7/m8 是 ⑦⑧⑨ 三个访问器各一条（报告没有逐条给出 m 号；按输出内容分别是
  `lastBinEntryCount` / `lastTileCount` / `lastTileEntryCounts`）。
- **② 的敏感性是概率性的**：它依赖两个线程的 tile 任务在时间上重叠。本机（12 逻辑核）两种构建
  各 10 次全部红，但红的位置每次不同；N=1 永不红。单核机器、或 worker 启动慢到调用者已跑完
  自己那一块的场景下，它可能绿。
- **③ 只在 N≥2 有牙**：N=1 时各 tile 区间首尾相接、Σ ≈ 墙钟，与正确实现不可区分。
- 变异②第一版（顺手去掉 `msRasterCpu` 累加）会让 `msRasterCpu > 0` 确定性红——那是变异自身
  多改了一处，不是竞争的证据；上表数字全部来自"只改共享"之后。

### Task 5.1 补的六条（矩阵 + golden-under-B；首轮 `d4361fe`，修复轮 `50e7f4a`）

报告的表（逐字，首轮）：

| # | 变异 | 期望 | 实际 |
|---|---|---|---|
| ⑤ | `th = min(kTileSizePx, height - tileY)` → `th = kTileSizePx` | 160×90 的 parity 红 | **无杀伤力**：Debug 在 `view()` 断言上 abort（不算证据）；Release **全绿 563/0** |
| ⑥ | `renderGoldenSceneTextured` 默认参改成"总是用 BackendB"（`backend ? backend : &fallbackB`） | 抓不到 | **抓不到**：全套 564/0，m4 写盘 md5 仍是 `1f767a…` |
| ⑦（补） | 尾参被忽略：四个函数一律 `&fallbackA()` | golden-under-B 红 | 三条各 6 处红（`lastTileCount() == 60  实际 0`），全套 564/3 |
| ⑧（补） | 最后一个 tile 的 stats 不 merge（Review Focus 4） | 计数红 | 8 夹具用例红 18 处；**矩阵绿**（盲区，见遗留疑虑 2） |
| ⑨（补） | tile 内 slot 顺序反转（4.4 报告建议重跑） | 只有 coplanar 红 | 仍是只有 coplanar 红 6 处；矩阵绿 |
| ⑩（补） | per-tile stats merge 两次（Review Focus 4 的另一半） | 计数红 | **矩阵红 72 处**、8 夹具用例红 72 处，全套 564/2 |

**⑤：Debug（abort，不算证据）**

```
[run] 6/564 个用例（过滤: backend_b）
[case] golden_textured_under_backend_b_is_byte_identical_to_a
Assertion failed: x0 >= 0 && y0 >= 0 && w > 0 && h > 0 && x0 + w <= width && y0 + h <= height, file D:\code\soft-raster\src\render\render_target.cpp, line 47
[harness] SIGABRT: abort()（缺陷信号，立即失败）
test exit=3
```

**⑤：Release（全绿）**

```
[run] 6/563 个用例（过滤: backend_b）
[case] golden_textured_under_backend_b_is_byte_identical_to_a
[case] obj_golden_under_backend_b_is_byte_identical_to_a
[case] golden_lit_under_backend_b_is_byte_identical_to_a
[case] backend_b_matches_a_byte_for_byte_at_every_thread_count
[case] backend_b_bin_snapshot_describes_the_last_draw_call
[case] backend_b_set_threads_rebuilds_the_pool_on_the_next_draw
[done] 6 个用例，失败 0 个
[run] 1/563 个用例（过滤: parity_counters）
[done] 1 个用例，失败 0 个
[done] 563 个用例，失败 0 个
```

**⑥：抓不到（如实记录）**

```
[run] 3/564 个用例（过滤: golden_m）
[case] golden_m3_cube_matches_reference
[case] golden_m6_lit_sphere_matches_reference
[case] golden_m4_textured_cube_matches_reference
[done] 3 个用例，失败 0 个
[done] 564 个用例，失败 0 个
1f767a114a49d38c454448eec4465d51 *sr_tmp_bmp/t51_m6_g4.bmp
```

**⑦：尾参被忽略（golden-under-B 的牙）**

```
FAIL D:\code\soft-raster\tests\unit\test_golden_scene_textured.cpp:406  backendB.lastTileCount() == 60  实际 0  期望 60  (0x00000000 vs 0x0000003C)
FAIL D:\code\soft-raster\tests\unit\test_golden_scene_textured.cpp:407  断言不成立: backendB.lastBinEntryCount() > 0
（×3 档线程数）
FAIL golden_textured_under_backend_b_is_byte_identical_to_a  (6 处断言失败)
FAIL obj_golden_under_backend_b_is_byte_identical_to_a  (6 处断言失败)
FAIL golden_lit_under_backend_b_is_byte_identical_to_a  (6 处断言失败)
[done] 564 个用例，失败 3 个
```

**⑧ / ⑨ / ⑩（首轮）**

```
--- ⑧ 最后一个 tile 的 stats 不 merge
[run] 1/564 个用例（过滤: parity_counters）
[case] parity_counters_match_exactly_across_backends_and_thread_counts
[done] 1 个用例，失败 0 个                       ← 矩阵绿
FAIL backend_b_matches_a_byte_for_byte_at_every_thread_count  (18 处断言失败)
[done] 564 个用例，失败 1 个

--- ⑨ tile 内 slot 顺序反转
    FAIL …test_backend_parity.cpp:217  断言不成立: coplanar@1 color 首差像素 (x=16,y=9) 字节5825 A=0xFF B=0x00
    （coplanar@1/@2/@all 各 2 处，共 6 处）
FAIL backend_b_matches_a_byte_for_byte_at_every_thread_count  (6 处断言失败)
[done] 564 个用例，失败 1 个                     ← 矩阵绿（twomats/dense/litsphere 320×180 也抓不到）

--- ⑩ per-tile stats merge 两次
    FAIL …test_backend_parity.cpp:250  断言不成立: cube 320x180@1 fragmentsCovered  实际 4239  期望 8478
    FAIL …test_backend_parity.cpp:250  断言不成立: cube 320x180@1 fragmentsWritten  实际 4239  期望 8478
    FAIL …test_backend_parity.cpp:250  断言不成立: cube 320x180@1 fragmentsShaded  实际 4239  期望 8478
    （24 次运行 × 3 个字段 = 72 处）
FAIL parity_counters_match_exactly_across_backends_and_thread_counts  (72 处断言失败)
FAIL backend_b_matches_a_byte_for_byte_at_every_thread_count  (72 处断言失败)
[done] 564 个用例，失败 2 个
```

修复轮复验（终态 `50e7f4a`，矩阵补了 bigtri 之后）。**⑦ 尾参被忽略**：

```
$ ./build/Debug/soft_raster_tests.exe --only under_backend_b 2>&1 | head -14
[run] 3/564 个用例（过滤: under_backend_b）
[case] golden_textured_under_backend_b_is_byte_identical_to_a
    FAIL D:\code\soft-raster\tests\unit\test_util.h:122  backendB.lastTileCount() == expectTiles  实际 0  期望 60  (0x00000000 vs 0x0000003C)
    FAIL D:\code\soft-raster\tests\unit\test_util.h:123  断言不成立: backendB.lastBinEntryCount() > 0
    FAIL D:\code\soft-raster\tests\unit\test_util.h:122  backendB.lastTileCount() == expectTiles  实际 0  期望 60  (0x00000000 vs 0x0000003C)
    FAIL D:\code\soft-raster\tests\unit\test_util.h:123  断言不成立: backendB.lastBinEntryCount() > 0
    FAIL D:\code\soft-raster\tests\unit\test_util.h:122  backendB.lastTileCount() == expectTiles  实际 0  期望 60  (0x00000000 vs 0x0000003C)
    FAIL D:\code\soft-raster\tests\unit\test_util.h:123  断言不成立: backendB.lastBinEntryCount() > 0
FAIL golden_textured_under_backend_b_is_byte_identical_to_a  (6 处断言失败)
[case] obj_golden_under_backend_b_is_byte_identical_to_a
    FAIL D:\code\soft-raster\tests\unit\test_util.h:122  backendB.lastTileCount() == expectTiles  实际 0  期望 60  (0x00000000 vs 0x0000003C)
    FAIL D:\code\soft-raster\tests\unit\test_util.h:123  断言不成立: backendB.lastBinEntryCount() > 0
    FAIL D:\code\soft-raster\tests\unit\test_util.h:122  backendB.lastTileCount() == expectTiles  实际 0  期望 60  (0x00000000 vs 0x0000003C)
    FAIL D:\code\soft-raster\tests\unit\test_util.h:123  断言不成立: backendB.lastBinEntryCount() > 0
```

```
$ ./build/Debug/soft_raster_tests.exe | grep -E "^FAIL|^\[done\]"
FAIL golden_textured_under_backend_b_is_byte_identical_to_a  (6 处断言失败)
FAIL obj_golden_under_backend_b_is_byte_identical_to_a  (6 处断言失败)
FAIL golden_lit_under_backend_b_is_byte_identical_to_a  (6 处断言失败)
[done] 564 个用例，失败 3 个
```

**⑧ 最后一个 tile 的 stats 不 merge：矩阵现在自己红**：

```
$ ./build/Debug/soft_raster_tests.exe --only parity_counters 2>&1 | head -30
[run] 1/564 个用例（过滤: parity_counters）
[case] parity_counters_match_exactly_across_backends_and_thread_counts
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:243  断言不成立: bigtri 320x180@1 fragmentsCovered  实际 24856  期望 24796
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:243  断言不成立: bigtri 320x180@1 fragmentsWritten  实际 24856  期望 24796
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:243  断言不成立: bigtri 320x180@1 fragmentsShaded  实际 24856  期望 24796
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:243  断言不成立: bigtri 160x90@1 fragmentsCovered  实际 6215  期望 5846
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:243  断言不成立: bigtri 160x90@1 fragmentsWritten  实际 6215  期望 5846
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:243  断言不成立: bigtri 160x90@1 fragmentsShaded  实际 6215  期望 5846
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:243  断言不成立: bigtri 320x180@2 fragmentsCovered  实际 24856  期望 24796
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:243  断言不成立: bigtri 320x180@2 fragmentsWritten  实际 24856  期望 24796
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:243  断言不成立: bigtri 320x180@2 fragmentsShaded  实际 24856  期望 24796
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:243  断言不成立: bigtri 160x90@2 fragmentsCovered  实际 6215  期望 5846
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:243  断言不成立: bigtri 160x90@2 fragmentsWritten  实际 6215  期望 5846
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:243  断言不成立: bigtri 160x90@2 fragmentsShaded  实际 6215  期望 5846
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:243  断言不成立: bigtri 320x180@all fragmentsCovered  实际 24856  期望 24796
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:243  断言不成立: bigtri 320x180@all fragmentsWritten  实际 24856  期望 24796
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:243  断言不成立: bigtri 320x180@all fragmentsShaded  实际 24856  期望 24796
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:243  断言不成立: bigtri 160x90@all fragmentsCovered  实际 6215  期望 5846
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:243  断言不成立: bigtri 160x90@all fragmentsWritten  实际 6215  期望 5846
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:243  断言不成立: bigtri 160x90@all fragmentsShaded  实际 6215  期望 5846
FAIL parity_counters_match_exactly_across_backends_and_thread_counts  (18 处断言失败)
[done] 1 个用例，失败 1 个
test exit=1
```

全套（报告写的是 `grep -E "^FAIL|^\[done\]"` 的输出）：

```
FAIL backend_b_matches_a_byte_for_byte_at_every_thread_count  (18 处断言失败)
FAIL parity_counters_match_exactly_across_backends_and_thread_counts  (18 处断言失败)
[done] 564 个用例，失败 2 个
```

**⑨ tile 内 slot 顺序反转**（仍只有 coplanar 红，矩阵绿）：

```
$ ./build/Debug/soft_raster_tests.exe --only backend_b 2>&1 | head -14
[run] 6/564 个用例（过滤: backend_b）
[case] golden_textured_under_backend_b_is_byte_identical_to_a
[case] obj_golden_under_backend_b_is_byte_identical_to_a
[case] golden_lit_under_backend_b_is_byte_identical_to_a
[case] backend_b_matches_a_byte_for_byte_at_every_thread_count
    FAIL D:\code\soft-raster\tests\unit\test_util.h:81  断言不成立: coplanar@1 color 首差像素 (x=16,y=9) 字节5825 A=0xFF B=0x00
    FAIL D:\code\soft-raster\tests\unit\test_util.h:81  断言不成立: coplanar@1 color 首差像素 (x=32,y=18) 字节23169 A=0xFF B=0x00
    FAIL D:\code\soft-raster\tests\unit\test_util.h:81  断言不成立: coplanar@2 color 首差像素 (x=16,y=9) 字节5825 A=0xFF B=0x00
    FAIL D:\code\soft-raster\tests\unit\test_util.h:81  断言不成立: coplanar@2 color 首差像素 (x=32,y=18) 字节23169 A=0xFF B=0x00
    FAIL D:\code\soft-raster\tests\unit\test_util.h:81  断言不成立: coplanar@all color 首差像素 (x=16,y=9) 字节5825 A=0xFF B=0x00
    FAIL D:\code\soft-raster\tests\unit\test_util.h:81  断言不成立: coplanar@all color 首差像素 (x=32,y=18) 字节23169 A=0xFF B=0x00
FAIL backend_b_matches_a_byte_for_byte_at_every_thread_count  (6 处断言失败)
[case] backend_b_bin_snapshot_describes_the_last_draw_call
[case] backend_b_set_threads_rebuilds_the_pool_on_the_next_draw
```

```
$ ./build/Debug/soft_raster_tests.exe --only parity_counters 2>&1 | head -4
[run] 1/564 个用例（过滤: parity_counters）
[case] parity_counters_match_exactly_across_backends_and_thread_counts
[done] 1 个用例，失败 0 个
```

**⑩ per-tile stats merge 两次**：

```
$ ./build/Debug/soft_raster_tests.exe --only parity_counters 2>&1 | head -5
[run] 1/564 个用例（过滤: parity_counters）
[case] parity_counters_match_exactly_across_backends_and_thread_counts
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:243  断言不成立: cube 320x180@1 fragmentsCovered  实际 4239  期望 8478
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:243  断言不成立: cube 320x180@1 fragmentsWritten  实际 4239  期望 8478
    FAIL D:\code\soft-raster\tests\unit\test_backend_parity.cpp:243  断言不成立: cube 320x180@1 fragmentsShaded  实际 4239  期望 8478
$ ./build/Debug/soft_raster_tests.exe --only parity_counters 2>&1 | grep -cE "^    FAIL"
90
```

```
$ ./build/Debug/soft_raster_tests.exe | grep -E "^FAIL|^\[done\]"
FAIL backend_b_matches_a_byte_for_byte_at_every_thread_count  (72 处断言失败)
FAIL parity_counters_match_exactly_across_backends_and_thread_counts  (90 处断言失败)
[done] 564 个用例，失败 2 个
```

读法：

- **⑤ 无杀伤力**：机制是纵深防御——`view()` 在 Debug 断言（`render_target.cpp:47` 那条
  assert），Release 把高度夹回 26 行，`scissor ∩ extent` 又出不了目标（`setupTriangle` 已把
  extent 夹进目标）⇒ 没有任何像素写进邻居，parity 无从红。按 R-P37 **没有为了让它变红而削弱
  任何夹取**。
- **⑦ 的牙在分箱快照**：只比字节抓不到这条（A 与 B 本来就逐字节相同），所以三条 golden-under-B
  还断言**传进去的** `BackendB` 的 `lastTileCount() == 60` / `lastBinEntryCount() > 0`
  （`tests/unit/test_util.h:122-123`）——尾参被忽略时它一次 `drawRange` 都没跑过，报 0。
- **⑧ 的矩阵盲区与修复**：首轮矩阵（spec 的四个夹具都是居中物体，右下角 tile 一个片元都没有）
  在 ⑧ 下绿，由 8 夹具用例红 18 处；修复轮按控制器裁定给矩阵补了 bigtri
  （`test_backend_parity.cpp:404-405, 416-417`）⇒ 终态矩阵自己红 18 处。
- **⑨ 仍是只有 coplanar 红**：twomats / dense / litsphere / bigtri 都抓不到 slot 顺序（可见
  三角形互不重叠），矩阵在 ⑨ 下绿。
- **⑩**：终态矩阵红 90 处（30 次运行 × 3 个字段）、8 夹具用例红 72 处。
- 一次作废的运行（报告过程记录）：⑦ 第一轮脚本保留 mtime ⇒ MSBuild 没重编、读到上一条变异的
  旧二进制（输出"全绿"），作废后重跑。

### 三条抓不到的变异意味着什么

- **4.4 的 ①（把前 `chunks-1` 块包成一个任务投给单个 worker）⇒ 全套 560 条仍全绿**：parity 对
  **负载均衡不敏感**（每个 tile 仍恰好被处理一次、tile 内顺序不变）。这是好事，但也意味着
  **本套件里没有任何一条用例钉住"真的并行了几路"**——并行度只能由 `--bench` 的
  `rasterCpu / raster` 数字看，不靠断言（计时断言故意不钉比例）。
- **5.1 的 ⑤（tile 高度不夹取）⇒ Debug abort / Release 全绿 563/0**：挡住越界的是 `view()` 的
  断言/夹取与 `setupTriangle` 的 extent 夹取**这两层**，不是 parity 用例。Debug 的 abort 不算
  证据（验证纪律①）。结论不是"这条变异无害"，而是"它被纵深防御挡在用例之前"。
- **5.1 的 ⑥（golden 默认参总是用 BackendB）⇒ 全套 564/0、m4 写盘 md5 仍是 `1f767a…`**：
  **golden 锚不能区分 A 与 B**（B 与 A 本来就逐字节相同）；区分它们的是 parity 测试本身。
  把默认后端换成 B 而 golden 全绿，是锚的盲区，不是"B 被 golden 验过了"。

### 终态

三侧全套（5.1 修复轮报告逐字；每侧 `grep -Ein "warning|error"` 输出 0 行）：

```
=== MSVC Debug
build exit=0
    Start 1: unit
1/1 Test #1: unit .............................   Passed    3.04 sec

100% tests passed out of 1
[done] 564 个用例，失败 0 个
=== g++
build exit=0
    Start 1: unit
1/1 Test #1: unit .............................   Passed    3.01 sec

100% tests passed out of 1
[done] 564 个用例，失败 0 个
=== MSVC Release (--clean-first)
build exit=0
    Start 1: unit
1/1 Test #1: unit .............................   Passed   11.76 sec

100% tests passed out of 1
[done] 563 个用例，失败 0 个
```

用例数 **MSVC Debug 564 / MSVC Release 563 / g++ 564，失败 0**（起点 514，spec §1 的基线；
Release 恒少 1 是既有 Debug-only 用例）。

锚（5.1 修复轮报告逐字，Debug 与 Release）：

```
4d988faaa4e2541e85ed5e6a2f7ee214 *sr_tmp_bmp/t51fix_Debug_a.bmp
4d988faaa4e2541e85ed5e6a2f7ee214 *sr_tmp_bmp/t51fix_Debug_anchor.bmp
4d988faaa4e2541e85ed5e6a2f7ee214 *sr_tmp_bmp/t51fix_Debug_b8.bmp
3b292a91cc297b803f3e113ac245cae8 *sr_tmp_bmp/t51fix_Debug_g3.bmp
1f767a114a49d38c454448eec4465d51 *sr_tmp_bmp/t51fix_Debug_g4.bmp
7ffdeca771d7cc41a4c60fbb7a347bfc *sr_tmp_bmp/t51fix_Debug_g6.bmp
4d988faaa4e2541e85ed5e6a2f7ee214 *sr_tmp_bmp/t51fix_Release_a.bmp
4d988faaa4e2541e85ed5e6a2f7ee214 *sr_tmp_bmp/t51fix_Release_anchor.bmp
4d988faaa4e2541e85ed5e6a2f7ee214 *sr_tmp_bmp/t51fix_Release_b8.bmp
3b292a91cc297b803f3e113ac245cae8 *sr_tmp_bmp/t51fix_Release_g3.bmp
1f767a114a49d38c454448eec4465d51 *sr_tmp_bmp/t51fix_Release_g4.bmp
7ffdeca771d7cc41a4c60fbb7a347bfc *sr_tmp_bmp/t51fix_Release_g6.bmp
e3b881c12c47aa8fc61d045152af3862 *assets/golden/m3_cube.bmp
1f767a114a49d38c454448eec4465d51 *assets/golden/m4_textured_cube.bmp
7ffdeca771d7cc41a4c60fbb7a347bfc *assets/golden/m6_lit_sphere.bmp
```

- 默认离屏帧、`--backend a`、`--backend b --threads 8`：Debug 与 Release 都是
  `4d988faaa4e2541e85ed5e6a2f7ee214`。
- 三张参考图未重生成：报告同节记 `git status --short assets/` 为空。
- m3 写盘 md5 `3b292a91…` ≠ 参考图 `e3b881…`（差 2 字节各 ±1）是 M3 期既有现象（m3 只由 ±1
  门禁判，md5 不是它的门禁），与 M8 无关。

收尾这一轮的只读复核（2026-12-12，HEAD `50e7f4a`）：

```
$ md5sum assets/golden/*.bmp
e3b881c12c47aa8fc61d045152af3862 *assets/golden/m3_cube.bmp
1f767a114a49d38c454448eec4465d51 *assets/golden/m4_textured_cube.bmp
7ffdeca771d7cc41a4c60fbb7a347bfc *assets/golden/m6_lit_sphere.bmp
```

### 终审修复波后的终值

终审修复波（2026-12-12；`--threads` 256 / `--dense` 2000000 上限、golden 写盘接 B、HUD 第 4 行的
`CPU` 字段）之后重跑三侧全套与锚，数字如下（命令与逐字输出见
`.superpowers/sdd/2026-11-30-soft-raster-m8-tiled-mt-core/final-fix-report.md`）：

- 用例数 **MSVC Debug 567 / MSVC Release 566 / g++ 567，失败 0**（相对 564/563/564 各 +3）。
- 默认离屏帧与 `--backend b --threads 8`（640×360）：都是
  `4d988faaa4e2541e85ed5e6a2f7ee214`。
- `--backend a --golden-write-textured` 与 `--backend b --threads 4 --golden-write-textured`
  都写出 `1f767a114a49d38c454448eec4465d51`；`[golden]` 行分别打印 `后端 a（scalar）` 与
  `后端 tiled`（这条打印是"写盘路径真的接了后端"的可观察证据）。
- 三张参考图 md5 与上面只读复核相同，`git status --short assets/` 为空。

---

## ④ 性能矩阵与观察者效应（spec §5.5 / #4、C7）

### A/B × 线程数（Release MSVC，`a701eed`，`--bench 60 --dense 100000` @1280×720）

命令模板（每条只换后端参数）：

```bash
./build/Release/soft-raster.exe --bench 60 --dense 100000 --width 1280 --height 720 --out sr_tmp_bmp/m86_a.bmp
```

| 后端/线程 | 整帧 ms/帧 | **fps（整帧）** | 三角形/秒 | 片元/秒 | VS | clip | setup | raster | rasterCpu | total | bin entries / tiles |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| A | 136.858 | **7.31** | 733 256 | 5 564 856 | 6.367 | 10.925 | 12.756 | 102.817 | 102.817 | 132.865 | n/a |
| B@1 | 139.695 | 7.16 | 718 365 | 5 451 842 | 7.329 | 10.873 | 12.459 | 104.841 | 104.558 | 135.614 | 6376 / 920 |
| B@2 | 91.535 | 10.92 | 1 096 324 | 8 320 260 | 7.551 | 11.547 | 12.345 | 55.806 | 103.702 | 87.365 | 6376 / 920 |
| B@4 | 92.517 | 10.81 | 1 084 687 | 8 231 947 | 9.803 | 11.069 | 12.550 | 54.838 | 104.613 | 88.374 | 6376 / 920 |
| B@auto（12 逻辑核） | 57.924 | **17.26** | 1 732 477 | 13 148 177 | 7.553 | 11.826 | 12.459 | 21.752 | 107.024 | 53.694 | 6376 / 920 |

**overdraw 比 = 着色片元/覆盖像素 = 761 595 / 111 020 = 6.86**（五个配置相同：夹具与画面逐字节
相同，只有时间/并行度在变）。覆盖像素数的取证：Release `--offscreen --dense 100000 --view overdraw`
写出的 BMP，在 HUD 以下（y ≥ 60）统计非纯黑像素 = 111 020；内层先画 ⇒ 覆盖片元全部着色
⇒ `fragmentsShaded` 可当分子。这个数同时复核了 R-P17 的轮廓面积预估（≈111k）。

- **门**：A 7.31 < 15 fps；B@auto 17.26 ≥ 15 fps——spec §5.6 的 G3 在验收夹具上成立。
- B@1 比 A 略慢（+2.8 ms）：分箱 + tile 切分的固定成本；同口径 `rasterCpu ≈ raster`。
- **B@4 不比 B@2 快**（10.81 vs 10.92）：静态块切分按 tile 索引连续分段，4 段里上下两段
  大部分是空 tile、中间两段承担主要工作 ⇒ 有效并行度只有 ~2。这正是 spec §6 记录的
  "静态块切分在 tile 工作量极不均匀时有长尾"的实测；动态窃取归 M9+，M8 不改。
- B@auto 的 `rasterCpu / raster = 107.024 / 21.752 ≈ 4.9`：12 逻辑核没有线性扩展，
  瓶颈在几何阶段（单线程 ~32 ms）与内存/调度；这个比值就是"并行度被吃到多少"的直接读数。

### 观察者效应重测

M6 的结论是"在 12–24 三角形/帧下计时开销可忽略（−0.1%）"，但它同时写明"结论随三角形数线性
失效，M8 必须重测"。本节用**同一棵树**（`a701eed`）的 Release 构建测两组：正常构建，以及把
render 侧分阶段/每 tile 计时编译出去的临时构建（`SR_TIMING_OFF`；app 的帧秒表仍是真 `Timer`，
所以 `[offscreen]` 平均仍是墙钟）。临时工作树测完即删，未提交回主树。

命令（A；B@auto 把后端参数换成 `--backend b --threads 0`，每档跑 3 次取平均）：

```bash
./build/Release/soft-raster.exe --bench 60 --dense 100000 --width 1280 --height 720 --out sr_tmp_bmp/obs_on_a_1.bmp
```

| 配置 | 计时 ON 平均（3 次，ms/帧） | 计时 OFF 平均（3 次，ms/帧） | Δ | Δ 占 ON |
|---|---|---|---|---|
| A @ `--dense 100000` | **137.505**（136.712–138.847） | **132.002**（130.053–135.634） | 5.503 ms | **4.0%** |
| B@auto 同夹具 | **56.809**（56.742–56.924） | **51.749**（51.475–52.275） | 5.060 ms | **8.9%** |

- **结论**：在高密度夹具上，观察者效应**不再可忽略**——A 约 4%，B 约 9%。`--bench` 的交货数字
  包含这部分开销；15 fps 门是在计时 ON 下过的（B@auto 17.26 fps），所以门本身是保守的。
- **量级对账**：A 每帧约 10 万个三角形 × 4 次 lap（VS/clip/setup/raster）= 40 万次读时钟；
  B 的几何阶段每三角形 3 次 lap = 30 万次，再乘 920 tile × 8 DC 的每 tile 2 次读
  （14 720 次/帧）。按 QPC 约 20–30 ns/次估算，量级正好落在 5–10 ms；与实测差值一致。
- **B 的百分比更高**不是噪声的方向性错误：B 的墙钟基数小（~57 ms vs A ~137 ms），同样的
  5 ms 绝对开销占比自然翻倍。
- **OFF 构建的实际形状**（2026-12-12，临时工作树；与计划里"全局 stub Timer"不同，否则
  app 的帧秒表也会归零、`[offscreen]` 变 0）：只把 **render 侧** 的 `Timer` 替换成
  `StatsTimer`，`main.cpp` 的 `frameTimer` 仍是真 `Timer`。片段：
  ```cpp
  // src/bench/stats_timer.h（仅临时工作树）
  #ifdef SR_TIMING_OFF
  class StatsTimer { public: StatsTimer()=default; double elapsedMs() const { return 0.0; }
                      double lapMs() { return 0.0; } void restart() {} };
  #else
  using StatsTimer = Timer;
  #endif
  // render_backend.cpp / backend_b.cpp / geometry_pass.h：Timer -> StatsTimer
  // CMakeLists.txt：add_compile_definitions(SR_TIMING_OFF)
  ```
- **OFF 原始跑数**（每档 3 次 60 帧，`[offscreen] 平均 ms/帧`）：
  A ON 136.956 / 136.712 / 138.847；A OFF 135.634 / 130.318 / 130.053；
  B@auto ON 56.761 / 56.924 / 56.742；B@auto OFF 51.475 / 51.496 / 52.275。
  临时工作树测完已 `git worktree remove`，本节的 patch 片段是重建方法；原始 stdout 未单独存档（见终审 M11）。

### M8.6 计划（二）后的终值

计划（二）（TILEBIN、N 键梯子、isfinite、SetCapture、性能表/观察者效应、文档重锚）完成后，
在最终树（2026-12-12，计划（二）分支 tip）重跑三侧与锚：

- **用例数**：MSVC Debug **583/0**、MSVC Release **582/0**、g++ **583/0**（Debug/Release 的 1 条差异
  是 `test_texture.cpp` 的 `texture_concurrent_out_of_range_samples_keep_exact_count` 在 Release 下被 `#ifndef NDEBUG` 整条编译掉（lit 门禁在 Release 仍注册并打印 `[skip]`，不改变条数）；Release 的 `color_view_clamps` `[skip]` 计数 = 0）。
- **离屏帧**：`--backend a` 与 `--backend b --threads 8`（640×360）都是
  `4d988faaa4e2541e85ed5e6a2f7ee214`。
- **三张参考图**：`e3b881…` / `1f767a…` / `7ffdeca…`，`git status --short assets/` 为空。
- **性能门**：Release `--bench 60 --dense 100000` @1280×720：A **7.31 fps** < 15；B@auto
  **17.26 fps** ≥ 15；A/B × {1,2,4,auto} 与观察者效应见 §④。窗口冒烟
  `--dense 100000 --backend b --threads 4 --auto-close 120` 退出 0。
- **TILEBIN 的机器可测半边**（2026-12-12 实测，Debug，640×360，默认立方体）：
  A 下 `--view tilebin` 与 `--view color` 在 HUD 以下（y ≥ 60）逐像素相同（639 种颜色、diff = 0
  ⇒ sink 确实是恒等，没有画假图）；B@4 下同一视图只有 3 种颜色（黑 + 两档色阶），说明 tile
  网格真的按 bin 密度上色。标签文字与 N 键肉眼门已由产品方确认通过。
- **肉眼门**：spec §5.8 的四项（N 键梯子、TILEBIN 的 A 下 `NO BINS`、dense 下 B 键文案、
  右键捕获）已由产品方 **2026-12-12 确认通过**；本节其余数字均为机器实测。

---

## 交接账销账（spec §4 的 14 行，M8 最终）

**计划（一）关闭 8 条**（#1、#2、#5、#6、#7、#9、#10、#11）；#3 无需改动；**计划（二）关闭
#4、#8、#12、#13、#14**。行标题取自 spec §4 的表；"落点"列只列当前树亲眼确认存在的代码/用例。

| # | 来源 | 内容（spec §4 原文） | 最终处置 | 落点 |
|---|---|---|---|---|
| 1 | M6 #1 | `Texture::outOfRangeTexelSamples` 非原子 `mutable` | **已关闭**（计划一） | `src/render/texture.h:53`（`std::atomic<int64_t>`） |
| 2 | M6 #2 | 逐三角形 `FrameStats` 写入 | **已关闭**（计划一） | `src/render/backend_b.cpp`（每 tile 一份 + 按索引 merge） |
| 3 | M6 #3 | `goldenLitRig`/`litDefaultMaterialShade` 可直接共享 | 无需改动 | — |
| 4 | M6 #4 | 观察者效应结论随三角形数失效 | **已关闭**（计划二 ④） | 本节 ④；A 4.0% / B 8.9% |
| 5 | M7 ⑥.1 | `g_overdraw`/`g_wireBuf` 单线程应用状态 | **已关闭**（计划一） | `src/render/geometry_pass.h:105`；`src/app/main.cpp` 的 g_overdraw/g_tileCounts |
| 6 | M7 ⑥.2 | `OverdrawTarget` 没有 `view()` | **已关闭**（计划一） | `src/render/render_target.cpp:118-141` |
| 7 | M7 ⑥.3 | `whollyOutside` 忽略 `Viewport::x/y` 偏移 | **已关闭**（计划一） | `src/render/wireframe.cpp:31`；`tests/unit/test_wireframe.cpp:496` |
| 8 | M7 ⑥.4 | tile bin 可视化推后 | **已关闭**（计划二） | `src/app/view_mode.h:24`；`src/render/sink.cpp:76`；`tests/unit/test_sink.cpp` 的 tilebin_* 三条；快照口径 = **最后一次 drawRange**，`--dense` 的 8 次 DC 下显示最外层壳的分箱，不是整帧累计 |
| 9 | M7 开工前 #1 | `overdraw_target_addresses_by_stride_not_width` 写死 `i < 24` 与两处裸 `2*6+2` | **已关闭**（计划一） | `tests/unit/test_render_target.cpp:276` |
| 10 | M7 开工前 #2 | `whollyOutside` 只测两侧 + 防御分支无用例 | **已关闭**（计划一） | 同 #7 |
| 11 | M7 开工前 #3 | overdraw 色阶用例画布写死 16、与 `kOverdrawRampTop` 潜在耦合 | **已关闭**（计划一） | `tests/unit/test_sink.cpp:119, 140` |
| 12 | M7 顺带 #4 | `pan` 的退化守卫不挡 `+inf` | **已关闭**（计划二） | `src/scene/camera.h:81`；`fit.h:47`；`transform.h:20`；用例 `pan_with_infinite_fov_does_nothing` 等 3 条 |
| 13 | M7 顺带 #5 | `%5` 魔数 | **已关闭**（计划二） | `src/app/view_mode.h:24` 的 `kViewModeCount`；`nextViewMode`（`view_mode.cpp:39`）；用例 `next_view_mode_cycles_all_six_and_skips_normal_under_dense` |
| 14 | M7 顺带 #6 | 左右键共用单条 `SetCapture` | **已关闭**（计划二） | `src/app/input.h:26`；`win32_window.cpp:171,184`；用例 `capture_is_released_only_when_both_buttons_are_up` |

### 计划（二）的 C1–C9 表

| # | 条目 | 状态 | 落点/证据 |
|---|---|---|---|
| C1 | `--dense` 下 V 仍进 NORMAL | **已关闭** | `nextViewMode`（`view_mode.cpp:39`）；`next_view_mode_cycles_all_six_and_skips_normal_under_dense` |
| C2 | dense 下 B 键文案偏乐观 | **已关闭** | `backfacesToggleMessage`（`scene.cpp:300`）；`backfaces_toggle_message_is_honest_under_dense` |
| C3 | `main.cpp` "自铺 golden 背景"假注释 | **已关闭**（计划一终审修复波） | 现有注释"自清深度、不自铺背景" |
| C4 | notes §① `depth.clear ×2` 口径 | **已关闭** | 本节上方 R-P24 段：第二次是契约保留的幂等重复 |
| C5 | 像素闸"抽样+计数"措辞 | **已关闭** | §① 像素级取证：全量 `D == S`，旧帧底色计数 0 |
| C6 | = spec #12/#13/#14 | **已关闭** | 见上表 12/13/14 |
| C7 | 性能表、观察者效应、肉眼门、文档重锚 | **机器项与肉眼门均已关闭（产品方 2026-12-12 确认）** | 本节 + Task 8 的 README/guide/spec；肉眼门四项见最终消息 |
| C8 | 用例 4 的"跨度膨胀族会先越界写"假注释 | **已关闭** | `tests/unit/test_render_target.cpp:196-199`（算术改正：165/210 < 280，界内错误像素） |
| C9 | 变异取证是压缩转写 | **已关闭** | ② 末尾的当前树逐字输出（`color_view`/`overdraw_target`） |

---

## 待补

无。②、③、④ 与交接账销账均已在计划（一）/（二）落地；肉眼门四项已由产品方 2026-12-12
确认通过，不计入"待补"（它们是验收，不是未完成的实现）。
