# M10 实施计划：SSAA（2×/4× + 线性 resolve）、golden 脚本化、笔记与效果图

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 以默认 1×、显式 `--ssaa 2|4` 的方式把整条 3D 管线跑在更大的内部 `RenderTarget` 上，再用线性空间 box filter resolve 到输出分辨率；HUD 在 resolve 之后绘制。配套完成 golden 重生成/性能一键脚本、M0–M10 笔记索引与 README 效果图，且默认 A/B 锚与三张 golden 一个字节不动。

**Architecture:** 在核心库新增 `sr::SsaaTarget`（拥有内部颜色/深度，输出颜色为外部视图）和 `sr::resolveBoxFilter`；`Surface` 只委托它。`renderFrame` 拆成 `renderScene → Surface::resolve → renderHud`，使场景/sink/wireframe 被超采样、HUD 保持输出分辨率。CLI/窗口 `X` 键/HUD 只负责选择档位；默认 1× 时内部颜色**别名**输出缓冲，resolve 是 no-op。

**Tech Stack:** C++20、现有 `ColorTarget`/`DepthTarget`/`RenderTarget`、sRGB LUT、CMake/CTest、MSVC + MSYS2 g++、Windows PowerShell 5.1、Win32 GDI。

**Spec:** `docs/superpowers/specs/2026-12-12-soft-raster-m10-ssaa-design.md`（权威；上游 `2026-11-21-soft-raster-design.md` §7.6/§8）

## Global Constraints

- 默认 1× 的离屏 640×360 A 帧 md5 必须仍是 `4d988faaa4e2541e85ed5e6a2f7ee214`；B 逐字节相同；三张 golden `e3b881…`/`1f767a…`/`7ffdeca…` 不变。**不重生成、不提交 golden**。
- SSAA 默认 **1×（关闭）**；`--ssaa` 只接受 1/2/4。2×/4× 是 opt-in，`--ssaa != 1` 与 golden/资产入口互斥。
- resolve 在**线性空间**：每个子采样 `decodeSRGB` → 线性 RGB 平均 → `linearToSrgb8` 编码一次；alpha 字节平均；源/目标 pitch 都按字节处理。
- HUD 在 resolve **之后**、输出分辨率；场景、debug sink、overdraw、wireframe 在 resolve **之前**、内部尺寸。
- 1× 不许多一次拷贝：`target().color.pixels == outputColor().pixels`，`resolve()` 不写字节。
- 内部尺寸上限：`width * factor <= 16384` 且 `height * factor <= 16384`；超过在 `parseCmdline` 报错。
- 相机输入换算（`pan`/`refit`）用**输出**宽高；viewport/投影/backends/sink/overdraw 用**内部**尺寸。
- 不做 MSAA、任意 factor、HDR/tonemap、alpha blending；不改 A/B 默认路径与 C 的 ±1 契约。
- 不加休眠旗标/字段：`--ssaa`、`X` 键、`SsaaTarget`、脚本、HUD 都要有生产消费者和断言。
- 测试条数只认二进制 `[done] N 个用例，失败 0 个`；MSVC Debug/Release 与 g++ 三侧零警告。
- 性能数字进 notes，不写 fps 测试断言；不许为了让表好看改夹具或门。
- 新注释必须说代码实际做的事；不确定的写"推导"而不是"实测"。
- 所有 golden/资产重生成默认只写 `build/`；`-Write` 覆盖工作树必须由产品方明确批准。

## Review Focus

1. **默认锚被帧拆分改坏**：`renderFrame → renderScene+renderHud` 可能改变 HUD 与场景的先后、统计 merge 或 clear 顺序。捕手：Task 2 的默认 md5、B parity、三张 golden；任何一字节变化先回退拆分层级。
2. **resolve 色彩/寻址错**：sRGB 字节平均（黑白各半得 128 而不是 188）、pitch 当 width、alpha/通道顺序错、少读最后一个样本。捕手：Task 1 的 6 条 resolve 用例。
3. **1× 别名/换档生命周期错**：`SsaaTarget` 的内部视图悬垂、`outputColor()` 指向旧 vector、`setFactor(1)` 没重新别名。捕手：Task 1 的 `ssaa_target_*`，Task 3 的窗口 `--auto-close` 冒烟。
4. **SSAA 被静默忽略或越界分配**：golden 入口不读 SSAA；`--width 16000 --ssaa 4` 请求数十 GB；`--ssaa` 与 `--dense` 被误拒。捕手：Task 3 的 CLI 用例 + 离屏输出尺寸/哈希。
5. **HUD 被降采样**：把 HUD 留在内部 target 会糊字，且默认像素可能变化。捕手：Task 2 的 md5（默认 HUD 必须逐字节不变）+ Task 5 的 4× 截图人眼检查。

---

## 文件结构

| 文件 | 职责 | 任务 |
|---|---|---|
| `src/render/ssaa.{h,cpp}` | factor 域/循环、线性 box resolve、拥有内部颜色/深度的 `SsaaTarget` | 1 |
| `tests/unit/test_ssaa.cpp` | resolve 数学、pitch、1× 别名、2×/4×、换档/非法配置 | 1 |
| `src/app/surface.{h,cpp}` | 输出/内部目标双视图、工厂 factor、`setSsaa`/`resolve` 委托 | 2/3 |
| `src/app/main.cpp` | `renderScene→resolve→renderHud`、offline/window/截图接 surface、CLI/X 键接线 | 2/3 |
| `src/app/cmdline.{h,cpp}` | `AppOptions.ssaa`、`--ssaa`、内部尺寸上限、golden 互斥 | 3 |
| `src/app/scene.{h,cpp}` | `ssaaHudTag`（可单测的 HUD 文本） | 3 |
| `src/app/input.h` / `src/app/win32_window.cpp` | `cycleSsaa` 字段与 `X` 键映射 | 3 |
| `tests/unit/test_cmdline.cpp` / `test_scene.cpp` | SSAA CLI/HUD 文本断言 | 3 |
| `scripts/regenerate_golden.ps1` | 默认核对到 `build/golden-regen/`；`-Write` 才覆盖 assets | 4 |
| `scripts/bench.ps1` | dense/flat A/B/C + flat B 的 1×/2×/4×，原始日志 + Markdown 汇总 | 4 |
| `docs/notes/M10-SSAA与收尾.md` / `docs/notes/README.md` | M10 笔记与 M0–M10 索引 | 5 |
| `README.md` / 上游 spec / `assets/golden/README.md` | 状态、用法、键位、脚本、效果图 | 5 |
| `docs/notes/img/m8-tilebin.png` / `m9-flat.png` / `m10-ssaa-compare.png` | README 效果图（展示用，不作回归锚） | 5 |

---

## Task 1: 核心 `SsaaTarget` 与线性 resolve

**Files:**
- Create: `src/render/ssaa.h`, `src/render/ssaa.cpp`
- Create: `tests/unit/test_ssaa.cpp`
- Modify: `CMakeLists.txt`（core 源列表 + tests 源列表）

**Interfaces:**
- Consumes: `ColorTarget`（`pixels/width/height/pitch`）、`DepthTarget`、`RenderTarget`、`decodeSRGB`/`linearToSrgb8`/`packBGRA`。
- Produces:
  ```cpp
  namespace sr {
  inline constexpr int kSsaaOff = 1;
  inline constexpr int kSsaa2x = 2;
  inline constexpr int kSsaa4x = 4;
  inline constexpr int kMaxSsaaInternalDimension = 16384;

  bool isSupportedSsaaFactor(int factor);   // 1 | 2 | 4
  int nextSsaaFactor(int factor);           // 1→2→4→1；非法输入返回 1
  bool ssaaFits(int width, int height, int factor);
  int nextAvailableSsaaFactor(int current, int width, int height);
  void resolveBoxFilter(const ColorTarget& src, ColorTarget dst, int factor);

  class SsaaTarget {
    public:
      SsaaTarget() = default;
      SsaaTarget(const SsaaTarget&) = delete;
      SsaaTarget& operator=(const SsaaTarget&) = delete;
      bool configure(int width, int height, int factor,
                     uint32_t* outputPixels, int outputPitch);
      bool setFactor(int factor);
      int factor() const;
      int width() const;
      int height() const;
      RenderTarget& target();
      const RenderTarget& target() const;
      ColorTarget outputColor() const;
      void resolve();
  };
  }
  ```
  `ssaaFits`：`width>0 && height>0 && factor∈{1,2,4}` 且 `width*factor <= 16384` 且 `height*factor <= 16384`。
  `resolveBoxFilter` 前置条件：factor ∈ {2,4}；`src` 尺寸 = `dst` 尺寸 × factor；两个 pitch 都是合法字节跨度。违反时 Debug assert + 立刻返回。
  `SsaaTarget` 不可拷贝/移动；`configure` 非法参数（含 `ssaaFits` 失败）返回 false 且不改状态；`setFactor` 非法或超尺寸上限返回 false 且不改状态；同 factor 直接成功。

- [ ] **Step 1: 写失败测试**

创建 `tests/unit/test_ssaa.cpp`：

```cpp
#include "render/ssaa.h"

#include <cstdint>
#include <vector>

#include "harness.h"

namespace {

constexpr uint32_t kBlack = 0xFF000000u;
constexpr uint32_t kWhite = 0xFFFFFFFFu;

struct Buf {
    int w = 0, h = 0, pitchPx = 0;
    std::vector<uint32_t> px;
    Buf(int width, int height, int pad = 0)
        : w(width), h(height), pitchPx(width + pad), px(static_cast<size_t>(pitchPx) * h, kBlack) {}
    sr::ColorTarget view() const { return sr::ColorTarget{px.data(), w, h, pitchPx * 4}; }
    uint32_t& at(int x, int y) { return px[static_cast<size_t>(y) * pitchPx + x]; }
};

uint32_t gray(uint8_t v) { return sr::packBGRA(v, v, v, 255); }

}  // namespace

SR_TEST(ssaa_factor_domain_and_cycle) {
    SR_ASSERT(sr::isSupportedSsaaFactor(1));
    SR_ASSERT(sr::isSupportedSsaaFactor(2));
    SR_ASSERT(sr::isSupportedSsaaFactor(4));
    SR_ASSERT_FALSE(sr::isSupportedSsaaFactor(0));
    SR_ASSERT_FALSE(sr::isSupportedSsaaFactor(3));
    SR_ASSERT_FALSE(sr::isSupportedSsaaFactor(8));
    SR_ASSERT_EQ(sr::nextSsaaFactor(1), 2);
    SR_ASSERT_EQ(sr::nextSsaaFactor(2), 4);
    SR_ASSERT_EQ(sr::nextSsaaFactor(4), 1);
    SR_ASSERT_EQ(sr::nextSsaaFactor(3), 1);
}

SR_TEST(ssaa_next_available_skips_factors_over_cap) {
    SR_ASSERT_EQ(sr::nextAvailableSsaaFactor(1, 1280, 720), 2);
    SR_ASSERT_EQ(sr::nextAvailableSsaaFactor(2, 1280, 720), 4);
    SR_ASSERT_EQ(sr::nextAvailableSsaaFactor(4, 1280, 720), 1);
    SR_ASSERT_EQ(sr::nextAvailableSsaaFactor(2, 8193, 1), 1);
    SR_ASSERT_EQ(sr::nextAvailableSsaaFactor(1, 8193, 1), 1);
    SR_ASSERT_EQ(sr::nextAvailableSsaaFactor(1, 8192, 720), 2);
    SR_ASSERT_EQ(sr::nextAvailableSsaaFactor(2, 8192, 720), 1);
}

SR_TEST(ssaa_fits_internal_dimension_cap) {
    SR_ASSERT(sr::ssaaFits(8192, 4096, 2));
    SR_ASSERT_FALSE(sr::ssaaFits(8193, 4096, 2));
    SR_ASSERT(sr::ssaaFits(4096, 4096, 4));
    SR_ASSERT_FALSE(sr::ssaaFits(4097, 4096, 4));
    SR_ASSERT_FALSE(sr::ssaaFits(0, 1, 1));
    SR_ASSERT_FALSE(sr::ssaaFits(1, 1, 3));
}

SR_TEST(ssaa_target_set_factor_rejects_over_cap) {
    std::vector<uint32_t> out(8193, kBlack);
    sr::SsaaTarget target;
    SR_ASSERT(target.configure(8193, 1, 1, out.data(), 8193 * 4));
    SR_ASSERT_FALSE(target.setFactor(2));   // 16386 > 16384
    SR_ASSERT_EQ(target.factor(), 1);
    SR_ASSERT_EQ(target.target().color.width, 8193);
}

SR_TEST(ssaa_resolve_2x_black_and_white_is_linear_not_byte_average) {
    Buf src(2, 2);
    src.at(0, 0) = kWhite;
    src.at(1, 0) = kWhite;   // 两黑两白 ⇒ 线性平均 0.5 ⇒ sRGB 188，不是字节平均 128
    uint32_t dst = 0;
    sr::resolveBoxFilter(src.view(), sr::ColorTarget{&dst, 1, 1, 4}, 2);
    SR_ASSERT_EQ(dst, gray(188));
}

SR_TEST(ssaa_resolve_solid_colors_roundtrip_all_256_bytes) {
    Buf src(2, 2);
    for (int v = 0; v <= 255; ++v) {
        for (uint32_t& p : src.px) p = gray(static_cast<uint8_t>(v));
        uint32_t dst = 0;
        sr::resolveBoxFilter(src.view(), sr::ColorTarget{&dst, 1, 1, 4}, 2);
        SR_ASSERT_EQ(dst, gray(static_cast<uint8_t>(v)));
    }
}

SR_TEST(ssaa_resolve_4x_uses_all_sixteen_samples) {
    Buf src(4, 4);
    src.at(3, 3) = kWhite;   // 最后一个样本；少读一个的平均会变
    uint32_t dst = 0;
    sr::resolveBoxFilter(src.view(), sr::ColorTarget{&dst, 1, 1, 4}, 4);
    // 线性平均 1/16；encode(1/16) 的 LUT 输出是 71（lround 70.71）。
    SR_ASSERT_EQ(dst, gray(71));
}

SR_TEST(ssaa_resolve_respects_source_and_destination_pitch) {
    Buf src(4, 4, 1);   // 每行 5 像素，第 5 个是 padding
    Buf dst(2, 2, 1);   // 每行 3 像素，第 3 个是 padding
    const uint8_t block[2][2] = {{10, 20}, {30, 40}};
    for (int by = 0; by < 2; ++by) {
        for (int bx = 0; bx < 2; ++bx) {
            for (int y = 0; y < 2; ++y)
                for (int x = 0; x < 2; ++x)
                    src.at(bx * 2 + x, by * 2 + y) = gray(block[by][bx]);
        }
        src.at(4, by * 2) = 0xDEADBEEFu;
        src.at(4, by * 2 + 1) = 0xDEADBEEFu;
        dst.at(2, by) = 0xDEADBEEFu;
    }
    sr::resolveBoxFilter(src.view(), dst.view(), 2);
    SR_ASSERT_EQ(dst.at(0, 0), gray(10));
    SR_ASSERT_EQ(dst.at(1, 0), gray(20));
    SR_ASSERT_EQ(dst.at(0, 1), gray(30));
    SR_ASSERT_EQ(dst.at(1, 1), gray(40));
    SR_ASSERT_EQ(dst.at(2, 0), 0xDEADBEEFu);
    SR_ASSERT_EQ(dst.at(2, 1), 0xDEADBEEFu);
    SR_ASSERT_EQ(src.at(4, 0), 0xDEADBEEFu);
    SR_ASSERT_EQ(src.at(4, 3), 0xDEADBEEFu);
}

SR_TEST(ssaa_resolve_channels_are_independent) {
    Buf src(2, 2);
    src.at(0, 0) = sr::packBGRA(255, 0, 0, 255);
    src.at(1, 0) = sr::packBGRA(0, 255, 0, 255);
    src.at(0, 1) = sr::packBGRA(0, 0, 255, 255);
    uint32_t dst = 0;
    sr::resolveBoxFilter(src.view(), sr::ColorTarget{&dst, 1, 1, 4}, 2);
    const uint8_t expected = sr::linearToSrgb8(0.25f);
    SR_ASSERT_EQ(dst, sr::packBGRA(expected, expected, expected, 255));
}

SR_TEST(ssaa_target_1x_aliases_output_and_resolve_is_noop) {
    std::vector<uint32_t> out(4 * 3, 0xDEADBEEFu);
    sr::SsaaTarget target;
    SR_ASSERT(target.configure(4, 3, 1, out.data(), 4 * 4));
    SR_ASSERT_EQ(target.factor(), 1);
    SR_ASSERT_EQ(target.target().color.pixels, out.data());
    SR_ASSERT_EQ(target.target().color.width, 4);
    SR_ASSERT_EQ(target.target().color.height, 3);
    SR_ASSERT_EQ(target.target().depth.width, 4);
    SR_ASSERT_EQ(target.target().depth.height, 3);
    SR_ASSERT_EQ(target.outputColor().pixels, out.data());
    target.resolve();
    for (const uint32_t p : out) SR_ASSERT_EQ(p, 0xDEADBEEFu);
}

SR_TEST(ssaa_target_2x_renders_at_double_extent_and_resolves) {
    std::vector<uint32_t> out(4 * 2, kBlack);
    sr::SsaaTarget target;
    SR_ASSERT(target.configure(4, 2, 2, out.data(), 4 * 4));
    SR_ASSERT_EQ(target.target().color.width, 8);
    SR_ASSERT_EQ(target.target().color.height, 4);
    SR_ASSERT_EQ(target.target().depth.width, 8);
    SR_ASSERT_EQ(target.target().depth.height, 4);
    target.target().color.clear(kBlack);
    for (int y = 0; y < 2; ++y)
        for (int x = 0; x < 2; ++x) target.target().color.writePacked(x, y, kWhite);
    target.resolve();
    SR_ASSERT_EQ(out[0], kWhite);
    SR_ASSERT_EQ(out[1], kBlack);
    SR_ASSERT_EQ(out[4], kBlack);
}

SR_TEST(ssaa_target_factor_switch_reallocates_and_rejects_invalid) {
    std::vector<uint32_t> out(2 * 2, kWhite);
    sr::SsaaTarget target;
    SR_ASSERT(target.configure(2, 2, 1, out.data(), 2 * 4));
    SR_ASSERT_EQ(target.target().color.pixels, out.data());
    SR_ASSERT(target.setFactor(2));
    SR_ASSERT_EQ(target.factor(), 2);
    SR_ASSERT_EQ(target.target().color.width, 4);
    SR_ASSERT_EQ(target.outputColor().pixels, out.data());
    SR_ASSERT(target.setFactor(4));
    SR_ASSERT_EQ(target.factor(), 4);
    SR_ASSERT_EQ(target.target().color.width, 8);
    SR_ASSERT(target.setFactor(1));
    SR_ASSERT_EQ(target.factor(), 1);
    SR_ASSERT_EQ(target.target().color.pixels, out.data());
    SR_ASSERT_FALSE(target.setFactor(3));
    SR_ASSERT_EQ(target.factor(), 1);
    SR_ASSERT_EQ(target.target().color.width, 2);
}

SR_TEST(ssaa_target_rejects_bad_configuration) {
    std::vector<uint32_t> out(8, kWhite);
    sr::SsaaTarget target;
    SR_ASSERT_FALSE(target.configure(2, 2, 3, out.data(), 8));
    SR_ASSERT_FALSE(target.configure(2, 2, 1, nullptr, 8));
    SR_ASSERT_FALSE(target.configure(2, 2, 1, out.data(), 4));
    SR_ASSERT_FALSE(target.configure(0, 2, 1, out.data(), 8));
    SR_ASSERT_EQ(target.factor(), 0);
}
```

- [ ] **Step 2: 跑测试确认 RED**

Run:
```bash
cmake --build build --config Debug --target soft_raster_tests
./build/Debug/soft_raster_tests.exe --only ssaa
```
Expected: 编译失败，`render/ssaa.h` 找不到（核心 API 尚不存在）。

- [ ] **Step 3: 实现 `src/render/ssaa.h`**

声明 D1 的常量、两个纯函数、`resolveBoxFilter`、`SsaaTarget`。`SsaaTarget` 成员：

```cpp
uint32_t* m_outputPixels = nullptr;
int m_outputPitch = 0;
int m_width = 0, m_height = 0, m_factor = 0;
ColorTarget m_output{};
RenderTarget m_target{};
std::vector<uint32_t> m_internalColor;
std::vector<float> m_depth;
bool rebuild(int factor);
```

- [ ] **Step 4: 实现 `src/render/ssaa.cpp`**

`ssaaFits`：`width>0 && height>0 && isSupportedSsaaFactor(factor)` 且两个轴的 `dimension*factor <= kMaxSsaaInternalDimension`。
`nextAvailableSsaaFactor`：从 `current` 起最多走三步 `nextSsaaFactor`，返回第一个 `ssaaFits` 通过的档位；都不通过返回 `current`。
`resolveBoxFilter`：断言 factor/dimensions/pitch；按 `src.pitch/4` 与 `dst.pitch/4` 寻址；每个输出像素读 `factor×factor` 个 `packed`，RGB 用 `srgb8ToLinear` 求和后乘 `1/(factor*factor)`，alpha 字节求和后用 `(sum + count/2)/count` 四舍五入，最后 `packBGRA(linearToSrgb8(...), ..., alpha)`。
`SsaaTarget::configure`：先校验 factor/尺寸/`ssaaFits`/空指针/`outputPitch >= width*4`，再提交状态并 `rebuild`。
`SsaaTarget::rebuild`：先构造新的内部颜色/深度 vector（factor 1 时内部颜色为空），成功后再 swap/提交视图；factor 1 时 `m_target.color = m_output`；深度始终按内部宽高分配并 `DepthTarget{...}`；清空 `m_target.overdraw`、`m_target.wireframe = nullptr`。
`SsaaTarget::setFactor`：非法或 `!ssaaFits(width,height,factor)` 返回 false；同值返回 true；否则调用 `rebuild`。`resolve` 只在 factor > 1 时调用 `resolveBoxFilter`。

- [ ] **Step 5: 跑目标测试与全套**

Run:
```bash
cmake --build build --config Debug --target soft_raster_tests
./build/Debug/soft_raster_tests.exe --only ssaa
ctest --test-dir build -C Debug --timeout 60 --output-on-failure
```
Expected: `ssaa` 用例全绿；全套 `[done] N 个用例，失败 0 个`，退出码 0。

- [ ] **Step 6: Commit**

```bash
git add src/render/ssaa.h src/render/ssaa.cpp tests/unit/test_ssaa.cpp CMakeLists.txt
git commit -m "feat(render)(M10): SsaaTarget 与线性 box resolve"
```

---

## Task 2: Surface 双目标 + `renderScene → resolve → renderHud`（仍恒为 1×）

**Files:**
- Modify: `src/app/surface.h`, `src/app/surface.cpp`
- Modify: `src/app/main.cpp:168-397, 403-452, 528-743`
- Test: 现有锚、`ctest`

**Interfaces:**
- Consumes: Task 1 的 `sr::SsaaTarget`。
- Produces:
  ```cpp
  class Surface {
    public:
      sr::RenderTarget& renderTarget();
      const sr::RenderTarget& renderTarget() const;
      sr::ColorTarget outputColor() const;
      void resolve();
      // width()/height() 仍是输出尺寸
  };
  std::unique_ptr<Surface> createOffscreenSurface(int width, int height, int ssaa);
  std::unique_ptr<Surface> createWindowSurface(int width, int height,
                                               const std::wstring& title, int ssaa,
                                               std::string& err);

  // main.cpp 内部
  void renderScene(sr::RenderTarget& target, float phase,
                   app::SceneState& scene, const app::AppOptions& opts,
                   sr::FrameStats& stats);
  void renderHud(sr::ColorTarget color, const std::string& statusLine,
                 app::SceneState& scene, const app::AppOptions& opts,
                 const sr::FrameStats& stats);
  double renderFrame(app::Surface& surface, float phase, const std::string& statusLine,
                     app::SceneState& scene, const app::AppOptions& opts,
                     sr::FrameStats* statsOut = nullptr);
  ```
  `renderFrame` 顺序固定：`renderScene` → `surface.resolve()` → `renderHud` → `statsOut->merge(stats)`；
  返回 resolve 的墙钟毫秒（1× no-op 约 0）。
- `saveScreenshot` 改收 `const sr::ColorTarget&`；`writeGolden` 用 factor 1。

- [ ] **Step 1: 记录 1× 基线**

Run:
```bash
ctest --test-dir build -C Debug --timeout 60 --output-on-failure
./build/Debug/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --out build/m10-task2-a.bmp
./build/Debug/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --backend b --threads 8 --out build/m10-task2-b.bmp
md5sum build/m10-task2-a.bmp build/m10-task2-b.bmp
```
Expected: 全绿；两个 md5 都是 `4d988faaa4e2541e85ed5e6a2f7ee214`。

- [ ] **Step 2: 改造 Surface**

`OffscreenSurface` 的输出颜色改为 `std::vector<uint32_t> m_color`（内存布局不变），构造时 `m_color.assign(w*h,0)`，然后 `m_ssaa.configure(w,h,ssaa,m_color.data(),w*4)`。`WindowSurface::init` 在 DIB 选入后 `m_ssaa.configure(w,h,ssaa,m_dib.pixels(),m_dib.pitch())`；失败时返回 false 并写 err。两个工厂都把 ssaa 传到构造/init。
`Surface` 删除 `m_target`，改为在 `protected` 区持有 `sr::SsaaTarget m_ssaa`，设置 `m_width/m_height` 后由派生类调用 `m_ssaa.configure(...)`；提供 `renderTarget()`/`outputColor()`/`resolve()`；保留 `width()`/`height()` 为输出尺寸。基类注释写清“输出永远给 HUD/截图/上屏，内部给 3D 管线”。

- [ ] **Step 3: 拆 `renderFrame`**

把现有 168–314 行的场景/sink/wireframe 原样搬进 `renderScene`，唯一的语义变化是 `sr::FrameStats stats` 改为参数 `sr::FrameStats& stats` 并在函数入口 `stats = sr::FrameStats{}`。
把 289–355 行的 HUD 原样搬进 `renderHud`，`target.color` 全部换成 `color`；`plan` 不再需要，视图标签仍读 `g_viewMode/g_backendMode`。
新 `renderFrame` 只做编排与 merge（顺序见 Interfaces），用 `sr::Timer` 只包住 `surface.resolve()` 并返回 elapsedMs；所有 clear、sink、wireframe、HUD 的内部语句与顺序不得改动。窗口调用点忽略返回值，离屏在 Task 3 累加。

- [ ] **Step 4: 接线所有调用点**

- `writeGolden`：`createOffscreenSurface(kGoldenWidth,kGoldenHeight,1)`；scene 写 `surface->renderTarget()`；保存 `surface->outputColor()`。
- `runOffscreen`：`createOffscreenSurface(o.width,o.height,1)`；循环调 `renderFrame(*surface,...)`；保存 `surface->outputColor()`。
- `runWindow`：`createWindowSurface(o.width,o.height,kWindowTitle,1,err)`；删除局部 `RenderTarget& target`；`refit`/`reload`/拖放用 `surface->width()/height()`；`pan` 用 `surface->height()`（输入是窗口像素）；截图用 `surface->outputColor()`；渲染用 `renderFrame(*surface,...)`。
- `saveScreenshot` 改为 `const sr::ColorTarget&`。

- [ ] **Step 5: 验证默认锚**

Run:
```bash
cmake --build build --config Debug
ctest --test-dir build -C Debug --timeout 60 --output-on-failure
./build/Debug/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --out build/m10-task2-a2.bmp
./build/Debug/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --backend b --threads 8 --out build/m10-task2-b2.bmp
md5sum build/m10-task2-a2.bmp build/m10-task2-b2.bmp
```
Expected: 全绿；md5 与 Step 1 完全一致。若变化，按 Review Focus 1 回退查 clear/HUD/merge 顺序。

- [ ] **Step 6: Commit**

```bash
git add src/app/surface.h src/app/surface.cpp src/app/main.cpp
git commit -m "refactor(app)(M10): Surface 双目标与 renderScene/resolve/HUD 分层（1× 字节不变）"
```

---

## Task 3: `--ssaa`、内部尺寸上限、`X` 键与 HUD

**Files:**
- Modify: `src/app/cmdline.h`, `src/app/cmdline.cpp`
- Modify: `src/app/scene.h`, `src/app/scene.cpp`
- Modify: `src/app/input.h`, `src/app/win32_window.cpp`
- Modify: `src/app/surface.h`（`setSsaa`/`ssaaFactor`）
- Modify: `src/app/main.cpp`
- Test: `tests/unit/test_cmdline.cpp`, `tests/unit/test_scene.cpp`

**Interfaces:**
- Consumes: Task 1/2 的 `SsaaTarget`/`Surface`；`sr::isSupportedSsaaFactor`/`nextAvailableSsaaFactor`。
- Produces:
  ```cpp
  struct AppOptions { int ssaa = 1; /* ... */ };
  bool Surface::setSsaa(int factor);   // 委托 SsaaTarget::setFactor
  int Surface::ssaaFactor() const;
  std::string app::ssaaHudTag(int factor);   // "SSAA 1X" | "SSAA 2X" | "SSAA 4X"
  // InputState
  bool cycleSsaa = false;   // X
  ```
  窗口 HUD 第一行在 `BACKEND/THR` 后插入 `SSAA nX`；离屏状态行仅在 factor>1 时追加 `SSAA nX`（默认 1× 像素不变）；终端 `[window]` banner 与 `[ssaa]` 切换行打印实际档位。

- [ ] **Step 1: 写失败 CLI/HUD 测试**

在 `test_cmdline.cpp` 增加：

```cpp
SR_TEST(cmdline_ssaa_domain_and_internal_size_cap) {
    bool ok = false;
    std::string err;
    {
        Args a{{}};
        const auto o = parse(a, ok, err);
        SR_ASSERT(ok);
        SR_ASSERT_EQ(o.ssaa, 1);
    }
    for (const char* v : {"2", "4"}) {
        Args a{{"--ssaa", v}};
        const auto o = parse(a, ok, err);
        SR_ASSERT(ok);
        SR_ASSERT_EQ(o.ssaa, v[0] == '2' ? 2 : 4);
    }
    for (const char* v : {"0", "3", "8"}) {
        Args a{{"--ssaa", v}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--ssaa") != std::string::npos);
        SR_ASSERT(err.find(v) != std::string::npos);
    }
    {
        Args a{{"--ssaa", "2x"}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--ssaa") != std::string::npos);
    }
    {
        Args a{{"--width", "8192", "--ssaa", "2"}};
        parse(a, ok, err);
        SR_ASSERT(ok);
    }
    {
        Args a{{"--width", "8193", "--ssaa", "2"}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--ssaa") != std::string::npos);
    }
    {
        Args a{{"--height", "4096", "--ssaa", "4"}};
        parse(a, ok, err);
        SR_ASSERT(ok);
    }
    {
        Args a{{"--height", "4097", "--ssaa", "4"}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
    }
}

SR_TEST(cmdline_rejects_ssaa_with_golden_and_asset_entries) {
    bool ok = false;
    std::string err;
    for (const char* flag : {"--golden-write", "--golden-write-textured",
                             "--golden-write-obj", "--golden-write-lit"}) {
        Args a{{"--ssaa", "2", flag, "out.bmp"}};
        if (std::string(flag) == "--golden-write-obj") {
            Args withObj{{"--ssaa", "2", flag, "out.bmp", "--obj", "assets/obj/cube.obj"}};
            parse(withObj, ok, err);
        } else {
            parse(a, ok, err);
        }
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--ssaa") != std::string::npos);
    }
    {
        Args a{{"--ssaa", "2", "--emit-checker-tga", "checker.tga"}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--ssaa") != std::string::npos);
    }
    {
        Args a{{"--ssaa", "1", "--golden-write", "out.bmp"}};
        parse(a, ok, err);
        SR_ASSERT(ok);
    }
}

SR_TEST(cmdline_allows_ssaa_with_fixtures_and_backends) {
    bool ok = false;
    std::string err;
    {
        Args a{{"--ssaa", "2", "--dense", "1000", "--backend", "b", "--threads", "2"}};
        parse(a, ok, err);
        SR_ASSERT(ok);
    }
    {
        Args a{{"--ssaa", "4", "--flat", "1000", "--backend", "c"}};
        parse(a, ok, err);
        SR_ASSERT(ok);
    }
}
```

在 `test_scene.cpp` 增加：

```cpp
SR_TEST(ssaa_hud_tag_matches_factor) {
    SR_ASSERT(app::ssaaHudTag(1) == "SSAA 1X");
    SR_ASSERT(app::ssaaHudTag(2) == "SSAA 2X");
    SR_ASSERT(app::ssaaHudTag(4) == "SSAA 4X");
}
```

- [ ] **Step 2: 跑测试确认 RED**

Run:
```bash
cmake --build build --config Debug --target soft_raster_tests
./build/Debug/soft_raster_tests.exe --only ssaa
```
Expected: 编译失败（`AppOptions::ssaa`/`ssaaHudTag` 不存在）。

- [ ] **Step 3: 实现 CLI 与 HUD 文本**

`cmdline.h` 加 `int ssaa = 1;` 与注释。`cmdline.cpp`：
- include `render/ssaa.h`；
- 循环里加 `--ssaa` 分支：`nextInt`、`isSupportedSsaaFactor`，错误文案点名 `--ssaa` 与值；
- golden/资产互斥段后加：`if (out.ssaa != 1 && (goldenEntries > 0 || !out.emitCheckerTga.empty()))` 报错；
- 循环末尾/离屏默认名前用 `sr::ssaaFits(out.width,out.height,out.ssaa)` 检查内部尺寸上限，失败报错；
- `usageString` 加 `--ssaa <1|2|4>` 与内部尺寸上限说明。
`scene.h/cpp` 加 `ssaaHudTag`，用 switch 1/2/4。

- [ ] **Step 4: 接 Surface 与输入**

`Surface` 加 `int ssaaFactor() const`、`bool setSsaa(int)`（委托 `m_ssaa`）。
`InputState` 加 `bool cycleSsaa = false;`；`win32_window.cpp` 的 `WM_KEYDOWN` 加 `case 'X': in->cycleSsaa = true; break;`。
`runWindow`：
- `createWindowSurface(..., o.ssaa, err)`；
- 键处理里 `next = sr::nextAvailableSsaaFactor(current, surface->width(), surface->height())`：
  按 1→2→4→1 跳过超限档（2× 下 4× 超限 ⇒ 回 1×，不卡死）；全不可用 ⇒ 保持原档并打印原因；
- status 行在 `backendTag` 后插入 `app::ssaaHudTag(surface->ssaaFactor())`；
- banner 加 `X=SSAA 1x/2x/4x`。
`runOffscreen`：
- 工厂传 `o.ssaa`；
- status 行在 factor>1 时追加 `"  " + app::ssaaHudTag(...)`；
- 每帧 `resolveMsSum += renderFrame(*surface,...)`；
- `[offscreen]` 行打印 `SSAA nX`（stderr/stdout 文本，不影响 BMP）；
- `[bench]` 行追加 `resolve <ms/帧>`（口径见 Task 5）。
`writeGolden` 继续显式传 1。

- [ ] **Step 5: 跑测试与档位冒烟**

Run:
```bash
cmake --build build --config Debug
ctest --test-dir build -C Debug --timeout 60 --output-on-failure
./build/Debug/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --ssaa 1 --out build/m10-ssaa1.bmp
./build/Debug/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --ssaa 2 --out build/m10-ssaa2.bmp
./build/Debug/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --ssaa 4 --out build/m10-ssaa4.bmp
./build/Debug/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --ssaa 2 --view overdraw --wireframe --out build/m10-ssaa2-debug.bmp
./build/Debug/soft-raster.exe --ssaa 2 --auto-close 3
md5sum build/m10-ssaa1.bmp
```
Expected:
- ctest 全绿；
- `m10-ssaa1.bmp` md5 仍是 `4d988faa…`；
- `m10-ssaa2/4.bmp` 都是 640×360，md5 与 1× 不同；
- overdraw+wireframe 命令成功；
- 窗口 `--ssaa 2 --auto-close 3` 退出码 0，终端打印 `[ssaa]`/`SSAA` 相关行。
- `--ssaa 2 --golden-write build/x.bmp` 应退出 2 并点名 `--ssaa`。

- [ ] **Step 6: Commit**

```bash
git add src/app/cmdline.h src/app/cmdline.cpp src/app/scene.h src/app/scene.cpp \
        src/app/input.h src/app/win32_window.cpp src/app/surface.h src/app/main.cpp \
        tests/unit/test_cmdline.cpp tests/unit/test_scene.cpp
git commit -m "feat(app)(M10): --ssaa 1/2/4、X 键与 HUD 档位"
```

---

## Task 4: golden 与 bench 脚本

**Files:**
- Create: `scripts/regenerate_golden.ps1`
- Create: `scripts/bench.ps1`
- Modify: `assets/golden/README.md`（重新生成入口指向脚本）
- Test: 脚本实跑

**Interfaces:**
- `regenerate_golden.ps1 -BuildDir build -Config Debug [-SkipTests] [-Write]`
  - 开头执行 `cmake --build $BuildDir --config $Config` 并检查退出码。
  - 默认核对：生成到 `build/golden-regen/`；`-Write` 才覆盖 `assets/golden/` 与 `assets/tga/checker.tga`。
  - 生成命令固定为：
    ```powershell
    & $exe --golden-write            (Join-Path $out "m3_cube.bmp")
    & $exe --golden-write-textured   (Join-Path $out "m4_textured_cube.bmp")
    & $exe --golden-write-lit        (Join-Path $out "m6_lit_sphere.bmp")
    & $exe --emit-checker-tga        (Join-Path $out "checker.tga")
    ```
  - 打印每个文件的 SHA256；核对模式下逐字节比较 `assets/` 与 `build/golden-regen/`，打印首个差异偏移与差异字节数（不因 M3 的 2 个 ±1 差异失败）。
  - 最后跑 `ctest --test-dir $BuildDir -C $Config --timeout 60 --output-on-failure`（`-SkipTests` 跳过）。
- `bench.ps1 -BuildDir build -Config Release -Frames 60 -Width 1280 -Height 720 -OutDir build/bench-results`
  - 开头执行 `cmake --build $BuildDir --config $Config` 并检查退出码；构建失败立即退出。
  - 场景固定：
    - `dense-a/b/c`：`--bench N --dense 100000 --width W --height H --backend a|b|c --threads 0 --out OutDir/<name>.bmp`
    - `flat-a/b/c`：同上，`--flat 50000`
    - `flat-b-ssaa2`、`flat-b-ssaa4`：`--flat 50000 --backend b --threads 0 --ssaa 2|4`
  - 每场景 stdout 写 `OutDir/<name>.txt`；解析 `[offscreen]` 平均 ms/帧 与 `[bench]` 的 `raster/rasterCpu/total/resolve`，写 `OutDir/summary.md`。
  - 脚本用 Windows PowerShell 5.1 兼容语法（无 `??`/三元）；路径全部用 `Join-Path`/`Resolve-Path`；失败看 `$LASTEXITCODE` 并 `exit 1`。

- [ ] **Step 1: 写两个脚本**

ASCII 输出/注释（避免 PowerShell 5.1 对无 BOM UTF-8 中文的解析问题）。`regenerate_golden.ps1` 必须在 `-Write` 前打印一行警告；默认核对模式不得调用任何写 `assets/` 的命令。

- [ ] **Step 2: 跑 golden 核对模式**

Run:
```bash
powershell.exe -NoProfile -ExecutionPolicy Bypass -File scripts/regenerate_golden.ps1 -SkipTests
git status --porcelain assets
```
Expected: 退出码 0；`assets/` 无修改；输出显示 m4/m6/checker 逐字节相同、m3 有 2 个 ±1 字节差异（与 `assets/golden/README.md` 记录一致）。

- [ ] **Step 3: 跑 ctest 与 bench 冒烟**

Run:
```bash
powershell.exe -NoProfile -ExecutionPolicy Bypass -File scripts/regenerate_golden.ps1
powershell.exe -NoProfile -ExecutionPolicy Bypass -File scripts/bench.ps1 -Frames 2
```
Expected: ctest 全绿；`build/bench-results/summary.md` 存在，8 个场景各有 `.txt`，无解析崩溃。

- [ ] **Step 4: Commit**

```bash
git add scripts/regenerate_golden.ps1 scripts/bench.ps1 assets/golden/README.md
git commit -m "chore(scripts)(M10): golden 核对/重生成与 bench 全量脚本"
```

---

## Task 5: 性能表、M10 笔记、索引与 README 效果图

**Files:**
- Create: `docs/notes/M10-SSAA与收尾.md`
- Create: `docs/notes/README.md`
- Create: `docs/notes/img/m7-overdraw.png`, `m8-tilebin.png`, `m9-flat.png`, `m10-ssaa-compare.png`
- Modify: `README.md`
- Modify: `docs/superpowers/specs/2026-11-21-soft-raster-design.md`（M10 行 + 默认 1× 偏离说明）
- Modify: `assets/golden/README.md`（脚本入口，若 Task 4 未改）

**Interfaces:**
- Consumes: Task 4 的 `bench.ps1` 输出、Task 3 的离屏 SSAA 图。
- Produces: 索引、笔记、README 状态与图片。

- [ ] **Step 1: 生成三张效果图**

Run（Release 或 Debug 均可；优先 Release）：
```bash
./build/Release/soft-raster.exe --obj assets/obj/cube.obj --view overdraw --wireframe \
  --offscreen --frames 1 --width 640 --height 360 --out build/m7-overdraw.bmp
./build/Release/soft-raster.exe --dense 2000 --backend b --threads 4 --view tilebin \
  --offscreen --frames 1 --width 640 --height 360 --out build/m8-tilebin.bmp
./build/Release/soft-raster.exe --flat 50000 --backend c --wireframe \
  --offscreen --frames 1 --width 640 --height 360 --out build/m9-flat.bmp
./build/Release/soft-raster.exe --obj assets/obj/cube.obj --ssaa 1 \
  --offscreen --frames 1 --width 640 --height 360 --out build/m10-ssaa1.bmp
./build/Release/soft-raster.exe --obj assets/obj/cube.obj --ssaa 4 \
  --offscreen --frames 1 --width 640 --height 360 --out build/m10-ssaa4.bmp
```
用 PowerShell `System.Drawing` 转 PNG：M7/M8 全图直接保存；M9 取中心区域 nearest 放大（flat 平色
本身没有可看的纹理，线框才是结构）；M10 选同一轮廓区域（用 `Read` 查看 BMP 后定坐标，记录在
笔记里），以 nearest 放大 4× 并排成 `m10-ssaa-compare.png`。图片只展示，不参与测试。

- [ ] **Step 2: 跑全量 bench 并记录数字**

Run:
```bash
powershell.exe -NoProfile -ExecutionPolicy Bypass -File scripts/bench.ps1 -Frames 60
```
把 `build/bench-results/summary.md` 的 1×/2×/4× 行、以及 dense/flat 的 A/B/C 行抄进 M10 笔记；同时记录 `[offscreen]`（含 resolve/HUD）与 `[bench] total`（drawRange）以及单独解析的 `resolve` ms 三者的口径差异。若 4× 过慢，如实写。

- [ ] **Step 3: 写 M10 笔记与索引**

`docs/notes/M10-SSAA与收尾.md` 至少包含：
1. SSAA vs MSAA 的选择；默认 1× 是对上游“默认 2×”的明确偏离（产品方 2026-12-12 决定）。
2. 数据流图（scene→resolve→HUD）与为什么 HUD 必须在 resolve 后。
3. 线性 resolve 推导：黑白 2× 得 188，字节平均得 128；8-bit sRGB 量化边界。
4. `SsaaTarget` 的 1× 别名不变量与换档生命周期。
5. 性能表（flat B@auto 1×/2×/4×；dense/flat A/B/C 仍引用 M9 表并标注本机复测）。
6. CLI/`X` 键/HUD、golden 互斥、内部尺寸上限。
7. 脚本用法；golden 核对模式与 M3 的 2 个 ±1 差异。
8. 效果图说明、复跑命令、已知边界。

`docs/notes/README.md` 用表格索引 M0–M10，每行“为什么/学到什么”一句话，链接到各笔记与 `docs/guide/README.md`。

- [ ] **Step 4: 更新 README 与上游 spec**

- README 运行块加：
  ```bash
  ./build/Release/soft-raster.exe --ssaa 2
  ./build/Release/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --ssaa 4 --out ssaa4.bmp
  powershell -NoProfile -ExecutionPolicy Bypass -File scripts/regenerate_golden.ps1
  powershell -NoProfile -ExecutionPolicy Bypass -File scripts/bench.ps1
  ```
- 按键表加 `X` 循环 SSAA；HUD 描述加 `SSAA nX`。
- 效果图区补 M7 overdraw+wireframe、M8 tilebin、M9 flat 线框、M10 SSAA compare，并链接 M10 笔记。
- 里程碑表 M10 行改成“机器项通过；肉眼门待产品方”（产品方确认后再 ✅），并链接 M10 笔记。
- 上游 spec §8 的 SSAA 段加偏离说明：M10 实施为默认 1×、`--ssaa 2|4` opt-in；M10 行在验收后更新状态。
- `assets/golden/README.md` 的“重新生成”改为脚本核对/`-Write` 两段，保留 M3 2 字节历史说明。

- [ ] **Step 5: 全套验证**

Run:
```bash
cmake --build build --config Debug
cmake --build build --config Release
ctest --test-dir build -C Debug --timeout 60 --output-on-failure
ctest --test-dir build -C Release --timeout 60 --output-on-failure
cmake --build build-gcc
ctest --test-dir build-gcc --timeout 60 --output-on-failure
./build/Debug/soft-raster.exe --offscreen --frames 1 --width 640 --height 360 --out build/m10-final-a.bmp
md5sum build/m10-final-a.bmp
PYTHONIOENCODING=utf-8 python -I build/lead-check/citecheck.py
```
Expected: 三侧全绿；默认 md5 不变；citecheck `problems 0`。若 line 引用越界，更新到当前行号。

- [ ] **Step 6: Commit**

```bash
git add docs/notes/M10-SSAA与收尾.md docs/notes/README.md docs/notes/img/m7-overdraw.png \
        docs/notes/img/m8-tilebin.png docs/notes/img/m9-flat.png docs/notes/img/m10-ssaa-compare.png \
        README.md docs/superpowers/specs/2026-11-21-soft-raster-design.md assets/golden/README.md
git commit -m "docs(M10): SSAA 笔记、notes 索引、README 效果图与最终状态"
```

---

## 自检

- **Spec 覆盖**：G1 Task1/2/3；G2 Task2；G3 Task2/3/5；G4 Task3；G5 Task4；G6 Task5。
- **类型一致**：`SsaaTarget::configure/setFactor/target/outputColor/resolve` 在 Task1 定义，Task2/3 只调用这些签名；`SsaaTarget` 的 `ColorTarget outputColor() const` 与 `renderScene` 无关。
- **Review Focus 的捕手**：1→Task2 Step5；2→Task1 Step1；3→Task1 Step1 + Task3 Step5；4→Task3 Step1/5；5→Task2 Step5 + Task5 Step1/Step5。
- **比例**：计划只钉接口/测试/命令；实现细节留给执行者，未把整个 `ssaa.cpp` 或脚本正文写成转录。
