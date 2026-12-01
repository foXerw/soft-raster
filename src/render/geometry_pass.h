#pragma once
// M8.4 Task 4.3（R-P2）：一次 draw call 的**共享几何阶段**——唯一一份。
//
// 为什么必须唯一一份（M5 lex.h 判例）：逐字重复的逻辑块会各自悄悄漂移。A 与 B 的几何阶段
// （VS → 六面裁剪 → 线框收集 → 扇形重三角化 → 投影 → Setup → 拒绝计数 → V/C/S 三段 lap）
// 若各写一份，改一处忘另一处就是"A/B 逐字节相同"锚的静默失效。所以抽成这一个模板，两个
// 后端都调它；副本会被评审按缺陷提。
//
// 回调里放什么（A 与 B 的唯一差异，像素循环体本身不在这里）：
//   - A：onAccepted = 原有逐像素循环（写整帧）+ trianglesRasterized 计数 + msRaster lap。
//   - B：onAccepted = bin_.push(setup) + trianglesRasterized 计数（像素留到 tile pass 写）。
//   msRaster 的 lap 留给调用者：A 在像素循环末尾用**同一只** stage 秒表 lap（相邻 lap 首尾
//   相接、telescoping 求和 ⇒ 四段划分 drawRange 时间）；B 的 msRaster 是 tile pass 墙钟
//   （join 前后各读一次，另测），不在本阶段 lap。V/C/S 三段随几何进本函数（唯一一份）。
//
// grid 为什么由调用者给：setupTriangle 只用 grid 写 out.tileRange（triangle_setup.cpp:87），
// 几何/extent/平面方程/接受判定全依赖**全帧** color.width/height（spec D4：几何只跑一次、
// 坐标永远全帧）。A 不需要 tile 信息 ⇒ 传 TileGrid{}（tileRange 停在空 Rect）；B 要分箱 ⇒
// 传 TileGrid::forTarget(...)。几何阶段本身对两者逐位相同——反面方案（按 tile 局部原点重算
// edge function）已被 spec §3.3 否决：平移后 c 变、大坐标下舍入不同 ⇒ 边缘像素与 A 差一个。
//
// header-only：geometryPass 是模板（OnAccepted 要能被内联，C5），且每帧热路径。

#include <algorithm>
#include <cstddef>
#include <cstdint>

#include "bench/timer.h"
#include "render/clipping.h"
#include "render/pipeline.h"
#include "render/triangle_setup.h"
#include "render/viewport.h"
#include "render/wireframe.h"
#include "scene/mesh.h"

namespace sr {

// 计数自增（nullptr 安全）。原住 render_backend.cpp 的匿名 namespace；几何阶段与两个后端
// 的回调都要用 ⇒ 提到这里成唯一一份（三份副本就是三个会各自漂的地方，M5 lex.h 判例）。
inline void bump(FrameStats* s, int64_t FrameStats::*field, int64_t n = 1) {
    if (s != nullptr) s->*field += n;
}

// 一次 draw call 的几何阶段。begin/end 是**已夹进索引数组范围**的下标（夹钳在调用方）。
// 每个**被接受**的三角形调一次 onAccepted(setup, state)；拒绝原因的计数与 V/C/S 三段 lap
// 全在这里（唯一一份）。调用方保证 state.target != nullptr 且索引非空（早退在调用方）。
template <class OnAccepted>
void geometryPass(const Mesh& mesh, const PipelineState& state, size_t begin, size_t end,
                  const TileGrid& grid, Timer& stage, OnAccepted&& onAccepted) {
    FrameStats* stats = state.stats;
    RenderTarget& target = *state.target;
    const Viewport vp = Viewport::fromColorTarget(target.color);   // 全帧视口（spec D4）
    const size_t count = end - begin;
    // trianglesSubmitted 在 VS 循环之前（与 A 原位一致）：数的是提交的三角形个数。
    bump(stats, &FrameStats::trianglesSubmitted, static_cast<int64_t>(count / 3));

    // 一个已裁剪的三角形：投影 → Setup → 交给回调。写成 lambda 保持内联（C5：内层不许间接派发）。
    auto setupOne = [&](const ClipVertex& a, const ClipVertex& b, const ClipVertex& c) {
        const ClipVertex cv[3] = {a, b, c};
        ScreenVertex sv[3];
        for (int k = 0; k < 3; ++k) sv[k] = vp.project(cv[k]);

        TriangleSetup setup;
        SetupResult res;
        const bool accepted = setupTriangle(sv, target.color, state.cull, grid, setup, res);
        // setup 段到此结束 —— 被拒绝的三角形也消费了投影+setup 时间，同样要归段。
        // 扇形重三角化会多次进入本 lambda ⇒ 累加（+=），不是覆盖。
        if (stats != nullptr) stats->msSetup += stage.lapMs();
        if (!accepted) {
            // 拒绝原因分开计数：offscreen 是正常事件，degenerate/nonfinite 是上游有问题的信号。
            // 把它们混成一个数会掩盖 bug（Task 2.4 的测试守住这条）。
            switch (res.reason) {
                case RejectReason::NonFinite:
                case RejectReason::Degenerate: bump(stats, &FrameStats::trianglesDegenerate); break;
                case RejectReason::Backface: bump(stats, &FrameStats::trianglesBackfaceCulled); break;
                case RejectReason::Offscreen: bump(stats, &FrameStats::trianglesOffscreen); break;
                default: bump(stats, &FrameStats::trianglesDegenerate); break;
            }
            return;
        }
        onAccepted(setup, state);
    };

    for (size_t i = begin; i + 2 < end; i += 3) {
        // ---- Vertex Shader ----
        ClipVertex cv[3];
        for (int k = 0; k < 3; ++k) {
            const uint32_t idx = mesh.indices[i + k];
            VSIn in;
            in.position = mesh.positions[idx];
            in.normal = idx < mesh.normals.size() ? mesh.normals[idx] : Vec3{0, 1, 0};
            in.uv = idx < mesh.uvs.size() ? mesh.uvs[idx] : Vec2{0, 0};
            in.color = idx < mesh.colors.size() ? mesh.colors[idx] : Vec4{1, 1, 1, 1};
            cv[k] = state.vertexShader != nullptr ? state.vertexShader(in, state.vu) : ClipVertex{};
        }
        if (stats != nullptr) stats->msVertex += stage.lapMs();

        // ---- Clipping（六面）----
        ClipVertex clipped[kMaxClippedVerts];
        const int n = clipPolygonToFrustum(cv, clipped);
        // clip 段在 continue 之前归段：被裁掉的三角形也消费了裁剪时间，
        // 漏掉这一 lap 会把它的耗时错记进下一个三角形的 VS 段。
        if (stats != nullptr) stats->msClip += stage.lapMs();
        if (n == 0) {
            bump(stats, &FrameStats::trianglesClippedOut);
            continue;
        }
        // 线框收集在裁剪之后、扇形之前，且只在 wireframe != nullptr 时（反目标 #4：关闭时零额外遍历）。
        if (target.wireframe != nullptr) collectPolygonEdges(clipped, n, vp, *target.wireframe);
        // ---- 扇形重三角化：凸多边形 out[0], out[i], out[i+1] ----
        for (int t = 1; t + 1 < n; ++t) setupOne(clipped[0], clipped[t], clipped[t + 1]);
    }

    // 残缺尾巴（count % 3 != 0）：防御性分支 —— parseObj（M5.2）保证 group 3 对齐，
    // 生产代码目前到不了这里（Ruling 45：保留）。一个坏 group 只记一次 degenerate，
    // 不许断言带走整帧，更不许把尾巴凑成三角形越界读（Review Focus 3）。
    if (count % 3 != 0) bump(stats, &FrameStats::trianglesDegenerate);
}

}  // namespace sr