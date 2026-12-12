#pragma once

#include <memory>
#include <string>

#include "app/input.h"
#include "render/render_target.h"
#include "render/ssaa.h"

namespace app {

// 像素的出口。两种实现：窗口（DIB + BitBlt）与离屏（堆内存）。
//
// 为什么要这个抽象：golden 回归与 `--bench` 必须能在**没有窗口**的情况下渲染整帧
// （设计文档 C1′ 与 §7.6），而渲染代码不该有两条路径。于是渲染只认识 RenderTarget，
// 显示方式由 present() 决定。
//
// M10：Surface 同时拥有一个 **SsaaTarget**：
//   - renderTarget() 是 3D 管线写入的目标（2×/4× 时是内部大缓冲）；
//   - outputColor() 是最终输出尺寸的颜色视图（离屏堆内存 / DIB），HUD、截图、present 用它；
//   - resolve() 把内部颜色按线性 box filter 降到输出；1× 时内部颜色**别名**输出，resolve 是 no-op。
// 因此"渲染尺寸"和"输出尺寸"是两个不同的概念；width()/height() 始终是输出尺寸。
//
// 生命周期约定：Surface 拥有像素内存，视图指向它自己的成员，
// 因此 Surface **不可拷贝也不可移动**（第一版 BMP 测试就是因为按值返回了含内部裸指针的
// 结构体，指针当场悬垂，症状是测试进程挂住）。工厂函数一律返回 unique_ptr。
class Surface {
  public:
    virtual ~Surface() = default;
    Surface(const Surface&) = delete;
    Surface& operator=(const Surface&) = delete;

    sr::RenderTarget& renderTarget() { return m_ssaa.target(); }
    const sr::RenderTarget& renderTarget() const { return m_ssaa.target(); }
    sr::ColorTarget outputColor() const { return m_ssaa.outputColor(); }
    void resolve() { m_ssaa.resolve(); }

    int ssaaFactor() const { return m_ssaa.factor(); }
    // 窗口 X 键用：内部尺寸超限/非法 factor 时返回 false，并保持当前档位不变。
    bool setSsaa(int factor) { return m_ssaa.setFactor(factor); }

    int width() const { return m_width; }
    int height() const { return m_height; }

    virtual bool present(std::string& err) = 0;
    virtual bool pumpInput(InputState& out) {
        out = InputState{};
        return true;
    }
    virtual bool shouldClose() const { return false; }
    virtual const char* kind() const = 0;

  protected:
    Surface() = default;

    sr::SsaaTarget m_ssaa;
    int m_width = 0;    // 输出宽度（不是内部渲染宽度）
    int m_height = 0;   // 输出高度
};

// ssaa ∈ {1,2,4} 且 ssaaFits(width,height,ssaa) 是前置条件；不满足时返回 nullptr
//（Release 下也有定义，不只靠 assert；调用方必须检查）。
std::unique_ptr<Surface> createOffscreenSurface(int width, int height, int ssaa);

// title 用 wstring：窗口标题里有中文是常见需求，标题本身是宽字符字面量（kWindowTitle）。
// argv 的编码转换不在这里：M5.6 起统一在 app/path（utf8FromWide / nativePath，D18）。
std::unique_ptr<Surface> createWindowSurface(int width, int height, const std::wstring& title,
                                             int ssaa, std::string& err);

}  // namespace app
