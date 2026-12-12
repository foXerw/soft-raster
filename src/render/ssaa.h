#pragma once

#include <cstdint>
#include <vector>

#include "render/render_target.h"

namespace sr {

// M10 的 SSAA（超采样）档位。1 = 关；2/4 = 内部宽高各放大 2/4 倍。
inline constexpr int kSsaaOff = 1;
inline constexpr int kSsaa2x = 2;
inline constexpr int kSsaa4x = 4;

// 内部宽高上限与 app 的 kMaxDimension 同一族。没有这个上限时，
// `--width 16000 --ssaa 4` 会请求数十 GB 的颜色 + 深度缓冲。
inline constexpr int kMaxSsaaInternalDimension = 16384;

bool isSupportedSsaaFactor(int factor);   // 1 | 2 | 4
int nextSsaaFactor(int factor);           // 1→2→4→1；非法输入返回 1

// width/height 是**输出**尺寸；两个轴乘 factor 后都不得超过内部上限。
bool ssaaFits(int width, int height, int factor);

// 窗口 X 键的"下一档"：按 nextSsaaFactor 循环，跳过 ssaaFits 失败的档位。
// 所有档位都不可用（例如宽 8193 时 2×/4× 都超限）⇒ 返回 current。
// 没有这个函数时，2×→4× 超限会永远停在 2×，用户无法用 X 回到 1×。
int nextAvailableSsaaFactor(int current, int width, int height);

// 线性空间 box filter：每个输出像素读 factor×factor 个 sRGB8 子采样，
// decodeSRGB → 线性 RGB 平均 → 只 encode 一次；alpha 按字节平均。
//
// 前置条件：factor ∈ {2,4}；src 尺寸 = dst 尺寸 × factor；两个 pitch 都是
// 合法的字节跨度（>= width*4 且 4 字节对齐）。违反时 Debug 断言并立即返回。
void resolveBoxFilter(const ColorTarget& src, ColorTarget dst, int factor);

// 拥有内部颜色/深度，输出颜色是外部（DIB/离屏堆内存）的非拥有视图。
// 1× 时内部颜色**别名**输出，resolve 不写任何字节；2×/4× 时内部颜色/深度
// 是自有 vector。不可拷贝/移动：视图指向自己的成员。
class SsaaTarget {
  public:
    SsaaTarget() = default;
    SsaaTarget(const SsaaTarget&) = delete;
    SsaaTarget& operator=(const SsaaTarget&) = delete;

    // 校验 factor、尺寸、ssaaFits、输出指针与 pitch；失败返回 false 且不改状态。
    bool configure(int width, int height, int factor, uint32_t* outputPixels, int outputPitch);
    // 非法 factor 或新尺寸超出 ssaaFits 上限 ⇒ false 且不改状态；同 factor 直接成功。
    bool setFactor(int factor);

    int factor() const { return m_factor; }
    int width() const { return m_output.width; }
    int height() const { return m_output.height; }

    RenderTarget& target() { return m_target; }
    const RenderTarget& target() const { return m_target; }
    ColorTarget outputColor() const { return m_output; }

    void resolve();   // 1× no-op；2×/4× 调 resolveBoxFilter

  private:
    void rebuild(int factor);

    int m_factor = 0;
    ColorTarget m_output{};
    RenderTarget m_target{};
    std::vector<uint32_t> m_internalColor;   // 仅 factor > 1 使用
    std::vector<float> m_depth;
};

}  // namespace sr
