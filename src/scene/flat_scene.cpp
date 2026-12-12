#include "scene/flat_scene.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

#include "math/mat.h"
#include "render/builtin_shaders.h"
#include "render/color.h"

namespace sr {
namespace {

// 屏幕空间四边形网格：列/行按 16:9 近似，让 quad 在 1280×720 上接近正方。
// 只覆盖 NDC [-1,1]^2；给定 quadsPerLayer 后取 cols = ceil(sqrt(q*aspect))、rows = ceil(q/cols)，
// 最后一行允许不满（迭代只走 q 个 quad）。
void appendQuadLayer(int quadsPerLayer, float z, Mesh& m) {
    constexpr float kAspect = 16.0f / 9.0f;
    const int cols = std::max(1, static_cast<int>(std::ceil(std::sqrt(
                                    static_cast<double>(quadsPerLayer) * kAspect))));
    const int rows = std::max(1, (quadsPerLayer + cols - 1) / cols);

    m.positions.reserve(static_cast<size_t>(quadsPerLayer) * 4u);
    m.colors.reserve(static_cast<size_t>(quadsPerLayer) * 4u);
    m.indices.reserve(static_cast<size_t>(quadsPerLayer) * 6u);
    for (int q = 0; q < quadsPerLayer; ++q) {
        const int cx = q % cols;
        const int cy = q / cols;
        const float x0 = -1.0f + 2.0f * static_cast<float>(cx) / static_cast<float>(cols);
        const float x1 = -1.0f + 2.0f * static_cast<float>(cx + 1) / static_cast<float>(cols);
        const float y0 = -1.0f + 2.0f * static_cast<float>(cy) / static_cast<float>(rows);
        const float y1 = -1.0f + 2.0f * static_cast<float>(cy + 1) / static_cast<float>(rows);
        const uint32_t base = static_cast<uint32_t>(m.positions.size());
        m.positions.push_back({x0, y0, z});
        m.positions.push_back({x1, y0, z});
        m.positions.push_back({x1, y1, z});
        m.positions.push_back({x0, y1, z});
        for (int k = 0; k < 4; ++k) {
            m.colors.push_back({1.0f, 1.0f, 1.0f, 1.0f});
        }
        // cull 关掉，绕向不影响可见性；两个三角形覆盖一个 quad。
        m.indices.push_back(base + 0);
        m.indices.push_back(base + 1);
        m.indices.push_back(base + 2);
        m.indices.push_back(base + 0);
        m.indices.push_back(base + 2);
        m.indices.push_back(base + 3);
    }
    m.recomputeBounds();
}

}  // namespace

void makeFlatQuads(int triangleBudget, std::vector<Mesh>& out) {
    out.clear();
    if (triangleBudget <= 0) return;
    const int perLayer = std::max(2, triangleBudget / kFlatLayers);
    const int quadsPerLayer = std::max(1, perLayer / 2);
    for (int layer = 0; layer < kFlatLayers; ++layer) {
        Mesh m;
        // 远 → 近：layer 0 z=0.9，layer kFlatLayers-1 z=0.75。深度 test `<=` + 这个顺序
        // ⇒ 每层都通过、都着色（overdraw ≈ kFlatLayers），与 dense 的"内层先画"同一个手法。
        const float z = 0.9f - 0.05f * static_cast<float>(layer);
        appendQuadLayer(quadsPerLayer, z, m);
        out.push_back(std::move(m));
    }
}

void renderFlatScene(int triangleBudget, RenderTarget& target, FrameStats* stats,
                     RenderBackend& backend) {
    // 只清深度；颜色底色归调用方（与 renderDenseScene 的 R-P24 同规）。
    target.depth.clear();

    std::vector<Mesh> layers;
    makeFlatQuads(triangleBudget, layers);
    if (layers.empty()) return;

    PipelineState st;
    st.target = &target;
    st.stats = stats;
    st.vertexShader = sr::transformVS;
    // 为隔离覆盖/插值，flat 走管线的 baseColor 路径（FS 为空）：不读光照/贴图，也没有
    // 逐像素 shader 函数指针调用。dense 保留完整 Blinn-Phong，用来展示 shader 主导时
    // SIMD 的收益有限（M9 notes 的两张表就是这组对照）。
    st.fragmentShader = nullptr;
    st.depthTest = true;
    st.depthWrite = true;
    st.cull.backfaceCull = false;          // 屏幕空间 quad 的绕向不重要
    st.vu.model = Mat4::identity();
    st.vu.view = Mat4::identity();
    st.vu.proj = Mat4::identity();
    st.vu.normalMatrix = Mat4::identity();
    // 每层一个可区分的平色；最后一层（最近）会赢，中心像素是它的颜色。
    static const LinearColor kLayerColors[kFlatLayers] = {
        {0.35f, 0.20f, 0.20f}, {0.20f, 0.35f, 0.20f},
        {0.20f, 0.20f, 0.35f}, {0.85f, 0.85f, 0.85f},
    };
    for (int i = 0; i < static_cast<int>(layers.size()); ++i) {
        st.fu.baseColor = kLayerColors[i % kFlatLayers];
        backend.draw(layers[static_cast<size_t>(i)], st);   // 每层一次 draw call
    }
}

}  // namespace sr
