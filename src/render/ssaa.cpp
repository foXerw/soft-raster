#include "render/ssaa.h"

#include <cassert>
#include <cstddef>

#include "render/color.h"

namespace sr {

bool isSupportedSsaaFactor(int factor) {
    return factor == kSsaaOff || factor == kSsaa2x || factor == kSsaa4x;
}

int nextSsaaFactor(int factor) {
    switch (factor) {
        case kSsaaOff: return kSsaa2x;
        case kSsaa2x: return kSsaa4x;
        case kSsaa4x: return kSsaaOff;
        default: return kSsaaOff;   // 非法输入回到"关"，与 nextFilter 的定义域外行为同族
    }
}

bool ssaaFits(int width, int height, int factor) {
    if (width <= 0 || height <= 0 || !isSupportedSsaaFactor(factor)) return false;
    // 用 long long 算乘法：这个函数也会被测试和运行时换档直接调用，
    // 不应该假设调用方已经把 int 限制在 16384。
    const long long internalW = static_cast<long long>(width) * factor;
    const long long internalH = static_cast<long long>(height) * factor;
    return internalW <= kMaxSsaaInternalDimension && internalH <= kMaxSsaaInternalDimension;
}

int nextAvailableSsaaFactor(int current, int width, int height) {
    int candidate = current;
    for (int i = 0; i < 3; ++i) {
        candidate = nextSsaaFactor(candidate);
        if (ssaaFits(width, height, candidate)) return candidate;
    }
    return current;
}

void resolveBoxFilter(const ColorTarget& src, ColorTarget dst, int factor) {
    const bool valid = (factor == kSsaa2x || factor == kSsaa4x) && src.pixels != nullptr &&
                       dst.pixels != nullptr && src.width == dst.width * factor &&
                       src.height == dst.height * factor && src.pitch >= src.width * 4 &&
                       dst.pitch >= dst.width * 4 && src.pitch % 4 == 0 && dst.pitch % 4 == 0;
    assert(valid);
    if (!valid) return;

    const int count = factor * factor;
    const float invCount = 1.0f / static_cast<float>(count);
    const size_t srcStride = static_cast<size_t>(src.pitch) / 4u;
    const size_t dstStride = static_cast<size_t>(dst.pitch) / 4u;

    for (int y = 0; y < dst.height; ++y) {
        for (int x = 0; x < dst.width; ++x) {
            float r = 0.0f, g = 0.0f, b = 0.0f;
            unsigned alphaSum = 0;
            for (int sy = 0; sy < factor; ++sy) {
                const uint32_t* row = src.pixels +
                                      (static_cast<size_t>(y) * factor + static_cast<size_t>(sy)) * srcStride +
                                      static_cast<size_t>(x) * factor;
                for (int sx = 0; sx < factor; ++sx) {
                    const uint32_t p = row[sx];
                    // 颜色先在解码后的线性空间求和；alpha 不是 gamma 编码，按字节平均。
                    r += srgb8ToLinear(static_cast<uint8_t>((p >> 16) & 0xFFu));
                    g += srgb8ToLinear(static_cast<uint8_t>((p >> 8) & 0xFFu));
                    b += srgb8ToLinear(static_cast<uint8_t>(p & 0xFFu));
                    alphaSum += (p >> 24) & 0xFFu;
                }
            }
            const uint8_t alpha = static_cast<uint8_t>((alphaSum + static_cast<unsigned>(count / 2)) /
                                                       static_cast<unsigned>(count));
            dst.pixels[static_cast<size_t>(y) * dstStride + static_cast<size_t>(x)] =
                packBGRA(linearToSrgb8(r * invCount), linearToSrgb8(g * invCount),
                         linearToSrgb8(b * invCount), alpha);
        }
    }
}

bool SsaaTarget::configure(int width, int height, int factor, uint32_t* outputPixels,
                           int outputPitch) {
    // 所有校验先于任何状态写入：configure 失败不得留下半个目标。
    if (!ssaaFits(width, height, factor) || outputPixels == nullptr ||
        outputPitch < width * 4 || outputPitch % 4 != 0) {
        return false;
    }
    m_output = ColorTarget{outputPixels, width, height, outputPitch};
    rebuild(factor);
    return true;
}

bool SsaaTarget::setFactor(int factor) {
    if (!ssaaFits(m_output.width, m_output.height, factor)) return false;
    if (factor == m_factor) return true;
    rebuild(factor);
    return true;
}

void SsaaTarget::rebuild(int factor) {
    const int internalW = m_output.width * factor;
    const int internalH = m_output.height * factor;
    const size_t pixelCount = static_cast<size_t>(internalW) * static_cast<size_t>(internalH);

    // 先构造新缓冲，成功后再 swap：bad_alloc 不会把现有视图指向半成品。
    std::vector<uint32_t> newColor;
    if (factor > 1) newColor.assign(pixelCount, 0u);
    std::vector<float> newDepth(pixelCount, 1.0f);

    m_internalColor.swap(newColor);
    m_depth.swap(newDepth);
    m_factor = factor;

    if (factor == 1) {
        // 1× 零拷贝：渲染目标与输出/截图/HUD 是同一块内存。
        m_target.color = m_output;
    } else {
        m_target.color = ColorTarget{m_internalColor.data(), internalW, internalH, internalW * 4};
    }
    m_target.depth = DepthTarget{m_depth.data(), internalW, internalH};
    m_target.overdraw = OverdrawTarget{};
    m_target.wireframe = nullptr;
}

void SsaaTarget::resolve() {
    if (m_factor > 1) resolveBoxFilter(m_target.color, m_output, m_factor);
}

}  // namespace sr
