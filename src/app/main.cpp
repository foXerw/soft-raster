#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// 顺序与宏都有作用：WIN32_LEAN_AND_MEAN 少拉一坨头，
// NOMINMAX 保住 std::min/std::max —— windows.h 的 min/max 宏会把
// `std::min(best, v)` 解析成成员访问，报错信息还特别难看懂（C2589）。
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>   // CommandLineToArgvW（WIN32_LEAN_AND_MEAN 不带它）

#include "app/cmdline.h"
#include "app/input.h"
#include "app/path.h"
#include "app/scene.h"
#include "app/surface.h"
#include "app/view_mode.h"   // M6.5（D23）：视图 → FS 选择 + 帧末 sink
#include "bench/timer.h"
#include "loader/bmp_writer.h"
#include "loader/lex.h"   // displayPath（Ruling 62：消息里的路径不用 .string()）
#include "loader/model.h"      // loadModel（--golden-write-obj 的装配入口）
#include "loader/obj_scene.h"  // renderObjGoldenScene（M5.7 锚 3 的场景函数）
#include "loader/tga_writer.h"
#include "math/transform.h"
#include "render/backend_b.h"     // M8.4：BackendB（--backend b）
#include "render/backend_c.h"     // M9：BackendC（--backend c）
#include "render/builtin_shaders.h"
#include "render/color.h"
#include "render/render_backend.h"
#include "render/sampler.h"
#include "render/sink.h"
#include "render/ssaa.h"   // M10：sr::nextSsaaFactor / kMaxSsaaInternalDimension
#include "render/overlay_font.h"
#include "render/patterns.h"
#include "scene/golden_scene.h"
#include "scene/camera.h"
#include "scene/dense_scene.h"   // M8.1：renderDenseScene（--dense 验收夹具）
#include "scene/flat_scene.h"    // M9：renderFlatScene（--flat 像素/覆盖主导夹具）
#include "scene/fit.h"   // kDefaultFovYRadians（P24：投影与 fit 同一个角）
#include "scene/mesh.h"
#include "render/raster_scalar.h"
#include "render/render_target.h"
#include "render/wireframe.h"   // M7.9：WireframeBuffer + strokeWireframe（帧末描边）
#include "version.h"

#ifndef SR_VERSION
#define SR_VERSION "0.0.0-unspecified"
#endif

namespace {

const wchar_t* kWindowTitle = L"soft-raster — 纯 CPU 软件光栅化";

[[maybe_unused]] constexpr float kTop = 0.06f;   // 一个"有得看"的渐变，用来确认像素真的在流动
[[maybe_unused]] constexpr float kBottom = 0.85f;

// 渲染一整帧。M0 还没有任何 3D：能证明"像素从我们手里走到了屏幕"就够。
// 从这里到 M2 之间唯一的变化是"这一帧的内容由谁产生"。
bool g_gradientBackground = false;   // 由 --gradient 打开
bool g_showBackfaces = false;   // B 键切换（M7.9 起）：只作用于 fallback 立方体，drawModel 用默认 cull 不读它
sr::DebugViewSink g_sink;       // 帧末 sink：view 每帧由 planView 写入（D23）
// 'V' 循环：color → depth → gray → normal → overdraw → tilebin（M6.5 建循环，M7.9 加进
// OVERDRW，M8.6 加进 TILEBIN；顺序真源是 app::nextViewMode，dense 下跳过 normal）。
// 状态是 ViewMode 而不是 sink.view —— normal 根本不是 sink（它是 FS 视图），旧枚举装不下它（D23）。
app::ViewMode g_viewMode = app::ViewMode::Color;

// M8.4：后端选择。默认 A（标量逐像素）——默认路径一个字节都不动；`--backend b` 选 B
// （分箱 + tile pass），线程数由 `--threads` 给（0 = 用满逻辑核）。与 g_viewMode 同一层级：
// **单线程应用状态**，只在 renderFrame 之前改（runOffscreen / runWindow 落初值）。
// 窗口里运行期按键切换后端/线程数是 M8.6 的 N 键，本任务不做。
app::BackendMode g_backendMode = app::BackendMode::A;
unsigned g_threadCount = 0;   // --threads 的值，原样交给 B/C 的 setThreads（0 = auto）

// 三个后端各一个实例、跨帧存活：B/C 的线程池与分箱缓冲都要复用（每帧重建线程的代价
// 与帧预算同量级）。renderScene 按 g_backendMode 选一个引用去提交（每 draw call 仍只有一次虚派发）。
sr::BackendA g_backendA;
sr::BackendB g_backendB;
sr::BackendC g_backendC;

app::BackendMode backendModeFromCli(const std::string& b) {
    return (b == "b") ? app::BackendMode::B
                      : (b == "c") ? app::BackendMode::C : app::BackendMode::A;
}

// M7 的两个应用开关。默认全关：关掉的画面逐字节等于 M6（§7 的硬验收），
// 而离屏基线帧那条锚就是它的机器证据。
bool g_wireframe = false;     // W：真线框。toggleWireframe 的消费者在 runWindow 的键位处理（M7.9 起），
                              // 开着时 renderScene 把 target.wireframe 指到 g_wireBuf，帧末描边。
bool g_showTiming = false;    // T：HUD 第 4 行分阶段 ms。默认关是刻意的：它是墙钟数字，
                              // 常开既糊屏、又会让离屏出图不再是确定性的（M7.9 Step 4）。

std::vector<uint8_t> g_overdraw;   // overdraw 计数内存（仅 OVERDRW 视图那一帧被接进 target）
// M8.6（D14）：TILEBIN 视图的 per-tile 分箱条目数快照，与 g_overdraw 同层级。
// 数据源是 BackendB::lastTileEntryCounts()（**最后一次 drawRange**，不是整帧累计）；
// 每帧先 clear：Backend A 下它是空的（sink 恒等、HUD 标签说 NO BINS），不会残留上次 B 的
// 分箱向量。
std::vector<uint32_t> g_tileCounts;
sr::WireframeBuffer g_wireBuf;     // 每帧 clear；描边在帧末（§4.1 延迟描边）。
                                   // 与 g_sink 同一个层级：**单线程应用状态**。M8 若把 drawRange
                                   // 搬进线程池，这两个都要改成每任务一份（记进 notes 的交接节）。

// M4 的两个采样旋钮（`1` 与 `2`）。它们是**应用状态**而不是管线状态：
// PipelineState 每帧重建，而这两个变量的生命期是整个程序 —— 暂停时反复按也保持得住。
// 两个旋钮正交（Ruling 31）：`1` 关 mip 时 `2` 依然在三线性/双线性/最近邻之间循环，
// "关 mip + 三线性"的语义是"永远在 level 0 上做双线性"，不是"退回最近邻"。
bool g_useMip = true;
sr::FilterMode g_filter = sr::FilterMode::Trilinear;

const char* filterName(sr::FilterMode f) {
    switch (f) {
        case sr::FilterMode::Nearest: return "NEAREST";
        case sr::FilterMode::Bilinear: return "BILINEAR";
        case sr::FilterMode::Trilinear: return "TRILINEAR";
    }
    return "?";
}

// 循环顺序固定 NEAREST → BILINEAR → TRILINEAR → NEAREST：
// 与"从最便宜到最贵"一致，按两下就能从"看锯齿"走到"看 mip"，不用绕远路。
sr::FilterMode nextFilter(sr::FilterMode f) {
    return (f == sr::FilterMode::Nearest)
               ? sr::FilterMode::Bilinear
               : (f == sr::FilterMode::Bilinear) ? sr::FilterMode::Trilinear
                                                 : sr::FilterMode::Nearest;
}

// 转台速度（弧度/秒）。0.6 ≈ 每秒 34°，一圈约 10 秒：慢到能看清形状，
// 又快到让人觉得画面是活的。
constexpr float kTurntableRadiansPerSecond = 0.6f;
constexpr int kTargetFps = 60;

// HUD 投影成 ASCII（M5.6 评审 Important 3）：位图字体是 8×8 **ASCII** 字形
// （overlay_font.h），>= 0x80 的字节没有字形、glyphFor 画成方块 —— 中文错误原因在
// 屏幕上读不到，而 D18 的中文路径场景恰恰是屏幕最该读到信息的地方（"该看到什么必须
// always 在画面上"，"细节进终端"不满足它）。所以这里把非 ASCII 字节转义成 \xHH：
// 非 ASCII 字节无损保真，终端继续拿完整 UTF-8。注意这**不是严格可逆**的：路径里
// 本来就含字面 \xHH 序列时，转义结果与真的非 ASCII 字节无法区分（不是单射）。
// **不加中文字体**（那是一整块与渲染无关的工作）。
std::string hudAscii(const std::string& utf8) {
    std::string out;
    out.reserve(utf8.size());
    for (const unsigned char c : utf8) {
        if (c < 0x80) {
            out.push_back(static_cast<char>(c));
            continue;
        }
        const char* hex = "0123456789ABCDEF";
        out += "\\x";
        out.push_back(hex[c >> 4]);
        out.push_back(hex[c & 0x0F]);
    }
    return out;
}

// 3D 场景阶段（M10 拆出）：清颜色/深度、选后端、场景/夹具、debug sink、线框。
// 它在**渲染目标**上跑——2×/4× 时这是内部大缓冲；HUD 不在这里。
// stats 是本帧的局部累加器，由 renderFrame 在 HUD 之后 merge 给跨帧统计。
void renderScene(sr::RenderTarget& target, float phase, app::SceneState& scene,
                 const app::AppOptions& opts, sr::FrameStats& stats) {
    stats = sr::FrameStats{};
    target.depth.clear();
    // 背景从"全屏渐变填充"换成纯色 clear。
    // 渐变是 M0 的验收物（当时除了它没有别的东西可画），但它每帧要做 width*height 次
    // encodeSRGB + writePacked：实测 640x360 下整帧 29ms，其中大半是背景，
    // 于是自动旋转只有 35fps —— 用户说的"不丝滑"其实主要是这件事，不是节流的锅。
    // 现在画面本身在动，背景只需要把立方体衬出来。渐变仍可用 --gradient 打开。
    if (g_gradientBackground) {
        const sr::LinearColor a{kTop, kTop * 0.55f, kBottom * 0.35f};
        const sr::LinearColor b{kBottom, kBottom * 0.7f, kTop * 0.4f};
        sr::fillLinearGradient(target.color, a, b, phase);
    } else {
        target.color.clear(sr::encodeSRGB({0.045f, 0.05f, 0.07f}));
    }

    // M8.4/M9：按 g_backendMode 选后端（默认 A）。三个实例在命名空间级（见上）。
    sr::RenderBackend& backend = (g_backendMode == app::BackendMode::B)
        ? static_cast<sr::RenderBackend&>(g_backendB)
        : (g_backendMode == app::BackendMode::C)
              ? static_cast<sr::RenderBackend&>(g_backendC)
              : static_cast<sr::RenderBackend&>(g_backendA);
    // M6.6（Ruling 97）：uniforms 的矩阵 + 光照指针由 prepareFrameUniforms 从 scene 单一真源
    // 组装（vu.lights == fu.lights == &scene.rig，可单测）。物体不自转：旋转在轨道相机，
    // model 恒单位阵；near/far 来自 SceneState（fit 写入），fov 与 refit 同一常量（P24）。
    // 法线矩阵走 setNormalMatrix（P91 单一实现），其成败记进 scene.normalMatrixDegenerate（P98）。
    sr::VertexUniforms vu;
    sr::FragmentUniforms fu;
    app::prepareFrameUniforms(scene, target.color.width, target.color.height, vu, fu);

    // M6.6（(d)1）：着色模式 + 视图组合成**一份**帧计划，VS 与 FS 成对从这里出。
    // planFrame 内部调 planShade + planView（M6.5 机制不动）；提交点只消费这一份，
    // 不再"VS 从 shadePlan、FS 从 planView"两处分别决定（P101：默认 FS 只在 planShade 写一份）。
    const app::FramePlan plan = app::planFrame(scene.shade, g_viewMode);

    // ---- M7 的两个 debug 通道。关闭时的样子：两个指针都是空的 ⇒ 光栅内层各多一个
    // 恒假分支，除此之外零成本（§2 反目标 #4）。golden 场景函数不经本函数，
    // 所以 M3/M4/M6 三张参考图的结构面就没人碰过（见计划的"文件结构·不动"表）。
    if (plan.sink == sr::DebugViewSink::View::Overdraw) {
        // 只在该视图那一帧清零并接上：assign 既是清零也是尺寸对齐。窗口外框尺寸不可缩放，
        // 但 M10 的 X 键会改变**内部**渲染尺寸 ⇒ 每帧按 target 的当前尺寸重接。
        g_overdraw.assign(static_cast<size_t>(target.color.width) * static_cast<size_t>(target.color.height), 0);
        // 三参数构造：stride 就是 width（整帧视图，没有父缓冲要偏移进）。
        target.overdraw = sr::OverdrawTarget{g_overdraw.data(), target.color.width, target.color.height};
    } else {
        target.overdraw = sr::OverdrawTarget{};   // 置空而不是"清零但接着算"（反目标 #4）
    }
    g_wireBuf.clear();
    target.wireframe = g_wireframe ? &g_wireBuf : nullptr;

    if (opts.denseTriangles > 0) {
        // M8.1：--dense 验收夹具。renderDenseScene 是 core 的生产函数，与测试共用同一实现
        //（Ruling 39 先例）：它自清深度，**不自铺背景**（R-P24：颜色底由上面 renderScene 的
        // 纯色 clear 负责，渐变税不该进性能门），按半径升序提交 8 层独立 draw call。
        // 上面的 scene/plan 是为立方体/OBJ 路径准备的，夹具不读它们；而 overdraw/线框缓冲已由
        // renderScene 按 --view 接进 target，所以 `--dense --view overdraw` 的
        // 计数与线框会照常作用在夹具帧上——这正是夹具的用途。既有 `scene.model == nullptr` 分支
        // 一字未动（brief 的硬约束：无 --dense 时一行代码都不该走到这里）。
        // 修复轮 1 · Important #1：HUD 第二行的标签要跟着画面走（"DENSE" 而不是兜底的
        // "CUBE"）。赋值本身在 scene.cpp（可被单测链接），理由与守门用例见那里与 scene.h。
        app::setDenseFixtureLabel(scene, opts);
        sr::renderDenseScene(opts.denseTriangles, target, &stats, backend);
    } else if (opts.flatTriangles > 0) {
        // M9：--flat 夹具。与 dense 同一形状：生产函数、自清深度、不自铺背景；只清深度，
        // 颜色底归上面的纯色 clear。每层一次 draw call（DC=kFlatLayers），unlit/identity。
        app::setFlatFixtureLabel(scene, opts);
        sr::renderFlatScene(opts.flatTriangles, target, &stats, backend);
    } else if (scene.model == nullptr) {
        // 老路径（M2–M4）：立方体 + 程序棋盘。这一分支的像素必须逐字节不变 ——
        // 无 --obj 的离屏图与 M4 golden 是它的回归证据。立方体本体在 scene.cpp
        // （fallbackCube 单例）：renderScene 只负责画，不持有场景内容。
        sr::PipelineState st;
        st.target = &target;
        // M6.6：VS 跟着色模式（unlit/phong=transformVS，gouraud=lambertVS），与 FS 同一份计划。
        st.vertexShader = plan.vertexShader;
        // M4 的可见成果：贴一张程序生成的 checker。顶点色仍保留 —— Gouraud 的 lambertVS
        // 消费它（基础色取顶点色，Kd 由被调方乘，D17/D26）；**Gouraud 下** B 键看背面时
        // "哪面哪个颜色"仍读得出。默认的 Phong（与 unlit）FS 不读 v.color —— 那时画面
        // 由棋盘贴图主导，顶点色不参与（这句承诺只在 Gouraud 下成立，别读成无条件）。
        // P101：plan.fragmentShader 已是"视图覆写或着色默认 FS"，不再三元值重述 planView。
        st.fragmentShader = plan.fragmentShader;
        st.depthTest = true;
        st.depthWrite = true;
        st.cull.backfaceCull = !g_showBackfaces;
        st.fu = fu;   // lights/mat 指针来自 prepareFrameUniforms（Ruling 97）
        // baseColor 是乘上去的材质 tint，不是兜底色 ⇒ 给白，否则参考图与窗口都会暗一档。
        st.fu.baseColor = sr::LinearColor{1.0f, 1.0f, 1.0f};
        // 贴图与 golden 用**同一个单例**：窗口里看到的那张贴图就是参考图里那一张。
        st.fu.texture = &sr::goldenCheckerTexture();
        // ClampEdge 是"每面一整张贴图"的特例语义（Ruling 37），**只属于这个立方体**；
        // 导入模型走下面的 Repeat。理由见 golden_scene.cpp 的 goldenSampler()。
        st.fu.sampler.wrapU = sr::WrapMode::ClampEdge;
        st.fu.sampler.wrapV = sr::WrapMode::ClampEdge;
        st.fu.sampler.filter = g_filter;
        st.fu.sampler.useMip = g_useMip;
        st.vu = vu;
        st.stats = &stats;
        backend.draw(app::fallbackCube(), st);
    } else {
        // 导入模型（M5.4 drawModel）：逐组一次 drawRange，Kd/贴图/材质按组覆写。
        sr::FragmentUniforms base = fu;   // lights/mat 指针来自 prepareFrameUniforms（Ruling 97）
        base.baseColor = sr::LinearColor{1.0f, 1.0f, 1.0f};   // drawModel 按组覆写成线性 Kd
        // 导入模型用 **Repeat**：外部模型的 uv 常越界（平铺语义）。ClampEdge 是
        // "每面一整张贴图"的特例语义（Ruling 37），只属于上面的 golden 立方体 ——
        // 两条路径的 wrap 不同是故意的，不是漏改。
        base.sampler.wrapU = sr::WrapMode::Repeat;
        base.sampler.wrapV = sr::WrapMode::Repeat;
        // `1`/`2` 两个旋钮对导入模型同样生效：传活的应用状态。
        base.sampler.filter = g_filter;
        base.sampler.useMip = g_useMip;
        // M6.6：FS 用 plan.fragmentShader（视图覆写或着色默认 FS，P101）；VS 用着色模式的
        // VS（Gouraud=lambertVS，逐组读 mat->diffuse）。unlit 时 plan.fragmentShader=texturedFS
        // ⇒ 与旧的 nullptr 语义逐字节相同。NORMAL 视图仍覆写 FS（画面与标签不许撒谎）。
        sr::drawModel(backend, *scene.model, target, vu, base, &stats,
                      plan.fragmentShader, plan.vertexShader);
    }

    // 调试视图在文字之前应用：HUD 必须永远可读，否则切到深度视图时文字被一起冲掉。
    // sink 选择来自 plan（D23）：normal 视图的 plan.sink 是 Color（恒等），
    // 法线像素绝不被后处理改写；depth/gray 才真正改写整帧。
    // M8.6（D14）：TILEBIN 的数据在同一帧 draw 完之后才取快照（BackendB 的访问器口径
    // 是最后一次 drawRange）；Backend A / 空分箱 ⇒ nullptr，sink 保持正常 COLOR 帧。
    g_tileCounts.clear();   // A 下不保留上次 B 的陈旧快照（注释见 g_tileCounts 声明处）
    g_sink.tileCounts = nullptr;
    if (plan.sink == sr::DebugViewSink::View::TileBin) {
        if (g_backendMode == app::BackendMode::B) {
            g_tileCounts = g_backendB.lastTileEntryCounts();
        } else if (g_backendMode == app::BackendMode::C) {
            g_tileCounts = g_backendC.lastTileEntryCounts();
        }
        if (!g_tileCounts.empty()) g_sink.tileCounts = &g_tileCounts;
    }
    g_sink.view = plan.sink;
    g_sink.present(target);

    // 线框必须在 sink **之后**描：Depth/Gray/Overdraw 三个 sink 用整张缓冲覆写颜色，
    // 提前描的线会被抹掉（§4.1 的 Q1 裁定；顺序不变式由 core 侧的
    // wireframe_strokes_survive_the_depth_sink_when_applied_after_it 钉着）。仍在 HUD 之前
    // ⇒ 文字永远压在线之上（"该看到什么必须在画面上"）。
    const uint32_t wireColor = sr::encodeSRGB({1.0f, 1.0f, 1.0f});   // 固定白（§4.1 子决策）
    if (target.wireframe != nullptr) sr::strokeWireframe(target, g_wireBuf, wireColor);
}

// HUD 阶段（M10 拆出）：在**输出分辨率**的颜色上画文字，位于 resolve 之后。
// 2×/4× 时若把 HUD 留在内部 target，文字会被 box filter 糊掉；这是为什么它不是
// renderScene 的一部分。
void renderHud(sr::ColorTarget color, const std::string& statusLine, app::SceneState& scene,
               const app::AppOptions& opts, const sr::FrameStats& stats) {
    // HUD 文字由我们自己画（设计文档 §10.3：屏幕上不该出现一个不是我们算出来的像素）。
    // 离屏路径也画它，这样"字体对不对"能靠一张 BMP 检查，而不必等人盯着窗口看。
    const uint32_t fg = sr::encodeSRGB({1.0f, 1.0f, 1.0f});
    const uint32_t bg = sr::encodeSRGB({0.015f, 0.015f, 0.02f});
    // flat 夹具的近层是 0.85 线性（约 237 灰），字距列若透明会变成白色竖缝、把 HUD 切碎。
    // 只给它填实字距背景；默认场景/A-B 锚/golden 的像素一个都不变。
    const bool flatHud = opts.flatTriangles > 0;

    sr::drawText(color, 4, 4, statusLine, fg, bg, 2, flatHud);
    // 第二行：errorLine 非空 ⇒ **整行给错误**，持续到下次成功载入（"该看到什么必须
    // always 在画面上"）。否则 = 模型标签 + DC/UNRECOGNIZED 计数 + 按键提示。
    // drawText 越界静默丢弃（render_target.h），长错误行在右缘截断，不会写坏内存。
    // 错误行与标签都经 hudAscii：屏幕上是 \xHH 转义串而不是中文原文（字体只有 ASCII
    // 字形，理由见 hudAscii 注释）；终端拿完整 UTF-8。
    const int line2Y = 4 + 2 * sr::kGlyphHeightPx + 4;
    if (!scene.errorLine.empty()) {
        sr::drawText(color, 4, line2Y, hudAscii(scene.errorLine),
                     sr::encodeSRGB({1.0f, 0.4f, 0.35f}), bg, 1, flatHud);
    } else {
        char line2[256];
        const int unrecognized = scene.model ? scene.model->stats.unrecognized : 0;
        // M6.5：第二行显示当前视图——切到 NORMAL 时画面是法线色，标签必须同步说出来
        //（"该看到什么必须 always 在画面上"）。M8.6：TILEBIN 在 Backend A 下没有分箱数据，
        // viewHudLabel 会把 "BACKEND A: NO BINS" 一并写进标签，而不是只写 TILEBIN。
        const std::string viewLabel =
            app::viewHudLabel(g_viewMode, g_backendMode);
        std::snprintf(line2, sizeof(line2),
                      "VIEW %s  %s  DC %lld  UNRECOGNIZED %d  P=PAUSE S=SHOT V=VIEW 1=MIP 2=FILT R=RELOAD F=FIT ESC=QUIT",
                      viewLabel.c_str(), hudAscii(scene.modelLabel).c_str(),
                      static_cast<long long>(stats.drawCalls), unrecognized);
        sr::drawText(color, 4, line2Y, line2,
                     sr::encodeSRGB({0.9f, 0.85f, 0.6f}), bg, 1, flatHud);
    }
    // M6.6（D10）第三行：着色模式 + 光参数（输入值→线性值都显示）+ Ka + 衰减 + NM DEGENERATE。
    // 截图与离屏路径同样画（M0 先例：字体对不对要能靠一张 BMP 判）。字符串组装在 scene.cpp
    // 的 shadeHudLine（可单测）；这里只负责画。y 偏移 = 第二行底 + 4。
    const int line3Y = line2Y + sr::kGlyphHeightPx + 4;
    sr::drawText(color, 4, line3Y, hudAscii(app::shadeHudLine(opts, scene)),
                 sr::encodeSRGB({0.6f, 0.8f, 0.9f}), bg, 1, flatHud);
    if (g_showTiming && !opts.offscreen) {
        // M7.9 第四行：分阶段 ms。行距递进沿用既有那条算术：4 → 24 → 36 → 48
        //（kGlyphHeightPx == 8，overlay_font.h:21）。只在 T 开时画：默认关才有离屏锚。
        // M7.11（W1 裁定，spec §4.1）：再加 `!opts.offscreen`——离屏画墙钟数字会破坏
        // 逐字节回归（同一命令两次跑出的 BMP 不同），离屏改由 runOffscreen 打 stdout。
        const int line4Y = line3Y + sr::kGlyphHeightPx + 4;
        sr::drawText(color, 4, line4Y, hudAscii(app::timingHudLine(stats)),
                     sr::encodeSRGB({0.7f, 0.9f, 0.7f}), bg, 1, flatHud);
    }
}

// 一帧的编排（M10）：场景在 renderTarget（可能是内部大缓冲）上跑，resolve 到 outputColor，
// 再在输出分辨率上画 HUD。返回 resolve 的墙钟毫秒；离屏 --bench 用它单列 resolve 成本。
// statsOut（M6.7/D21）：非空时把本帧的 FrameStats merge 出去，供 --bench 跨帧累加。
double renderFrame(app::Surface& surface, float phase, const std::string& statusLine,
                   app::SceneState& scene, const app::AppOptions& opts,
                   sr::FrameStats* statsOut = nullptr) {
    sr::FrameStats stats;
    renderScene(surface.renderTarget(), phase, scene, opts, stats);
    sr::Timer resolveTimer;
    surface.resolve();
    const double resolveMs = resolveTimer.elapsedMs();
    renderHud(surface.outputColor(), statusLine, scene, opts, stats);
    if (statsOut != nullptr) statsOut->merge(stats);
    return resolveMs;
}

int saveScreenshot(const sr::ColorTarget& color, const std::filesystem::path& path,
                   std::string& err) {
    // writeBmp 需要一个非常量的 ColorTarget（视图对象本身是值语义，不修改它），
    // 所以这里拷贝一份视图而不是 const_cast。
    sr::ColorTarget copy = color;
    if (!sr::writeBmp(path, copy, err)) {
        std::printf("[screenshot] 失败: %s\n", err.c_str());
        return 1;
    }
    std::printf("[screenshot] 已写出 %s (%dx%d)\n", sr::lex::displayPath(path).c_str(),
                copy.width, copy.height);
    return 0;
}

// 四个 golden 入口共用"建离屏面 → 渲一帧 → 存图"这一段，唯一区别是**调用哪个场景函数**。
// 场景以可调用对象传入而不是复制两份：图必须由生产代码里的那一个函数生成，
// 而"哪个函数生成了它"要能从打印出来的标签里读出来（标签与函数搞错的代价是一整帧白比对）。
// M5.7：从裸函数指针放宽到 std::function，因为 OBJ 场景要携带一个已载入的模型
// （renderObjGoldenScene(m, ...)）—— 但**没有引入带默认值的场景选择**：每个入口
// 仍是自己的 flag（Ruling 38），缺 --obj 在 parseCmdline 就报错。
// M8.5（终审 Important 2）：backend 是**实际传给场景函数**的那个后端（nullptr ⇒ 场景函数
// 内部 fallbackA()，即 A）。它只用于打印归因——spec §5.3 的验收命令
// `--backend b --golden-write-textured` 必须真的走 B，写出的图与 A 逐字节相同；
// 若这行不打印后端名，"静默退回 A"就没有任何可观察证据。BackendA::name() == "scalar"，
// 所以 A 侧打印 "a（scalar）"，B 侧打印 "tiled"（两者不可能混淆）。
int writeGolden(const std::string& label, const std::filesystem::path& path,
                const sr::RenderBackend* backend,
                const std::function<void(sr::RenderTarget&, sr::FrameStats*)>& scene) {
    auto surface = app::createOffscreenSurface(sr::kGoldenWidth, sr::kGoldenHeight, 1);
    if (surface == nullptr) {
        std::printf("[golden] 无法创建离屏表面（尺寸/SSAA 不合法）\n");
        return 1;
    }
    sr::FrameStats stats;
    scene(surface->renderTarget(), &stats);
    std::string err;
    if (saveScreenshot(surface->outputColor(), path, err) != 0) return 1;
    const std::string backendName = backend != nullptr ? backend->name() : "a（scalar）";
    const std::string line = "[golden] " + label + " → " + sr::lex::displayPath(path) + "  后端 " +
                             backendName + "  由 " + sr::buildInfoString();
    std::puts(line.c_str());
    return 0;
}

// loadObjIntoScene / initSceneLighting / reloadObjScene 已移入 app/scene.cpp（P110，M6.9）：
// 它们不含 Win32，移进被 tests 链接的 TU 后，"失败载入不复位光/模式"这道门可被单测钉住。
// 行为逐字保留；本文件只留调用点。

int runOffscreen(const app::AppOptions& o) {
    g_gradientBackground = o.gradient;   // 离屏默认也走纯色，golden 场景自己决定背景
    // M7.11（spec §4.3）：四个调试旗标落到既有全局——离屏与窗口**同一套初值**，否则
    // 同一命令在两种模式下是两种行为。离屏没有按键，旗标就是全部真相。
    g_viewMode = o.view;
    g_wireframe = o.wireframe;
    g_showTiming = o.timing;
    g_showBackfaces = o.backfaces;   // 只作用 fallback-cube：drawModel 用默认 cull（设计 §8 Q2）
    // M8.4：后端与线程数（与窗口同一套初值）。setThreads 只记下请求值，池在第一次 drawRange 懒建。
    g_backendMode = backendModeFromCli(o.backend);
    g_threadCount = static_cast<unsigned>(o.threads);
    if (g_backendMode == app::BackendMode::B) g_backendB.setThreads(g_threadCount);
    if (g_backendMode == app::BackendMode::C) g_backendC.setThreads(g_threadCount);
    auto surface = app::createOffscreenSurface(o.width, o.height, o.ssaa);
    if (surface == nullptr) {
        std::printf("[错误] 无法创建离屏表面（尺寸/SSAA 不合法）\n");
        return 1;
    }

    app::SceneState scene;
    scene.camera.yaw = o.yaw;
    scene.camera.pitch = o.pitch;
    scene.camera.distance = o.distance;
    scene.fitEnabled = !o.noFit;   // --no-fit：载入后不自动调整相机（F 仍可手动）
    if (!o.obj.empty()) {
        // nativePath：全仓库唯一的 UTF-8→path 转换点（D18）。argv 已在 main 开头统一成 UTF-8。
        app::loadObjIntoScene(scene, app::nativePath(o.obj), o.width, o.height);
    }
    app::initSceneLighting(scene, o);   // M6.6：着色模式 + rig（载入后组装，半径默认跟模型尺度）

    sr::Timer total;
    std::vector<double> frameMs;
    frameMs.reserve(static_cast<size_t>(o.frames));
    sr::FrameStats benchStats;   // M6.7：跨帧累加的分阶段计时（--bench 的表用）
    double resolveMsSum = 0.0;    // M10：resolve 的墙钟，与 drawRange 的 FrameStats 分开

    for (int i = 0; i < o.frames; ++i) {
        sr::Timer frameTimer;
        std::string status = "OFFSCREEN FRAME " + std::to_string(i + 1) + "/" +
                             std::to_string(o.frames) + "  " + std::to_string(o.width) + "X" +
                             std::to_string(o.height);
        // M10：1× 不添加任何像素（锚）；2×/4× 的图自己说明档位。
        if (surface->ssaaFactor() > 1) status += "  " + app::ssaaHudTag(surface->ssaaFactor());
        // M7.11：--timing 也要采样 stats——离屏不画第 4 行（W1），但 stdout 那行要用。
        // M8.1：--dense 同样要采样（[dense] 行要报提交三角形数——Step 5 的"打印数 ≈ 预算"锚）。
        resolveMsSum += renderFrame(
            *surface, static_cast<float>(i) / static_cast<float>(o.frames), status, scene, o,
            (o.bench > 0 || o.timing || o.denseTriangles > 0 || o.flatTriangles > 0)
                ? &benchStats
                : nullptr);
        frameMs.push_back(frameTimer.elapsedMs());
    }
    const double ms = total.elapsedMs();

    const std::filesystem::path outPath = app::nativePath(o.out.empty() ? "out.bmp" : o.out);
    std::string err;
    if (saveScreenshot(surface->outputColor(), outPath, err) != 0) return 1;

    double sum = 0.0;
    double best = 1e30, worst = 0.0;
    for (const double v : frameMs) {
        sum += v;
        best = std::min(best, v);
        worst = std::max(worst, v);
    }
    std::printf("[offscreen] %s\n", sr::buildInfoString());
    std::printf("[offscreen] %dx%d, %d 帧, SSAA %dX, 平均 %.3f ms/帧 (最快 %.3f / 最慢 %.3f),"
                " 总 %.1f ms\n",
                o.width, o.height, o.frames, surface->ssaaFactor(),
                sum / static_cast<double>(frameMs.size()), best, worst, ms);
    if (o.denseTriangles > 0) {
        // M8.1：打印**实测**提交三角形数——它必须 ≈ 名义预算（Step 5 的验收），但偏差是预算
        // 的锯齿函数（lround 半 tie，spec R-P15：1600→1568 −2.0%、4000→3872 −3.2%、
        // 1680→1792 +6.67%），所以报"实测数"而不是"≈ 预算"的口径。fps 表的分母就是这个数。
        const double n = static_cast<double>(o.frames);
        std::printf("[dense] 预算 %d → 提交三角形/帧 %.0f  着色片元/帧 %.0f  DC/帧 %.0f\n",
                    o.denseTriangles, static_cast<double>(benchStats.trianglesSubmitted) / n,
                    static_cast<double>(benchStats.fragmentsShaded) / n,
                    static_cast<double>(benchStats.drawCalls) / n);
    }
    if (o.flatTriangles > 0) {
        const double n = static_cast<double>(o.frames);
        std::printf("[flat] 预算 %d → 提交三角形/帧 %.0f  着色片元/帧 %.0f  DC/帧 %.0f\n",
                    o.flatTriangles, static_cast<double>(benchStats.trianglesSubmitted) / n,
                    static_cast<double>(benchStats.fragmentsShaded) / n,
                    static_cast<double>(benchStats.drawCalls) / n);
    }
    if (o.timing) {
        // M7.11（W1）：离屏的计时信息只进 stdout、不进像素（renderHud 的
        // `!opts.offscreen` 是同一裁定的另一半）。数字沿用 timingHudLine 的口径，帧数 >1
        // 时是跨帧累计值（FrameStats::merge），每帧均值看 --bench 的表。
        std::printf("[timing] %s（离屏只打印不画进像素；每帧均值见 --bench）\n",
                    app::timingHudLine(benchStats).c_str());
    }
    if (o.bench > 0) {
        // M6.7（D21）：M0 占位文案（"分阶段计时要到 M2 才有内容可测"）删除 —— 四个
        // ms* 字段现在由 drawRange 写入。注意口径：这里的 total 是 **drawRange 时间**
        // （四段划分它），上面 [offscreen] 行的平均是**整帧**时间（含 clear/HUD/sink）。
        // 构建配置由上一行的 buildInfoString() 归因（性能数字必须能归因到具体构建）。
        // M8.4（spec D9）：rasterCpu = Σ 各 tile（各线程）的 raster 墙钟，是聚合 CPU 时间而不是
        // 墙钟；rasterCpu / raster ≈ 有效并行度。
        // M10：resolve 不在 drawRange 里，单独计时；1× 时它是 no-op，接近 0。
        const double n = static_cast<double>(o.frames);
        std::printf("[bench] ms/帧: VS %.3f  clip %.3f  setup %.3f  raster %.3f  rasterCpu %.3f"
                    "  total %.3f  resolve %.3f"
                    "  |  三角形/帧 %.0f  着色片元/帧 %.0f  DC/帧 %.0f",
                    benchStats.msVertex / n, benchStats.msClip / n, benchStats.msSetup / n,
                    benchStats.msRaster / n, benchStats.msRasterCpu / n, benchStats.msTotal / n,
                    resolveMsSum / n,
                    static_cast<double>(benchStats.trianglesSubmitted) / n,
                    static_cast<double>(benchStats.fragmentsShaded) / n,
                    static_cast<double>(benchStats.drawCalls) / n);
        // R-P4：分箱两列——读的是 BackendB 的快照（条目总数 = TileBin::entryCount()、tile 数 =
        // TileBin::tileCount()），口径是**最后一次 draw call** 的分箱（不是整帧平均：每 draw call
        // 一次分箱 + 一次屏障，跨 draw call 的分箱没有"平均"可言）。A 下没有分箱：打印 n/a，
        // 不许编一个 0——那会把"没有分箱"与"分箱全空"混成同一个数字。
        if (g_backendMode == app::BackendMode::B) {
            std::printf("  |  末次 draw call: bin entries %d / tiles %d\n",
                        g_backendB.lastBinEntryCount(), g_backendB.lastTileCount());
        } else if (g_backendMode == app::BackendMode::C) {
            std::printf("  |  末次 draw call: bin entries %d / tiles %d\n",
                        g_backendC.lastBinEntryCount(), g_backendC.lastTileCount());
        } else {
            std::printf("  |  末次 draw call: bin entries n/a / tiles n/a（Backend A 不分箱）\n");
        }
        if (g_backendMode == app::BackendMode::C) {
            const double frames = static_cast<double>(o.frames);
            std::printf("  |  C 诊断: micro tiles/帧 %.0f  simd blocks/帧 %.0f\n",
                        static_cast<double>(benchStats.microTilesEntered) / frames,
                        static_cast<double>(benchStats.simdBlocksExecuted) / frames);
        }
    }
    return 0;
}

int runWindow(const app::AppOptions& o) {
    std::string err;
    auto surface = app::createWindowSurface(o.width, o.height, kWindowTitle, o.ssaa, err);
    if (surface == nullptr) {
        std::printf("[错误] 无法创建窗口: %s\n", err.c_str());
        return 1;
    }
    std::printf("[window] %s — %dx%d  SSAA %dX\n", sr::buildInfoString(), o.width, o.height,
                surface->ssaaFactor());
    std::printf("[window] P=暂停 O=单步 S=截图 V=视图 Esc=退出\n");
    std::printf("[window] 1=开关 mip（关掉后斜面和远处会闪） 2=采样模式 nearest/bilinear/trilinear\n");
    std::printf("[window] R=重载模型 F=重新 fit（不动视角） 拖放 .obj 进窗口即可载入\n");
    std::printf("[window] 3=着色模式(unlit/gouraud/phong) [/]=点光强度 -/==方向光强度 A=衰减 0=恢复启动参数\n");
    std::printf("[window] W=线框 B=背面演示（只作用程序立方体） T=分阶段计时 N=后端/线程"
                " X=SSAA 1x/2x/4x 右键拖拽=平移\n");

    sr::Timer clock;
    app::InputState input;

    bool paused = false;
    float phase = 0.0f;
    g_gradientBackground = o.gradient;
    // M7.11（spec §4.3）：与 runOffscreen 同一套旗标初值——旗标在这里是**初值**而不是覆盖，
    // V/W/B/T 键仍可在运行期改；只做离屏会让 `--view overdraw` 在两种模式下是两种行为。
    g_viewMode = o.view;
    g_wireframe = o.wireframe;
    g_showTiming = o.timing;
    g_showBackfaces = o.backfaces;   // 只作用 fallback-cube：drawModel 用默认 cull（设计 §8 Q2）
    // M8.4：后端与线程数（与离屏同一套初值）。
    g_backendMode = backendModeFromCli(o.backend);
    g_threadCount = static_cast<unsigned>(o.threads);
    if (g_backendMode == app::BackendMode::B) g_backendB.setThreads(g_threadCount);
    if (g_backendMode == app::BackendMode::C) g_backendC.setThreads(g_threadCount);
    app::SceneState scene;
    scene.camera.yaw = o.yaw;
    scene.camera.pitch = o.pitch;
    scene.camera.distance = o.distance;
    scene.fitEnabled = !o.noFit;   // --no-fit：载入后不自动调整相机（F 仍可手动）
    if (!o.obj.empty()) {
        // 首载失败不退出：兜底立方体留在画面上，错误进终端 + HUD 第二行（M5.6）。
        // nativePath：全仓库唯一的 UTF-8→path 转换点（D18）。
        app::loadObjIntoScene(scene, app::nativePath(o.obj), o.width, o.height);
    }
    app::initSceneLighting(scene, o);   // M6.6：着色模式 + rig（载入后组装）
    // 自动旋转在**没有拖拽**时进行；拖拽一次之后从新朝向接着转（不是回到原角度），
    // 否则用户刚摆好的视角会被下一帧覆盖掉，那种"抢镜头"的观感非常差。
    bool dragging = false;
    double lastFrameSeconds = 1.0 / 60.0;
    double frameBudgetMs = 1000.0 / static_cast<double>(kTargetFps);
    double lastMs = 0.0;
    double fpsPrintAccum = 0.0;
    int screenshotCounter = 0;
    int renderedFrames = 0;

    // --auto-close 是给冒烟测试用的：不开这个选项，"窗口能跑"就只能靠人盯着看，
    // 而 CI 化的验证需要的是"跑 N 帧、退出码 0、没有断言"。
    while (!surface->shouldClose()) {
        if (!surface->pumpInput(input) || surface->shouldClose()) break;   // 复审 I3：
        // WM_CLOSE 会同步 DestroyWindow，句柄当场失效；继续渲染并 present 就是在
        // 已释放的 DC 上做 BitBlt（未定义行为 + 一句误导性的"上屏失败" + 退出码 1）。

        if (input.togglePause) paused = !paused;
        // 房风（[mip]/[filter]/[shade] 先例）：状态翻转的回显打印**翻转后的实际值**，
        // 终端一份 + HUD 状态位一份（M7.9 评审裁定 2：光有回显没画面、或反之都算半个）。
        if (input.toggleWireframe) {
            g_wireframe = !g_wireframe;   // W：真线框
            std::printf("[wireframe] %s\n", g_wireframe ? "开" : "关");
        }
        if (input.toggleBackfaces) {
            g_showBackfaces = !g_showBackfaces;   // B：M2 的背面穿帮演示挪到这里
            // 括号那句是刻意中的作用域声明（设计 §8 Q2 裁定）：drawModel 不读这个开关，
            // 带 --obj 时画面不动、HUD 的 BACK 位也不亮（标签不许撒谎）⇒ 终端必须说实话。
            // M8.6/C2：--dense 夹具同样不读它，文案由 backfacesToggleMessage 按是否 dense 分支。
            const std::string msg = app::backfacesToggleMessage(
                g_showBackfaces, o.denseTriangles > 0 || o.flatTriangles > 0);
            std::puts(msg.c_str());
        }
        if (input.cycleBackend) {
            // M8.6（spec D11/G3）：N 键走固定梯子。setThreads 丢旧池（析构 join），
            // 新池在下次 drawRange 懒建 —— 与 CLI 路径同一条生命周期。
            const app::BackendChoice cur{g_backendMode, g_threadCount};
            const app::BackendChoice next = app::nextBackendChoice(cur);
            g_backendMode = next.mode;
            g_threadCount = next.threads;
            if (next.mode == app::BackendMode::B) g_backendB.setThreads(g_threadCount);
            else if (next.mode == app::BackendMode::C) g_backendC.setThreads(g_threadCount);
            const std::string line = "[backend] " + app::backendHudTag(next);
            std::puts(line.c_str());
        }
        if (input.cycleSsaa) {
            // M10：1×→2×→4×→1×。SsaaTarget::setFactor 与 CLI 共用 ssaaFits 上限；
            // 超限档**跳过**（2×→4× 超限时回到 1×），否则用户会在 2× 上卡死，无法用 X 关掉 SSAA。
            const int current = surface->ssaaFactor();
            const int immediate = sr::nextSsaaFactor(current);
            const int next =
                sr::nextAvailableSsaaFactor(current, surface->width(), surface->height());
            if (next == current) {
                std::printf("[ssaa] 2X/4X 超出内部尺寸上限（%d），保持 %dX\n",
                            sr::kMaxSsaaInternalDimension, current);
            } else if (surface->setSsaa(next)) {
                if (next != immediate) {
                    std::printf("[ssaa] %dX（跳过超出内部尺寸上限的档位）\n", next);
                } else {
                    std::printf("[ssaa] %dX\n", next);
                }
            } else {
                // nextAvailable 只返回 ssaaFits 通过的档位；走到这里说明 Surface 状态被破坏。
                std::printf("[ssaa] %dX 配置失败，保持 %dX\n", next, current);
            }
        }
        if (input.toggleTiming) {
            g_showTiming = !g_showTiming;   // T：分阶段计时行
            std::printf("[timing] %s\n", g_showTiming ? "开" : "关");
        }
        if (input.cycleView) {
            // M8.6（C1/#13）：模数绑 kViewModeCount（不再有裸 5），dense 下跳过 Normal
            //（夹具不读视图计划，进入 NORMAL 会让画面是 lit 球、标签却写 NORMAL）。
            // 名字从 viewHudLabel 取（单一真源 + A 下 TILEBIN 的 NO BINS 例外）。
            g_viewMode = app::nextViewMode(g_viewMode, o.denseTriangles > 0 || o.flatTriangles > 0);
            // puts 自带换行，所以这里不需要转义序列（本会话里 "\\n" 被工具层吃成真实换行两次了）。
            const std::string line = std::string("[view] ") +
                                     app::viewHudLabel(g_viewMode, g_backendMode);
            std::puts(line.c_str());
        }
        if (input.toggleMip) {
            g_useMip = !g_useMip;
            // 关掉之后斜面和远处会开始闪烁 —— 那正是 spec §8 的 M4 验收，
            // 所以状态必须打在终端与 HUD 两处：只改画面不显示状态，没人知道现在该看什么。
            std::printf("[mip] %s\n", g_useMip ? "开（按屏幕导数选级）" : "关（永远 level 0，会闪）");
        }
        if (input.cycleFilter) {
            g_filter = nextFilter(g_filter);
            std::printf("[filter] %s\n", filterName(g_filter));
        }
        // M6.6：着色模式与光参数按键（D24）。状态进终端 + HUD 第三行（"该看到什么必须在画面上"）。
        if (input.cycleShade) {
            scene.shade = app::cycleShadeMode(scene.shade);
            std::printf("[shade] %s\n", app::planShade(scene.shade).name);
        }
        if (input.toggleAttenuate) {
            scene.rig.attenuate = !scene.rig.attenuate;
            std::printf("[attenuate] %s\n", scene.rig.attenuate ? "开" : "关");
        }
        if (input.resetLights) {
            scene.resetLights();
            // R101（P103）：R99 之后恢复的是**启动基线**（命令行构造的 rig），不是内置
            // 默认；衰减状态打印**实际值** —— --attenuate 启动时按 0 恢复的是"开"，
            // 硬编码"衰减关"会与画面/HUD 矛盾（标签不许撒谎）。
            std::printf("[lights] 恢复启动参数（key %.2f / point %.2f / 衰减%s）\n",
                        static_cast<double>(scene.rig.keyIntensity),
                        static_cast<double>(scene.rig.pointIntensity),
                        scene.rig.attenuate ? "开" : "关");
        }
        // 加法步进 ±0.1，夹 [0,3] ⇒ 0 可达（"只留一盏灯"真能按出来，D24）。
        if (input.stepPointUp) app::stepIntensity(scene.rig.pointIntensity, 0.1f);
        if (input.stepPointDown) app::stepIntensity(scene.rig.pointIntensity, -0.1f);
        if (input.stepKeyUp) app::stepIntensity(scene.rig.keyIntensity, 0.1f);
        if (input.stepKeyDown) app::stepIntensity(scene.rig.keyIntensity, -0.1f);
        // F = 显式重 fit：只动 distance/target/near/far，yaw/pitch 归用户（D15）。
        // 不受 --no-fit 门控：fitEnabled 只管"载入后的自动 fit"，按 F 是手动请求。
        if (input.refit) scene.refit(surface->width(), surface->height());
        // R = 重载同一个 path（失败保留旧模型，错误行持续到下次成功）。
        // 从未请求过模型（无 --obj 无拖放）时无事可做。
        if (input.reloadModel && !scene.requested.empty()) {
            // P103：只有成功载入才重新应用 CLI 光照。失败时旧模型保留（A1），用户
            // 步进过的光强与切过的着色模式同样保留 —— 失败不该有副作用。
            // 门收在 app::reloadObjScene 一处（P110），可单测。
            app::reloadObjScene(scene, o, scene.requested, surface->width(), surface->height());
        }
        // 拖放（M5.6）：shell 给的路径已在 win32_window.cpp 转成 UTF-8，这里经
        // nativePath 走与 --obj 完全相同的入口（后缀守卫在 SceneState::load，A4）。
        // 凭 dropEvent 而非 droppedObj 非空（终审 M3）：转换失败时 droppedObj 为空，
        // 但事件发生过 —— 仍走 load，空路径拿到自己的错误消息，不静默忽略（A4）。
        if (input.dropEvent) {
            // P103：与 R 重载同一条门 —— 失败的拖放不得复位光/模式（app::reloadObjScene，P110）。
            app::reloadObjScene(scene, o, app::nativePath(input.droppedObj), surface->width(),
                                surface->height());
        }
        if (input.screenshot) {
            ++screenshotCounter;
            const std::string path = "screenshots/screenshot-" + std::to_string(screenshotCounter) + ".bmp";
            std::error_code ec;
            std::filesystem::create_directories("screenshots", ec);
            saveScreenshot(surface->outputColor(), path, err);
        }

        const bool shouldRender = !paused || input.stepFrame;
        if (shouldRender) {
            // 鼠标：左键拖拽 = 轨道旋转，右键 = 平移，滚轮 = 推拉。纯暂停（未按 O）时不消费鼠标，
            // 这样"冻结当前帧再看细节"才成立（设计文档 C7）；O 单步的那一帧仍会吃鼠标（见 shouldRender）。
            dragging = input.leftPressed;
            const bool panning = input.rightPressed;   // M7：右键 = 平移
            if (dragging) {
                scene.camera.orbit(input.dx, input.dy);
            } else if (!panning) {
                // 与帧时间无关的角速度：掉帧时转速不变（否则慢帧会让物体看起来忽快忽慢）。
                // **按住任一键都暂停自转**：只认左键时，右键平移期间转台照转，
                // 模型在你手底下跑 ⇒ §7.2 的"跟手"必然失败（设计 §4.4 的 builder check 查出）。
                scene.camera.yaw += kTurntableRadiansPerSecond * static_cast<float>(lastFrameSeconds * 1.0);
            }
            if (panning) scene.camera.pan(input.dx, input.dy, sr::kDefaultFovYRadians, surface->height());
            if (input.wheel != 0.0f) scene.camera.dolly(input.wheel);

            sr::Timer frameTimer;
            const double fpsNow = lastMs > 0.0 ? 1000.0 / lastMs : 0.0;
            // 采样状态与相机姿态都要上 HUD：前者是"我现在该看到什么"（关 mip 该闪），
            // 后者是"这张截图怎么用命令行复现"（--yaw/--pitch/--distance 同名字段）。
            char buf[200];
            // 两键标签各自成立、同按要都报（M7.8 评审裁定）：只写 DRAG 会说漏"这一帧 pan
            // 也真的动了"。DRAG=左键 orbit、PAN=右键平移（§4.4 的 minor 裁定保留：平移时
            // 不许误显示 DRAG）。加入 BACKEND/THR + SSAA 后最长组合串约 131 字符、PAUSED 变体约 138，
            // buf[200] 余量充足。
            const char* dragTag = dragging && panning ? "  DRAG+PAN" : dragging ? "  DRAG" : panning ? "  PAN" : "";
            // M8.6（G3）：后端/线程数放在 FPS 之后——状态行本来就会在 1280 宽度被截断，
            // 放在最前面才能保证 BACKEND/THR 始终可见（spec §5.8 的肉眼门要看它）。
            const std::string backendTag =
                app::backendHudTag({g_backendMode, g_threadCount});
            const std::string ssaaTag = app::ssaaHudTag(surface->ssaaFactor());
            std::snprintf(buf, sizeof(buf),
                          "FPS %.1f  %.2f MS  %s  %s  Y %.2f P %.2f D %.1f  MIP %s  %s%s%s%s%s",
                          fpsNow, lastMs, backendTag.c_str(), ssaaTag.c_str(),
                          static_cast<double>(scene.camera.yaw),
                          static_cast<double>(scene.camera.pitch),
                          static_cast<double>(scene.camera.distance),
                          g_useMip ? "ON" : "OFF", filterName(g_filter),
                          g_wireframe ? "  WIRE" : "",
                          // BACK 只承诺 fallback 立方体（设计 §8 Q2：drawModel 自建 PipelineState、
                          // 用默认 cull，不读 g_showBackfaces）⇒ 带 --obj 时亮 BACK 就是标签撒谎；
                          // R-P21b（M8.1 补波）：--dense 夹具同样硬编 backfaceCull=true，按 B 画面
                          // 不动 ⇒ dense 在跑时这个位也必须压住。判定收进 app::backfaceHudBit
                          // （scene.cpp，可单测；理由见 scene.h 声明处）。
                          app::backfaceHudBit(scene.model != nullptr,
                                              o.denseTriangles > 0 || o.flatTriangles > 0,
                                              g_showBackfaces) ? "  BACK" : "",
                          g_showTiming ? "  TIME" : "",
                          paused ? (dragging && panning ? "  PAUSED DRAG+PAN"
                                        : dragging ? "  PAUSED DRAG"
                                                   : (panning ? "  PAUSED PAN" : "  PAUSED"))
                                 : dragTag);
            renderFrame(*surface, phase, buf, scene, o);
            // 与帧时间相关：掉帧时动画速度不变（float 累加，所以乘的是 float）。
            phase += static_cast<float>(0.35 * lastMs * 0.001);
            lastMs = frameTimer.elapsedMs();
            if (!surface->present(err)) {
                std::printf("[错误] 上屏失败: %s\n", err.c_str());
                return 1;
            }
        } else {
            // 暂停时也要泵一下窗口，否则系统会认为它没响应。内容不动，画面就不会闪。
            surface->present(err);
        }

        // 一帧的总耗时在这里结算一次，节流与 FPS 打印都用它（分两次读会把时间吃掉一段）。
        const double elapsed = clock.lapMs();
        lastFrameSeconds = elapsed * 0.001;

        ++renderedFrames;
        if (o.autoClose > 0 && renderedFrames >= o.autoClose) break;

        fpsPrintAccum += elapsed;
        if (fpsPrintAccum >= 500.0) {
            const double fps = lastMs > 0.0 ? 1000.0 / lastMs : 0.0;
            std::printf("[frame] %.2f ms  %.1f fps  phase=%.3f%s\n", lastMs, fps, phase,
                        paused ? "  (暂停)" : "");
            fpsPrintAccum = 0.0;
        }

        // 帧率节流。原先是固定的 Sleep(1)：Windows 的 Sleep 粒度约 1~15ms，
        // 于是每一帧的耗时被随机拉长，动画看起来就是"不丝滑"——不是慢，是抖。
        // 现在按剩余预算睡到下一帧；睡不够就不睡（宁可掉一帧也不要累积延迟）。
        const double remaining = frameBudgetMs - elapsed;
        if (remaining > 1.0) {
            Sleep(static_cast<DWORD>(remaining));
        }
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    // UTF-8 argv 桥（D18）：产品方的 shell 是 Git Bash/MSYS2，传的是 UTF-8；而 MSVC CRT
    // 的窄 argv 按本地 ANSI 码页（本机 936）从 UTF-16 命令行转出来，中文路径会 mojibake。
    // 所以这里用 GetCommandLineW + CommandLineToArgvW 取 UTF-16 argv，统一转成 UTF-8
    // 再喂**现有的** parseCmdline（cmdline.cpp 与它的测试一行不改，它们喂的一直是 ASCII）。
    // AppOptions 的路径字段从此是 UTF-8 语义；nativePath 是全仓库唯一的 UTF-8→path 转换点。
    std::vector<std::string> args;
    std::vector<char*> argp;
    int argcW = 0;
    LPWSTR* argvW = CommandLineToArgvW(GetCommandLineW(), &argcW);
    if (argvW != nullptr) {
        args.reserve(static_cast<size_t>(argcW));
        for (int i = 0; i < argcW; ++i) args.push_back(app::utf8FromWide(argvW[i]));
        LocalFree(argvW);
        for (std::string& s : args) argp.push_back(s.data());
        argc = static_cast<int>(argp.size());
        argv = argp.data();
    }
    // CommandLineToArgvW 失败（极端 OOM）时退回 CRT argv：ASCII 路径仍可用，比不启动好。

    app::AppOptions o;
    std::string err;
    if (!app::parseCmdline(argc, argv, o, err)) {
        std::printf("[参数错误] %s\n\n%s", err.c_str(), app::usageString().c_str());
        return 2;
    }
    if (o.help) {
        std::printf("%s", app::usageString().c_str());
        return 0;
    }
    // 资产生成入口（M5 锚 2 的 provenance）：不渲染、不建 surface，写完即返回。
    // 与 golden 入口互斥已在 parseCmdline 里拒绝，这里不会静默忽略谁。
    if (!o.emitCheckerTga.empty()) {
        const std::filesystem::path tgaPath = app::nativePath(o.emitCheckerTga);
        const sr::ImageRGBA8 checker =
            sr::makeCheckerImage(sr::kGoldenCheckerCells, sr::kGoldenCheckerCellPx, {});
        std::string werr;
        if (!sr::writeTga(tgaPath, checker, werr)) {
            std::printf("[checker-tga] 失败: %s\n", werr.c_str());
            return 1;
        }
        std::printf("[checker-tga] %dx%d → %s 由 makeCheckerImage(%d,%d) + writeTga，%s\n",
                    checker.width, checker.height, sr::lex::displayPath(tgaPath).c_str(),
                    sr::kGoldenCheckerCells, sr::kGoldenCheckerCellPx, sr::buildInfoString());
        return 0;
    }
    // M8.5（终审 Important 2）：golden 写盘路径也接所选后端。此前四个入口都用不捕获后端的
    // 两参 lambda，`--backend b --golden-write-textured` 解析通过却写出 A 的图 ⇒ spec §5.3
    // 的验收命令（"`--backend b --golden-write-textured` 写出的图与 A 逐字节相同"）双方
    // 都是 A，空转通过。A 仍用 nullptr（场景函数内部 fallbackA()，与既有调用点同一份 static
    // 实例、输出逐字节不变）；B 指向跨帧存活的 g_backendB，线程数在这里落一次（与
    // runOffscreen/runWindow 的初值同规）。两者**不做互斥**——验收要的就是同给。
    sr::RenderBackend* goldenBackend = nullptr;
    if (o.backend == "b") {
        g_backendB.setThreads(static_cast<unsigned>(o.threads));
        goldenBackend = &g_backendB;
    }
    // --backend c 与 golden/资产入口在 cmdline 层被拒绝（C 的颜色契约是 ±1，不是逐字节锚）。
    if (!o.goldenWrite.empty()) {
        // R-P36：场景函数多了默认 nullptr 的后端尾参，函数类型跟着变，取地址不再能作为
        // writeGolden 要的 void(RenderTarget&, FrameStats*) 可调用对象（默认实参不经过函数
        // 指针）⇒ 包一层两参 lambda；后端指针经 capture 显式传尾参（M8.5）。
        return writeGolden("m3_cube", app::nativePath(o.goldenWrite), goldenBackend,
                           [goldenBackend](sr::RenderTarget& t, sr::FrameStats* s) {
                               sr::renderGoldenScene(t, s, goldenBackend);
                           });
    }
    if (!o.goldenWriteTextured.empty()) {
        return writeGolden("m4_textured_cube", app::nativePath(o.goldenWriteTextured),
                           goldenBackend, [goldenBackend](sr::RenderTarget& t, sr::FrameStats* s) {
                               sr::renderGoldenSceneTextured(t, s, goldenBackend);
                           });
    }
    if (!o.goldenWriteObj.empty()) {
        // parseCmdline 已保证 --obj 非空（缺它 ⇒ 参数错误），这里没有默认场景。
        // 输出只是给人看的图（notes 用）：锚 3 的比对在测试里进程内对着既有 M4
        // 参考图做，**不新增参考图**（收紧 2）。载入失败 ⇒ 响亮退出，不画兜底立方体。
        sr::LoadedModel model;
        std::string loadErr;
        if (!sr::loadModel(app::nativePath(o.obj), model, loadErr)) {
            std::printf("[golden-obj] 载入失败: %s\n", loadErr.c_str());
            return 1;
        }
        return writeGolden("m5_obj_cube", app::nativePath(o.goldenWriteObj), goldenBackend,
                           [&model, goldenBackend](sr::RenderTarget& t, sr::FrameStats* s) {
                               sr::renderObjGoldenScene(model, t, s, goldenBackend);
                           });
    }
    if (!o.goldenWriteLit.empty()) {
        // M6.8：与 M3/M4 入口同形 —— 两参 lambda 即可（无 LoadedModel 要携带；R-P36）。
        // 参考图由生产函数 renderGoldenSceneLit 生成（Ruling 39），互斥已在 parseCmdline 拒绝。
        return writeGolden("m6_lit_sphere", app::nativePath(o.goldenWriteLit), goldenBackend,
                           [goldenBackend](sr::RenderTarget& t, sr::FrameStats* s) {
                               sr::renderGoldenSceneLit(t, s, goldenBackend);
                           });
    }
    if (o.offscreen) return runOffscreen(o);
    return runWindow(o);
}
