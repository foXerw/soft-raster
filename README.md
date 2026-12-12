# soft-raster

纯 CPU 软件光栅化渲染器。C++20，零第三方渲染依赖，运行在 Windows 实时窗口里。

这是一个**学习项目**：目标不是做一个引擎，而是把实时渲染管线的每一步亲手实现一遍并且真正理解——
顶点变换、齐次裁剪、透视投影、视口映射、三角形 Setup、覆盖判定、属性插值、深度测试、纹理采样、
光照着色，以及"为什么 CPU 要按 tile 渲染才能并行"。

- 设计文档：[`docs/superpowers/specs/2026-11-21-soft-raster-design.md`](docs/superpowers/specs/2026-11-21-soft-raster-design.md)
- 实施计划：[`docs/superpowers/plans/2026-11-21-soft-raster-m0-m3.md`](docs/superpowers/plans/2026-11-21-soft-raster-m0-m3.md)
- 学习笔记：[`docs/notes/`](docs/notes/README.md)（M0–M10 索引；每个里程碑一篇"为什么"）

## 构建

```bash
cmake -S . -B build
cmake --build build --config Debug
ctest --test-dir build -C Debug --output-on-failure
```

主构建路径是 CMake + Visual Studio 2022（`cl` 不在普通 shell 的 PATH，VS 生成器会自己找到它）。
核心库与测试也能用 MSYS2 g++ 配置编译，但这台机器上 `make` 与 `g++` 不在同一个环境，
需要把三处都指明：

```bash
cmake -S . -B build-gcc -G "MSYS Makefiles" \
  -DCMAKE_MAKE_PROGRAM=/c/msys64/usr/bin/make.exe \
  -DCMAKE_CXX_COMPILER=/c/msys64/ucrt64/bin/g++.exe \
  -DSR_BUILD_APP=OFF -DCMAKE_BUILD_TYPE=Debug
cmake --build build-gcc && ctest --test-dir build-gcc --timeout 60
```

`ctest` 一律带 `--timeout`：Windows 上"缺 DLL"的表现不是报错而是进程起不来，
CTest 会把它记成 Timeout —— 没有上限时，一个误导性故障能吃掉整个会话。

## 运行

```bash
./build/Debug/soft-raster.exe                       # 1280x720 窗口
./build/Debug/soft-raster.exe --width 640 --height 360
./build/Debug/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --out shot.bmp   # 离屏渲染并存图
./build/Debug/soft-raster.exe --bench 60      # 离屏真跑 60 帧，打印每帧 + 分阶段（VS/clip/setup/raster，M8 起还有 rasterCpu）耗时
./build/Release/soft-raster.exe --bench 60 --dense 100000 --width 1280 --height 720 --backend b --threads 0   # M8 验收夹具：A < 15 fps、B@auto ≥ 15 fps（B@4 只有 ~10.8 fps，别拿它当门）
./build/Release/soft-raster.exe --bench 60 --flat 50000 --width 1280 --height 720 --backend c --threads 0   # M9 SIMD：覆盖/插值主导夹具，C 的 raster 约 B 的 1.87×
./build/Release/soft-raster.exe --bench 60 --dense 100000 --width 1280 --height 720 --backend c --threads 0  # M9 对照：shader 主导，C ≈ B（见 docs/notes/M9）
./build/Release/soft-raster.exe --ssaa 2                     # M10：窗口 2× SSAA；X 键循环 1×→2×→4×
./build/Release/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --ssaa 4 --out ssaa4.bmp   # 4× 离屏；默认 1×，SSAA 是 opt-in
./build/Release/soft-raster.exe --bench 60 --flat 50000 --width 1280 --height 720 --backend b --threads 0 --ssaa 2 --out flat2.bmp   # SSAA 成本表（见 scripts/bench.ps1）
./build/Release/soft-raster.exe --dense 100000 --backend b --threads 4 --width 1280 --height 720 --view tilebin --offscreen --frames 1 --out tilebin.bmp   # 看 per-tile 分箱（窗口里 V 走到 TILEBIN）
./build/Debug/soft-raster.exe --shade gouraud  # 着色模式：unlit | gouraud | phong（默认 phong）
./build/Debug/soft-raster.exe --key-color 0.5 0.5 0.5 --key-intensity 0.35 --point-intensity 0.4   # 光参数（sRGB 输入）
./build/Debug/soft-raster.exe --obj assets/obj/cube.obj   # 载入 OBJ（含 MTL/贴图），自动 fit 相机
./build/Debug/soft-raster.exe --obj assets/obj/cube.obj --golden-write-obj shot.bmp   # 按 M4 固定姿态写 OBJ 图（人眼查看）
./build/Debug/soft-raster.exe --emit-checker-tga assets/tga/checker.tga   # 生成锚 2 的 checker 资产（不渲染）
./build/Debug/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --out overdraw.bmp --view overdraw --wireframe   # M7.11：调试视图+线框可从命令行出图（离屏/窗口同一套初值，V/W 键仍可运行期再改）
./build/Debug/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --out shot.bmp --timing   # M7.11：计时——离屏只往 stdout 打 [timing] 行、不画进像素（带不带它离屏 BMP 逐字节相同）；窗口模式则画 HUD 第 4 行
./build/Debug/soft-raster.exe --help          # 完整选项表
bash scripts/verify-m711-debug-flags.sh       # M7.11 调试旗标→全局接线的可重跑校验：只断图像间的关系（t==a、b0==a、b1==b2、o1==o2、ov0!=ov1、a 与 d/g/w 互异），不硬断绝对哈希；需已构建的 Debug exe，全 PASS 时退出码 0
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/regenerate_golden.ps1   # M10：默认核对到 build/golden-regen/，assets 不动；-Write 才覆盖（需产品方批准）
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/bench.ps1              # M10：dense/flat A/B/C + flat B 的 1×/2×/4×，写 build/bench-results/summary.md
```

`--flat` 的画面是一整片近白（近层 0.85 线性 ≈ 237 灰），因为 4 层四边形都铺满屏幕、最近层获胜；
这本来就是覆盖/插值性能夹具，不是视觉场景。看 HUD 的 FPS 比较，线框才显示网格；窗口/离屏的
HUD 在 flat 下会填实字距背景，避免白底上的白色竖缝。

计时口径三行（真源在 [`src/render/stats.h`](src/render/stats.h) 第 31-38 行的注释，这里只搬运不复述）：
HUD 第 4 行（或离屏 `[timing]` 行）的 `T` 段 = **drawRange 时间**，前面 V/C/S/R 四段划分它；
尾段 `CPU` = `msRasterCpu`（各 tile raster 墙钟之和，聚合 CPU 时间；A 下等于 R，B 下 CPU/R ≈ 有效并行度）；
HUD 第一行的 `N MS` 与 `[offscreen]` 的平均 = **整帧时间**（含 clear/HUD/sink/resolve）；`--bench` 的 `total` 同 `T` 段口径（drawRange），M10 起另有单独的 `resolve` 列——前两者与它们是不同数字，别混用。

可用的按键：`P` 暂停、`O` 单步、`S` 截图到 `screenshots/`、`V` 循环调试视图（color → depth → gray → normal → overdraw → tilebin，六档；`--dense` 下跳过 normal）、
`N` 切换后端与线程数（A → B@1 → B@2 → B@4 → B@auto → A；HUD 第一行的 `BACKEND/THR` 跟着变；`--backend c` 是 M9 的 SIMD 后端，CLI-only，按 N 从 C 回 A）、
`W` 切换真线框（延迟描边，六种视图下都叠得上）、
`B` 背面穿帮演示（**仅程序立方体**；`drawModel` 不读这个开关，对导入 OBJ 无效）、`T` 分阶段计时（HUD 第 4 行 `TIMING V/C/S/R/T`）、
`1` 开关 mipmap（关掉之后斜面与远处开始闪，这是 M4 的验收）、
`2` 循环采样模式 nearest → bilinear → trilinear、`F` 重新 fit 相机（只动 distance/near/far/target，不重置视角）、
`R` 重载当前 OBJ（失败时保留上一份模型，错误行持续到下次成功）、`X` 循环 SSAA（1× → 2× → 4× → 1×；超限档自动跳过并在终端说明）、`Esc` 退出。
**M6 新增**：`3` 循环着色模式（Phong → Gouraud → Unlit）、`[`/`]` 点光强度、`-`/`=` 方向光强度
（加法 ±0.1、夹 [0,3]，能按到 0＝关掉那盏灯）、`A` 切衰减、`0` 恢复**启动基线**（命令行给的值，不是内置默认）。
鼠标左键拖拽 = 轨道旋转，右键拖拽 = 平移，滚轮 = 推拉；**按住任一键时自转暂停**（平移一个自转的模型不可能跟手）；把 `.obj` 文件**拖进窗口**即换模型并载入
（非 `.obj` 后缀走 HUD 错误行，不静默忽略）。
**M8.6 已关闭 M7 的已知限制**：左右键现在各持捕获——只有两键都松开才 `ReleaseCapture`，按住右键期间
点按左键不会再让右键拖出窗口后丢跟手（`MouseButtons::shouldReleaseCapture`，`tests/unit/test_input.cpp` 钉住纯逻辑）。
HUD 第一行显示当前的 `FPS/ms`、`BACKEND A|B THR n`（`N` 键梯子；B@auto 显示 `THR auto`）、`SSAA nX`（`X` 键循环；1× 也显示）、`MIP ON/OFF`、过滤模式与 `WIRE`/`BACK`/`TIME`/`PAN`/`DRAG` 状态位（`BACK` 位只在无导入模型时显示——标签不许撒谎），
第二行有 `DC n`（draw call 数）与 `UNRECOGNIZED n`（被忽略的未知指令数）+ `VIEW <名>`，
**第三行（M6）显示 `SHADE <模式>` 与两盏灯的"输入值>线性值 ×强度"、`Ka`、`ATT on/off`**
（光色被 sRGB 解码过一次，只显示输入值会让人算错期望），
所以"该看到什么" always 在画面上。

M0 的样子（离屏渲染；HUD 两行文字由自绘的 8×8 位图字体画出，不经过 GDI 字体）：

![M0 HUD](docs/notes/img/m0-hud-preview.png)

完整笔记见 [`docs/notes/M0-骨架与像素通路.md`](docs/notes/M0-骨架与像素通路.md)。

M4 的样子（golden 参考图原尺寸 320×180；立方体贴一张程序生成的 checker，
三个角格是 uv 方向标记：红 = `uv(0,0)`、绿 = `uv(1,0)`、蓝 = `uv(0,1)`，第四角留素棋盘）：

![M4 golden](docs/notes/img/m4-golden.png)

完整笔记见 [`docs/notes/M4-纹理与采样.md`](docs/notes/M4-纹理与采样.md) ——
包括"为什么纯棋盘不能当采样测试的夹具"这一族坑（M4 里踩了五次）。

M5 的样子（`--golden-write-obj` 写出，与 M4 参考图零容差相同、只差 HUD 一个字；
立方体的贴图来自 OBJ 引用的 `checker.tga`，经我们自己的 TGA 解析器载入）：

![M5 OBJ golden](docs/notes/img/m5-obj-cube.png)

完整笔记见 [`docs/notes/M5-OBJ导入与三次翻转.md`](docs/notes/M5-OBJ导入与三次翻转.md) ——
包括"两个错误互相抵消"为什么是本项目最贵的假通过，以及三条独立的锚怎么各自钉住一次翻转。

M6 的样子（lit golden 参考图 `m6_lit_sphere.bmp` 的文档插图：无贴图 UV 球 + 两盏灯 +
逐像素 Blinn-Phong，高光带不饱和；球 12 stacks / 15 slices 奇数⇒无顶点正对眼）：

![M6 lit golden](docs/notes/img/m6-lit-sphere.png)

完整笔记见 [`docs/notes/M6-光照与休眠接口.md`](docs/notes/M6-光照与休眠接口.md) ——
包括"声明了没人读的字段是把 0 读成结论的陷阱"（休眠接口）、inverse-transpose 的几何必然、
以及"为什么第一版『Gouraud 最大亮度更小』那条断言在真实夹具上是假的"。

M7 的样子（`--obj assets/obj/cube.obj --view overdraw --wireframe`）：每个像素的覆盖计数（蓝）
加屏幕空间线框；这两条正是 M7 调试视图的产物：

![M7 overdraw](docs/notes/img/m7-overdraw.png)

M8 的样子（`--dense 2000 --backend b --view tilebin`；颜色 = 每个 32×32 tile 的条目数，
所以能直接看到"哪些 tile 被提交、哪些是空的"）：

![M8 TILEBIN](docs/notes/img/m8-tilebin.png)

M9 的样子（`--flat 50000 --backend c --wireframe` 的中心区域 nearest 放大）：flat 夹具是
**铺满屏幕的 4 层四边形网格**，平色本身没有纹理/光照可看；线框才显示出它的结构。M9 的真正
成果是 A/B/C 的 raster 性能表，见笔记：

![M9 flat grid](docs/notes/img/m9-flat.png)

完整笔记见 [`docs/notes/M9-SIMD与着色瓶颈.md`](docs/notes/M9-SIMD与着色瓶颈.md)。

M10 的样子（同一 OBJ 立方体、同一轮廓区域 nearest 放大；左 1×、右 4× SSAA）：

![M10 SSAA compare](docs/notes/img/m10-ssaa-compare.png)

完整笔记见 [`docs/notes/M10-SSAA与收尾.md`](docs/notes/M10-SSAA与收尾.md) ——
包括线性空间 resolve 的推导（黑白各半 2× 得 188 而不是 128）、1× 零拷贝别名、
resolve 耗时、golden 脚本与默认 1× 的取舍。

## 回归基准

```bash
ctest --test-dir build -C Debug --timeout 60        # 单元测试 + golden 比对
./build/Debug/soft-raster.exe --golden-write assets/golden/m3_cube.bmp   # 重新生成 M3 基准图
./build/Debug/soft-raster.exe --golden-write-textured assets/golden/m4_textured_cube.bmp   # M4
./build/Debug/soft-raster.exe --golden-write-lit assets/golden/m6_lit_sphere.bmp   # M6 lit（MSVC-only 门禁）
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/regenerate_golden.ps1   # M10：默认只核对到 build/golden-regen/；-Write 才覆盖 assets（需产品方批准）
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/bench.ps1              # M10：A/B/C × dense/flat + flat B 的 1×/2×/4×
```

写图入口是**四个独立 flag**（`--golden-write` / `--golden-write-textured` / `--golden-write-obj` /
`--golden-write-lit`）加一个资产生成入口（`--emit-checker-tga`），而不是一个带默认值的场景选择：
默认值意味着"忘了指定场景"会把 M4 的图画进 M3 的路径，而那个错误的症状是"重新生成之后一切正常"。

M5 的 OBJ 场景**不新增参考图**：锚 3 在测试里进程内渲染 OBJ 场景，与既有的 `m4_textured_cube.bmp`
**零容差**逐像素比对（只跳过 HUD 条带）；`--golden-write-obj` 只写给人看的图（notes 插图），不进 `assets/golden/`。
三处方向约定（OBJ 的 `vt`、TGA 的 origin bit、PNG/JPG 的行序）各有独立的锚：
锚 1 钉 `cube.obj` 解析出的三角形与 `makeCube` 一致，锚 2 钉 `checker.tga` 读回字节与 `makeCheckerImage` 一致，
锚 3 钉合成画面。**只有合成检查是不够的**——两处翻转同时做错会抵消，画面看起来完全正确
（实测在 ±1 容差下完全不可见，详见 M5 笔记 §1）。

M6 的 lit 球**新增第三张参考图** `m6_lit_sphere.bmp`：与自己的参考图 ±1/通道比对（MSVC-only，
g++ 打印 `[skip]`，因含 `pow`），**不跳任何矩形**（两边同一条标签条；抄 M5 的排除矩形会静默漏掉标签差）。
配套守卫钉住确定性、不饱和（峰值 <255 且高光像素 >0）、非 M3/M4 帧，以及 Gouraud-vs-逐像素的
半高宽/峰位/边界 kink 三条量化断言；地板级破坏性验证（法线矩阵改 identity ⇒ 红 2985 像素）见 M6 笔记。

golden 只在 MSVC 主路径判定（g++ 侧只要求编译 + 纯逻辑单测全绿），理由见
[`docs/notes/M3-深度与插值.md`](docs/notes/M3-深度与插值.md) 第 6 节与
[`assets/golden/README.md`](assets/golden/README.md)。

## 里程碑进度

| # | 内容 | 状态 |
|---|---|---|
| M0 | 仓库骨架、CMake、Win32 窗口 + DIB、测试图案、BMP 截图、位图字体 HUD | ✅ [笔记](docs/notes/M0-骨架与像素通路.md) |
| M1 | 数学库 + 标量 edge-function 光栅器（Backend A）| ✅ [笔记](docs/notes/M1-数学与光栅器.md) |
| M2 | 完整几何阶段：VS / 六面裁剪 / 透视除法 / 视口 / Setup / 背面剔除 | ✅ [笔记](docs/notes/M2-几何阶段.md) |
| M3 | Z-buffer + 透视正确插值 + 顶点色 + golden image | ✅ [笔记](docs/notes/M3-深度与插值.md) |
| M4 | 透视正确 UV + 纹理采样（nearest/bilinear/trilinear）+ mipmap + stb_image/TGA 加载 | ✅ [笔记](docs/notes/M4-纹理与采样.md) |
| M5 | OBJ/MTL 导入 + 多材质 + 包围球自动 fit | ✅ [笔记](docs/notes/M5-OBJ导入与三次翻转.md) |
| M6 | 光照：Gouraud 与 Blinn-Phong 逐像素对比、线性空间 + sRGB | ✅ [笔记](docs/notes/M6-光照与休眠接口.md) |
| M7 | 轨道相机 + 阶段可视化 + 计时 HUD（**可演示终态**）| ✅ [笔记](docs/notes/M7-交互打磨与调试视图.md) |
| M8 | tile 分箱 + 多线程（Backend B），验收 ≥15 fps @1280×720 | ✅ 机器项与肉眼门均通过（产品方 2026-12-12 确认）[笔记](docs/notes/M8-tile分箱与多线程.md)（Release：A 7.31 fps、B@auto 17.26 fps @1280×720，`--dense 100000`；A/B 逐字节相同） |
| M9 | SIMD inner loop（覆盖 + 插值 + 深度掩码）| ✅ 机器项与肉眼门均通过（产品方 2026-12-13 确认）[笔记](docs/notes/M9-SIMD与着色瓶颈.md)（C 的 flat raster ≈ B 的 1.87×；dense C≈B；AVX2 默认 OFF） |
| M10 | SSAA（2×/4× + 线性 resolve，默认 1×）、golden/bench 脚本、M0–M10 笔记索引、README 效果图 | ✅ 机器项与肉眼门均通过（产品方 2026-12-13 确认）[笔记](docs/notes/M10-SSAA与收尾.md)（flat B@auto：1× 34.05 ms / 2× 86.03 ms / 4× 233.73 ms；resolve 16.30/41.80 ms） |

## 依赖策略

渲染数学、光栅化、着色、OBJ 解析全部手写。唯一的第三方文件是 `third_party/stb_image.h`
（只在 loader 里做 PNG/JPG 贴图解码，核心库不感知它），这样网上随便下载的 OBJ + PNG 贴图能直接拖进来演示。
窗口与显示是 Win32 GDI + `CreateDIBSection`：像素由渲染器直接写进 DIB 内存，`BitBlt` 上屏。
HUD 文字也是自绘的 8×8 位图字体——屏幕上没有任何一个像素不是我们算出来的。
