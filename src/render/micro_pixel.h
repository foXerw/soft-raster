#pragma once

namespace sr {

// 8×8 微 tile 的尺寸常量。M9 Task 2 的标量微 tile 函数在 SIMD 路径落地后已删除：
// 它从未被生产代码调用，保留它会把"这里有一条标量回退"说成事实。现在只有
// simd_pixel.cpp 的分块循环与测试的计数断言使用这个常量。
inline constexpr int kMicroTilePx = 8;

}  // namespace sr
