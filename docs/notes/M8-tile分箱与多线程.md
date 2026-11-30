# M8 — tile 分箱与多线程（进行中）

这一篇的每条数字都是**命令输出的粘贴**（M7 引用计数教训：数字是快照，判据是命令）。
测量时的树 = `be6af55`（本文件随该树之后的第一个提交入库，其间无代码改动）。
后续小节（分箱形状、A/B 一致性、观察者效应）由 M8 计划（一）/（二）填入，见文末待补清单。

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
  ——所以离屏路径用 `[dense]` 行打印**实测**提交数/帧（`src/app/main.cpp:398-406`），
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
  `src/app/cmdline.cpp:85-94,407-444`）。相机对**最外层壳的包围盒**做 fit ⇒ 外层轮廓占屏
  ≈12%（R-P17 的推导在 `dense_scene.cpp:74-84`，本节实测会回头核对它）。

### 测量条件

- **构建标识原文**（程序自己打印的，非 `--version`——本程序没有该旗标；串来自
  `sr::buildInfoString()`，`src/version.cpp:30-37`，定义注入点 `CMakeLists.txt:59-62`，
  出现在每条离屏输出的 `[offscreen]` 第一行，`src/app/main.cpp:394`）：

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
  `--backend b` 尚不存在，窗口路径会打"现在总是用标量后端 a"提示，`src/app/main.cpp:439-441`）。
- 每个预算 **`--bench 60` 跑两次**（`--bench N` 隐含离屏并令 frames=N，
  `src/app/cmdline.cpp:250-259`；不开窗口模式——前一任务实测窗口+overdraw 会超时）。

### 计时口径（先读真源再换算）

README `计时口径三行`（`README.md:54-56`，真源 `src/render/stats.h:31-38`）+ 两处打印点
（`[offscreen]` 平均 `src/app/main.cpp:395-397`，`[bench]` 表 `:421-427`）：

- `[bench]` 的 `total` = **drawRange 时间**（VS/clip/setup/raster 四段划分它，不含别的）；
- `[offscreen]` 的 `平均 ms/帧` = **整帧时间**（`frameTimer` 包住整个 `renderFrame`：
  两次全屏底色 + HUD + sink + 夹具绘制，`src/app/main.cpp:370-379`）；
- **fps 一律用整帧口径换算**；drawRange 口径只用于阶段分解。写图（`out.bmp`）在
  `total.elapsedMs()` 取完之后才发生（`:381-385`），**两个口径都不含写图**。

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
那个常数：改前 ≈40.2–42.2 ms，改后 ≈2.1–3.3 ms（余下的是纯色 clear + `depth.clear` ×2 +
HUD/统计这些每帧必需项，`renderFrame` 的 clear **仍在**、不是冗余）。常数税对预算不敏感：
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

- 差异像素数 **42263 = 改后帧中底色像素的精确计数**（直方图 top `((60,63,75), 42263)`，
  命令 `python -I /tmp/hist.py h ...` 可见）——即差异**恰好**是背景像素的集合。
- 每个差异像素在改后帧里都等于纯色底 `(60,63,75)` ⇒ 没有任何球面/文字像素被改动。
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

## 待补

以下小节由 M8 计划（一）（分箱与 Backend B）/（二）（A/B 对照与一致性）实施时填入，
数字同样必须带可整行粘贴的复现命令：

- **② 分箱与 tile pass 的形状**：tile 尺寸、分箱数据结构、屏障位置与为什么。
- **③ A/B 一致性六个变异**：`fragmentsCovered/Written/DepthRejected/Shaded` 四计数 +
  像素级比对的变异覆盖清单。
- **④ 观察者效应重测**：stats 聚合改"每线程一份 + merge"后（`stats.h:9-10` 的预告），
  热路径读时钟次数与 fps 的复测。
- **⑤ 交接账关闭情况**：spec §10.1 各门与 R-P15/P17/P18/P19/P21a 的逐条销账。
