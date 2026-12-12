# 学习笔记索引

每个里程碑一篇"为什么"：推导、踩过的坑、实测数字与已知边界。
按实现顺序重建的教程在 [`docs/guide/README.md`](../guide/README.md)。

| # | 笔记 | 为什么 / 学到什么 |
|---|---|---|
| M0 | [骨架与像素通路](M0-骨架与像素通路.md) | 像素如何从 CPU 写进 DIB；为什么行序、pitch 与 sRGB 从第一天就要定死 |
| M1 | [数学与光栅器](M1-数学与光栅器.md) | edge function、fill rule 与"三角形边界到底归谁" |
| M2 | [几何阶段](M2-几何阶段.md) | 六面裁剪、透视除法、视口与背面剔除 |
| M3 | [深度与插值](M3-深度与插值.md) | Z-buffer、透视正确的 `attr/w`、golden 回归为什么值钱 |
| M4 | [纹理与采样](M4-纹理与采样.md) | nearest/bilinear/trilinear、mip、三种行序翻转与"错误互相抵消" |
| M5 | [OBJ 导入与三次翻转](M5-OBJ导入与三次翻转.md) | OBJ/MTL/负索引、fit、UTF-8 路径、三条独立锚 |
| M6 | [光照与休眠接口](M6-光照与休眠接口.md) | 线性空间光照、Gouraud vs Blinn-Phong、休眠字段为什么是缺陷 |
| M7 | [交互打磨与调试视图](M7-交互打磨与调试视图.md) | 轨道相机、延迟描边、overdraw、分阶段计时与 HUD 不可撒谎 |
| M8 | [tile 分箱与多线程](M8-tile分箱与多线程.md) | tile 局部 view、无锁并行、A/B 逐字节相同与静态切分长尾 |
| M9 | [SIMD 与着色瓶颈](M9-SIMD与着色瓶颈.md) | 8×8 微 tile、前向差分的 ±1、为什么 shader 必须 SIMT 化 |
| M10 | [SSAA 与收尾](M10-SSAA与收尾.md) | 2×/4× 超采样、线性 resolve、HUD 后置、golden 脚本与默认 1× 的取舍 |

效果图放在 [`img/`](img/)：M0/M1/M2 的早期画面、M4/M5/M6 的参考图、M7 的 overdraw + 线框、
M8 的 TILEBIN、M9 的 flat 线框网格、M10 的 1×/4× 边缘对比。图片只展示，不参与回归。
