#include "scene/camera.h"

#include <cmath>
#include <limits>

#include "harness.h"
#include "math/vec.h"
#include "render/viewport.h"
#include "scene/fit.h"

namespace {
constexpr float kPi = 3.14159265358979323846f;
}

SR_TEST(orbit_camera_default_eyes_are_on_a_sphere) {
    sr::OrbitCamera c;
    c.distance = 5.0f;
    const sr::Vec3 e = c.eye();
    SR_ASSERT_NEAR(sr::length(e - c.target), 5.0f, 1e-5f);
    // 默认 pitch 是 0.35 而不是 0，所以 z = d·cos(pitch)：
    // 断言里忽略 pitch 会把"正确的实现"判成错的（本任务第一版就错了）。
    c.pitch = 0.0f;
    SR_ASSERT_NEAR(c.eye().z, 5.0f, 1e-5f);
}

SR_TEST(yaw_90_moves_the_eye_to_the_x_axis) {
    sr::OrbitCamera c;
    c.distance = 4.0f;
    c.yaw = kPi / 2.0f;
    c.pitch = 0.0f;
    SR_ASSERT_NEAR(c.eye().x, 4.0f, 1e-5f);
    SR_ASSERT_NEAR(c.eye().z, 0.0f, 1e-5f);
}

SR_TEST(pitch_is_clamped_so_the_camera_never_flips) {
    sr::OrbitCamera c;
    for (int i = 0; i < 10000; ++i) c.orbit(0.0f, 10.0f);
    SR_ASSERT(c.pitch <= 1.5534f);
    SR_ASSERT_NEAR(c.eye().y, c.distance * std::sin(c.pitch), 1e-4f);
    // 极点附近 up 与视线接近平行，view 矩阵不该出现非有限值
    const sr::Mat4 v = c.view();
    for (int r = 0; r < 4; ++r)
        for (int k = 0; k < 4; ++k) SR_ASSERT(std::isfinite(v.m[r][k]));
}

SR_TEST(view_matrix_puts_the_eye_at_the_origin_and_target_at_minus_distance) {
    sr::OrbitCamera c;
    c.yaw = 0.6f;
    c.pitch = -0.2f;
    c.distance = 3.0f;
    const sr::Mat4 v = c.view();
    const sr::Vec3 atEye = sr::xyz(v * sr::makeVec4(c.eye(), 1.0f));
    SR_ASSERT_NEAR(atEye.x, 0.0f, 1e-4f);
    SR_ASSERT_NEAR(atEye.y, 0.0f, 1e-4f);
    SR_ASSERT_NEAR(atEye.z, 0.0f, 1e-4f);
    const sr::Vec3 atTarget = sr::xyz(v * sr::makeVec4(c.target, 1.0f));
    SR_ASSERT_NEAR(atTarget.z, -3.0f, 1e-4f);
}

SR_TEST(dolly_is_multiplicative_and_bounded) {
    sr::OrbitCamera c;
    c.distance = 10.0f;
    c.dolly(1.0f);
    SR_ASSERT_NEAR(c.distance, 9.0f, 1e-5f);
    c.dolly(-1.0f);
    SR_ASSERT_NEAR(c.distance, 10.0f, 1e-4f);
    for (int i = 0; i < 200; ++i) c.dolly(1.0f);
    SR_ASSERT(c.distance >= 0.05f);
    for (int i = 0; i < 400; ++i) c.dolly(-1.0f);
    SR_ASSERT(c.distance <= 1000.0f);
}

SR_TEST(dolly_clamps_to_the_cameras_own_fields_not_the_global_constants) {
    // Ruling 73：夹钳区间是**状态**不是常数。min=2 / max=3 都远离旧常数 0.05/1000：
    // dolly 若仍写常数，两个方向各红一条（2.1*0.9=1.89 不该被放行；2.9/0.9=3.222 不该被放行）。
    sr::OrbitCamera c;
    c.minDistance = 2.0f;
    c.maxDistance = 3.0f;
    c.distance = 2.1f;
    c.dolly(1.0f);
    SR_ASSERT_NEAR(c.distance, 2.0f, 1e-6f);
    c.distance = 2.9f;
    c.dolly(-1.0f);
    SR_ASSERT_NEAR(c.distance, 3.0f, 1e-6f);
}

SR_TEST(dragging_right_turns_the_object_right) {
    // 手感方向：往右拖 ⇒ 物体向右转 ⇒ 相机绕到物体左侧 ⇒ yaw **减小**。
    // 第一版写成 yaw += dx，方向是反的（产品方反馈"拖动方向和鼠标方向相反"）。
    // 这条断言之所以重要：它不能靠"跟着实现写"来通过，必须靠上面那段投影验证。
    sr::OrbitCamera c;
    c.yaw = 0.0f;
    c.orbit(100.0f, 0.0f);
    SR_ASSERT(c.yaw < 0.0f);
    SR_ASSERT(c.eye().x < 0.0f);        // 相机到了 -x 一侧
    SR_ASSERT_NEAR(c.eye().x, c.distance * std::cos(c.pitch) * std::sin(c.yaw), 1e-5f);
}

SR_TEST(dragging_down_brings_the_top_toward_the_viewer) {
    // 垂直轴与水平轴符号不同，理由见 camera.h：往下拖时相机要升到上方。
    // 如果这里也写成 -=，用户会觉得"上下反了"，而它其实是对的。
    sr::OrbitCamera c;
    c.pitch = 0.0f;
    c.orbit(0.0f, 100.0f);
    SR_ASSERT(c.pitch > 0.0f);
    SR_ASSERT(c.eye().y > 0.0f);
}

SR_TEST(pan_at_identity_moves_target_along_camera_axes) {
    // yaw=pitch=0 ⇒ right=(1,0,0)、up=(0,1,0)（推导见 camera.h 的 pan 注释）。
    // fov=π/2 ⇒ tan=1；wpp = 2·4·1/100 = 0.08。两轴**分开各来一次**是为了归因清晰：
    // 合并成一次拖动同样抓得住"两轴同时反"（断言按分量写，期望 (−0.8,+0.8) vs 变异
    // (+0.8,−0.8) 两分量都红），但红了之后要再推一遍才知道是哪根轴——单轴调用让
    // "一次一个符号写反"当场红在对应轴上。
    sr::OrbitCamera c;
    c.yaw = 0.0f;
    c.pitch = 0.0f;
    c.distance = 4.0f;
    c.pan(10.0f, 0.0f, kPi / 2.0f, 100);
    SR_ASSERT_NEAR(c.target.x, -0.8f, 1e-5f);   // 往右拖 ⇒ 相机往左走
    SR_ASSERT_NEAR(c.target.y, 0.0f, 1e-5f);
    SR_ASSERT_NEAR(c.target.z, 0.0f, 1e-5f);

    sr::OrbitCamera d;
    d.yaw = 0.0f;
    d.pitch = 0.0f;
    d.distance = 4.0f;
    d.pan(0.0f, 10.0f, kPi / 2.0f, 100);
    SR_ASSERT_NEAR(d.target.x, 0.0f, 1e-5f);
    SR_ASSERT_NEAR(d.target.y, 0.8f, 1e-5f);    // 往下拖 ⇒ 相机往上走
    SR_ASSERT_NEAR(d.target.z, 0.0f, 1e-5f);
}

SR_TEST(pan_at_yaw_90_uses_the_rotated_right_axis) {
    // yaw=π/2 ⇒ right=(0,0,-1)（cos/sin 写反的变异在这里红：那会给出 right=(1,0,0) 不动 z）。
    sr::OrbitCamera c;
    c.yaw = kPi / 2.0f;
    c.pitch = 0.0f;
    c.distance = 4.0f;
    c.pan(10.0f, 0.0f, kPi / 2.0f, 100);
    SR_ASSERT_NEAR(c.target.x, 0.0f, 1e-5f);
    SR_ASSERT_NEAR(c.target.z, 0.8f, 1e-5f);
}

SR_TEST(pan_scales_linearly_with_distance) {
    // 远处看的东西像素比更大（同一像素覆盖更大世界面积）：distance 4→8 ⇒ 位移翻倍。
    // wpp 若拿掉 distance，这里两条都红（-0.8 与 -1.6 变成同一个值）。
    sr::OrbitCamera near4;
    near4.yaw = 0.0f;
    near4.pitch = 0.0f;
    near4.distance = 4.0f;
    near4.pan(10.0f, 0.0f, kPi / 2.0f, 100);
    sr::OrbitCamera far8;
    far8.yaw = 0.0f;
    far8.pitch = 0.0f;
    far8.distance = 8.0f;
    far8.pan(10.0f, 0.0f, kPi / 2.0f, 100);
    SR_ASSERT_NEAR(near4.target.x, -0.8f, 1e-5f);
    SR_ASSERT_NEAR(far8.target.x, -1.6f, 1e-5f);
}

SR_TEST(pan_translates_eye_with_the_target_and_keeps_orientation) {
    // pan 是**平移**相机：yaw/pitch/distance 一字不变，eye-target 这个向量也不变
    // （若实现误把 pan 写成改角度，orbit 语义会混进来，这两类断言各红一头）。
    sr::OrbitCamera c;
    c.yaw = 0.7f;
    c.pitch = 0.3f;
    c.distance = 5.0f;
    const sr::Vec3 offset = c.eye() - c.target;
    c.pan(12.0f, -5.0f, kPi / 2.0f, 90);
    SR_ASSERT_NEAR(c.yaw, 0.7f, 0.0f);
    SR_ASSERT_NEAR(c.pitch, 0.3f, 0.0f);
    SR_ASSERT_NEAR(c.distance, 5.0f, 0.0f);
    const sr::Vec3 newOffset = c.eye() - c.target;
    SR_ASSERT_NEAR(newOffset.x, offset.x, 1e-5f);
    SR_ASSERT_NEAR(newOffset.y, offset.y, 1e-5f);
    SR_ASSERT_NEAR(newOffset.z, offset.z, 1e-5f);
}

SR_TEST(pan_with_degenerate_viewport_height_does_nothing) {
    // height ≤ 0 ⇒ wpp 会除 0（或翻符号）：守卫必须挡住 0 **和**负数（上游 fit.h
    // 的退化守卫是同族先例）。六个字段（yaw/pitch/distance/target/min/max）一个都不许动。
    sr::OrbitCamera c;
    c.yaw = 0.4f;
    c.pitch = 0.2f;
    c.distance = 6.0f;
    c.target = {1.0f, 2.0f, 3.0f};
    const sr::OrbitCamera snap = c;
    c.pan(10.0f, 10.0f, kPi / 2.0f, 0);
    SR_ASSERT_NEAR(c.yaw, snap.yaw, 0.0f);
    SR_ASSERT_NEAR(c.pitch, snap.pitch, 0.0f);
    SR_ASSERT_NEAR(c.distance, snap.distance, 0.0f);
    SR_ASSERT_NEAR(c.target.x, snap.target.x, 0.0f);
    SR_ASSERT_NEAR(c.target.y, snap.target.y, 0.0f);
    SR_ASSERT_NEAR(c.target.z, snap.target.z, 0.0f);
    SR_ASSERT_NEAR(c.minDistance, snap.minDistance, 0.0f);
    SR_ASSERT_NEAR(c.maxDistance, snap.maxDistance, 0.0f);
    c.pan(10.0f, 10.0f, kPi / 2.0f, -5);
    SR_ASSERT_NEAR(c.target.x, snap.target.x, 0.0f);
    SR_ASSERT_NEAR(c.target.y, snap.target.y, 0.0f);
    SR_ASSERT_NEAR(c.target.z, snap.target.z, 0.0f);
}

SR_TEST(pan_with_degenerate_fov_does_nothing) {
    // fov=NaN 或负数 ⇒ wpp 是 NaN，而 target 是跨帧持久状态（见 camera.h 守卫注释）：
    // 一帧污染，之后每帧 view/proj 全 NaN，症状是"场景消失且无报错"。守卫用
    // !(fov > 0) 形式（fit.h:46、transform.h:18 同风）顺带吃掉 NaN——fov <= 0 的写法
    // 放 NaN 过关。fov=0 不进这条用例：不守卫时位移也是 0，断言它不变是空断言。
    sr::OrbitCamera c;
    c.yaw = 0.4f;
    c.pitch = 0.2f;
    c.distance = 6.0f;
    c.target = {1.0f, 2.0f, 3.0f};
    const sr::OrbitCamera snap = c;
    c.pan(10.0f, 10.0f, std::nanf(""), 100);
    c.pan(10.0f, 10.0f, -1.0f, 100);
    SR_ASSERT_NEAR(c.yaw, snap.yaw, 0.0f);
    SR_ASSERT_NEAR(c.pitch, snap.pitch, 0.0f);
    SR_ASSERT_NEAR(c.distance, snap.distance, 0.0f);
    SR_ASSERT_NEAR(c.target.x, snap.target.x, 0.0f);
    SR_ASSERT_NEAR(c.target.y, snap.target.y, 0.0f);
    SR_ASSERT_NEAR(c.target.z, snap.target.z, 0.0f);
    SR_ASSERT_NEAR(c.minDistance, snap.minDistance, 0.0f);
    SR_ASSERT_NEAR(c.maxDistance, snap.maxDistance, 0.0f);
}

SR_TEST(pan_keeps_the_cursor_point_under_the_cursor) {
    // "抓住表面"的定义：target 平面上那个世界点，pan(dx,dy) 之后投影到屏幕的位移
    // 必须正好是 (dx, dy) 像素。这条测的是**行为**而不是内部基向量，所以两轴符号
    // 与世界/像素比三件事只要有一件错它就红（camera.h 的 orbit 注释是同一套推理，
    // 但 orbit 的两轴当时写反过一版 —— 行为断言比"我以为的符号"便宜得多）。
    // fov 直接用 kDefaultFovYRadians 本身而不是它的字面量：副本会漂移（项目判例）。
    const int W = 128, H = 72;
    sr::OrbitCamera c;
    c.yaw = 0.7f;
    c.pitch = 0.3f;
    c.distance = 5.0f;
    c.target = {0, 0, 0};
    const sr::Vec3 p = c.target;   // 正被光标按住的点 = target 平面中心
    const float fov = sr::kDefaultFovYRadians;
    const sr::Mat4 proj = sr::makePerspective(fov, float(W) / float(H), 0.1f, 100.0f);
    auto screenOf = [&](const sr::OrbitCamera& cam) {
        sr::ClipVertex cv;
        cv.clip = proj * cam.view() * sr::Vec4{p.x, p.y, p.z, 1.0f};
        const sr::Viewport vp{0, 0, W, H};
        const sr::ScreenVertex s = vp.project(cv);
        return sr::Vec2{s.pos.x, s.pos.y};
    };
    const sr::Vec2 before = screenOf(c);
    c.pan(10.0f, -7.0f, fov, H);
    const sr::Vec2 after = screenOf(c);
    SR_ASSERT_NEAR(after.x - before.x, 10.0f, 0.05f);
    SR_ASSERT_NEAR(after.y - before.y, -7.0f, 0.05f);
}

SR_TEST(pan_with_infinite_fov_does_nothing) {
    // +inf 通过旧守卫 !(fov > 0)（inf > 0 为真）⇒ tan(inf)=NaN ⇒ target 永久污染。
    // isfinite 与 !(fov > 0) 一起把 ±inf 与 NaN/≤0 挡在门外（M8.6 #12）。
    sr::OrbitCamera c;
    c.yaw = 0.4f;
    c.pitch = 0.2f;
    c.distance = 6.0f;
    c.target = {1.0f, 2.0f, 3.0f};
    const sr::OrbitCamera snap = c;
    c.pan(10.0f, 10.0f, std::numeric_limits<float>::infinity(), 100);
    SR_ASSERT_NEAR(c.target.x, snap.target.x, 0.0f);
    SR_ASSERT_NEAR(c.target.y, snap.target.y, 0.0f);
    SR_ASSERT_NEAR(c.target.z, snap.target.z, 0.0f);
    SR_ASSERT_NEAR(c.distance, snap.distance, 0.0f);
}
