#include "app/view_mode.h"

#include "render/builtin_shaders.h"   // sr::debugNormalFS

namespace app {

// 路由表（D23）：视图 → "FS 选择 + 帧末 sink"。两种机制的分界见 view_mode.h / sink.h。
ViewPlan planView(ViewMode mode, sr::FragmentShaderFn defaultFS) {
    switch (mode) {
        case ViewMode::Normal:
            // 法线是普通 FS 视图：覆写 FS，sink 保持 Color（恒等）——
            // 再过后处理会把 (N+1)/2 的编码改写掉（D23）。
            return {sr::debugNormalFS, sr::DebugViewSink::View::Color, "NORMAL"};
        case ViewMode::Depth:
            // 深度/灰度天生是后处理：FS 不动（defaultFS 原样），帧末走对应 sink。
            return {defaultFS, sr::DebugViewSink::View::Depth, "DEPTH"};
        case ViewMode::Gray:
            return {defaultFS, sr::DebugViewSink::View::Gray, "GRAY"};
        case ViewMode::Overdraw:
            // overdraw 天生是 sink 侧：计数要跨所有命中同一像素的片元累加，FS 只看得到自己那一个
            //（view_mode.h 的分界注释原先把它挂在 FS 侧 —— 本任务已更正，D23 分界规则一字未变）。
            return {defaultFS, sr::DebugViewSink::View::Overdraw, "OVERDRW"};
        case ViewMode::TileBin:
            // M8.6（D14）：tile 分箱快照也是整张缓冲的后处理 —— 数据是 BackendB 的
            // per-tile 条目数数组，FS 看不到。Backend A 下没有数据，sink 按恒等处理
            //（viewHudLabel 负责在标签里说 NO BINS，画面仍是正常 COLOR 帧）。
            return {defaultFS, sr::DebugViewSink::View::TileBin, "TILEBIN"};
        case ViewMode::Color:
            break;
        case ViewMode::kViewModeCount:
            break;   // 哨兵不是合法视图；switch 穷举它只为让新增档位时编译器提醒这里也要想
    }
    return {defaultFS, sr::DebugViewSink::View::Color, "COLOR"};
}

// V 键的下一档（M8.6/C1）：模数与 kViewModeCount 绑定，dense 下跳过 Normal。
// 跳过而不是"拒绝进入"：V 是循环键，用户不该在 dense 下被卡在某一档；跳过让
// 循环仍然每次前进一格可见档位，且 Normal 从不可达。
ViewMode nextViewMode(ViewMode current, bool denseActive) {
    int next = (static_cast<int>(current) + 1) % static_cast<int>(ViewMode::kViewModeCount);
    if (denseActive && next == static_cast<int>(ViewMode::Normal)) {
        next = (next + 1) % static_cast<int>(ViewMode::kViewModeCount);
    }
    return static_cast<ViewMode>(next);
}

// HUD 第二行的视图名（M8.6）：唯一例外是 Backend A 下的 TILEBIN——没有分箱数据时
// 画面是正常 COLOR 帧，标签必须显式说 NO BINS，不能只写 TILEBIN 让人以为在看分箱。
std::string viewHudLabel(ViewMode mode, BackendMode backend) {
    if (mode == ViewMode::TileBin && backend == BackendMode::A) {
        return "TILEBIN (BACKEND A: NO BINS)";
    }
    return planView(mode, sr::texturedFS).name;
}

// CLI 输入名 → ViewMode（契约与"两套名字不合并""与 parseShadeMode 不同形"的理由见
// view_mode.h 声明上方注释）。未知值 return false 且不写 out——不回默认。
bool parseViewMode(const std::string& text, ViewMode& out) {
    // ASCII 小写化（只做 A-Z：位图字体/CLI 契约都是纯 ASCII，<cctype> 反而带 locale 面）：
    // 大小写不敏感是 spec §4.2 的输入契约，"OverDraw"/"OVERDRAW" 都须命中 overdraw。
    std::string lower = text;
    for (char& ch : lower) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    if (lower == "color")    { out = ViewMode::Color;    return true; }
    if (lower == "depth")    { out = ViewMode::Depth;    return true; }
    if (lower == "gray")     { out = ViewMode::Gray;     return true; }
    if (lower == "normal")   { out = ViewMode::Normal;   return true; }
    if (lower == "overdraw") { out = ViewMode::Overdraw; return true; }
    if (lower == "tilebin")  { out = ViewMode::TileBin;  return true; }
    return false;   // 含 HUD 名 "OVERDRW"/"tile"：显示名/缩写不是输入名；out 一字不动
}

}  // namespace app
