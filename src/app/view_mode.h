#pragma once

#include <cstdint>
#include <string>

#include "render/pipeline.h"   // sr::FragmentShaderFn
#include "render/sink.h"       // sr::DebugViewSink::View

namespace app {

// M6.5（D23）：app 的"视图"状态，以及它到"FS 选择 + 帧末 sink"的映射。
// 本文件**不含任何 Win32**（cmdline.cpp / scene.cpp 的先例，C4）：它被直接编进
// tests 目标（CMakeLists 的 tests 源列表显式列出），路由表由 test_view_mode.cpp 逐条断言。
//
// 两种机制并存、各归其位（D23，分界注释在 sink.h 的 DebugViewSink 上方）：
// - 能逐像素判定的视图走**普通 FS**（法线；overdraw 计数原 D23 曾预言挂这边 —— M7.3
//   更正：overdraw 挂下行，分界规则本身一字未变）—— spec §7.3 的"debug_* 走正式
//   shader 同一条路"只适用于前者：法线读的是本像素插值出来的 worldNormal，只有 FS 拿得到。
// - 需要整张缓冲的视图只能是帧末后处理 sink —— 深度读整张深度缓冲、灰度读已写好的
//   颜色、overdraw 读整张计数缓冲；硬改成 FS 等于伪造一个不可能的接口。
// M8.6：第六档 TileBin（M8 spec D14）也是 sink 视图（数据是 BackendB 的 per-tile 分箱快照）。
// 末尾的 kViewModeCount 是**哨兵**：V 键模数、parseViewMode 的取值域与测试的穷举都绑它，
// 不再写裸 5（M7 顺带 #5 的 %5 魔数正是在这一档变成载荷性 bug 的）。
enum class ViewMode : uint8_t { Color, Depth, Gray, Normal, Overdraw, TileBin, kViewModeCount };

// M9：后端选择（A=标量逐像素，B=tile+线程标量，C=tile+线程+SIMD）。放在本头而不是
// scene.h，是因为 viewHudLabel 需要它，而 view_mode.h 不能反过来 include scene.h。
enum class BackendMode : uint8_t { A, B, C };

// V 键的下一档。denseActive 时跳过 Normal：--dense 夹具硬编码 blinnPhongPerPixelFS、
// 不读视图计划 ⇒ NORMAL 的画面仍是 lit 球、标签却会写 NORMAL（C1/R-P22 的按键入口）。
// 纯函数，真值表由 test_view_mode.cpp 钉住；main.cpp 只调它，不再自己写模数。
ViewMode nextViewMode(ViewMode current, bool denseActive);

// HUD 第二行的视图名。除 TileBin + Backend A 外都等于 planView 的 name：
// A 下 TILEBIN 没有分箱数据，必须画正常 COLOR 帧并显式写 "NO BINS"（标签不许撒谎）。
// B/C 都有分箱快照 ⇒ 显示 TILEBIN。
std::string viewHudLabel(ViewMode mode, BackendMode backend);

// fragmentShader 是**解析后的** FS，它自己携带"覆写与否"的真相（终审裁定删掉了
// 原来的覆写开关 bool：P101 删掉它唯一的生产消费者——重述 planView 的多余三元——之后
// 只剩测试读它，正是本章谴责的休眠字段）。Normal ⇒ {debugNormalFS, View::Color, "NORMAL"}：
// FS 被覆写、sink 保持恒等，法线视图绝不能再被后处理改写（D23）；
// 其余视图 ⇒ {defaultFS 原样, 对应 sink}（视图不干预着色，只干预帧末 sink）。
// 覆写/透传语义由测试直接断言解析后的 FS 与 sink（test_view_mode.cpp）。
struct ViewPlan {
    sr::FragmentShaderFn fragmentShader;
    sr::DebugViewSink::View sink;
    const char* name;   // HUD / 终端显示（ASCII：位图字体没有非 ASCII 字形）
};

ViewPlan planView(ViewMode mode, sr::FragmentShaderFn defaultFS);

// M7.11（spec §4.2）：CLI 输入名 → ViewMode 的唯一映射。**大小写不敏感**地接受全称小写
// 词 color/depth/gray/normal/overdraw/tilebin；HUD 显示名（planView 的 COLOR/.../OVERDRW、
// M8.6 的 TILEBIN）是位图
// 字体的 7 字符宽度预算，不是输入接口——复用它会让"改显示名"变成"改 CLI 契约"，两套不合并。
// 未知值返回 false 且**不写 out**。这条与 parseShadeMode（scene.cpp:163-168 对非法值
// "回默认"）**刻意不同形**：CLI 上静默回退意味着回归跑的是 COLOR 而记录写着 OVERDRW。
bool parseViewMode(const std::string& text, ViewMode& out);

}  // namespace app
