#include "app/input.h"

#include "harness.h"

using app::InputState;
using app::MouseButtons;

// 测的是"事件 vs 持续状态"的分离。产品反馈"拖动一卡一卡"的根因就在这里：
// InputState 每帧清零是对的（位移必须每帧重置），但按住不放是跨帧状态，
// 跟着一起清零就只有按下那一帧算拖拽，之后自动旋转接管，两边打架。

SR_TEST(button_state_survives_frames_with_no_messages) {
    MouseButtons b;
    b.setLeft(true);

    InputState frame1;
    b.seed(frame1);
    SR_ASSERT(frame1.leftPressed);

    // 关键：接下来几帧一条消息都没有（按住但不动，或系统没派发），
    // 快照仍然必须报告"按着"。旧实现里这几帧会变成"没按"。
    for (int i = 0; i < 3; ++i) {
        InputState f;
        b.seed(f);
        SR_ASSERT(f.leftPressed);
    }

    b.setLeft(false);
    InputState after;
    b.seed(after);
    SR_ASSERT_FALSE(after.leftPressed);
}

SR_TEST(right_button_is_independent_of_left) {
    MouseButtons b;
    b.setRight(true);
    InputState f;
    b.seed(f);
    SR_ASSERT(f.rightPressed);
    SR_ASSERT_FALSE(f.leftPressed);
}

SR_TEST(seed_does_not_clobber_the_per_frame_deltas) {
    // seed 只碰按键字段。若它顺手清零整个结构体，位移就丢了 —— 那会是"拖不动"。
    MouseButtons b;
    b.setLeft(true);
    InputState f;
    f.dx = 12.0f;
    f.dy = -7.0f;
    f.wheel = 2.0f;
    b.seed(f);
    SR_ASSERT(f.leftPressed);
    SR_ASSERT_NEAR(f.dx, 12.0f, 1e-6f);
    SR_ASSERT_NEAR(f.dy, -7.0f, 1e-6f);
    SR_ASSERT_NEAR(f.wheel, 2.0f, 1e-6f);
}

SR_TEST(new_event_fields_default_off_and_are_independent) {
    app::InputState f;
    SR_ASSERT_FALSE(f.toggleBackfaces);
    SR_ASSERT_FALSE(f.toggleTiming);
    f.toggleBackfaces = true;
    SR_ASSERT(f.toggleBackfaces);
    SR_ASSERT_FALSE(f.toggleTiming);      // 两个键不是同一个旗标的别名
    SR_ASSERT_FALSE(f.toggleWireframe);   // W 没被 B 顺带置上
}

SR_TEST(mouse_right_button_is_a_held_state_like_the_left) {
    // 右键已有真实用途（M7.8 起被 main.cpp 消费做平移），所以它必须与左键同一条纪律：
    // 跨帧持续（`MouseButtons` 存在的理由就是这一条，见 input.h:9-15 的"拖拽一卡一卡"教训）。
    app::MouseButtons b;
    b.setRight(true);
    for (int i = 0; i < 3; ++i) { app::InputState f; b.seed(f); SR_ASSERT(f.rightPressed); }
    b.setLeft(true);                       // 左键不抢右键的持续状态（两轴各一份）
    app::InputState after; b.seed(after);
    SR_ASSERT(after.rightPressed && after.leftPressed);
    b.setRight(false);
    app::InputState up; b.seed(up);
    SR_ASSERT_FALSE(up.rightPressed);
}

SR_TEST(cycle_backend_is_an_independent_event_field) {
    app::InputState f;
    SR_ASSERT_FALSE(f.cycleBackend);
    f.cycleBackend = true;
    SR_ASSERT(f.cycleBackend);
    SR_ASSERT_FALSE(f.cycleView);
}

SR_TEST(capture_is_released_only_when_both_buttons_are_up) {
    // M8.6 #14：左右键共用单条 SetCapture 时，左键先抬起会解除仍按着的右键捕获
    // ⇒ 右键拖出窗口后收不到 WM_RBUTTONUP，m_right 停在 true。两键都松开才放。
    app::MouseButtons b;
    SR_ASSERT(b.shouldReleaseCapture());          // 初始：没有键按着
    b.setLeft(true);
    SR_ASSERT_FALSE(b.shouldReleaseCapture());
    b.setRight(true);
    b.setLeft(false);                             // 右键还按着 ⇒ 不许放捕获
    SR_ASSERT_FALSE(b.shouldReleaseCapture());
    b.setRight(false);
    SR_ASSERT(b.shouldReleaseCapture());
}
