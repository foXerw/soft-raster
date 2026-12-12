#include "render/sink.h"

#include <algorithm>
#include <cmath>

#include "render/color.h"
#include "render/triangle_setup.h"   // kTileSizePx：TILEBIN 的网格与后端同一常量

namespace sr {
namespace {

inline float grayToByte(float v) {
    return std::clamp(v, 0.0f, 1.0f);
}

// overdraw 与 tilebin 共用的色阶（0 ⇒ 黑；n ≥ kOverdrawRampTop ⇒ 平台色）。
// 唯一一份：两个视图的颜色若各自漂移，同一个计数在两张图里会给出不同答案。
LinearColor rampColor(uint32_t n) {
    if (n == 0) return LinearColor{0, 0, 0};
    const float t = std::min(static_cast<float>(n), static_cast<float>(kOverdrawRampTop)) /
                    static_cast<float>(kOverdrawRampTop);
    // 冷 → 暖：蓝单调降、红单调升，绿走中段。诊断视图要的是"越叠越暖"，不是好看。
    return LinearColor{t, 0.25f + 0.5f * t, 1.0f - t};
}

}  // namespace

void DebugViewSink::present(RenderTarget& target) {
    switch (view) {
        case View::Color:
            return;   // 恒等：调试视图绝不能改变正常显示

        case View::Depth: {
            // 近 = 亮，远 = 暗（与 depth 数值相反，因为 1.0 是最远）。
            // 归一化到 [depthNear, depthFar] 再取反：直接画 depth 的话，
            // 场景里几乎所有东西都挤在 1.0 附近（非线性深度的固有性质），
            // 看起来就是一片白 —— 那个"看起来正常"的视图毫无诊断价值。
            const float span = depthFar - depthNear;
            const float inv = (std::fabs(span) > 1e-9f) ? 1.0f / span : 0.0f;
            for (int y = 0; y < target.color.height; ++y) {
                for (int x = 0; x < target.color.width; ++x) {
                    const float d = target.depth.read(x, y);
                    const float t = (inv == 0.0f) ? 0.0f : (d - depthNear) * inv;
                    const float g = grayToByte(1.0f - t);
                    target.color.writePacked(x, y, encodeSRGB(LinearColor{g, g, g}));
                }
            }
            return;
        }

        case View::Gray: {
            for (int y = 0; y < target.color.height; ++y) {
                for (int x = 0; x < target.color.width; ++x) {
                    const LinearColor c = decodeSRGB(target.color.readPacked(x, y));
                    // 亮度系数在线性空间组合，然后再编码一次：
                    // 直接在 sRGB 字节上做加权平均会让亮色区域权重失真。
                    const float g = grayToByte(0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b);
                    target.color.writePacked(x, y, encodeSRGB(LinearColor{g, g, g}));
                }
            }
            return;
        }

        case View::Overdraw: {
            // 读**整张**计数缓冲 —— 这正是 D23 把它归 sink 侧的理由：FS 只看得到自己那一个片元。
            for (int y = 0; y < target.color.height; ++y) {
                for (int x = 0; x < target.color.width; ++x) {
                    // n == 0（含"本帧没开计数"的 nullptr）⇒ 纯黑：背景与"被画过一次"一眼分得开。
                    const uint32_t n = static_cast<uint32_t>(target.overdraw.read(x, y));
                    target.color.writePacked(x, y, encodeSRGB(rampColor(n)));
                }
            }
            return;
        }

        case View::TileBin: {
            // Backend A 没有分箱：不画假图。颜色缓冲保持 renderFrame 已写好的正常帧，
            // HUD 第二行由 app::viewHudLabel 说 "BACKEND A: NO BINS"。
            if (tileCounts == nullptr || tileCounts->empty()) return;
            // 网格由 target 尺寸与后端的同一个 kTileSizePx 算出；最后一列/行可以不满。
            // 数据是**最后一次 drawRange** 的 per-tile 条目数（app 侧快照），不是跨 DC 累计。
            const int tilesX = (target.color.width + kTileSizePx - 1) / kTileSizePx;
            const int tilesY = (target.color.height + kTileSizePx - 1) / kTileSizePx;
            for (int ty = 0; ty < tilesY; ++ty) {
                for (int tx = 0; tx < tilesX; ++tx) {
                    const size_t idx = static_cast<size_t>(ty) * static_cast<size_t>(tilesX) +
                                       static_cast<size_t>(tx);
                    const uint32_t n =
                        idx < tileCounts->size() ? (*tileCounts)[idx] : 0u;   // 缺项按 0，不越界读
                    const uint32_t packed = encodeSRGB(rampColor(n));
                    const int x0 = tx * kTileSizePx, y0 = ty * kTileSizePx;
                    const int x1 = std::min(x0 + kTileSizePx, target.color.width);
                    const int y1 = std::min(y0 + kTileSizePx, target.color.height);
                    for (int y = y0; y < y1; ++y)
                        for (int x = x0; x < x1; ++x) target.color.writePacked(x, y, packed);
                }
            }
            return;
        }
    }
}

}  // namespace sr
