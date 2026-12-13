# M10 — SSAA 与收尾

- 日期：2026-12-12
- 设计：[`docs/superpowers/specs/2026-12-12-soft-raster-m10-ssaa-design.md`](../superpowers/specs/2026-12-12-soft-raster-m10-ssaa-design.md)
- 计划：[`docs/superpowers/plans/2026-12-12-soft-raster-m10-ssaa.md`](../superpowers/plans/2026-12-12-soft-raster-m10-ssaa.md)
- 结论先行：SSAA 默认 **1×（关）**，`--ssaa 2|4` 是显式 opt-in；2×/4× 把整条 3D 管线放大，
  最后在**线性空间**做 box filter。1280×720/flat B@auto 的整帧从 34.05 ms 涨到 86.03 ms（2×）
  与 233.73 ms（4×）；resolve 单独约 16.3/41.8 ms。默认 1× 的旧锚一个字节没变。

## ① 为什么是 SSAA，不是 MSAA

上游 §8 的裁决是 **(a) 超采样**：整个 `RenderTarget` 放大 2×/4× 跑完，再 box filter 降采样。
它不是 MSAA——不引入每像素多 coverage/depth sample，不改 `DepthTarget` 布局，也不改
`FragmentShader` 的逐像素标量接口。代价是填充率按 factor² 增长；收益是**不需要改管线**，
而且能顺便验证"RenderTarget 是外部拥有、后端只拿视图"这条 M8 的架构承诺。

**默认档位偏离上游旧句**：上游写"默认 2×，4× 作为可关选项"，产品方在 2026-12-12 改为
**默认 1×**，2×/4× 都从 `--ssaa` 显式开启。理由：默认离屏 md5、A/B 逐字节锚、golden 与
G3 的 15 fps 门都建立在 1× 上；默认画质的收益不该以默认性能/确定性为代价。窗口里按 `X`
即可试 2×/4×；README 的演示命令显式给 `--ssaa 2`。

## ② 数据流：场景在内部，HUD 在输出

```
renderScene(renderTarget)                 // W*f × H*f：clear → backend → sink → wireframe
        │
        ▼
surface.resolve()                         // 线性 box filter：W*f × H*f → W × H
        │
        ▼
renderHud(outputColor)                    // W × H：文字不参与超采样
```

- **sink、overdraw、wireframe 在 resolve 之前**：它们是 3D 图像的一部分，应该被抗锯齿。
- **HUD 在 resolve 之后**：M10 的一条硬验收是 4× 截图里的文字仍清晰；把文字留在内部目标
  再降采样，会直接糊掉。`renderFrame` 因此拆成 `renderScene`/`renderHud` 两个函数，顺序由
  一个编排入口固定，避免两条路径各自漂移。
- **相机输入换算用输出尺寸**：`pan` 的 dx/dy 是窗口像素，SSAA 下仍传输出高度；viewport、
  `prepareFrameUniforms` 的 aspect、tile 分箱、overdraw 缓冲用内部尺寸。两者在 2×/4× 下
  数值不同，但宽高比相同。

## ③ 线性空间 resolve

每个输出像素读 `f×f` 个子采样：

```
sumRGB = Σ decodeSRGB(sample).rgb
linear = sumRGB / f²
alpha  = round(Σ sampleAlpha / f²)
dst    = packBGRA(linearToSrgb8(linear.r), ..., linearToSrgb8(linear.b), alpha)
```

为什么必须解码：颜色在渲染时已经过一次 `encodeSRGB`。若直接在 sRGB 字节上平均，
黑/白各半的 2× 块会得到 **128**；在线性空间平均后再编码得到 **188**（`0.5` 的 sRGB）。
`tests/unit/test_ssaa.cpp` 用这条用例把"错误的 gamma"直接钉红，另有：

- `ssaa_resolve_solid_colors_roundtrip_all_256_bytes`：常色块在 2× 下必须还原同一个字节；
- `ssaa_resolve_4x_uses_all_sixteen_samples`：只在**最后一个**样本放白，验证没有少读；
- `ssaa_resolve_respects_source_and_destination_pitch`：源/目标 padding 写哨兵，验证 pitch
  不是 width；
- `ssaa_resolve_channels_are_independent`：红/绿/蓝通道各自平均。

**边界**：内部颜色是 8-bit sRGB，不是浮点线性 framebuffer。每个子采样在写入时已经量化过一次，
resolve 只能还原到量化后的线性值；本里程碑不把它说成 HDR/tonemap 级正确性。

## ④ `SsaaTarget`：1× 别名与换档

`src/render/ssaa.{h,cpp}` 的 `SsaaTarget` 拥有内部颜色/深度，输出颜色是外部视图（DIB 或离屏堆内存）：

- **1× 不许多一次拷贝**：`m_target.color = m_output`，`resolve()` 是 no-op。默认锚的逐字节
  不变就是这条不变量的机器证据。
- **2×/4×**：内部颜色/深度是自有 vector；`target().color` 指向内部，`outputColor()` 指向输出。
- **换档**：`setFactor` 先校验 `ssaaFits(width,height,factor)`（每轴 `<= 16384`），再构造新
  vector 后 swap，最后才改视图；失败返回 false 且不分配。窗口 `X` 用 `nextAvailableSsaaFactor`
  跳过超限档（2× 下 4× 超限时回到 1×）；2×/4× 都超限时保持 1× 并打印原因。
- **测试**：`ssaa_target_1x_aliases_output_and_resolve_is_noop`、
  `ssaa_target_2x_renders_at_double_extent_and_resolves`、
  `ssaa_target_factor_switch_reallocates_and_rejects_invalid`、
  `ssaa_target_set_factor_rejects_over_cap`；收尾补了 alpha 平均、同 factor 保持内容、
  失败 reconfigure 保持状态，以及 `ssaa_target_renders_scene_at_internal_resolution_and_changes_edges`
  （BackendA 渲染立方体到 64×36 输出 / 2× 内部目标，resolve 后输出非黑且与 1× 场景像素不同）。

## ⑤ 性能（Release MSVC，1280×720，60 帧）

命令：

```bash
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/bench.ps1 -Frames 60
```

脚本跑 dense/flat 的 A/B/C，以及 flat B 的 1×/2×/4×。本次实测：

| 场景 | 整帧 ms/帧 | fps | raster | rasterCpu | total（drawRange） | resolve |
|---|---:|---:|---:|---:|---:|---:|
| dense-a | 136.95 | 7.30 | 102.84 | 102.84 | 132.98 | 0.000 |
| dense-b | 57.54 | 17.38 | 21.37 | 106.00 | 53.30 | 0.000 |
| dense-c | 57.31 | 17.45 | 21.68 | 108.82 | 52.86 | 0.000 |
| flat-a | 98.22 | 10.18 | 78.43 | 78.43 | 96.48 | 0.000 |
| flat-b | 34.05 | 29.37 | 12.20 | 97.80 | 31.91 | 0.000 |
| flat-c | 29.17 | 34.29 | 7.30 | 48.24 | 26.95 | 0.000 |
| flat-b-ssaa2 | 86.03 | 11.62 | 44.00 | 384.10 | 65.86 | 16.30 |
| flat-b-ssaa4 | 233.73 | 4.28 | 154.50 | 1531.22 | 178.09 | 41.80 |

口径：
- **整帧 ms/帧** = `[offscreen]` 平均，含 clear/sink/HUD/resolve；
- **total** = `[bench]` 的 drawRange 时间，**不含** resolve/HUD；
- **resolve** = `renderFrame` 只包住 `surface.resolve()` 的墙钟；1× 是 no-op，接近 0。

读法：
- 2× 的 raster 从 12.20 → 44.00 ms（3.61×），4× → 154.50 ms（12.67×）；填充率增长不是严格
  4×/16×，因为几何阶段（VS+clip+setup ≈ 20 ms）与并行长尾不随分辨率线性增长。
- 2×/4× 的整帧相对 1× 为 **2.53×/6.87×**（34.05 → 86.03/233.73），resolve 占整帧
  **18.9%/17.9%**。4× 的 4.28 fps 是诚实成本，不拿它当默认。
- dense 的 1× G3 门仍在：A 7.30 fps < 15，B@auto 17.38 fps ≥ 15；M9 的结论（dense C≈B、
  flat C 的 raster 快于 B）在本机复测中保持。与 M9 notes 的具体毫秒有约 ±10% 的机器波动，
  不改变结论。

## ⑥ CLI、`X` 键与 HUD

```bash
./build/Release/soft-raster.exe --ssaa 2
./build/Release/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --ssaa 4 --out ssaa4.bmp
./build/Release/soft-raster.exe --bench 60 --flat 50000 --backend b --threads 0 --ssaa 2 --out flat2.bmp
```

- `--ssaa` 只接受 1/2/4，默认 1；与 golden/资产入口互斥（golden 入口固定 1×、直接调
  `renderGoldenScene*`，不走 `renderFrame` 的 resolve/HUD，静默忽略会比报错危险）。
- 内部尺寸每轴上限 16384；`--ssaa 4` 在 1280×720 下是 5120×2880，合法。运行期 `X` 会
  **跳过超限档**（2× 下 4× 超限 ⇒ 回 1×，不会卡在 2×）；2×/4× 都超限时保持 1×并打印原因。
- 窗口 HUD 第一行：`BACKEND ...  SSAA nX`；离屏在 factor>1 时把 `SSAA nX` 追加到第一行
  （1× 不添加，保护锚）。终端 `[window]` 启动行打印尺寸 + 实际 `SSAA nX`；
  `[offscreen]` 行打印档位与平均时间；`[bench]` 行打印单独的 `resolve` 列。
- 窗口按键：`X` 循环 1×→2×→4×→1×（跳过超限档）；暂停时与其它状态键同语义（下次渲染生效）。

## ⑦ golden 与 bench 脚本

```bash
# 默认核对：三张参考图 + checker 生成到 build/golden-regen/，assets 不动
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/regenerate_golden.ps1

# 只有产品方批准后才覆盖 assets/
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/regenerate_golden.ps1 -Write
```

核对模式实跑结果：m4/m6/checker **逐字节相同**；m3 有 **2 个 ±1 字节**差异（首个偏移 64924），
与 `assets/golden/README.md` 记录的历史漂移一致，ctest 的 ±1 门仍绿。脚本默认不写 assets，
这是对"重新生成必须产品方批准"这条纪律的机械化。

`scripts/bench.ps1` 默认 Release/60 帧/1280×720，输出 8 个场景的原始日志与
`build/bench-results/summary.md`；解析 `[offscreen]` 平均、`[bench]` 的 raster/rasterCpu/
total 与单独 resolve 列。PowerShell 5.1 下显式把 native stdout 解码为 UTF-8，否则日志会乱码。

## ⑧ 效果图与复跑

README 效果图（展示用，不作回归锚）：

- `docs/notes/img/m7-overdraw.png`：`--obj assets/obj/cube.obj --view overdraw --wireframe`（M7 的覆盖计数 + 屏幕空间线框）
- `docs/notes/img/m8-tilebin.png`：`--dense 2000 --backend b --view tilebin`，颜色 = 每 tile 条目数
- `docs/notes/img/m9-flat.png`：`--flat 50000 --backend c --wireframe` 的中心区域 nearest 放大；
  flat 是**铺满屏幕的分层四边形**，本身是平色，线框才看得出 4 层网格
- `docs/notes/img/m10-ssaa-compare.png`：同一 OBJ 立方体，左 1× / 右 4×，同一轮廓区域 nearest 放大 4×

复跑：

```bash
# 效果图的原始 BMP（M10 compare 用后两张的同一 crop 做 nearest 放大并排）
./build/Release/soft-raster.exe --obj assets/obj/cube.obj --view overdraw --wireframe \
  --offscreen --frames 1 --width 640 --height 360 --out m7-overdraw.bmp
./build/Release/soft-raster.exe --dense 2000 --backend b --threads 4 --view tilebin \
  --offscreen --frames 1 --width 640 --height 360 --out m8-tilebin.bmp
./build/Release/soft-raster.exe --flat 50000 --backend c --wireframe \
  --offscreen --frames 1 --width 640 --height 360 --out m9-flat.bmp
./build/Release/soft-raster.exe --obj assets/obj/cube.obj --ssaa 1 \
  --offscreen --frames 1 --width 640 --height 360 --out m10-ssaa1.bmp
./build/Release/soft-raster.exe --obj assets/obj/cube.obj --ssaa 4 \
  --offscreen --frames 1 --width 640 --height 360 --out m10-ssaa4.bmp

# 性能表
./build/Release/soft-raster.exe --bench 60 --dense 100000 --width 1280 --height 720 --backend b --threads 0 --out b.bmp
./build/Release/soft-raster.exe --bench 60 --flat 50000 --width 1280 --height 720 --backend b --threads 0 --ssaa 2 --out b2.bmp
```

图片转换/裁剪用 Windows PowerShell 的 `System.Drawing`（BMP → PNG、nearest 放大、并排）；它只影响展示图，
不参与任何像素断言。M9 的 flat 线框图与 M10 的对比图都用了同一套 NearestNeighbor 绘制。

## ⑨ 已知边界（记录，不做）

- 8-bit sRGB 目标上的 SSAA：子采样已量化，resolve 不是浮点线性 framebuffer 的精确平均。
- 4× 填充率约 1× 的 16×；本机 flat B@auto 从 29.37 fps 掉到 4.28 fps，默认关闭是性能决定。
- 只支持 1/2/4；任意 factor、运行期 CPU 分派、MSAA、temporal AA、HDR/tonemap 都不在范围内。
- HUD 不参与 SSAA，这是目标而非遗漏；文字清晰度靠"resolve 后再画"保证。
- 运行时 `X` 换档会一次性重分配内部缓冲；切换瞬间不承诺无卡顿。
- 性能表是单次 60 帧的代表值；与 M9 表有 ±10% 机器波动，结论不依赖具体毫秒。
- M9 的肉眼门与 M10 的 SSAA 肉眼门均于 2026-12-13 由产品方确认通过；机器项与默认锚同时通过。

## ⑩ 验证状态（2026-12-12 机器项 / 2026-12-13 肉眼门）

- MSVC Debug **620/0**、MSVC Release **619/0**、MSYS2 g++ Debug **620/0**；ctest 两侧 100%。
- 默认 1× 离屏 640×360 A 的 md5 仍是 `4d988faaa4e2541e85ed5e6a2f7ee214`；B@8 同值；
  `--ssaa 1` 显式给也同值。三张 golden 的 ctest ±1 全绿（M4/M6/checker 重生成逐字节相同）。
- `scripts/regenerate_golden.ps1` 核对模式实跑：m3 2 个 ±1 字节、m4/m6/checker identical；
  `scripts/bench.ps1 -Frames 60` 实跑 8 场景并生成 summary。
- `citecheck 679 refs / 0 problems`。
- 未做 AVX2 重跑（M10 不碰 SIMD TU；M9 的 AVX2 状态保持不变）。
- 未做 `-Write` 覆盖 golden：按纪律需要产品方肉眼批准。
