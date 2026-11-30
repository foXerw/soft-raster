#pragma once

#include <cstddef>  // size_t：add/read 内联寻址要用（本头不再靠传递包含拿到它）
#include <cstdint>

namespace sr {

// 一块颜色像素的**非拥有视图**。
//
// 两个约定来自设计文档，不是本地偏好：
//   C4：这里没有 <windows.h>，没有 GDI 类型。DIB 的内存由 app 层分配后交进来。
//   C8：行序一律 top-down —— 第 0 行是图像的上边缘。Win32 DIB 想按 bottom-up 排，
//        那个翻转只允许发生在 src/app/dib.cpp（我们用负 biHeight 让它根本不发生）。
// 之所以带 pitch 而不是假定 width*4：DIB 的 stride 有 4 字节对齐要求，
// 而测试里的目标故意用不连续的 pitch，好让"行跨度写错"在第一行之后立刻暴露。
struct ColorTarget {
    // 不变量：pixels == nullptr 必须伴随 width == height == 0。null 的安全性靠**零几何**
    // （contains 的无符号 inRange 对 size==0 恒假 ⇒ 读写全被丢弃）而非指针检查——与
    // OverdrawTarget::contains 查 values != nullptr **刻意不对称**：那边的 null 是"本帧
    // 不计数"的开关（有独立语义），这边的 null 只是空对象。{nullptr, w>0, h>0} 是危险
    // 形状（clear 会无条件解引用），现存构造点产不出它；M8.2 后端逐 tile 调 color.view()
    // 时，这条不变量就是"空 target 天然安全"的前提。
    uint32_t* pixels = nullptr;
    int width = 0;
    int height = 0;
    int pitch = 0;  // 单位：字节，必须 >= width*4

    void clear(uint32_t packed);
    void writePacked(int x, int y, uint32_t packed);  // 越界：静默丢弃
    uint32_t readPacked(int x, int y) const;         // 越界：返回 0（有定义，不读垃圾）
    bool contains(int x, int y) const;

    // 子矩形 view（M8.2）：偏移指针 + 局部坐标 + **pitch 继承父缓冲**（spec D6）。
    // 跨度继承 ⇒ 子矩形寻址正确是 tile 无锁的前提：设计文档 §7.2 把并行安全建立在
    // "每个 tile 拿到互不重叠的子矩形"之上，而不是"记得加锁"之上。
    // 语义照抄 DepthTarget::view（见本文件 DepthTarget 与 render_target.cpp）：
    // Debug assert + Release 夹取（复审 I2：只有 assert 等于没做）。
    // 注意 pitch 单位是**字节** ⇒ 偏移 = y0*(pitch/4) + x0（复审 I1 那一族：错一个单位，
    // view 的第 2 行就落到父缓冲的错误行上）。
    ColorTarget view(int x0, int y0, int w, int h) const;
};

// 一块深度缓冲的非拥有视图，支持**子矩形 view**。
//
// 这个能力不是锦上添花：设计文档 §7.2 的并行安全完全建立在"每个 tile 拿到自己的
// 深度子矩形，而所有子矩形指向同一份全局缓冲"之上。tile 之间不重叠 ⇒ 无锁、无原子，
// 同时 debug 深度视图仍然能读到整帧。所以 view() 必须是偏移指针而不是拷贝。
struct DepthTarget {
    float* values = nullptr;
    int width = 0;
    int height = 0;
    // 行跨度（元素个数），**必须与 width 分开**：子矩形 view 的行跨度是父缓冲的宽度。
    // 复审 I1：原先用 width 当跨度，于是 view 里 y>0 的读写落到错误的父像素上，
    // 而 M8 的"tile 不重叠所以无锁"前提正是建立在子矩形寻址正确之上。
    int stride = 0;

    DepthTarget() = default;
    DepthTarget(float* v, int w, int h) : values(v), width(w), height(h), stride(w) {}

    void clear(float v = 1.0f);  // 约定：默认最远 = 1.0（非 reverse-Z，§7.1）
    void write(int x, int y, float d);
    float read(int x, int y) const;  // 越界：返回 +Infinity
    bool contains(int x, int y) const;

    DepthTarget view(int x0, int y0, int w, int h) const;
};

// 逐像素覆盖计数的非拥有视图（M7 的 overdraw 诊断）。values == nullptr 表示
// **本帧不计数**——开关与缓冲是同一个事实，不会出现"开关开着但没接缓冲"的休眠组合。
// uint8_t 饱和到 255：overdraw 的诊断价值在 1..8 这一档（色阶上限 sr::kOverdrawRampTop 定义在 render/sink.h），
// 255 层重叠的场景在本项目里不存在，而为它翻一倍内存不值。
struct OverdrawTarget {
    uint8_t* values = nullptr;
    int width = 0;
    int height = 0;
    int stride = 0;                    // 单位：元素。与 width 分开（DepthTarget 复审 I1）

    OverdrawTarget() = default;
    OverdrawTarget(uint8_t* v, int w, int h) : values(v), width(w), height(h), stride(w) {}

    // add/read/contains 内联在头文件里：它们在 forEachCoveredPixel 的最热循环上，
    // 一个非内联的 out-of-line 调用在"关闭"时也要付 call 开销，那就不再是
    // "只多一个恒假分支"（反目标 #4）。clear() 走 .cpp（每帧一次，不在热路径）。
    void clear();                                   // values == nullptr ⇒ 无动作
    // 子矩形 view（M8.2）：偏移指针 + 局部坐标 + **stride 继承父缓冲**（spec D6）。
    // 跨度继承 ⇒ 子矩形寻址正确是 tile 无锁的前提（复审 I1：stride 与 width 混用时，
    // view 里 y>0 的读写落到错误的父像素）。与 DepthTarget::view 同语义：Debug assert +
    // Release 夹取（复审 I2）。stride 单位是**元素**（不像 ColorTarget::pitch 是字节），
    // 偏移 = y0*stride + x0。values == nullptr（"本帧不计数"的开关）⇒ 返回空 view，
    // 不 assert 不崩：null 目标的宽高是 0，任何请求都会把断言假响。声明在头、定义在 .cpp：
    // 每 tile 一次，不在逐像素热路径上（与 clear 同一档）。
    OverdrawTarget view(int x0, int y0, int w, int h) const;
    bool contains(int x, int y) const { return values != nullptr && x >= 0 && x < width && y >= 0 && y < height; }
    void add(int x, int y) {                        // 越界/nullptr：静默丢弃（同 ColorTarget::writePacked）
        if (!contains(x, y)) return;
        uint8_t& v = values[static_cast<size_t>(y) * stride + x];
        if (v < 255) ++v;
    }
    uint8_t read(int x, int y) const { return contains(x, y) ? values[static_cast<size_t>(y) * stride + x] : 0; }
};

// M7.2：定义在 render/wireframe.h。前向声明是为了不成环——wireframe.h 本就要
// include 本头（strokeLine 的参数是这两个目标），反向 include 会绕不过去。
struct WireframeBuffer;

struct RenderTarget {
    ColorTarget color;
    DepthTarget depth;
    OverdrawTarget overdraw;   // M7：values == nullptr ⇒ 光栅一个计数都不写
    // 开关就是指针本身（同上房风）：nullptr ⇒ drawRange 连一次 collectPolygonEdges 都不调
    //（反目标 #4：线框关闭时零额外遍历）。缓冲的生命周期归调用方，这里只存视图。
    WireframeBuffer* wireframe = nullptr;
};

}  // namespace sr
