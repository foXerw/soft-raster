// M9：--flat 分层四边形夹具。目标不是"好看"，而是把时间压在像素阶段（覆盖/插值），
// 让 Backend C 的 SIMD 有可测量的空间；Task 7 的 --bench 表用 raster > VS+clip+setup
// 作为"像素主导"的实测判据（不写成计时断言，避免调度抖动造成闪红）。

#include "scene/flat_scene.h"

#include <cstdint>
#include <vector>

#include "app/scene.h"
#include "harness.h"
#include "render/render_backend.h"
#include "test_util.h"

SR_TEST(flat_quads_are_layered_screen_space_and_budgeted) {
    std::vector<sr::Mesh> layers;
    sr::makeFlatQuads(50000, layers);
    SR_ASSERT_EQ(layers.size(), static_cast<size_t>(sr::kFlatLayers));
    int64_t total = 0;
    for (const sr::Mesh& m : layers) {
        SR_ASSERT(m.triangleCount() > 0);
        for (const sr::Vec3& p : m.positions) {
            SR_ASSERT(p.x >= -1.0f && p.x <= 1.0f);
            SR_ASSERT(p.y >= -1.0f && p.y <= 1.0f);
            SR_ASSERT(p.z >= -1.0f && p.z <= 1.0f);
        }
        total += m.triangleCount();
    }
    // 预算按层均分 + 每 quad 2 三角形；实际数可能因网格取整略少，但不许超预算。
    SR_ASSERT(total > 40000);
    SR_ASSERT(total <= 50000);
}

SR_TEST(flat_scene_draws_every_layer_and_is_unlit) {
    Canvas c{320, 180};
    sr::FrameStats s;
    sr::BackendA a;
    sr::renderFlatScene(8000, c.rt, &s, a);
    SR_ASSERT_EQ(s.drawCalls, sr::kFlatLayers);   // 每层一次 draw call
    // 少一层就只剩 3 屏覆盖 ⇒ 172800；四层 = 230400。门卡在 3 屏之上，漏一层会红。
    SR_ASSERT(s.fragmentsWritten > (sr::kFlatLayers - 1) * 320 * 180);
    SR_ASSERT(s.fragmentsShaded == s.fragmentsWritten);   // unlit：覆盖即着色
    SR_ASSERT_EQ(s.fragmentsDepthRejected, 0);            // 远→近，每层都过深度
    // 中心像素必须等于**最近层**的平色，未受光照/贴图/任何 FS 影响。
    SR_ASSERT_EQ(c.rt.color.readPacked(160, 90),
                 sr::encodeSRGB(sr::kFlatLayerColors[sr::kFlatLayers - 1]));
}

SR_TEST(flat_fixture_label_says_flat_only_when_active) {
    app::SceneState scene;
    app::AppOptions o;
    o.flatTriangles = 4000;
    app::setFlatFixtureLabel(scene, o);
    SR_ASSERT(scene.modelLabel == "FLAT");
    o.flatTriangles = 0;
    scene.modelLabel = "CUBE";
    app::setFlatFixtureLabel(scene, o);
    SR_ASSERT(scene.modelLabel == "CUBE");   // 关掉时一个字段都不碰
}
