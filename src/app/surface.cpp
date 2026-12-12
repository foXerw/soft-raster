#include "app/surface.h"

#include <cassert>
#include <vector>

#include "app/dib.h"
#include "app/win32_window.h"

namespace app {
namespace {

class OffscreenSurface final : public Surface {
  public:
    OffscreenSurface(int width, int height, int ssaa) {
        m_width = width;
        m_height = height;
        // 输出颜色先分配；SsaaTarget 在 1× 时直接别名这块内存，2×/4× 时另建内部大缓冲。
        m_color.assign(static_cast<size_t>(width) * static_cast<size_t>(height), 0u);
        const bool configured =
            m_ssaa.configure(width, height, ssaa, m_color.data(), width * 4);
        // 工厂的前置条件由 cmdline 保证；这里只把"契约被破坏"暴露成断言。
        assert(configured);
        (void)configured;
    }

    bool present(std::string&) override { return true; }  // 离屏没有屏幕可上
    bool pumpInput(InputState& out) override {
        out = InputState{};
        return true;
    }
    const char* kind() const override { return "offscreen"; }

  private:
    std::vector<uint32_t> m_color;
};

class WindowSurface final : public Surface {
  public:
    bool init(int width, int height, int ssaa, const std::wstring& title, std::string& err) {
        if (!m_window.create(width, height, title, err)) return false;

        HDC dc = m_window.windowDc();
        if (!m_dib.create(dc, width, height, err)) {
            err = "createWindowSurface: " + err;
            return false;
        }
        // 复审 C1：DIB 必须**选进** memory DC，否则 BitBlt 的源是 CreateCompatibleDC
        // 自带的那张 1×1 默认位图 —— 渲染写进了 DIB 内存，屏幕上却什么也没有。
        // 这个 bug 逃过了全部 178 个测试，因为离屏与 golden 走的是堆内存，根本不碰 DIB；
        // 而 "BitBlt 返回成功" 也不是证据（blit 错位图照样成功）。
        // 所以下面加一条自检：选完之后确认 DC 里当前位图就是这块 DIB。
        m_window.selectIntoMemory(m_dib.bitmap());
        if (GetCurrentObject(m_window.memoryDc(), OBJ_BITMAP) != m_dib.bitmap()) {
            err = "createWindowSurface: DIB 没能选进 memory DC（BitBlt 会 blit 错位图）";
            return false;
        }

        m_width = width;
        m_height = height;
        // DIB 是 top-down（负 biHeight），所以核心库按 C8 写的行序可以直接 BitBlt，
        // 这里不需要任何翻转 —— 这正是 dib.h 里那条决定的兑现时刻。
        if (!m_ssaa.configure(width, height, ssaa, m_dib.pixels(), m_dib.pitch())) {
            err = "createWindowSurface: SSAA 目标配置失败（factor/尺寸/DIB pitch 不合法）";
            return false;
        }
        return true;
    }

    bool present(std::string& err) override {
        if (!m_window.blitMemoryToWindow(m_width, m_height, err)) return false;
        m_window.requestRepaint();
        return true;
    }

    bool pumpInput(InputState& out) override { return m_window.pumpInput(out); }
    bool shouldClose() const override { return m_window.shouldClose(); }
    const char* kind() const override { return "window"; }

  public:
    // 成员按声明逆序析构：m_dib 会先于 m_window 死掉，而那时位图还选在 m_window 的
    // memory DC 里 ⇒ DeleteObject 失败 ⇒ 泄漏（复审 I5）。所以显式先 deselect。
    ~WindowSurface() override { m_window.deselectFromMemory(); }

  private:
    Window m_window;
    Dib m_dib;
    // 深度由基类的 SsaaTarget 拥有；DIB 只是颜色。
};

}  // namespace

std::unique_ptr<Surface> createOffscreenSurface(int width, int height, int ssaa) {
    // 显式失败路径：CLI 已验证，但 Release 不能让未来的内部调用方拿到一个
    // 零几何/未配置的 Surface（那会表现为"渲染成功但没有像素"）。
    if (!sr::ssaaFits(width, height, ssaa)) return nullptr;
    return std::unique_ptr<Surface>(new OffscreenSurface(width, height, ssaa));
}

std::unique_ptr<Surface> createWindowSurface(int width, int height, const std::wstring& title,
                                             int ssaa, std::string& err) {
    auto s = std::unique_ptr<WindowSurface>(new WindowSurface());
    if (!s->init(width, height, ssaa, title, err)) return nullptr;
    return std::unique_ptr<Surface>(s.release());
}

}  // namespace app
