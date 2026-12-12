#pragma once

#include <cmath>

#include "math/mat.h"
#include "math/transform.h"
#include "math/vec.h"

namespace sr {

// 轨道相机：绕一个目标点转，距离可推拉。M7 的正式形态，这里先落地"拖拽旋转"这一件事。
//
// 约定：yaw 绕世界 +y，pitch 是仰角并夹在 ±89°（越过极点时 up 与视线接近平行，
// makeLookAt 会退回备用 up，画面会突然翻转 —— 夹住比处理翻转更省事也更符合直觉）。
struct OrbitCamera {
    float yaw = 0.0f;
    float pitch = 0.35f;
    float distance = 5.0f;
    Vec3 target{0, 0, 0};
    // dolly 的夹钳区间（Ruling 73）。**默认值就是旧常数** ⇒ 非 fit 路径（程序立方体、
    // test_camera 既有用例）行为一字不变 —— 刻意不让 M5.6 顺带改 M2 以来的相机语义。
    // fit 是 distance 的第二个写者：SceneState::refit 按模型尺度设这两个字段，否则
    // mm 级 / 千单位级模型第一次滚轮就被旧常数 snap（"某些模型一动就飞走"）。
    float minDistance = 0.05f;
    float maxDistance = 1000.0f;

    Vec3 eye() const {
        const float cp = std::cos(pitch), sp = std::sin(pitch);
        return target + Vec3{distance * cp * std::sin(yaw), distance * sp, distance * cp * std::cos(yaw)};
    }

    Mat4 view() const { return makeLookAt(eye(), target, Vec3{0, 1, 0}); }

    // "抓住表面"的约定：光标下的那个点应当跟着光标走。两个轴的符号因此不同，
    // 这不是笔误，而是"相机绕物体转"与"物体跟着手转"之间的换算在两个轴上方向相反：
    //   水平：往右拖 ⇒ 物体向右转 ⇒ 相机必须绕到物体的**左**侧 ⇒ yaw 减小。
    //         （验证：yaw 从 0 减小，eye 移到 -x；此时世界 +z 上的点投影到画面右侧 ✓）
    //   垂直：往下拖 ⇒ 物体前表面向下走、顶部转过来 ⇒ 相机必须升到物体**上方** ⇒ pitch 增大。
    //         （验证：eye 上移并俯视原点，原点高度的点落到画面下方 ✓）
    // 第一版两个轴都写成 +=，水平方向因此是反的（产品方反馈）。
    void orbit(float dxPixels, float dyPixels) {
        // 每像素 0.01 弧度：一屏拖动约转半圈，手感上"跟手"。
        yaw -= dxPixels * 0.01f;
        pitch += dyPixels * 0.01f;
        constexpr float kLimit = 1.5533f;   // 89°
        if (pitch > kLimit) pitch = kLimit;
        if (pitch < -kLimit) pitch = -kLimit;
    }

    void dolly(float wheelSteps) {
        distance *= (wheelSteps > 0.0f) ? 0.9f : 1.0f / 0.9f;
        // 夹钳读**字段**而不是常数（Ruling 73）：fit 过的相机带着自己尺度的区间。
        if (distance < minDistance) distance = minDistance;
        if (distance > maxDistance) distance = maxDistance;
    }

    // 右键平移：target 在相机的 right/up 平面内移动，位移 ∝ 世界/像素比（远看的东西同样跟手）。
    //
    // 基向量从 eye() 与 makeLookAt(eye, target, (0,1,0)) 的构造里**导出**，不是抄来的：
    //   ẑ = normalize(eye - target) = (cos p·sin y, sin p, cos p·cos y)
    //   x̂ = normalize((0,1,0) × ẑ) = (cos y, 0, -sin y)              ← 与 pitch 无关（(0,1,0)×ẑ = (cos p·cos y, 0, -cos p·sin y)，模长 cos p，pitch 夹在 ±89° 故 cos p > 0 可约掉）
    //   ŷ = ẑ × x̂ = (-sin p·sin y, cos p, -sin p·cos y)              ← 检查模长：sin²p(sin²y+cos²y) + cos²p = 1
    // 三个向量都是单位的，所以不做归一化除法。
    //
    // 符号（"抓住表面"，与 orbit 同一套推理，两轴方向相反是几何必然）：
    //   水平：往右拖（dx>0）⇒ 画面上的点要往右走 ⇒ 相机必须往**左**移 ⇒ target -= x̂。
    //   垂直：往下拖（dy>0）⇒ 点要往下走 ⇒ 相机必须往**上**移 ⇒ target += ŷ。
    //   （第一版若写成 target -= ŷ，图像会与光标反向滑动；pan_keeps_the_cursor_point_under_the_cursor 红。）
    //
    // worldPerPixel = 2·distance·tan(fovY/2)/heightPx 是"target 深度处的一个像素是多少世界单位"：
    // 视锥在距离 d 处的高度是 2·d·tan(fovY/2)，摊到 heightPx 行上。可执行证明就是上面那条投影断言
    // （代数上：ΔndcX = (cot(fovY/2)/aspect)·(wpp·dx)/distance = 2dx/W ⇒ Δpixel = dx，与 fov/distance 无关）。
    // 为什么收四个参数而不是两个：见实施计划"本会话复核"偏离 3。
    //
    // 守卫挡三件事：height ≤ 0（除 0）、fov ≤ 0 或 NaN（wpp 变 NaN/inf）、fov = ±inf
    //（+inf 通过 !(fov > 0)，tan(inf) 得 NaN）。std::isfinite 挡 ±inf，!(fov > 0) 挡
    // NaN 与 ≤0 —— 两者合起来才是完整的非有限输入面（M8.6 #12，fit.h / transform.h 同形）。
    // 之所以必须拦——target 是**跨帧持久状态**，一帧 NaN 进去，之后每帧的 view/proj 全是
    // NaN，场景消失且没有任何报错；宁可不动。
    void pan(float dxPixels, float dyPixels, float fovYRadians, int viewportHeightPx) {
        if (!std::isfinite(fovYRadians) || !(fovYRadians > 0.0f) || viewportHeightPx <= 0)
            return;   // 退化守卫：宁可不动也不除 0/NaN/inf
        const float wpp = 2.0f * distance * std::tan(fovYRadians * 0.5f) / static_cast<float>(viewportHeightPx);
        const float cy = std::cos(yaw), sy = std::sin(yaw);
        const float cp = std::cos(pitch), sp = std::sin(pitch);
        const Vec3 right{cy, 0.0f, -sy};
        const Vec3 up{-sp * sy, cp, -sp * cy};
        target = target - right * (wpp * dxPixels) + up * (wpp * dyPixels);
    }
};

}  // namespace sr
