#pragma once
// 测试共用的极小工具。只给测试用，不进生产代码。
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "harness.h"
#include "math/vec.h"
#include "render/backend_b.h"       // BackendB（golden-under-B）
#include "render/render_target.h"
#include "render/texture.h"
#include "render/triangle_setup.h"  // kTileSizePx
#include "scene/golden_scene.h"     // kGoldenWidth / kGoldenHeight

// 一张灰度 RGBA8 图：每个纹素 rgb = fn(x,y)、a = 255。
// 纹理相关的测试都需要"按坐标给值"的图，而**值就是坐标的函数**是唯一能让人一眼看出
// 采样取到了哪个纹素的写法（取错一个纹素，读回来的数字自己就会说出来）。
// 放在这里而不是每个测试文件各写一份：test_texture 与 test_sampler 用的是同一个构造器，
// 副本的用法是先各自悄悄改样，然后两条测试对同一个函数给出不同的结论。
inline sr::ImageRGBA8 makeGrayImage(int w, int h, uint8_t (*fn)(int x, int y)) {
    sr::ImageRGBA8 img;
    img.width = w;
    img.height = h;
    img.rgba.assign(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u, 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const uint8_t v = fn(x, y);
            const size_t at = (static_cast<size_t>(y) * static_cast<size_t>(w) +
                               static_cast<size_t>(x)) * 4u;
            img.rgba[at] = v;
            img.rgba[at + 1] = v;
            img.rgba[at + 2] = v;
            img.rgba[at + 3] = 255;
        }
    }
    return img;
}

// 常用值函数。命名比 lambda 好在：断言失败时能报出"用的是哪张图"。
inline uint8_t grayConstant200(int, int) { return 200; }
inline uint8_t grayXPlus1(int x, int y) { return static_cast<uint8_t>(x + y * 16 + 1); }

inline void expectVec3Near(const sr::Vec3& a, float x, float y, float z, float tol) {
    SR_ASSERT_NEAR(a.x, x, tol);
    SR_ASSERT_NEAR(a.y, y, tol);
    SR_ASSERT_NEAR(a.z, z, tol);
}

// 就地构造（绝不按值返回）：RenderTarget 里存的是指向自己成员的裸指针。
struct Canvas {
    std::vector<uint8_t> colorMem;
    std::vector<float> depthMem;
    sr::RenderTarget rt;

    explicit Canvas(int w, int h)
        : colorMem(static_cast<size_t>(w) * h * 4u, 0), depthMem(static_cast<size_t>(w) * h, 1.0f) {
        rt.color = sr::ColorTarget{reinterpret_cast<uint32_t*>(colorMem.data()), w, h, w * 4};
        rt.depth = sr::DepthTarget{depthMem.data(), w, h};
    }
};

// 逐字节比较一块缓冲；不等时报出**首差像素坐标**（变异取证要它）。elemSize：color/depth=4、
// overdraw=1。走调用方自己的裸内存（不是视图读法），钉的是"增量落在了这块内存"。
// 红行指向这里（唯一一份，parity 与 golden-under-B 共用），定位靠消息里的标签：
// <夹具>@<线程数> <缓冲名> 首差像素 (x,y)。
inline void compareBytes(const void* a, const void* b, size_t bytes, size_t elemSize, int w,
                         const char* what, const char* label) {
    if (std::memcmp(a, b, bytes) == 0) return;
    const uint8_t* pa = static_cast<const uint8_t*>(a);
    const uint8_t* pb = static_cast<const uint8_t*>(b);
    for (size_t i = 0; i < bytes; ++i) {
        if (pa[i] != pb[i]) {
            const size_t pix = i / elemSize;
            char msg[256];
            std::snprintf(msg, sizeof msg, "%s %s 首差像素 (x=%zu,y=%zu) 字节%zu A=0x%02X B=0x%02X",
                          label, what, pix % static_cast<size_t>(w), pix / static_cast<size_t>(w),
                          i, pa[i], pb[i]);
            srtest::reportFailure(__FILE__, __LINE__, msg);
            return;
        }
    }
}

// M9：颜色缓冲按"每通道容差"比较（C 的契约是 ±1；depth/overdraw 仍用 compareBytes 逐位）。
// elemSize = 4（packed BGRA）；逐字节算差，首差 > tolerance 时报像素坐标/字节/两值/差值。
// 与 compareBytes 一样走调用方裸内存，钉的是"增量真的落在颜色缓冲里"。
inline void compareColorTolerance(const void* a, const void* b, size_t bytes, size_t elemSize,
                                  int w, int tolerance, const char* what, const char* label) {
    const uint8_t* pa = static_cast<const uint8_t*>(a);
    const uint8_t* pb = static_cast<const uint8_t*>(b);
    for (size_t i = 0; i < bytes; ++i) {
        const int delta = std::abs(static_cast<int>(pa[i]) - static_cast<int>(pb[i]));
        if (delta <= tolerance) continue;
        const size_t pix = i / elemSize;
        char msg[256];
        std::snprintf(msg, sizeof msg,
                      "%s %s 首差像素 (x=%zu,y=%zu) 字节%zu A=0x%02X B=0x%02X delta=%d tol=%d",
                      label, what, pix % static_cast<size_t>(w), pix / static_cast<size_t>(w), i,
                      pa[i], pb[i], delta, tolerance);
        srtest::reportFailure(__FILE__, __LINE__, msg);
        return;
    }
}

// M8.5 golden-under-B 的共用比较：三个 golden 场景文件各调一次，所以逻辑与理由只写一份
// （test_golden_scene_textured.cpp / test_obj_golden.cpp / test_golden_lit.cpp）。
// scene(target, stats, backend)：backend == nullptr ⇒ 场景函数走默认参（内部 fallbackA()）。
// 同一个场景函数先用默认后端（A）渲一次，再用 BackendB 的三档线程数 {1, 2, all} 各渲一次，
// color 与 depth 两块缓冲逐字节相同（不写盘、不比参考图：参考图的 md5 由既有 golden 测试守，
// 它们走默认参 ⇒ 仍是 A）。两侧编译器都跑：进程内比较，不涉及跨编译器的 pow 差异，没有 [skip]。
// what 是失败信息里的场景名（"textured" / "obj" / "lit"），红行带线程数与首差像素坐标。
//
// 假测试防线："尾参被忽略（函数内部仍画自己的 BackendA）"会红吗？会 —— 最后两行读的是**传进去的**
// BackendB 的分箱快照：尾参被忽略时它一次 drawRange 都没跑过，lastTileCount() 报 0
// （backend_b.h：没分箱的后端一律报"没有分箱"）。只比字节抓不到这条，因为 A 与 B 本来就逐字节相同。
template <typename Scene>
void expectGoldenUnderBMatchesA(Scene&& scene, const char* what) {
    // 局部名带 Scene 前缀：这是被许多 TU include 的头，kW/kH 这类短名会撞上某个 TU 自己的
    // 全局常量（test_golden_lit.cpp 就有 kW/kH ⇒ MSVC C4459）。
    constexpr int kSceneW = sr::kGoldenWidth;
    constexpr int kSceneH = sr::kGoldenHeight;
    Canvas a{kSceneW, kSceneH};
    sr::FrameStats sa;
    scene(a.rt, &sa, nullptr);
    // 期望的 tile 数由 kTileSizePx 算（320×180、32 ⇒ 10×6 = 60），不写死字面量。
    const int expectTiles = ((kSceneW + sr::kTileSizePx - 1) / sr::kTileSizePx) *
                            ((kSceneH + sr::kTileSizePx - 1) / sr::kTileSizePx);
    for (const unsigned threads : {1u, 2u, 0u}) {   // 0 = hardware_concurrency
        Canvas b{kSceneW, kSceneH};
        sr::FrameStats sb;
        sr::BackendB backendB;
        backendB.setThreads(threads);
        scene(b.rt, &sb, &backendB);
        const std::string tag =
            std::string(what) + "@" + (threads == 0 ? std::string("all") : std::to_string(threads));
        compareBytes(a.colorMem.data(), b.colorMem.data(), a.colorMem.size(), 4, kSceneW, "color",
                     tag.c_str());
        compareBytes(a.depthMem.data(), b.depthMem.data(), a.depthMem.size() * sizeof(float),
                     sizeof(float), kSceneW, "depth", tag.c_str());
        SR_ASSERT_EQ(backendB.lastTileCount(), expectTiles);
        SR_ASSERT(backendB.lastBinEntryCount() > 0);
    }
}
