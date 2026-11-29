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
        case ViewMode::Color:
            break;
    }
    return {defaultFS, sr::DebugViewSink::View::Color, "COLOR"};
}

}  // namespace app
