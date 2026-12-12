#include "app/cmdline.h"

#include <algorithm>  // find（dense 互斥登记表去重）
#include <charconv>
#include <cmath>     // isfinite（D10：方向/坐标分量的有限性检查）
#include <cstdlib>   // strtof
#include <string>
#include <vector>

#include "render/ssaa.h"   // M10：--ssaa 的取值域与内部尺寸上限（纯 core，无 Win32）

// 这个 .cpp 里出现 <windows.h> 就是设计文档 C4 被破坏。它之所以能被测试目标直接链接，
// 靠的正是这一点 —— 见计划 Task 0.6 Step 1 与 CMakeLists 里的 tests 源文件列表。

namespace app {
namespace {

constexpr int kMinDimension = 16;
constexpr int kMaxDimension = 16384;
// 终审 Critical 1：--threads 的硬上限。0 仍表示"用满逻辑核"；超过上限的值会让
// std::thread 构造在 OS 拒绝创建线程时抛 system_error——而 ThreadPool 只构造了一半，
// 其 vector<thread> 成员析构时对仍是 joinable 的线程调用 ~thread ⇒ std::terminate，
// 用户拿不到诊断、也拿不到输出文件。256 约为本机 12 个逻辑核的 21 倍：spec §6 刻意
// 保留的超订（用来测屏障/调度成本）仍在射程内，但线程创建失败不再是一个可达输入。
constexpr int kMaxThreads = 256;

// 终审 Minor 4：--dense 的预算上限。夹具按预算反解 (stacks,slices) 后每层建一个
// UV 球网格，预算没有上界时一个 --dense 2000000000 会请求数十 GB 并死在未捕获的
// bad_alloc 上；与 --width/--height 的 kMaxDimension 同一族边界。验收预算只有
// 100000（spec §5.5），2000000 = 它的 20 倍，给"加壳数/调参"留足余量。
constexpr int kMaxDenseTriangles = 2000000;

bool parseSignedInt(const char* text, int& value) {
    const char* first = text;
    const char* last = text + std::string(text).size();
    int out = 0;
    const std::from_chars_result r = std::from_chars(first, last, out);
    if (r.ec != std::errc{} || r.ptr != last) return false;  // 尾部有多余字符也算错
    value = out;
    return true;
}

struct Parser {
    int argc;
    char** argv;
    std::string& err;

    // nextInt/nextString 是所有带值选项的入口：缺值、非数字、越界三类错误都带上 flag 名，
    // 因为"哪个 flag 写坏了"是用户唯一能立刻行动的信息。

    bool fail(const std::string& message) {
        if (err.empty()) err = message;
        return false;
    }

    // 两个入口都先 ++index 跳过 flag 本身，再取下一个参数当值。
    // （第一版忘了这一步，症状是 `--width 640` 报"需要一个整数，收到 '--width'"，
    //  而 `--obj foo.obj` 静默把 obj 设成了 "--obj" —— 后者更危险，因为它不报错。）
    bool nextFloat(const char* flag, float& dst) {
        ++index;
        if (index >= argc) return fail(std::string(flag) + " 缺少值");
        char* end = nullptr;
        const float v = std::strtof(argv[index], &end);
        if (end == argv[index] || *end != 0) {
            return fail(std::string(flag) + " 需要一个数，收到 '" + argv[index] + "'");
        }
        dst = v;
        return true;
    }

    bool nextInt(const char* flag, int& dst) {
        ++index;
        if (index >= argc) return fail(std::string(flag) + " 缺少值");
        int parsed = 0;
        if (!parseSignedInt(argv[index], parsed)) {
            return fail(std::string(flag) + " 需要一个整数，收到 '" + argv[index] + "'");
        }
        dst = parsed;
        return true;
    }

    bool nextString(const char* flag, std::string& dst) {
        ++index;
        if (index >= argc) return fail(std::string(flag) + " 缺少值");
        dst = argv[index];
        return true;
    }

    int index = 1;
};

}  // namespace

bool parseCmdline(int argc, char** argv, AppOptions& out, std::string& err) {
    err.clear();
    out = AppOptions{};
    Parser p{argc, argv, err};

    // R-P19（修复轮 1 评审；终审 Minor 5 改正理由）：--dense 夹具硬编码 phong + 三线性 +
    // lit rig + fit 相机 + 默认剔除。下面这批旗标若与 --dense 同给，多数会被夹具的固定状态
    // **无声吞掉**；--gradient 是例外——Task 1.4 之后夹具不再自铺背景，它会**真的生效**，
    // 但会重新引入全屏渐变税、破坏 fps 门的可比性（拒绝它对归因仍然正确，只是理由不再是
    // "被忽略"）。这里先只**登记"被显式给过"**（不看值是否等于默认，Review Focus 4 的
    // viewGiven 判例：`--shade phong`/`--yaw 0` 的意图同样被表达过），循环之后与
    // denseTriangles>0 一起判。
    static const char* kDenseOverriddenFlags[] = {
        "--shade", "--key-color", "--key-dir", "--key-intensity", "--point-color",
        "--point-pos", "--point-intensity", "--ambient", "--ambient-color", "--attenuate",
        "--attenuate-radius", "--backfaces", "--no-fit", "--gradient", "--yaw", "--pitch",
        "--distance",
    };
    std::vector<std::string> denseOverridden;

    for (p.index = 1; p.index < argc; ++p.index) {
        const char* arg = argv[p.index];
        const std::string a(arg);
        for (const char* f : kDenseOverriddenFlags) {
            // 补波去重：同一旗标给多次（`--yaw 0.2 --yaw 0.4`）只登记一次——报错文案
            // 是名字清单，重复列同一个名字不加信息，反而让人怀疑解析器出了故障。
            if (a == f &&
                std::find(denseOverridden.begin(), denseOverridden.end(), a) ==
                    denseOverridden.end()) {
                denseOverridden.push_back(a);
            }
        }

        if (a == "--help" || a == "-h") {
            out.help = true;
            continue;
        }
        if (a == "--offscreen") {
            out.offscreen = true;
            continue;
        }
        if (a == "--no-fit") {
            out.noFit = true;
            continue;
        }
        if (a == "--gradient") {
            out.gradient = true;
            continue;
        }
        // ---- M7.11.2 调试视图旗标（spec §4.2/§4.6）。布尔三兄弟同 --offscreen 的形状 ----
        if (a == "--wireframe") {
            out.wireframe = true;
            continue;
        }
        if (a == "--backfaces") {
            out.backfaces = true;
            continue;
        }
        if (a == "--timing") {
            out.timing = true;
            continue;
        }
        // --view 是"枚举旗标 + 校验 + 报错文案"，抄 --shade 的形状，但真源是 parseViewMode。
        // 非法值必须报错（不许像 parseShadeMode 那样静默回默认）：否则回归跑的是 COLOR 而
        // 记录写着 OVERDRW。错误串逐字列出可取值，测试断言它；缺值由 nextString 报错。
        if (a == "--view") {
            std::string v;
            if (!p.nextString("--view", v)) return false;
            app::ViewMode mode;
            if (!parseViewMode(v, mode)) {
                return p.fail("--view 只接受 color|depth|gray|normal|overdraw|tilebin，收到 '" + v + "'");
            }
            out.view = mode;
            out.viewGiven = true;
            continue;
        }

        if (a == "--obj") {
            if (!p.nextString("--obj", out.obj)) return false;
            continue;
        }
        if (a == "--golden-write") {
            if (!p.nextString("--golden-write", out.goldenWrite)) return false;
            out.offscreen = true;   // 写 golden 不需要窗口
            continue;
        }
        // M4 的参考图有自己的入口，理由见 cmdline.h 的字段注释（Ruling 38）。
        if (a == "--golden-write-textured") {
            if (!p.nextString("--golden-write-textured", out.goldenWriteTextured)) return false;
            out.offscreen = true;
            continue;
        }
        // M5.7 的 OBJ golden 入口（Ruling 38：独立 flag、不带默认场景）。
        // 与 --obj 的配对检查放在循环之后：这里只收值，整体形状最后判。
        if (a == "--golden-write-obj") {
            if (!p.nextString("--golden-write-obj", out.goldenWriteObj)) return false;
            out.offscreen = true;
            continue;
        }
        // M6.8 的 lit golden 入口（Ruling 38：独立 flag、不带默认场景）。
        if (a == "--golden-write-lit") {
            if (!p.nextString("--golden-write-lit", out.goldenWriteLit)) return false;
            out.offscreen = true;
            continue;
        }
        // M5 的 checker.tga 资产入口（Ruling 38：独立 flag、不带默认值）。
        // 它不渲染，所以**不**隐含 --offscreen —— main 里写完即返回。
        if (a == "--emit-checker-tga") {
            if (!p.nextString("--emit-checker-tga", out.emitCheckerTga)) return false;
            continue;
        }
        if (a == "--out") {
            if (!p.nextString("--out", out.out)) return false;
            continue;
        }
        if (a == "--backend") {
            std::string b;
            if (!p.nextString("--backend", b)) return false;
            if (b != "a" && b != "b" && b != "c") {
                return p.fail("--backend 只接受 a/b/c，收到 '" + b + "'");
            }
            out.backend = b;
            continue;
        }
        if (a == "--width" || a == "--height") {
            int v = 0;
            if (!p.nextInt(a.c_str(), v)) return false;
            if (v < kMinDimension || v > kMaxDimension) {
                return p.fail(std::string(a) + " 必须在 [" + std::to_string(kMinDimension) + ", " +
                              std::to_string(kMaxDimension) + "] 之间，收到 " + std::to_string(v));
            }
            if (a == "--width") out.width = v; else out.height = v;
            continue;
        }
        if (a == "--frames") {
            int v = 0;
            if (!p.nextInt("--frames", v)) return false;
            if (v < 1) return p.fail("--frames 必须 >= 1，收到 " + std::to_string(v));
            out.frames = v;
            continue;
        }
        if (a == "--yaw" || a == "--pitch" || a == "--distance") {
            float v = 0.0f;
            if (!p.nextFloat(a.c_str(), v)) return false;
            if (a == "--yaw") out.yaw = v;
            else if (a == "--pitch") out.pitch = v;
            else {
                if (!(v > 0.0f)) return p.fail("--distance 必须为正，收到 " + std::to_string(v));
                out.distance = v;
            }
            continue;
        }
        if (a == "--auto-close") {
            int v = 0;
            if (!p.nextInt("--auto-close", v)) return false;
            if (v < 1) return p.fail("--auto-close 必须 >= 1，收到 " + std::to_string(v));
            out.autoClose = v;
            continue;
        }
        if (a == "--threads") {
            int v = 0;
            if (!p.nextInt("--threads", v)) return false;
            if (v < 0) return p.fail("--threads 不能为负，收到 " + std::to_string(v));
            // 终审 Critical 1：上限必须有。0 = 自动（用满逻辑核）是唯一"不限量"的合法值；
            // 再宽的线程数**可能**让 ThreadPool 的 std::thread 构造失败——部分构造的池
            // 析构时对 joinable 线程 terminate（异常安全已在 ThreadPool 构造函数里补，
            // 但 CLI 这个主防线要让失败根本不可达）。
            if (v > kMaxThreads) {
                return p.fail("--threads 上限是 " + std::to_string(kMaxThreads) +
                              "（0 = 自动用满逻辑核）；超过它的值可能让 std::thread 创建失败并"
                              "终止进程，收到 " +
                              std::to_string(v));
            }
            out.threads = v;
            continue;
        }
        // M10：--ssaa 只接受 1/2/4；不接受"任意倍数"。1 = 关，默认。
        if (a == "--ssaa") {
            int v = 0;
            if (!p.nextInt("--ssaa", v)) return false;
            if (!sr::isSupportedSsaaFactor(v)) {
                return p.fail("--ssaa 只接受 1/2/4（1=关），收到 " + std::to_string(v));
            }
            out.ssaa = v;
            continue;
        }
        // M8.1：--dense 总三角形预算。负数在边界就拒（"负三角形"没有语义，且 makeDenseShells
        // 的 ≤0 分支会静默产空，报错比让它悄悄退化成"没场景"清楚）。0 合法 = 关。
        if (a == "--dense") {
            int v = 0;
            if (!p.nextInt("--dense", v)) return false;
            if (v < 0) return p.fail("--dense 不能为负，收到 " + std::to_string(v));
            // 终审 Minor 4：上限同 --width/--height 家族的边界。夹具按预算建网格，
            // 无界预算会死在未捕获的 bad_alloc 上；验收预算只有 100000。
            if (v > kMaxDenseTriangles) {
                return p.fail("--dense 上限是 " + std::to_string(kMaxDenseTriangles) +
                              " 个三角形（验收预算 100000）；没有上限的巨大预算会请求数十 GB "
                              "内存并以未捕获的分配失败终止进程，收到 " +
                              std::to_string(v));
            }
            out.denseTriangles = v;
            continue;
        }
        // M9：--flat 分层四边形夹具的总三角形预算。0 合法 = 关；上限与 --dense 同一族。
        if (a == "--flat") {
            int v = 0;
            if (!p.nextInt("--flat", v)) return false;
            if (v < 0) return p.fail("--flat 不能为负，收到 " + std::to_string(v));
            if (v > kMaxDenseTriangles) {
                return p.fail("--flat 上限是 " + std::to_string(kMaxDenseTriangles) +
                              " 个三角形（验收预算 50000）；没有上限的巨大预算会请求数十 GB "
                              "内存并以未捕获的分配失败终止进程，收到 " + std::to_string(v));
            }
            out.flatTriangles = v;
            continue;
        }
        if (a == "--bench") {
            int v = 0;
            if (!p.nextInt("--bench", v)) return false;
            if (v < 1) return p.fail("--bench 必须 >= 1，收到 " + std::to_string(v));
            out.bench = v;
            // D21（M6.7）：bench N 就是跑 N 帧。此前只设 bench/offscreen 不设 frames ⇒
            // --bench 60 实际只跑 1 帧，"我以为在测 60 帧"比没有测量更糟。
            out.frames = v;
            out.offscreen = true;   // bench 是离屏测量入口，不需要再写 --offscreen
            continue;
        }

        // ---- M6.6 光照 flag（G-M6.4）。值一律原始 sRGB 域，解码归 buildLightRig ----
        // 三元组复用 nextFloat 三次：缺第 2/3 个分量同样点名 flag（不静默补 0）。
        if (a == "--key-color" || a == "--point-color" || a == "--ambient-color" ||
            a == "--key-dir" || a == "--point-pos") {
            float* dst = a == "--key-color" ? out.keyColor
                       : a == "--point-color" ? out.pointColor
                       : a == "--ambient-color" ? out.ambientColor
                       : a == "--key-dir" ? out.keyDir
                       : out.pointPos;
            for (int c = 0; c < 3; ++c) {
                if (!p.nextFloat(a.c_str(), dst[c])) return false;
            }
            // R103（P103，R100 同形）：颜色三元组是 sRGB 域，分量必须在 [0,1]。
            // 此前越界/NaN 在解析时合法，buildLightRig 的 srgbToLinear 把它们**静默改写**
            //（夹取 + NaN→0）：--key-color 2 0 0 变成 1 0 0。命令行是明确表达的意图，
            // 不许被下游悄悄改掉 ⇒ 在边界拒绝，消息点名 flag 与允许范围。
            // `!(v >= 0 && v <= 1)` 对 NaN 天然为真（NaN 的任何比较都 false）。
            // --key-dir / --point-pos 是方向/坐标，不是颜色 ⇒ 不受这条约束。
            if (a == "--key-color" || a == "--point-color" || a == "--ambient-color") {
                for (int c = 0; c < 3; ++c) {
                    if (!(dst[c] >= 0.0f && dst[c] <= 1.0f)) {
                        return p.fail(std::string(a) + " 的分量必须在 [0, 1] 之间（sRGB），收到 " +
                                      std::to_string(dst[c]));
                    }
                }
            }
            // D10（终审修复波，R103 同族）：方向/坐标不受 [0,1] 约束，但必须**有限**。
            // strtof 接受 "nan"/"inf"；--point-pos nan 0 0 曾在解析时合法，衰减开时
            // att=NaN ⇒ shadeDiffuseOnly 里 0 * NaN = NaN ⇒ clamp01 映成 0 ⇒ 整个 lit
            // 模型全黑、无诊断（输出有定义，所以不是崩溃，是静默失败族）。在边界拒绝，
            // 消息与 R100 同形：点名 flag + 允许范围 + 收到的值。
            if (a == "--key-dir" || a == "--point-pos") {
                for (int c = 0; c < 3; ++c) {
                    if (!std::isfinite(dst[c])) {
                        return p.fail(std::string(a) + " 的分量必须是有限数（拒绝 NaN/inf），收到 " +
                                      std::to_string(dst[c]));
                    }
                }
            }
            if (a == "--point-pos") out.pointPosGiven = true;
            continue;
        }
        if (a == "--key-intensity" || a == "--point-intensity" || a == "--ambient") {
            float v = 0.0f;
            if (!p.nextFloat(a.c_str(), v)) return false;
            if (!(v >= 0.0f)) return p.fail(std::string(a) + " 不能为负，收到 " + std::to_string(v));
            // R100（P103）：两个可按键步进的强度在**解析时**拒绝 >3。运行时夹钳 [0,3]
            // 是按键步进的边界，不是静默改写命令行的理由（与 R99 同构：命令行是明确
            // 表达的意图）。--ambient 没有按键步进 ⇒ 不设这个上限。
            if ((a == "--key-intensity" || a == "--point-intensity") && v > 3.0f) {
                return p.fail(std::string(a) + " 必须在 [0, 3] 之间（按键步进的夹钳范围），收到 " +
                              std::to_string(v));
            }
            if (a == "--key-intensity") out.keyIntensity = v;
            else if (a == "--point-intensity") out.pointIntensity = v;
            else out.ambientIntensity = v;
            continue;
        }
        if (a == "--attenuate") {
            out.attenuate = true;   // 布尔开关，无值（D7）
            continue;
        }
        if (a == "--attenuate-radius") {
            float v = 0.0f;
            if (!p.nextFloat("--attenuate-radius", v)) return false;
            // P97：radius>0 是 shading.h 除法的前提，必须在边界拒绝，不许 0/负数到达逐像素代码。
            if (!(v > 0.0f)) return p.fail("--attenuate-radius 必须为正，收到 " + std::to_string(v));
            out.attenuateRadius = v;
            continue;
        }
        if (a == "--shade") {
            std::string s;
            if (!p.nextString("--shade", s)) return false;
            if (s != "unlit" && s != "gouraud" && s != "phong") {
                return p.fail("--shade 只接受 unlit|gouraud|phong，收到 '" + s + "'");
            }
            out.shade = s;
            continue;
        }

        if (!a.empty() && a[0] == '-') {
            return p.fail("未知选项 '" + a + "'（--help 看可用选项）");
        }
        return p.fail("多余参数 '" + a + "'（这个程序只接受选项，不接受位置参数）");
    }

    // 四个 golden 入口同时给 ⇒ 拒绝。放在循环**之后**而不是分支里，是因为这里要判的是
    // "多个都非空"这个整体形状：写在分支里就得依赖参数顺序（先看到谁就赢），
    // 而那正是我们要消灭的东西 —— 静默忽略第二个入口的症状是"我以为两张都刷新了"。
    // M6.8：lit 入口加入计数（Ruling 38 谱系，5 选 1 含下面的 emit-checker-tga）。
    const int goldenEntries = (!out.goldenWrite.empty() ? 1 : 0) +
                              (!out.goldenWriteTextured.empty() ? 1 : 0) +
                              (!out.goldenWriteObj.empty() ? 1 : 0) +
                              (!out.goldenWriteLit.empty() ? 1 : 0);
    if (goldenEntries > 1) {
        return p.fail("--golden-write / --golden-write-textured / --golden-write-obj / "
                      "--golden-write-lit 不能同时给（一次只刷一张图；都要就分多次跑）");
    }

    // OBJ golden 必须与 --obj 配对（M5.7）：缺 --obj ⇒ 明确报错，**没有默认场景**。
    // 同样放在循环之后，与参数顺序无关。
    if (!out.goldenWriteObj.empty() && out.obj.empty()) {
        return p.fail("--golden-write-obj 需要 --obj 指定要载入的模型（没有默认场景）");
    }

    // 资产入口与四个 golden 入口互斥，理由与上面那条相同：main 里 emit-checker-tga
    // 分支先返回，同时给 golden 入口会被静默忽略 ——"我以为参考图也刷新了"没有别的信号。
    if (!out.emitCheckerTga.empty() && goldenEntries > 0) {
        return p.fail("--emit-checker-tga 与 --golden-write/--golden-write-textured/"
                      "--golden-write-obj/--golden-write-lit 不能同时给"
                      "（一次只做一件事；都要就分多次跑）");
    }

    // M10：SSAA != 1 与 golden/资产入口互斥。golden 入口在 writeGolden 里显式固定 1×，
    // 直接调 renderGoldenScene*，不经过 renderFrame 的 resolve/HUD 阶段；SSAA 会被静默忽略
    //（与 --backend c 的 golden 禁令同因）。
    if (out.ssaa != 1 && (goldenEntries > 0 || !out.emitCheckerTga.empty())) {
        return p.fail("--ssaa 2/4 与 golden/资产入口不能同时给："
                      "golden 入口固定 1×、不走 renderFrame/resolve/HUD，SSAA 会被静默忽略；"
                      "要刷参考图请用 --ssaa 1（默认），要 SSAA 就别带 golden/资产入口");
    }

    // M7.11.2（Review Focus 1）：调试视图旗标与 golden/资产入口互斥。真实原因不是"参数冲突"
    // 这种含糊话——golden 路径走 renderGoldenScene*，根本不读 g_viewMode/g_wireframe/
    // g_showBackfaces/g_showTiming，这些旗标会被静默忽略；症状恰是"重新生成基准图之后一切正常"
    // （Ruling 38 同因）。所以必须报错、且文案点名"golden 路径不读这些开关"。用 viewGiven（非值）
    // 判存在，否则 `--view color` 会漏网。--timing 与 --bench 不在这里（口径不同、正交，见 spec §4.6）。
    const bool debugFlagGiven = out.viewGiven || out.wireframe || out.backfaces || out.timing;
    if (debugFlagGiven && (goldenEntries > 0 || !out.emitCheckerTga.empty())) {
        return p.fail("--view/--wireframe/--backfaces/--timing 与 golden/资产入口不能同时给："
                      "golden 路径走 renderGoldenScene*，不读这些调试开关 ⇒ 会被静默忽略"
                      "（要调视图就别写 --golden-write*/--emit-checker-tga；要刷基准图就别带调试旗标）");
    }

    // M8.1：--dense 与 --obj 互斥（两个模型来源）。main 的场景选择分支是
    // "denseTriangles>0 → 密集夹具，否则 → OBJ/立方体"，同时给只能有一个赢 —— 静默
    // 忽略另一个比报错危险（用户以为两个都在画）。文案点名是哪两个旗标（M7.11 先例）。
    if (out.denseTriangles > 0 && !out.obj.empty()) {
        return p.fail("--dense 与 --obj 不能同时给："
                      "--dense 画程序生成的同心壳夹具、--obj 画外部模型，"
                      "两个模型来源不能同时生效（要夹具就别带 --obj；要模型就别带 --dense）");
    }

    // M8.1：--dense 与 golden/资产入口互斥。golden 路径走 renderGoldenScene*（各有自己的
    // 场景函数），根本不读 denseTriangles，同时给会让 --dense 被静默忽略（Ruling 38 同因，
    // 症状同样是"重新生成基准图之后一切正常"）。放在 debugFlag 之后，让"两个 --dense 冲突"
    // 里 golden/obj 的报错先于视图冲突（--dense 常与 --view overdraw 同给，那是合法的，
    // 见上面的 debugFlag 只管 golden 不管 dense）。
    if (out.denseTriangles > 0 && (goldenEntries > 0 || !out.emitCheckerTga.empty())) {
        return p.fail("--dense 与 --golden-write*/--emit-checker-tga 不能同时给："
                      "golden 路径走 renderGoldenScene*，不读 --dense 夹具 ⇒ 会被静默忽略"
                      "（要跑密集夹具就别带 golden/资产入口；要刷基准图夹具就无效）");
    }

    // M9：C 的颜色契约是每通道 ≤1（不是逐字节锚），不能写 golden/资产入口——否则
    // "参考图"会变成"接近的图"，与 M8 的 Ruling 38 同因。放在 golden/资产互斥段之后，
    // 让"两个 golden 入口"等更具体的报错先出。
    if (out.backend == "c" && (goldenEntries > 0 || !out.emitCheckerTga.empty())) {
        return p.fail("--backend c 与 --golden-write*/--emit-checker-tga 不能同时给："
                      "C 的颜色契约是每通道 ≤1（覆盖/深度/计数严格相等，颜色不是逐字节锚），"
                      "写出的图不能当参考图；要 golden/资产入口请用 --backend a 或 b");
    }

    // R-P19（修复轮 1 评审；终审 Minor 5 改正理由）：--dense 与"会被夹具固定状态无声吞掉、
    // 或破坏性能归因"的旗标互斥。夹具钉死 phong + 三线性 + lit rig + fit 相机 + 默认剔除，
    // 所以 --shade、--no-fit、--backfaces、--yaw/pitch/distance、以及整批 --key/--point/
    // --ambient/--attenuate 光照旗标传进去都不生效；--gradient 则相反——Task 1.4（R-P24）
    // 之后夹具不再自铺背景，它会**真的生效**并重新引入全屏渐变税（每帧 width*height 次
    // 编码），让 fps 门不再可比。两类都必须拒：回归的人会以为在测 gouraud / 自定义光 /
    // 渐变下的并行性能，而实际跑的是夹具默认或另一套成本。判例同 Ruling 38 / M7.11
    // Review Focus 1：静默忽略/归因失真必须报错，文案点名是哪两个旗标冲突
    //（kDenseOverriddenFlags）。
    // 另一条路——让夹具真的接受姿态/光照旗标——故意不走（R-P19 裁定）：基准夹具的价值就是
    // 状态固定、两侧可比；要姿态可调应当显式设计，不是把旋钮接到一个会忽略它的路径上。
    if (out.denseTriangles > 0 && !denseOverridden.empty()) {
        std::string names;
        for (size_t i = 0; i < denseOverridden.size(); ++i) {
            if (i != 0) names += " / ";
            names += denseOverridden[i];
        }
        return p.fail("--dense 与 " + names + " 不能同时给："
                      "--dense 夹具硬编码 phong/三线性/lit rig/fit 相机/默认剔除，"
                      "上面这些旗标与夹具的固定状态冲突；--gradient 若在清单里还会真的生效，"
                      "重新引入全屏渐变税、破坏 fps 门的可比性，性能与画面归因会失真"
                      "（要跑夹具就别带这些旋钮；要用它们就别带 --dense）");
    }

    // R-P21a（M8.1 补波，评审）：--dense 下**只有 --view normal 是假的**，必须单独按**值**拒，
    // 而不是进上面那张按**名字**登记的表——kDenseOverriddenFlags 会连 color/depth/gray/overdraw/
    // tilebin 一起杀掉，而那五档经帧末 sink / overdraw 缓冲（renderFrame 在夹具分支之前就把
    // target.overdraw 按 plan.sink 接好，帧末 g_sink 同一路径 present）真实作用在夹具帧上，
    // 是夹具的正当用途（spec 明写"overdraw 是看不见的——这正是 OVERDRW 视图存在的理由"）。
    // normal 特殊在机制：NORMAL 是**FS 覆写**
    // （view_mode.cpp planView：Normal ⇒ {debugNormalFS, sink=Color}），而夹具硬编
    // blinnPhongPerPixelFS（dense_scene.cpp 的 st.fragmentShader）根本不走 app 的帧计划 ⇒
    // 画面仍是 lit 球、HUD 第二行却写 VIEW NORMAL——静默吞，同 R-P19 家族，按同形处理：
    // 报错、文案点名 --dense 与 --view normal。判"给了且为 Normal"：viewGiven 判存在
    // （Review Focus 4 判例），大小写由 parseViewMode 归一，--view NORMAL 同样被拒。
    if (out.denseTriangles > 0 && out.viewGiven && out.view == app::ViewMode::Normal) {
        return p.fail("--dense 与 --view normal 不能同时给："
                      "NORMAL 视图靠 FS 覆写实现，而 --dense 夹具硬编码 blinnPhongPerPixelFS、"
                      "不读视图计划 ⇒ 画面仍是 lit 球、标签却说 NORMAL（静默失效比报错危险）。"
                      "其余 color/depth/gray/overdraw/tilebin 走 sink/overdraw 缓冲真实生效，可与 --dense 组合"
                      "（要用 normal 就别带 --dense）");
    }

    // M9：--flat 的互斥族。flat 是屏幕空间、unlit、identity 变换的固定状态夹具；与 dense
    // 的规则同形：两个夹具来源不能同时生效；与 OBJ/golden/资产入口互斥；会被夹具硬编码状态
    // 吞掉的旗标（含 --shade/光照批/姿态/--gradient）与 --view normal 全部报错，点名冲突旗标。
    if (out.denseTriangles > 0 && out.flatTriangles > 0) {
        return p.fail("--dense 与 --flat 不能同时给：两个夹具来源不能同时生效"
                      "（dense 是 shading 主导、flat 是覆盖/插值主导；一次只跑一个）");
    }
    if (out.flatTriangles > 0 && !out.obj.empty()) {
        return p.fail("--flat 与 --obj 不能同时给：--flat 画屏幕空间分层四边形、"
                      "--obj 画外部模型，两个模型来源不能同时生效");
    }
    if (out.flatTriangles > 0 && (goldenEntries > 0 || !out.emitCheckerTga.empty())) {
        return p.fail("--flat 与 --golden-write*/--emit-checker-tga 不能同时给："
                      "golden 路径走 renderGoldenScene*，不读 --flat 夹具 ⇒ 会被静默忽略");
    }
    if (out.flatTriangles > 0 && !denseOverridden.empty()) {
        std::string names;
        for (size_t i = 0; i < denseOverridden.size(); ++i) {
            if (i != 0) names += " / ";
            names += denseOverridden[i];
        }
        return p.fail("--flat 与 " + names + " 不能同时给："
                      "--flat 夹具硬编码 unlit/identity/无光照/无贴图，上面这些旗标与夹具的"
                      "固定状态冲突（--gradient 还会重新引入全屏渐变税、破坏像素阶段归因）；"
                      "要跑夹具就别带这些旋钮，要用它们就别带 --flat");
    }
    if (out.flatTriangles > 0 && out.viewGiven && out.view == app::ViewMode::Normal) {
        return p.fail("--flat 与 --view normal 不能同时给："
                      "NORMAL 视图靠 FS 覆写实现，而 --flat 夹具走 baseColor 路径"
                      "（fragmentShader == nullptr）、不读视图计划 ⇒ 画面仍是平色 quad、"
                      "标签却说 NORMAL（静默失效比报错危险）；"
                      "color/depth/gray/overdraw/tilebin 走 sink/overdraw 缓冲真实生效");
    }

    // M10：SSAA 内部尺寸上限。运行期 X 键也走同一个 ssaaFits（SsaaTarget::setFactor），
    // 所以启动参数与换档不会出现"一个能过、一个能分配数十 GB"的双口径。
    if (!sr::ssaaFits(out.width, out.height, out.ssaa)) {
        return p.fail("--ssaa " + std::to_string(out.ssaa) + " 让内部尺寸变成 " +
                      std::to_string(out.width) + "x" + std::to_string(out.height) +
                      " 的 " + std::to_string(out.ssaa) + " 倍，超过内部上限 " +
                      std::to_string(sr::kMaxSsaaInternalDimension) + "；"
                      "请降低 --width/--height 或 --ssaa");
    }

    // 离屏模式没给 --out 时给一个默认名：这样 `--bench 60` 这类纯测量的调用
    // 不会因为没有输出文件而报错，也不会有人误以为"没写 --out 就会弹窗"。
    if (out.offscreen && out.out.empty()) out.out = "out.bmp";
    return true;
}

std::string usageString() {
    return "soft-raster — 纯 CPU 软件光栅化渲染器\n"
           "用法: soft-raster [选项]\n"
           "  --obj <path>       载入 OBJ 模型（默认用程序生成的模型）\n"
           "  --width <N>        窗口/离屏宽度，默认 1280\n"
           "  --height <N>       窗口/离屏高度，默认 720\n"
           "  --offscreen        不开窗口，渲染 --frames 帧后写出 --out\n"
           "  --frames <N>       离屏帧数，默认 1\n"
           "  --out <path.bmp>   离屏输出文件，默认 out.bmp\n"
           "  --bench <N>        离屏跑 N 帧并打印分阶段耗时（隐含 --offscreen）\n"
           "  --backend <a|b|c>  a=标量逐像素，b=tile+多线程（M8），c=tile+多线程+SIMD（M9）\n"
           "  --threads <N>      Backend B/C 的线程数，0=用满逻辑核，上限 256（超过它的值可能\n"
           "                     让 std::thread 创建失败并终止进程）\n"
           "  --ssaa <1|2|4>     SSAA 档位：1=关（默认），2/4=内部宽高放大 2/4 倍后线性 box resolve。\n"
           "                     内部尺寸每轴上限 16384；与 golden/资产入口互斥。窗口 X 键运行期循环\n"
           "  --dense <N>        M8 验收夹具：kDenseShells 层同心壳的**总**三角形预算（不是每层；\n"
           "                     0=关，默认；上限 2000000，验收预算 100000）。层数**不写死在本帮助\n"
           "                     里**——它是构建期可调旋钮，真源是 src/scene/dense_scene.h 的\n"
           "                     sr::kDenseShells（写死数字会让 usage 成为调参规程三处之外的第 4 个\n"
           "                     同步点，动旋钮后先变成假话；M8.1 补波改正）。\n"
           "                     预算经整数反解成 (stacks,slices)，实际提交数不保证等于 N——离屏以\n"
           "                     [dense] 行打印**实测**提交数/帧（偏差是预算的锯齿函数，spec R-P15）。\n"
           "                     与 --obj、golden/资产入口、--view normal、以及会被夹具硬编码状态\n"
           "                     吞掉的旗标（--shade/光照批/--yaw/--pitch/--distance/--no-fit/\n"
           "                     --backfaces）互斥并报错（R-P19/R-P21a：夹具硬编码 phong+三线性+\n"
           "                     lit rig+fit 相机+默认剔除；--gradient 虽会真的生效，但重新引入全屏\n"
           "                     渐变税、破坏 fps 门可比性，同样互斥；normal 靠 FS 覆写实现、夹具\n"
           "                     不读视图计划，给了也是假的）；\n"
           "                     与 --backend/--threads/--view（normal 除外）/--wireframe/--timing/\n"
           "                     --offscreen/--frames/--width/--height/--out 可组合\n"
           "                     （fps 对照与 OVERDRW 视图就是它的用途）\n"
           "  --flat <N>         M9 像素/覆盖主导夹具：kFlatLayers 层屏幕空间四边形，N=总三角形预算；\n"
           "                     0=关，默认；上限 2000000，验收预算 50000。unlit/identity/无贴图；\n"
           "                     与 --dense/--obj/golden/资产入口/--view normal/夹具吞掉的旗标互斥，\n"
           "                     与 --backend/--threads/--view（normal 除外）/--wireframe/--timing 可组合\n"
           "  --gradient         背景用全屏渐变（默认纯色；渐变每帧要吃 width*height 次编码）"
           "\n"
           "  --no-fit           载入模型后不自动调整相机\n"
           "  --yaw <rad>        轨道相机初始偏航（离屏渲染要确定性，所以必须能从命令行给）\n"
           "  --pitch <rad>      轨道相机初始俯仰\n"
           "  --distance <N>     轨道相机初始距离，必须为正\n"
           "  --auto-close <N>   窗口模式渲染 N 帧后自动关闭（冒烟测试用，不改渲染内容）\n"
           "  --golden-write <path.bmp>\n"
           "                     渲染 M3 golden 场景（顶点色立方体）并写出，隐含 --offscreen\n"
           "  --golden-write-textured <path.bmp>\n"
           "                     渲染 M4 golden 场景（贴图立方体 + 三线性）并写出。\n"
           "                     与上面那个是**两个入口**而不是一个带默认值的场景选择：\n"
           "                     后者会把 M4 的图画进 M3 的路径，而症状是\"重新生成后一切正常\"\n"
           "  --golden-write-obj <path.bmp>\n"
           "                     载入 --obj 指定的模型，按 M4 golden 的固定姿态渲染并写出\n"
           "                     （M5.7 锚 3 的人眼查看入口；比对在测试里进程内做，不新增\n"
           "                     参考图）。必须与 --obj 同时给，缺 --obj 报错而不是默认场景\n"
           "  --golden-write-lit <path.bmp>\n"
           "                     渲染 M6 lit golden 场景（无贴图球 + Blinn-Phong 逐像素）并写出，\n"
           "                     隐含 --offscreen。与其余 golden/emit 入口互斥（Ruling 38）\n"
           "  --emit-checker-tga <path.tga>\n"
           "                     把程序生成的 checker（makeCheckerImage，128x128）写成\n"
           "                     未压缩 32bpp TGA（bottom-up）。不渲染；assets/tga/checker.tga\n"
           "                     的 provenance 入口（M5 锚 2）\n"
           "  --shade <mode>     着色模式 unlit|gouraud|phong，默认 phong（3 键运行时循环）\n"
           "  --key-color <r g b>      方向光颜色（sRGB 0..1），默认 1 1 1\n"
           "  --key-dir <x y z>        方向光\"照向\"的方向（世界空间，自动归一化）\n"
           "  --key-intensity <f>      方向光强度（线性乘子），默认 0.35，范围 [0,3]（-/= 键 ±0.1）\n"
           "  --point-color <r g b>    点光颜色（sRGB 0..1），默认 1 1 1\n"
           "  --point-pos <x y z>      点光世界坐标；不给则跟随相机 eye（[/] 键调强度）\n"
           "  --point-intensity <f>    点光强度（线性乘子），默认 0.4，范围 [0,3]（[/] 键 ±0.1）\n"
           "  --ambient <f>            环境光强度（线性乘子），默认 1.0\n"
           "  --ambient-color <r g b>  环境光颜色（sRGB 0..1），默认 1 1 1\n"
           "  --attenuate              打开点光距离衰减（A 键切换；默认关）\n"
           "  --attenuate-radius <f>   衰减半径（必须为正）；默认 = 场景半径 ×3\n"
           "  --view <mode>      调试视图 color|depth|gray|normal|overdraw|tilebin（大小写不敏感），默认 "
           "color；非法值报错（不静默回退）。与 golden/资产入口互斥\n"
           "  --wireframe        打开描边线框初值（运行期 W 键仍可切换）。与 golden/资产入口互斥\n"
           "  --backfaces        显示背面初值（运行期 B 键仍可切换）；仅对程序立方体有效，带 "
           "--obj 时无画面变化（设计 §8 Q2）。与 golden/资产入口互斥\n"
           "  --timing           显示计时：离屏只打印 [timing] 汇总行、不画进像素；窗口画 HUD 第 "
           "4 行。与 --bench 可共存。与 golden/资产入口互斥\n"
           "                     计时口径：HUD 第 4 行的 T 段 = drawRange 时间（四段划分）\n"
           "                     第一行的 N MS = 整帧时间（含 clear/HUD/sink）\n"
           "                     --bench 的 total = drawRange，与上面 T 段同口径\n"
           "  --help, -h         显示本帮助\n";
}

}  // namespace app
