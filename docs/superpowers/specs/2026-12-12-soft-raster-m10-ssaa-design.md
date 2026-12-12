# M10 设计：SSAA、golden 全量脚本化、notes 成文与交付收尾

- 日期：2026-12-12
- 上游：[`2026-11-21-soft-raster-design.md`](2026-11-21-soft-raster-design.md) §7.6（按键与显示）、§8（M10 行与 SSAA 语义）、§9（builder's call）
- 前序：M8 tile 多线程、M9 SIMD（`2026-12-12-soft-raster-m9-simd-design.md`）；A/B 的逐字节锚与三张 golden 是硬约束
- 产品方决定（2026-12-12）：① SSAA 默认 **1×（关闭）**，`--ssaa 2|4` 显式开启；② resolve 在**线性空间**做 box filter，解码 → 平均 → 编码一次。
- 实施者决定（本文 D1–D8）：核心库 `SsaaTarget`、Surface 委托、场景/HUD 分层、`X` 键、内部尺寸上限、脚本形状。

## 1. 现状（开工前事实）

| 事实 | 位置 | 对 M10 的意义 |
|---|---|---|
| 默认离屏 A 帧 md5 `4d988faa…`；三张 golden 的 md5 已记录 | M9 notes / `assets/golden/README.md` | 默认 1× 必须逐字节不变；SSAA 是 opt-in |
| `Surface` 只拥有**输出分辨率**的颜色/深度，`target()` 是唯一视图 | `src/app/surface.{h,cpp}` | SSAA 要加一份内部分辨率目标，并区分“渲染目标”与“输出目标” |
| `renderFrame` 把场景、sink、线框、HUD 全画进同一个 target | `src/app/main.cpp:168-357` | HUD 必须搬到 resolve **之后**；场景/sink/线框留在 resolve 之前 |
| golden 入口自己建 320×180 离屏面，直接调 `renderGoldenScene*` | `src/app/main.cpp:384-397` | 默认 1× 路径不变；`--ssaa != 1` 与 golden/资产入口互斥 |
| 颜色出口先 `encodeSRGB` 写 8-bit sRGB；`linearToSrgb8(srgb8ToLinear(v)) == v` 对全部 256 个字节成立 | `src/render/color.cpp`、`tests/unit/test_color.cpp:52` | 线性 resolve 可以精确还原常色块；黑/白各半的 2× 块应解出 188 而不是 128 |
| 相机 `pan` 的“每输出像素多少世界单位”按调用方给的视口高度算 | `src/scene/camera.h:80` | 输入 dx/dy 是**窗口像素**，SSAA 下仍必须传输出高度 |
| 现有脚本只有 `scripts/verify-m711-debug-flags.sh` | `scripts/` | M10 新增 golden 重生成与 bench 两张脚本 |

## 2. 目标 / 非目标 / 反目标

### 目标

- G1：`--ssaa 1|2|4`，默认 1。2×/4× 时**整条 3D 管线**（VS→裁剪→setup→raster→sink→wireframe）在
  `输出尺寸 × factor` 的内部目标上运行；最后用线性空间 box filter resolve 到输出尺寸。
- G2：HUD 永远在 resolve **之后**、以输出分辨率绘制；文字不因 SSAA 糊掉。场景、调试 sink、
  overdraw、wireframe 都在 resolve 之前，因此它们被正确超采样。
- G3：默认 1× 的离屏 md5、A/B 逐字节锚、三张 golden 一个字节不动。
- G4：窗口里 `X` 键循环 1×→2×→4×→1×；HUD 第一行显示 `SSAA nX`；终端 banner 说明键位。
- G5：`scripts/regenerate_golden.ps1` 一键重生成三张参考图 + checker 资产并跑 ctest；
  `scripts/bench.ps1` 一键跑 A/B/C × dense/flat 与 SSAA 档位，输出原始日志和 Markdown 汇总。
- G6：`docs/notes/README.md` 索引 + `docs/notes/M10-SSAA与收尾.md`；README 补 M7/M8/M9/M10 效果图、
  SSAA 用法与最终状态。

### 非目标

- 不做 MSAA / 逐像素多采样深度；不改 `DepthTarget` 布局（上游 §8 明确 SSAA 与 MSAA 的区别）。
- 不做 8×、任意 factor、运行期 CPU 特性分派、时间性抗锯齿、HDR/tonemap。
- 不改 A/B 的默认路径；不重生成 golden；不把 C 的 ±1 契约写进参考图。
- 不把 `--ssaa` 做成窗口默认 2×（产品方已选默认 1×；上游“默认 2×”的旧句在此被覆盖，
  理由：锚与默认性能确定性的优先级高于默认画质，SSAA 改为显式选择）。
- 不做 Alpha blending；颜色目标 alpha 仍是 255（resolve 对它求平均只作为定义好的通用行为）。

### 反目标

- A1：SSAA 只放大颜色不放大深度，或用输出分辨率的深度测试——这会改变遮挡关系。
- A2：把 HUD 画进内部目标再降采样——文字会糊，直接违反“该看到什么必须清晰”。
- A3：resolve 在 sRGB 字节上直接平均；产品方已选线性空间。
- A4：默认 1× 下改变任何像素（包括 HUD 文字）；离屏 md5 是第一道证据。
- A5：休眠旗标：`--ssaa`、`X` 键、脚本、`SsaaTarget` 都必须有可见消费者和断言。
- A6：为了“更正确”扩大到任意 factor、HDR、浮点 framebuffer；本里程碑只交付 1/2/4 三档。

## 3. 方案

### 3.1 SSAA 语义与数据流（D1）

```
scene render (internal W*f × H*f):
  clear color/depth → backend A/B/C → debug sink → wireframe
        │
        ▼
resolveBoxFilter: 每个输出像素取 f×f 个内部像素
  decodeSRGB → 线性 RGB 求和 / f² → encodeSRGB 一次；alpha 字节平均
        │
        ▼
HUD (output W×H) → present/screenshot
```

- 内部目标只扩大**颜色与深度**；overdraw / wireframe 由 `renderScene` 按内部尺寸重新接上。
- 1× 时内部目标**别名输出颜色缓冲**，`resolve()` 是 no-op；因此默认路径没有额外拷贝。
- 2×/4× 时内部分辨率 = `width*factor × height*factor`，行跨度按内部宽度；输出 pitch 仍可为 DIB 对齐留 padding。
- 不发散到“默认输出目标也变内部”：所有输出/上屏/截图/HUD 尺寸始终是 `o.width × o.height`。

### 3.2 核心 API：`sr::SsaaTarget`（D2）

新文件 `src/render/ssaa.{h,cpp}`，**不含 Win32**，可被测试目标直接链接：

```cpp
namespace sr {

inline constexpr int kSsaaOff = 1;
inline constexpr int kSsaa2x = 2;
inline constexpr int kSsaa4x = 4;
inline constexpr int kMaxSsaaInternalDimension = 16384;

bool isSupportedSsaaFactor(int factor);   // 1 | 2 | 4
int nextSsaaFactor(int factor);           // 1→2→4→1；非法输入返回 1
// 内部尺寸上限：width*factor <= kMaxSsaaInternalDimension 且 height*factor <= 同值。
bool ssaaFits(int width, int height, int factor);
// X 键的可用下一档：按 1→2→4→1 跳过 ssaaFits 失败的档位；全不可用 ⇒ 返回 current。
int nextAvailableSsaaFactor(int current, int width, int height);
// 前置条件：factor ∈ {2,4}；src 尺寸 = dst 尺寸 × factor；pitch 合法。
void resolveBoxFilter(const ColorTarget& src, ColorTarget dst, int factor);

// 拥有内部颜色/深度 + 外部输出颜色视图。不可拷贝/移动（内部视图指向自己的 vector）。
class SsaaTarget {
  public:
    bool configure(int width, int height, int factor,
                   uint32_t* outputPixels, int outputPitch);
    bool setFactor(int factor);           // 非法 factor 或超出 ssaaFits 上限 ⇒ false，状态不变
    int factor() const;
    int width() const;                    // 输出宽度
    int height() const;
    RenderTarget& target();               // 内部尺寸；1× 时颜色指向 output
    const RenderTarget& target() const;
    ColorTarget outputColor() const;      // 输出尺寸的视图
    void resolve();                       // 1× no-op；2×/4× 调 resolveBoxFilter
};
}
```

- `configure` 负责校验 factor、尺寸、`ssaaFits`、输出指针与 pitch；失败返回 false，不留下半配置状态。
- `setFactor` 同 factor 直接成功（不清内容）；换档先校验 `ssaaFits(width,height,factor)`，超限返回 false 且
  **不分配**；合法换档按新尺寸重建内部颜色/深度；`factor()==1` 时释放内部颜色，`target().color` 重新别名输出；
  深度始终按内部尺寸分配。运行时 `X` 与启动参数受同一个上限约束。
- 1× 的不变量：`target().color.pixels == outputColor().pixels`、深度尺寸 = 输出尺寸、`resolve()` 不写任何字节。
- `target().overdraw` / `wireframe` 在每次 `renderScene` 时由 app 重新接；`SsaaTarget` 只负责颜色/深度。

否决的方案：
- **Surface 自己管内部 vector**：离屏与窗口各写一遍尺寸/pitch/别名逻辑，且测试目标链接 `surface.cpp` 会碰到 Win32。
- **把颜色目标改成 float linear framebuffer**：更正确但要改全部 shader 输出、纹理/深度路径与所有 golden；
  上游 §8 明确 SSAA 是“RenderTarget 变大 + resolve sink”，不是重做颜色管线。
- **resolve 用 sRGB 字节平均**：实现更短，但平均 gamma 编码值，暗部边缘会偏亮/偏暗；产品方已否。

### 3.3 Surface 与帧顺序（D3）

- `Surface` 持有一个 `SsaaTarget`，对外：
  - `sr::RenderTarget& renderTarget()`（内部）
  - `sr::ColorTarget outputColor()`（输出）
  - `int ssaaFactor()`
  - `bool setSsaa(int)`（窗口 `X` 键用）
  - `void resolve()`
- 工厂签名显式带 factor：
  - `createOffscreenSurface(int width, int height, int ssaa)`
  - `createWindowSurface(int width, int height, const std::wstring& title, int ssaa, std::string& err)`
  - `writeGolden` 显式传 1；所有调用点不再依赖默认参数。
- `renderFrame` 拆成三个职责，并只保留一个编排入口：
  1. `renderScene(RenderTarget&, ..., FrameStats& stats)`：清颜色/深度、选后端、场景/夹具、sink、wireframe。
  2. `surface.resolve()`。
  3. `renderHud(ColorTarget, ..., const FrameStats& stats)`：四行 HUD（含 TILEBIN/错误行/计时行）。
- `renderFrame(Surface&, ...)` 按 `renderScene → resolve → renderHud → statsOut->merge` 执行。
  1× 时三步仍走同一条路径，但 resolve no-op，像素操作与 M9 完全同序。
  返回值为本次 `surface.resolve()` 的墙钟毫秒（1× 为 no-op 的计时，约 0）；离屏路径累加后由 `[bench]`
  打印 `resolve` 一列，窗口路径忽略返回值。resolve 不在 `drawRange` 的 `FrameStats` 里，因此
  `[bench] total` 仍不含它，`[offscreen]` 平均含它——notes 必须分开写。
- 相机/载入参数：
  - `pan` 与 `refit` 传**输出高度/宽度**（输入坐标是窗口像素）。
  - `prepareFrameUniforms`、viewport、sink、tile bin、overdraw 用**内部尺寸**。
- 截图（`S` 键/离屏写盘）与 present 使用 `outputColor()`。
- 暂停时 `X` 键改变 factor 但不强制重绘——与既有“暂停冻结当前帧”语义一致；按 `O` 单步后生效。

### 3.4 CLI、键位与 HUD（D4）

- `AppOptions.ssaa = 1`；`--ssaa <N>` 只接受 1/2/4，错误文案点名 `--ssaa` 与非法值。
- **内部尺寸上限**：`ssaaFits(width,height,factor)` = 两个轴都 `<= kMaxSsaaInternalDimension`（16384，
  与 `kMaxDimension` 同一族），否则参数错误。否则 `--width 16000 --ssaa 4` 会请求数十 GB 内部缓冲。
  `SsaaTarget::configure/setFactor` 也执行同一检查。窗口 `X` 用 `nextAvailableSsaaFactor(current,w,h)`
  按 1→2→4→1 循环并**跳过超限档**：例如 2× 下 4× 超限 ⇒ 直接回到 1×，不能卡在 2×；
  若 2×/4× 都超限（如宽 8193）⇒ 保持 1× 并打印原因。跳过时不分配、不崩溃。
- `--ssaa != 1` 与 golden/资产入口（`--golden-write*`、`--emit-checker-tga`）互斥并报错：
  golden 入口在 `writeGolden` 里显式固定 1×、直接调 `renderGoldenScene*`，不经过
  `renderFrame` 的 resolve/HUD 阶段，SSAA 会被静默忽略；与 `--backend c` 的 golden 禁令同因。
  `--ssaa 1` 显式给出是允许的（等于默认，无静默忽略）。
- `--ssaa` 与 `--dense`/`--flat`/`--backend`/`--threads`/`--view`/`--wireframe`/`--timing`/`--bench` 可组合
  （这些正是要测 SSAA 的路径）。
- 窗口键位：`X` 循环 SSAA；`InputState::cycleSsaa` + Win32 `WM_KEYDOWN 'X'`。
- HUD：
  - 窗口 status 行加 `SSAA nX`（紧随 `BACKEND/THR`，保证在 1280 宽度截断前可见）。
  - 离屏在 factor > 1 时，状态行追加 `SSAA nX`（opt-in 图自我描述）；factor == 1 时**像素一个字节不变**。
    终端 `[window]`/`[offscreen]` 行与 `[ssaa]` 切换行打印实际档位。
  - 错误行/视图/计时行语义不变。
- `app::ssaaHudTag(int)` 放进可单测的 `app/scene.cpp`（与 `backendHudTag` 同族），测试 1/2/4 的字符串。

### 3.5 线性 resolve 数学（D5）

对输出像素 `(x,y)`：
```
sumRGB = Σ_{sy=0..f-1} Σ_{sx=0..f-1} decodeSRGB(src[x*f+sx, y*f+sy]).rgb
linear = sumRGB / f²
alpha  = round(Σ alphaBytes / f²)
dst[x,y] = packBGRA(linearToSrgb8(linear.r),
                    linearToSrgb8(linear.g),
                    linearToSrgb8(linear.b),
                    alpha)
```
- 解码走 256 项 `srgb8ToLinear` LUT，编码走 4096 项 `linearToSrgb8` LUT；每个输出像素只编码一次。
- 源/目标 pitch 都必须按字节解释；目标 padding 不得被写。
- 常色块 `(v,v,v)` 在 2×/4× 下必须还原成同一个 `v`（对 0..255 全扫）。
- 黑/白各半的 2× 块：线性平均 0.5 → sRGB 188；若错误地在字节上平均会得到 128，测试必须抓住。
- 这是**8-bit sRGB 目标上的 SSAA**：每个子采样在写入时已量化到 8-bit，decode 只能还原量化后的线性值；
  notes 必须如实记录，不把它说成 HDR/浮点 framebuffer 级别的正确性。

### 3.6 脚本（D6）

- `scripts/regenerate_golden.ps1`：
  - 参数：`-BuildDir build -Config Debug -SkipTests -Write`；默认从脚本根目录定位 exe。
  - **默认是核对模式**：把三张 committed 参考图与 checker 资产重新生成到 `build/golden-regen/`，
    打印 SHA256 与和 `assets/` 原文件的逐字节差异摘要，**不覆盖工作树**。M3 参考图停在旧提交，
    当前输出有 2 个 ±1 字节差异（`assets/golden/README.md` 已记录）；核对模式必须如实报告它，
    而不是把它当成“重生成失败”。最后跑 ctest（±1 门）判定参考图门。
  - `-Write` 才覆盖 `assets/golden/` 与 `assets/tga/checker.tga`；覆盖前打印警告，要求只有在
    产品方肉眼批准后才使用。脚本本身不 commit。
  - 顺序：构建；生成三张参考图（`--golden-write`、`--golden-write-textured`、`--golden-write-lit`）
    与 `--emit-checker-tga`；打印 SHA256/差异；ctest。
  - 不生成 M5 的 `--golden-write-obj`：它不是 committed 参考图（M5 锚 3 在测试内进程比对）。
- `scripts/bench.ps1`：
  - 参数：`-BuildDir build -Config Release -Frames 60 -Width 1280 -Height 720 -OutDir build/bench-results`。
  - 固定场景：dense 100000 的 A/B/C@auto、flat 50000 的 A/B/C@auto、flat B 的 SSAA 1×/2×/4×。
  - 每个命令把完整 stdout 写进 `OutDir/<scenario>.txt`，同时解析 `[offscreen]` 平均 ms/fps 与
    `[bench] raster/rasterCpu/total/resolve`，生成 `OutDir/summary.md` 表格。
  - 不把 fps 当测试门；脚本失败仅由进程退出码决定。
- README 的“回归基准”与“运行”块补两条脚本命令；`assets/golden/README.md` 的“重新生成”改为指向脚本。

### 3.7 文档与效果图（D7）

- `docs/notes/README.md`：M0–M10 索引，每篇一行“为什么/学到什么”。
- `docs/notes/M10-SSAA与收尾.md`：SSAA 语义、线性 resolve 推导、1×/2×/4× 性能表、HUD 顺序、
  脚本用法、已知边界（8-bit 量化、4× 成本、无 MSAA）。
- README 效果图（PNG，放 `docs/notes/img/`）：
  - 新 `m7-overdraw.png`：`--obj assets/obj/cube.obj --view overdraw --wireframe --offscreen`
    （旧 `m7-orbit-compare.png` 没有可追溯的生成命令，不拿它当 M7 效果图）。
  - 新 `m8-tilebin.png`：`--dense 2000 --backend b --threads 4 --view tilebin --offscreen`
    （100000 时所有 tile 条目数相同、图变成纯色，故用小预算展示分箱差异）。
  - 新 `m9-flat.png`：`--flat 50000 --backend c --wireframe --offscreen` 的中心区域 nearest 放大
    （flat 本身是铺满屏幕的平色；线框才显示 4 层网格）。
  - 新 `m10-ssaa-compare.png`：同一相机/场景，1× 与 4× 的局部放大并排（nearest 放大，展示边缘阶梯 vs 平滑）。
  - 生成命令写进 M10 notes；图片只作为展示，不作为回归锚。
- README 的里程碑表在 2026-12-12 标为“机器项通过；肉眼门待产品方”；产品方 2026-12-13
  确认后已改 ✅。

### 3.8 失败/边界处置（D8）

- resolve 常色 roundtrip 失败 ⇒ 先查 LUT/alpha/pitch 顺序；不通过就停止，不放宽测试。
- `--ssaa 2/4` 的默认锚若变化 ⇒ 1× 别名/帧顺序拆分有 bug；恢复 1× 逐字节后再继续。
- SSAA 2×/4× 性能不达预期 ⇒ 仍交付，notes 如实写成本；默认 1× 保证 G3 不受影响。
- golden 重生成后 ctest 红 ⇒ 不 commit；脚本退出非零并打印差异来源。
- 本机 PowerShell 版本差异导致脚本失败 ⇒ 以 Windows PowerShell 5.1 兼容写法为准（不做 `??`/三元）。

## 4. 测试与验收

### 4.1 单元测试（TDD，先 RED 后 GREEN）

`tests/unit/test_ssaa.cpp`：
- `ssaa_factor_domain_and_cycle`：1/2/4 合法，0/3/8 非法；1→2→4→1；非法输入回 1。
- `ssaa_fits_internal_dimension_cap`：8192×4096 的 2× 可、8193×4096 的 2× 不可；4096×4096 的 4× 可、
  4097×4096 的 4× 不可。
- `ssaa_next_available_skips_factors_over_cap`：正常 1→2→4→1；8193 宽时 2→1；8192 宽时 1→2、2→1；
  2×/4× 都不可用时保持 1×。
- `ssaa_target_set_factor_rejects_over_cap`：1× 配置在 8193×1，`setFactor(2)` 返回 false 且 factor 仍 1。
- `ssaa_resolve_2x_black_and_white_is_linear_not_byte_average`：2×2 两黑两白 → 188。
- `ssaa_resolve_solid_colors_roundtrip_all_256_bytes`：常色块还原同一个字节。
- `ssaa_resolve_4x_uses_all_sixteen_samples`：一个白样本 + 15 黑 → `linearToSrgb8(1/16)`。
- `ssaa_resolve_respects_source_and_destination_pitch`：源/目标 padding 写入哨兵，resolve 后 target padding 不变。
- `ssaa_resolve_channels_are_independent`：红/绿/蓝单样本位置映射正确。
- `ssaa_resolve_alpha_averages_by_bytes`：0/255 alpha 各二 → 128。
- `ssaa_target_1x_aliases_output_and_resolve_is_noop`：指针相等、尺寸相等、输出字节不变。
- `ssaa_target_2x_render_target_is_doubled_and_resolves`：内部宽高 2×，写满块后输出正确。
- `ssaa_target_factor_switch_reallocates_and_rejects_invalid`：1→2→4→1、非法不改变状态、输出指针保持稳定。
- `ssaa_target_same_factor_preserves_internal_content`：同 factor 不重建、内部像素保持。
- `ssaa_target_failed_reconfigure_preserves_state`：成功配置后再失败不改变 factor/指针/内部内容。
- `ssaa_target_rejects_bad_configuration`：null 输出、pitch 不足、非法 factor 返回 false。
- `ssaa_target_renders_scene_at_internal_resolution_and_changes_edges`：BackendA 渲染立方体到
  64×36 输出 / 2× 内部目标，resolve 后输出非黑且与 1× 直接渲染有差异（不止 HUD 差异）。

`tests/unit/test_cmdline.cpp`：
- 默认 `ssaa == 1`；`--ssaa 2`/`4` 接受；0/3/8 与非整数报错并点名 `--ssaa`。
- `--ssaa 2` 与四种 golden 入口、`--emit-checker-tga` 分别互斥；`--ssaa 1` 与 golden 可共存。
- 内部尺寸上限：`--width 8193 --ssaa 2` 拒绝、`--width 8192 --ssaa 2` 接受；
  `--height 4097 --ssaa 4` 拒绝、`--height 4096 --ssaa 4` 接受。
- `--ssaa 2` 与 `--dense`/`--flat` 可共存（夹具性能表需要）。

`tests/unit/test_scene.cpp`：
- `ssaaHudTag(1)=="SSAA 1X"`、2/4 同理（窗口 HUD 与终端同一真源）。

### 4.2 集成/锚

- 默认 1× 离屏 640×360 A：md5 必须仍是 `4d988faaa4e2541e85ed5e6a2f7ee214`。
- 三张 golden ctest ±1 全绿；A/B 默认 parity 不变。
- `--ssaa 2`/`--ssaa 4` 的离屏 BMP：尺寸仍为请求的 `width×height`；1×/2×/4× 三张图的 md5 两两不同
  （证明档位真的作用到了像素）。**不断言“4× 边缘值必在 1×/2× 之间”**：resolved coverage 不保证这种
  逐像素序关系（1× 可能已在物体内、2× 可能是 50% 混合）。边缘平滑度由人眼门和对比图判定。
- HUD 文字在 2×/4× 下保持输出分辨率的清晰度（人眼门；截图放 notes）。
- `--ssaa 2 --view overdraw`/`--wireframe` 可运行且输出尺寸正确（调试路径在 resolve 之前）。
- `scripts/regenerate_golden.ps1` 默认核对模式实跑：三张图重生成到 `build/golden-regen/`，
  `assets/` 工作树不变；M3 的 2 个 ±1 字节差异被如实报告，ctest 仍绿。`-Write` 不在本里程碑执行
  （除非产品方明确批准重生成）。
- `scripts/bench.ps1` 实跑生成 summary.md；数字进 M10 notes。

### 4.3 性能/肉眼门

- Release MSVC 1280×720、60 帧：
  - flat 50000 B@auto：1×/2×/4× 的整帧 ms 与 raster 段；2×/4× 成本应近似 4×/16× 渲染量。
    resolve 额外成本由 `renderFrame` 的计时返回值累加，`[bench]` 打印 `resolve` 列后进 notes
    （不设硬 fps 门）。
  - dense 100000 B@auto 的 1× 作为 M8 的 15 fps 回归证据；SSAA 不用于 G3 门。
- 肉眼门（产品方）：`--ssaa 2`/`4` 窗口边缘明显平滑、HUD 仍清晰、`X` 切换生效、HUD `SSAA nX` 正确；
  `--ssaa 1` 与 M9 画面一致。

## 5. 交付清单

- 代码：`src/render/ssaa.{h,cpp}`、`src/app/surface.{h,cpp}`、`src/app/main.cpp`、`src/app/input.h`、
  `src/app/win32_window.cpp`、`src/app/cmdline.{h,cpp}`、`src/app/scene.{h,cpp}`、`CMakeLists.txt`、
  `tests/unit/test_ssaa.cpp`、`tests/unit/test_cmdline.cpp`、`tests/unit/test_scene.cpp`。
- 脚本：`scripts/regenerate_golden.ps1`、`scripts/bench.ps1`。
- 文档：M10 spec（本文）、M10 plan、`docs/notes/README.md`、`docs/notes/M10-SSAA与收尾.md`、
  README、`assets/golden/README.md`、效果图 3–4 张。
- 不提交：`build/bench-results/`、临时 BMP/PNG、任何重新生成但非零差异的 golden。

## 6. 已知边界（记录，不做）

- 8-bit sRGB 目标上的 SSAA：子采样已经过一次编码/量化，resolve 不是浮点线性 framebuffer 的精确平均。
- 4× 的填充率约为 1× 的 16×；在本机 dense/flat 上会显著掉帧，默认关闭。
- 只支持 1/2/4；任意 factor 需要新的尺寸/性能策略，留给以后。
- 不做 alpha blending、MSAA、temporal AA、HDR/tonemap。
- HUD 不参与 SSAA（这是设计目标，不是遗漏）。
- 运行时 `X` 切换会重新分配内部缓冲，切换瞬间有一次性分配/清空成本；不保证无卡顿。

## 7. 验收状态（2026-12-12 机器项 / 2026-12-13 肉眼门）

- 机器项通过：MSVC Debug **620/0**、MSVC Release **619/0**、MSYS2 g++ Debug **620/0**；
  ctest 两侧 100%。默认离屏 640×360 A/B md5 均为 `4d988faaa4e2541e85ed5e6a2f7ee214`；
  三张 golden ±1 全绿；M4/M6/checker 重生成逐字节相同，M3 为已知 2 个 ±1 字节。
- `--ssaa 1/2/4` 离屏输出均为请求尺寸，1×/2×/4× 三张 md5 两两不同；窗口 `--ssaa 2 --auto-close`
  冒烟通过；`--ssaa 2` 与 golden 互斥退出码 2。
- `scripts/regenerate_golden.ps1` 默认核对模式、`scripts/bench.ps1 -Frames 60` 实跑通过；
  `citecheck 679 refs / 0 problems`。
- 性能见 `docs/notes/M10-SSAA与收尾.md`；flat B@auto：1× 34.05 / 2× 86.03 / 4× 233.73 ms。
- **肉眼门通过（产品方 2026-12-13）**：窗口 2×/4× 的边缘平滑、HUD 清晰、`X` 切换与
  `SSAA nX` 标签；flat 近白背景上的 HUD 字距背景也已填实。机器项与视觉验收均关闭。
