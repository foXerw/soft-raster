#include "render/ssaa.h"

#include <cstdint>
#include <vector>

#include "harness.h"
#include "math/transform.h"
#include "render/builtin_shaders.h"
#include "render/color.h"
#include "render/render_backend.h"
#include "scene/mesh.h"

namespace {

constexpr uint32_t kBlack = 0xFF000000u;
constexpr uint32_t kWhite = 0xFFFFFFFFu;

struct Buf {
    int w = 0, h = 0, pitchPx = 0;
    std::vector<uint32_t> px;
    Buf(int width, int height, int pad = 0)
        : w(width), h(height), pitchPx(width + pad), px(static_cast<size_t>(pitchPx) * h, kBlack) {}
    sr::ColorTarget view() { return sr::ColorTarget{px.data(), w, h, pitchPx * 4}; }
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
    // 4× 超限时从 2× 必须能回到 1×，不能卡在 2×。
    SR_ASSERT_EQ(sr::nextAvailableSsaaFactor(2, 8193, 1), 1);
    // 2× 与 4× 都超限：保持 1×。
    SR_ASSERT_EQ(sr::nextAvailableSsaaFactor(1, 8193, 1), 1);
    // 2× 可、4× 不可：1×→2×，2×→1×。
    SR_ASSERT_EQ(sr::nextAvailableSsaaFactor(1, 8192, 720), 2);
    SR_ASSERT_EQ(sr::nextAvailableSsaaFactor(2, 8192, 720), 1);
    SR_ASSERT_EQ(sr::nextAvailableSsaaFactor(1, 4097, 180), 2);
    SR_ASSERT_EQ(sr::nextAvailableSsaaFactor(2, 4097, 180), 1);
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

SR_TEST(ssaa_resolve_alpha_averages_by_bytes) {
    Buf src(2, 2);
    src.at(0, 0) = sr::packBGRA(0, 0, 0, 0);
    src.at(1, 0) = sr::packBGRA(0, 0, 0, 0);
    src.at(0, 1) = sr::packBGRA(0, 0, 0, 255);
    src.at(1, 1) = sr::packBGRA(0, 0, 0, 255);
    uint32_t dst = 0;
    sr::resolveBoxFilter(src.view(), sr::ColorTarget{&dst, 1, 1, 4}, 2);
    SR_ASSERT_EQ((dst >> 24) & 0xFFu, 128u);   // 127.5 四舍五入；RGB 全 0
    SR_ASSERT_EQ(dst & 0x00FFFFFFu, 0u);
}

SR_TEST(ssaa_target_1x_aliases_output_and_resolve_is_noop) {
    std::vector<uint32_t> out(4 * 3, 0xDEADBEEFu);
    sr::SsaaTarget target;
    SR_ASSERT(target.configure(4, 3, 1, out.data(), 4 * 4));
    SR_ASSERT_EQ(target.factor(), 1);
    SR_ASSERT(target.target().color.pixels == out.data());
    SR_ASSERT_EQ(target.target().color.width, 4);
    SR_ASSERT_EQ(target.target().color.height, 3);
    SR_ASSERT_EQ(target.target().depth.width, 4);
    SR_ASSERT_EQ(target.target().depth.height, 3);
    SR_ASSERT(target.outputColor().pixels == out.data());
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
    SR_ASSERT(target.target().color.pixels == out.data());
    SR_ASSERT(target.setFactor(2));
    SR_ASSERT_EQ(target.factor(), 2);
    SR_ASSERT_EQ(target.target().color.width, 4);
    SR_ASSERT(target.outputColor().pixels == out.data());
    SR_ASSERT(target.setFactor(4));
    SR_ASSERT_EQ(target.factor(), 4);
    SR_ASSERT_EQ(target.target().color.width, 8);
    SR_ASSERT(target.setFactor(1));
    SR_ASSERT_EQ(target.factor(), 1);
    SR_ASSERT(target.target().color.pixels == out.data());
    SR_ASSERT_FALSE(target.setFactor(3));
    SR_ASSERT_EQ(target.factor(), 1);
    SR_ASSERT_EQ(target.target().color.width, 2);
}

SR_TEST(ssaa_target_same_factor_preserves_internal_content) {
    std::vector<uint32_t> out(2 * 2, kBlack);
    sr::SsaaTarget target;
    SR_ASSERT(target.configure(2, 2, 2, out.data(), 2 * 4));
    target.target().color.writePacked(0, 0, kWhite);
    target.target().color.writePacked(3, 3, 0xFF112233u);
    SR_ASSERT(target.setFactor(2));
    SR_ASSERT_EQ(target.factor(), 2);
    SR_ASSERT_EQ(target.target().color.readPacked(0, 0), kWhite);
    SR_ASSERT_EQ(target.target().color.readPacked(3, 3), 0xFF112233u);
}

SR_TEST(ssaa_target_failed_reconfigure_preserves_state) {
    std::vector<uint32_t> out(2 * 2, kBlack);
    sr::SsaaTarget target;
    SR_ASSERT(target.configure(2, 2, 2, out.data(), 2 * 4));
    target.target().color.writePacked(0, 0, kWhite);

    SR_ASSERT_FALSE(target.configure(2, 2, 3, out.data(), 2 * 4));   // 非法 factor
    SR_ASSERT_FALSE(target.configure(2, 2, 2, nullptr, 2 * 4));     // 空输出
    SR_ASSERT_EQ(target.factor(), 2);
    SR_ASSERT_EQ(target.target().color.width, 4);
    SR_ASSERT_EQ(target.target().color.readPacked(0, 0), kWhite);
    SR_ASSERT(target.outputColor().pixels == out.data());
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

SR_TEST(ssaa_target_renders_scene_at_internal_resolution_and_changes_edges) {
    constexpr int W = 64, H = 36;
    std::vector<uint32_t> direct(W * H, kBlack);
    std::vector<float> directDepth(W * H, 1.0f);
    sr::RenderTarget rt1;
    rt1.color = sr::ColorTarget{direct.data(), W, H, W * 4};
    rt1.depth = sr::DepthTarget{directDepth.data(), W, H};

    std::vector<uint32_t> ssaaOut(W * H, kBlack);
    sr::SsaaTarget ssaa;
    SR_ASSERT(ssaa.configure(W, H, 2, ssaaOut.data(), W * 4));
    SR_ASSERT_EQ(ssaa.target().color.width, W * 2);
    SR_ASSERT_EQ(ssaa.target().color.height, H * 2);
    SR_ASSERT_EQ(ssaa.target().depth.width, W * 2);

    sr::Mesh cube = sr::makeCube(2.0f, true);
    sr::applyPositionColors(cube);
    sr::VertexUniforms vu;
    vu.model = sr::Mat4::identity();
    vu.view = sr::makeLookAt({0, 0, 5}, {0, 0, 0}, {0, 1, 0});
    vu.proj = sr::makePerspective(1.047f, static_cast<float>(W) / static_cast<float>(H), 0.1f,
                                  100.0f);
    vu.normalMatrix = sr::Mat4::identity();

    sr::BackendA backend;
    sr::FrameStats stats1;
    sr::PipelineState st1;
    st1.target = &rt1;
    st1.vertexShader = sr::transformVS;
    st1.fragmentShader = sr::vertexColorFS;
    st1.vu = vu;
    st1.stats = &stats1;
    rt1.color.clear(kBlack);
    rt1.depth.clear();
    backend.draw(cube, st1);

    sr::FrameStats stats2;
    sr::PipelineState st2;
    st2.target = &ssaa.target();
    st2.vertexShader = sr::transformVS;
    st2.fragmentShader = sr::vertexColorFS;
    st2.vu = vu;
    st2.stats = &stats2;
    ssaa.target().color.clear(kBlack);
    ssaa.target().depth.clear();
    backend.draw(cube, st2);
    ssaa.resolve();

    SR_ASSERT(stats1.fragmentsWritten > 0);
    SR_ASSERT(stats2.fragmentsWritten > 0);
    int nonBlack = 0;
    int different = 0;
    for (size_t i = 0; i < direct.size(); ++i) {
        if ((ssaaOut[i] & 0x00FFFFFFu) != 0u) ++nonBlack;
        if (ssaaOut[i] != direct[i]) ++different;
    }
    SR_ASSERT(nonBlack > 0);     // resolve 不可能是 no-op（否则输出保持黑底）
    SR_ASSERT(different > 0);    // SSAA 确实改变了 1× 的场景像素（非仅 HUD）
}
