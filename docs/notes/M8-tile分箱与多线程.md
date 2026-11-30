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
  + goldenBackground 纯色背景（R-P19 互斥旗标表把会被无声吞掉的旋钮全报错，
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
