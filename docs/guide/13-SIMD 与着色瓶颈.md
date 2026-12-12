# 13 — SIMD 与着色瓶颈

## 这一章要解决什么问题

第 12 章结束时 Backend B 已经能多线程跑分箱，但每个像素仍是标量：dense 100000 在 Release
B@auto 下 17.6 fps，raster 段 21.5 ms/帧。M9 的问题是：**把覆盖、深度比较、插值做成 SIMD，
能快多少？** 答案不是"越多越好"——M9 的实测给出两个方向相反的结果：

- 覆盖/插值主导、且**没有逐像素 shader** 的 `--flat`：C 的 raster 是 B 的 **1.87×**；
- shader 主导的 `--dense`（Blinn-Phong）：C ≈ B，甚至略慢。

这一章交付：一个 4-wide 的 edge function 覆盖掩码片段、8×8 微 tile 的 SIMD 像素阶段形状、
以及"为什么 GPU 必须把 shader 也 SIMT 化"的实测账。`file:line` 指向当前树。

## 片段 1：4-wide edge function + top-left 掩码

SSE2 的 `__m128` 一次装 4 个 float。一个 edge function 是
`f(x,y) = n.x·x + n.y·y + c`；对 4 个像素中心同时求值，`_mm_cmpgt_ps` / `_mm_cmpeq_ps`
得到逐 lane 的布尔掩码，`_mm_movemask_ps` 把 4 个符号位压成一个 4-bit 整数。

```cpp
// 13 章片段 1：一条 edge function 在 4 个像素中心上的 SSE2 覆盖掩码。
// 顶/左规则：v > 0 一定进；v == 0 只有 top-left 边才进。
#include <emmintrin.h>
#include <cstdio>

int main() {
    constexpr float nx = 1.0f, ny = 1.0f, c = -20.0f;   // f(x,y)=x+y-20
    const int y = 8;
    // 像素中心 (x+0.5, y+0.5)，x = 8..11
    const __m128 px = _mm_setr_ps(8.5f, 9.5f, 10.5f, 11.5f);
    const __m128 py = _mm_set1_ps(static_cast<float>(y) + 0.5f);
    const __m128 v = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_set1_ps(nx), px),
                                           _mm_mul_ps(_mm_set1_ps(ny), py)),
                                _mm_set1_ps(c));
    const __m128 gt = _mm_cmpgt_ps(v, _mm_setzero_ps());
    const __m128 eq = _mm_cmpeq_ps(v, _mm_setzero_ps());
    // nx > 0 ⇒ 这条边是"左边" ⇒ v == 0 也进（top-left 规则）。
    const unsigned mask = static_cast<unsigned>(_mm_movemask_ps(_mm_or_ps(gt, eq)));
    alignas(16) float vals[4];
    _mm_store_ps(vals, v);
    std::printf("values: %.1f %.1f %.1f %.1f\n", vals[0], vals[1], vals[2], vals[3]);
    const unsigned gtMask = static_cast<unsigned>(_mm_movemask_ps(gt));
    std::printf("gt mask: %u (0x%X)  top-left mask: %u (0x%X)\n", gtMask, gtMask, mask, mask);
}
```

编译运行（x64 上 SSE2 是基线；`-msse2` 只是把意图写明）：

```bash
g++ -std=c++20 -Wall -Wextra -ffp-contract=off -msse2 snippet1.cpp -o snippet1 && ./snippet1
```

本机实测（g++ 16.2.0 MSYS2 UCRT64）：

```text
values: -3.0 -2.0 -1.0 0.0
gt mask: 0 (0x0)  top-left mask: 8 (0x8)
```

四个值分别是 `x+y-20` 在 (8.5,8.5)…(11.5,8.5) 的结果：-3、-2、-1、0。`gt mask = 0`
（没有 lane 严格大于 0）；但 nx>0 ⇒ 这条边是左边 ⇒ `v == 0` 的第 4 个 lane 也进 ⇒
`0x8`。**如果看到 `gt mask` 与 `top-left mask` 相同**，说明 top-left 的 `==0` 分支没接上；
如果 mask 的 bit 顺序反了，先检查 `_mm_setr_ps` 的 lane 顺序与 `_mm_movemask_ps` 的 bit0
对应关系。

## 指回本仓库：生产版本的 SIMD 像素阶段

| 概念 | 片段 | 生产 | 关键位置 |
|---|---|---|---|
| 4-wide/8-wide 抽象 | 手写 `__m128` | `simd::Vec` + 分离 mul/add | `src/render/simd_lanes.h` |
| 覆盖掩码 | 一条 edge | 三条 edge 的 `&`，top-left 逐边 | `src/render/simd_pixel.cpp` 的 `edgeMaskN` |
| 深度 | 无 | 逐 lane `planeDepth` 求值/比较，**不递推** | `simdPixelPassTile` |
| 1/w | 无 | 逐 lane 精确、夹取/计数与 `interpolateAt` 同语义 | `simdPixelPassTile` |
| 属性 | 无 | `attr/w` 行首精确、行内递推，再乘 `1/w` | `simdPixelPassTile` |
| 微 tile | 一行 4 像素 | 8×8 micro tile，只迭代 `extent ∩ tileRect` | `simdPixelPassTile`；`micro_pixel.h` |
| 后端 | 无 | `BackendC` 复用 `TiledBackend`/`tiledDrawRange` | `backend_c.{h,cpp}`；`tiled_draw_range.h` |
| flat 快路 | 无 | 无 FS 时只做覆盖/深度/常量色，不组装 Varyings | `simdPixelPassTile` 的 `baseColorOnly` |
| AVX2 | 无 | 同一份逻辑，`SR_SIMD_AVX2` 只编译 `simd_pixel.cpp` | `CMakeLists.txt` |

生产的两条路径：

1. **有 FS**（dense/lit）：SIMD 覆盖/深度 + 属性前向差分；FS 仍逐像素标量。
2. **无 FS**（`--flat`）：`fragmentShader == nullptr` ⇒ baseColor 快路，不组装 12 个 varying、
   不调 FS；这是"shader 缺席时 SIMD 能赢"的对照。

## 四个坑（都有一手账）

1. **4-wide 不是 8-wide**。`_mm_movemask_ps` 只返回 4 位；`__m128` 装 8 个 float 会静默
   截断/编译错。SSE2 基线是 4-wide；8-wide 是 AVX2（`SR_SIMD_AVX2`），且在本机实测**更慢**
   （flat C@1 raster 41.7 → 55.8 ms），所以默认 OFF。别把"用了 AVX2"当成"必然更快"。
2. **前向差分只用于 attr/w，不用于深度/1/w**。深度决定后续深度测试序列；1/w 决定 clamp
   计数。两者逐 lane 精确求值，才能让覆盖/深度/计数与标量严格相等（M9 spec D2）；只有
   颜色允许 ±1，实测最大通道差 1、差异像素 1–2 个/帧。
3. **top-left 的 `==0` 必须按边判**。`nx > 0 || (nx == 0 && ny > 0)` 是边的属性，不是像素的；
   漏掉它会让共享边出现缝隙或双写，overdraw/颜色在边缘红。
4. **baseColor 快路不是"跳过测试"**：它仍做覆盖、深度、overdraw、计数，只是不组装 varying/
   不调 FS。`simd_basecolor_path_matches_scalar_without_fs` 与 C 的 flat parity 逐字节钉住。

## 你应该看到 X；如果你看到 Y，说明 Z 错了

1. **片段 1**：`gt mask 0 (0x0)`、`top-left mask 8 (0x8)`。不同 ⇒ top-left 或 lane 顺序错。
2. **C 的 flat 明显快于 B，dense 不明显**：
   `--bench 60 --flat 50000 --backend b|c --threads 0` 的 `raster`：C 约为 B 的 1.87×；
   `--dense 100000` 的 `raster`：C ≈ B（甚至略慢）。如果 flat 也没变快，先确认
   `--flat` 真的走了 baseColor 快路（`fragmentShader == nullptr`），再看 micro tile 是否
   只处理了 `extent ∩ tileRect`。
3. **默认 A/B 锚不变**：`--offscreen --frames 1 --width 640 --height 360` 与
   `--backend b --threads 8` 的 md5 都应是 `4d988faaa4e2541e85ed5e6a2f7ee214`。变了 ⇒ C 的
   改动漏进了 A/B 路径（C 是 opt-in，不该影响它们）。
4. **C 的 parity**：`--only backend_c` 全绿；颜色每通道 ≤1、depth/overdraw/计数逐位。
   如果 depth/overdraw 红，先查深度是否被前向差分（不允许）或 micro tile 边界重复/漏写。

## 复跑这一章

```bash
# 片段（私有目录，不进构建树）
g++ -std=c++20 -Wall -Wextra -ffp-contract=off -msse2 snippet1.cpp -o snippet1 && ./snippet1

# C 的一致性
./build/Debug/soft_raster_tests.exe --only backend_c

# 两张性能表（Release）
./build/Release/soft-raster.exe --bench 60 --flat 50000  --width 1280 --height 720 --backend b --threads 0 --out b.bmp
./build/Release/soft-raster.exe --bench 60 --flat 50000  --width 1280 --height 720 --backend c --threads 0 --out c.bmp
./build/Release/soft-raster.exe --bench 60 --dense 100000 --width 1280 --height 720 --backend b --threads 0 --out b.bmp
./build/Release/soft-raster.exe --bench 60 --dense 100000 --width 1280 --height 720 --backend c --threads 0 --out c.bmp
```

完整表、±1 分布、AVX2 边界见 `docs/notes/M9-SIMD与着色瓶颈.md`。数字随机器变，**结构**不变：
SIMD 能吃掉覆盖/插值，吃不掉 shader 与串行几何。
