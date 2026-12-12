#include "app/cmdline.h"

#include <cstddef>
#include <string>
#include <vector>

#include "harness.h"

namespace {

// argv 的形状要真实：app/cmdline.cpp 被测试目标链接，靠的就是它不碰任何 Win32 头（C4）。
struct Args {
    std::vector<std::string> store;
    std::vector<const char*> ptrs;
    explicit Args(std::vector<std::string> in) : store(std::move(in)) {
        store.insert(store.begin(), "soft-raster");
        ptrs.reserve(store.size());
        for (const auto& s : store) ptrs.push_back(s.c_str());
    }
    int argc() const { return static_cast<int>(ptrs.size()); }
    // const 限定在这里是安全的：ptrs 里的每个元素都指向 store 中稳定的 std::string，
    // const_cast 只是为了拿到 argv 的形状（char**），被调方不会写入。
    char** argv() const { return const_cast<char**>(ptrs.data()); }
};

app::AppOptions parse(const Args& in, bool& ok, std::string& err) {
    app::AppOptions opts;
    ok = app::parseCmdline(in.argc(), const_cast<char**>(in.argv()), opts, err);
    return opts;
}

}  // namespace

SR_TEST(cmdline_defaults_match_the_specification) {
    Args a{{}};
    bool ok = false;
    std::string err;
    const auto o = parse(a, ok, err);
    SR_ASSERT(ok);
    SR_ASSERT(err.empty());
    SR_ASSERT_EQ(o.width, 1280);      // 设计文档 §10.6：默认 1280x720
    SR_ASSERT_EQ(o.height, 720);
    SR_ASSERT_FALSE(o.offscreen);
    SR_ASSERT_EQ(o.frames, 1);
    SR_ASSERT(o.backend == "a");
    SR_ASSERT_EQ(o.threads, 0);        // 0 = "用满逻辑核"，由 Backend B 自己解释
    SR_ASSERT_FALSE(o.noFit);
    SR_ASSERT(o.obj.empty());
    SR_ASSERT(o.out.empty());
}

SR_TEST(cmdline_applies_overrides) {
    Args a{{"--width", "640", "--height", "360", "--backend", "b", "--threads", "4"}};
    bool ok = false;
    std::string err;
    const auto o = parse(a, ok, err);
    SR_ASSERT(ok);
    SR_ASSERT_EQ(o.width, 640);
    SR_ASSERT_EQ(o.height, 360);
    SR_ASSERT(o.backend == "b");
    SR_ASSERT_EQ(o.threads, 4);
}

SR_TEST(cmdline_offscreen_mode) {
    Args a{{"--offscreen", "--frames", "3", "--out", "shot.bmp"}};
    bool ok = false;
    std::string err;
    const auto o = parse(a, ok, err);
    SR_ASSERT(ok);
    SR_ASSERT(o.offscreen);
    SR_ASSERT_EQ(o.frames, 3);
    SR_ASSERT(o.out == "shot.bmp");
}

SR_TEST(cmdline_accepts_obj_and_no_fit) {
    Args a{{"--obj", "assets/sphere.obj", "--no-fit"}};
    bool ok = false;
    std::string err;
    const auto o = parse(a, ok, err);
    SR_ASSERT(ok);
    SR_ASSERT(o.obj == "assets/sphere.obj");
    SR_ASSERT(o.noFit);
}

SR_TEST(cmdline_object_path_with_spaces_is_kept_whole) {
    // Windows 用户会把模型放在 "C:\Users\...\My Models\thing.obj"。
    // argv 已经由 shell 拆好，这里要确认我们没有二次切分这个值。
    Args a{{"--obj", "C:\\Models\\My Thing\\thing.obj"}};
    bool ok = false;
    std::string err;
    const auto o = parse(a, ok, err);
    SR_ASSERT(ok);
    SR_ASSERT(o.obj == "C:\\Models\\My Thing\\thing.obj");
}

SR_TEST(cmdline_rejects_unknown_flag_and_names_it) {
    Args a{{"--wobble"}};
    bool ok = false;
    std::string err;
    parse(a, ok, err);
    SR_ASSERT_FALSE(ok);
    SR_ASSERT(err.find("--wobble") != std::string::npos);
}

SR_TEST(cmdline_rejects_missing_value) {
    Args a{{"--width"}};
    bool ok = false;
    std::string err;
    parse(a, ok, err);
    SR_ASSERT_FALSE(ok);
    SR_ASSERT(err.find("--width") != std::string::npos);
}

SR_TEST(cmdline_rejects_non_numeric_and_out_of_range_values) {
    bool ok = false;
    std::string err;
    {
        Args a{{"--width", "big"}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--width") != std::string::npos);
    }
    {
        Args a{{"--width", "0"}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
    }
    {
        Args a{{"--width", "-4"}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
    }
    {
        // 上限是防止"手滑打了 8 个 0"就把 8GB 内存分配下去：宁可报错。
        Args a{{"--width", "100000"}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("100000") != std::string::npos);
    }
}

SR_TEST(cmdline_rejects_negative_threads_and_bad_backend) {
    bool ok = false;
    std::string err;
    {
        Args a{{"--threads", "-1"}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
    }
    {
        Args a{{"--backend", "d"}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("backend") != std::string::npos);
    }
}

SR_TEST(cmdline_rejects_threads_above_the_cap) {
    // 终审 Critical 1：--threads 有硬上限 256。没有它时 `--backend b --threads 100000`
    // 会在第一次 B draw 时让 std::thread 构造失败 → 部分构造的池析构 → ~thread →
    // std::terminate（无诊断、无输出文件）。0 = 自动用满逻辑核仍合法（spec §6 的
    // 故意超订）；上限值本身必须被接受，否则"可以超订"就被过度收紧了。
    bool ok = false;
    std::string err;
    {
        Args a{{"--threads", "257"}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--threads") != std::string::npos);
        SR_ASSERT(err.find("256") != std::string::npos);   // 点名上限
    }
    {
        Args a{{"--threads", "100000"}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--threads") != std::string::npos);
    }
    {
        Args a{{"--threads", "256"}};
        const auto o = parse(a, ok, err);
        SR_ASSERT(ok);
        SR_ASSERT(err.empty());
        SR_ASSERT_EQ(o.threads, 256);
    }
    {
        Args a{{"--threads", "0"}};
        const auto o = parse(a, ok, err);
        SR_ASSERT(ok);
        SR_ASSERT_EQ(o.threads, 0);   // 0 = auto，不是"越界"
    }
}

SR_TEST(cmdline_bench_requires_frames_at_least_one) {
    bool ok = false;
    std::string err;
    {
        Args a{{"--bench", "30"}};
        const auto o = parse(a, ok, err);
        SR_ASSERT(ok);
        SR_ASSERT_EQ(o.bench, 30);
        SR_ASSERT(o.offscreen);   // bench 是离屏测量入口，隐含 offscreen
    }
    {
        Args a{{"--bench", "0"}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
    }
}

SR_TEST(cmdline_help_is_not_an_error) {
    Args a{{"--help"}};
    bool ok = false;
    std::string err;
    const auto o = parse(a, ok, err);
    SR_ASSERT(ok);
    SR_ASSERT(o.help);
    SR_ASSERT_FALSE(app::usageString().empty());   // 报错时要把用法打出来，所以它必须非空
}

SR_TEST(cmdline_later_flags_win_so_a_typo_order_does_not_silently_take_the_default) {
    Args a{{"--width", "300", "--width", "400"}};
    bool ok = false;
    std::string err;
    const auto o = parse(a, ok, err);
    SR_ASSERT(ok);
    SR_ASSERT_EQ(o.width, 400);
}

SR_TEST(cmdline_auto_close_is_separate_from_offscreen_frames) {
    // 两个数字很容易混：--frames 说的是"离屏渲染多少帧"，--auto-close 说的是
    // "窗口开多久"。混用的话，冒烟测试就没法在不改变输出内容的前提下让窗口自己关掉。
    Args a{{"--auto-close", "5"}};
    bool ok = false;
    std::string err;
    const auto o = parse(a, ok, err);
    SR_ASSERT(ok);
    SR_ASSERT_EQ(o.autoClose, 5);
    SR_ASSERT_EQ(o.frames, 1);          // 没有被顺手改掉
    SR_ASSERT_FALSE(o.offscreen);       // 窗口模式依然开着
}

SR_TEST(cmdline_rejects_auto_close_below_one) {
    Args a{{"--auto-close", "0"}};
    bool ok = false;
    std::string err;
    parse(a, ok, err);
    SR_ASSERT_FALSE(ok);
    SR_ASSERT(err.find("--auto-close") != std::string::npos);
}

SR_TEST(cmdline_golden_write_textured_is_a_separate_entry) {
    // 两个 golden 入口必须**互不越界**：写 M4 的参考图不能顺手把 M3 的路径也填上。
    // 若哪天有人合并它们，这条会红 —— 而合并的真实代价是"重新生成基准图后一切正常"，
    // 那种故障没有别的信号。
    Args a{{"--golden-write-textured", "assets/golden/m4_textured_cube.bmp"}};
    bool ok = false;
    std::string err;
    const auto o = parse(a, ok, err);
    SR_ASSERT(ok);
    SR_ASSERT(err.empty());
    SR_ASSERT(o.goldenWriteTextured == "assets/golden/m4_textured_cube.bmp");
    SR_ASSERT(o.goldenWrite.empty());   // 没有被顺手填上
    SR_ASSERT(o.offscreen);             // 写 golden 不需要窗口（与 --golden-write 一致）
    SR_ASSERT_EQ(o.frames, 1);          // 也没有顺手改掉帧数
}

SR_TEST(cmdline_allows_backend_b_with_golden_write) {
    // 终审 Important 2：spec §5.3 的验收命令就是 `--backend b --golden-write-textured`。
    // 解析器不许把两者当互斥拒掉，且 backend/threads 必须原样保留 —— main 靠这两个
    // 字段把 golden 写盘路径真的接到 B（否则命令解析通过、写出的却是 A 的图，验收空转）。
    Args a{{"--backend", "b", "--threads", "4", "--golden-write-textured",
            "sr_tmp_bmp/m4_b.bmp"}};
    bool ok = false;
    std::string err;
    const auto o = parse(a, ok, err);
    SR_ASSERT(ok);
    SR_ASSERT(err.empty());
    SR_ASSERT(o.backend == "b");
    SR_ASSERT_EQ(o.threads, 4);
    SR_ASSERT(o.goldenWriteTextured == "sr_tmp_bmp/m4_b.bmp");
    SR_ASSERT(o.offscreen);   // golden 入口仍隐含离屏
}

SR_TEST(cmdline_parses_backend_c_and_rejects_it_with_golden_entries) {
    // M9：C 是 opt-in 的 SIMD 后端；颜色契约是每通道 ≤1，不能写 golden/资产入口。
    {
        Args a{{"--backend", "c", "--threads", "4", "--dense", "4000"}};
        bool ok = false; std::string err;
        const auto o = parse(a, ok, err);
        SR_ASSERT(ok); SR_ASSERT(err.empty());
        SR_ASSERT(o.backend == "c");
        SR_ASSERT_EQ(o.threads, 4);
        SR_ASSERT_EQ(o.denseTriangles, 4000);
    }
    for (const char* entry : {"--golden-write", "--golden-write-textured", "--golden-write-lit"}) {
        Args a{{"--backend", "c", entry, "x.bmp"}};
        bool ok = false; std::string err;
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--backend c") != std::string::npos);
    }
    {
        // --golden-write-obj 的入口还要求 --obj；给一个合法占位，确保命中的是 C+golden 守卫。
        Args a{{"--backend", "c", "--golden-write-obj", "x.bmp", "--obj", "assets/obj/cube.obj"}};
        bool ok = false; std::string err;
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--backend c") != std::string::npos);
    }
    {
        Args a{{"--backend", "c", "--emit-checker-tga", "x.tga"}};
        bool ok = false; std::string err;
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--backend c") != std::string::npos);
    }
}

SR_TEST(cmdline_rejects_two_golden_entries_together) {
    // 同时给两个入口时，"先检查谁"决定写哪张图 —— 于是第二个被**静默忽略**：
    // 用户以为两张都刷新了，实际只有一张变了。这与 Ruling 38 守的是同一个坑
    // （golden 相关的故障都不该有"看起来一切正常"这条路径），所以宁可拒绝。
    Args a{{"--golden-write", "a.bmp", "--golden-write-textured", "b.bmp"}};
    bool ok = false;
    std::string err;
    parse(a, ok, err);
    SR_ASSERT_FALSE(ok);
    if (err.find("golden") == std::string::npos) std::printf("[cmdline] 错误消息是：%s\n", err.c_str());
    SR_ASSERT(err.find("golden") != std::string::npos);
    // 顺序反过来也必须拒绝（否则"先写谁"又变成参数顺序的事）
    Args b{{"--golden-write-textured", "b.bmp", "--golden-write", "a.bmp"}};
    parse(b, ok, err);
    SR_ASSERT_FALSE(ok);
    SR_ASSERT(err.find("golden") != std::string::npos);
}

SR_TEST(cmdline_rejects_golden_write_textured_without_a_path) {
    Args a{{"--golden-write-textured"}};
    bool ok = false;
    std::string err;
    parse(a, ok, err);
    SR_ASSERT_FALSE(ok);
    SR_ASSERT(err.find("--golden-write-textured") != std::string::npos);
}

SR_TEST(cmdline_emit_checker_tga_is_a_separate_entry) {
    // Ruling 38 的第三个实例：资产生成入口不带默认值、不越界填别的字段。
    // 它不渲染（只写 makeCheckerImage 的字节），所以也不该顺手打开 offscreen。
    Args a{{"--emit-checker-tga", "assets/tga/checker.tga"}};
    bool ok = false;
    std::string err;
    const auto o = parse(a, ok, err);
    SR_ASSERT(ok);
    SR_ASSERT(err.empty());
    SR_ASSERT(o.emitCheckerTga == "assets/tga/checker.tga");
    SR_ASSERT(o.goldenWrite.empty());           // 没有被顺手填上
    SR_ASSERT(o.goldenWriteTextured.empty());
    SR_ASSERT(o.obj.empty());
    SR_ASSERT_FALSE(o.offscreen);               // 不渲染，无需离屏
}

SR_TEST(cmdline_emit_checker_tga_requires_a_value) {
    Args a{{"--emit-checker-tga"}};
    bool ok = false;
    std::string err;
    parse(a, ok, err);
    SR_ASSERT_FALSE(ok);
    SR_ASSERT(err.find("--emit-checker-tga") != std::string::npos);
    SR_ASSERT(err.find("缺少值") != std::string::npos);
}

SR_TEST(cmdline_rejects_emit_checker_tga_together_with_golden_entries) {
    // 与 cmdline_rejects_two_golden_entries_together 同一条理由：main 里
    // emit-checker-tga 分支先返回，同时给 golden 入口会被**静默忽略** ——
    // "我以为参考图也刷新了"正是 Ruling 38 要消灭的那类假通过。
    Args a{{"--emit-checker-tga", "a.tga", "--golden-write-textured", "b.bmp"}};
    bool ok = false;
    std::string err;
    parse(a, ok, err);
    SR_ASSERT_FALSE(ok);
    SR_ASSERT(err.find("emit-checker-tga") != std::string::npos);
    Args b{{"--golden-write", "a.bmp", "--emit-checker-tga", "b.tga"}};
    parse(b, ok, err);
    SR_ASSERT_FALSE(ok);
    SR_ASSERT(err.find("emit-checker-tga") != std::string::npos);
}

SR_TEST(cmdline_golden_write_obj_pairs_with_obj) {
    // Ruling 38 的第四个实例：OBJ golden 有自己的显式入口，不带默认场景。
    // 它需要 --obj 说明载入哪个模型；两个 flag 的顺序不该影响结果（检查在循环之后）。
    Args a{{"--obj", "assets/obj/cube.obj", "--golden-write-obj", "build/m5.bmp"}};
    bool ok = false;
    std::string err;
    const auto o = parse(a, ok, err);
    SR_ASSERT(ok);
    SR_ASSERT(err.empty());
    SR_ASSERT(o.goldenWriteObj == "build/m5.bmp");
    SR_ASSERT(o.obj == "assets/obj/cube.obj");
    SR_ASSERT(o.goldenWrite.empty());           // 没有被顺手填上
    SR_ASSERT(o.goldenWriteTextured.empty());
    SR_ASSERT(o.emitCheckerTga.empty());
    SR_ASSERT(o.offscreen);                     // 写 golden 不需要窗口
    Args b{{"--golden-write-obj", "build/m5.bmp", "--obj", "assets/obj/cube.obj"}};
    const auto o2 = parse(b, ok, err);
    SR_ASSERT(ok);
    SR_ASSERT(o2.goldenWriteObj == "build/m5.bmp");
    SR_ASSERT(o2.obj == "assets/obj/cube.obj");
}

SR_TEST(cmdline_golden_write_obj_without_obj_is_an_error_not_a_default_scene) {
    // 缺 --obj ⇒ 明确报错。给一个"默认场景"意味着忘了指定模型时画出来的东西
    // 看起来一切正常 —— 与 Ruling 38 要消灭的假通过同族。
    Args a{{"--golden-write-obj", "build/m5.bmp"}};
    bool ok = false;
    std::string err;
    parse(a, ok, err);
    SR_ASSERT_FALSE(ok);
    if (err.find("--obj") == std::string::npos) std::printf("[cmdline] 错误消息是：%s\n", err.c_str());
    SR_ASSERT(err.find("--obj") != std::string::npos);
    SR_ASSERT(err.find("--golden-write-obj") != std::string::npos);
}

SR_TEST(cmdline_golden_write_obj_requires_a_value) {
    Args a{{"--obj", "x.obj", "--golden-write-obj"}};
    bool ok = false;
    std::string err;
    parse(a, ok, err);
    SR_ASSERT_FALSE(ok);
    SR_ASSERT(err.find("--golden-write-obj") != std::string::npos);
    SR_ASSERT(err.find("缺少值") != std::string::npos);
}

SR_TEST(cmdline_rejects_golden_write_obj_together_with_other_golden_entries) {
    // 与 cmdline_rejects_two_golden_entries_together 同一条理由：main 里先匹配的分支
    // 先返回，同时给两个入口会被静默忽略 —— "我以为两张都刷新了"没有别的信号。
    Args a{{"--obj", "x.obj", "--golden-write-obj", "a.bmp", "--golden-write", "b.bmp"}};
    bool ok = false;
    std::string err;
    parse(a, ok, err);
    SR_ASSERT_FALSE(ok);
    SR_ASSERT(err.find("golden") != std::string::npos);
    Args b{{"--obj", "x.obj", "--golden-write-textured", "b.bmp", "--golden-write-obj", "a.bmp"}};
    parse(b, ok, err);
    SR_ASSERT_FALSE(ok);
    SR_ASSERT(err.find("golden") != std::string::npos);
}

SR_TEST(cmdline_rejects_emit_checker_tga_together_with_golden_write_obj) {
    Args a{{"--obj", "x.obj", "--emit-checker-tga", "a.tga", "--golden-write-obj", "b.bmp"}};
    bool ok = false;
    std::string err;
    parse(a, ok, err);
    SR_ASSERT_FALSE(ok);
    SR_ASSERT(err.find("emit-checker-tga") != std::string::npos);
}

// ---- M6.8：lit golden 入口（Ruling 38 的第五个实例）--------------------------

SR_TEST(cmdline_golden_write_lit_is_a_separate_entry) {
    // lit golden 有自己的显式入口，不带默认场景选择（Ruling 38）：与另外四个
    // golden/emit 入口互不越界。合并入口的真实代价是"重新生成基准图后一切正常"。
    Args a{{"--golden-write-lit", "assets/golden/m6_lit_sphere.bmp"}};
    bool ok = false;
    std::string err;
    const auto o = parse(a, ok, err);
    SR_ASSERT(ok);
    SR_ASSERT(err.empty());
    SR_ASSERT(o.goldenWriteLit == "assets/golden/m6_lit_sphere.bmp");
    SR_ASSERT(o.goldenWrite.empty());           // 没有被顺手填上
    SR_ASSERT(o.goldenWriteTextured.empty());
    SR_ASSERT(o.goldenWriteObj.empty());
    SR_ASSERT(o.emitCheckerTga.empty());
    SR_ASSERT(o.offscreen);                     // 写 golden 不需要窗口
    SR_ASSERT_EQ(o.frames, 1);
}

SR_TEST(cmdline_golden_write_lit_requires_a_value) {
    Args a{{"--golden-write-lit"}};
    bool ok = false;
    std::string err;
    parse(a, ok, err);
    SR_ASSERT_FALSE(ok);
    SR_ASSERT(err.find("--golden-write-lit") != std::string::npos);
    SR_ASSERT(err.find("缺少值") != std::string::npos);
}

SR_TEST(cmdline_rejects_golden_write_lit_together_with_every_other_entry) {
    // 5 选 1（M5.3/M5.7 的既有写法扩成五个）：lit 与另外四个入口两两同给都必须拒绝，
    // 两个顺序都拒绝（否则"先写谁"又变成参数顺序的事）。main 里先匹配的分支先返回，
    // 同时给两个入口会被静默忽略 —— "我以为两张都刷新了"没有别的信号。
    bool ok = false;
    std::string err;
    const char* others[] = {"--golden-write", "--golden-write-textured", "--golden-write-obj",
                            "--emit-checker-tga"};
    for (const char* other : others) {
        Args a{{"--golden-write-lit", "a.bmp", other, "b.bmp"}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("golden") != std::string::npos ||
                  err.find("emit-checker-tga") != std::string::npos);
        Args b{{other, "b.bmp", "--golden-write-lit", "a.bmp"}};
        parse(b, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("golden") != std::string::npos ||
                  err.find("emit-checker-tga") != std::string::npos);
    }
}

// ---- M6.6：光照 flag（G-M6.4 / D24 命令行清单）------------------------------

SR_TEST(cmdline_accepts_the_light_flags) {
    // 设计 §9 的清单：--key-color --key-dir --key-intensity --point-color --point-pos
    // --point-intensity --ambient --ambient-color --attenuate --attenuate-radius --shade
    // （10 个光 flag + --shade = 11）。每个 flag 一条断言；值一律**原始 sRGB 域**存进
    // AppOptions（解码归 buildLightRig，这里不许提前解）。
    Args a{{"--key-color", "0.2", "0.4", "0.6",
            "--key-dir", "0", "0", "-1",
            "--key-intensity", "0.7",
            "--point-color", "0.1", "0.3", "0.5",
            "--point-pos", "1", "2", "3",
            "--point-intensity", "0.9",
            "--ambient", "0.5",
            "--ambient-color", "0.8", "0.6", "0.4",
            "--attenuate",
            "--attenuate-radius", "5",
            "--shade", "gouraud"}};
    bool ok = false;
    std::string err;
    const auto o = parse(a, ok, err);
    SR_ASSERT(ok);
    SR_ASSERT(err.empty());
    SR_ASSERT_NEAR(o.keyColor[0], 0.2f, 1e-6f);
    SR_ASSERT_NEAR(o.keyColor[1], 0.4f, 1e-6f);
    SR_ASSERT_NEAR(o.keyColor[2], 0.6f, 1e-6f);
    SR_ASSERT_NEAR(o.keyDir[0], 0.0f, 1e-6f);
    SR_ASSERT_NEAR(o.keyDir[2], -1.0f, 1e-6f);
    SR_ASSERT_NEAR(o.keyIntensity, 0.7f, 1e-6f);
    SR_ASSERT_NEAR(o.pointColor[0], 0.1f, 1e-6f);
    SR_ASSERT_NEAR(o.pointColor[1], 0.3f, 1e-6f);
    SR_ASSERT_NEAR(o.pointColor[2], 0.5f, 1e-6f);
    SR_ASSERT_NEAR(o.pointPos[0], 1.0f, 1e-6f);
    SR_ASSERT_NEAR(o.pointPos[1], 2.0f, 1e-6f);
    SR_ASSERT_NEAR(o.pointPos[2], 3.0f, 1e-6f);
    SR_ASSERT(o.pointPosGiven);
    SR_ASSERT_NEAR(o.pointIntensity, 0.9f, 1e-6f);
    SR_ASSERT_NEAR(o.ambientIntensity, 0.5f, 1e-6f);
    SR_ASSERT_NEAR(o.ambientColor[0], 0.8f, 1e-6f);
    SR_ASSERT_NEAR(o.ambientColor[1], 0.6f, 1e-6f);
    SR_ASSERT_NEAR(o.ambientColor[2], 0.4f, 1e-6f);
    SR_ASSERT(o.attenuate);
    SR_ASSERT_NEAR(o.attenuateRadius, 5.0f, 1e-6f);
    SR_ASSERT(o.shade == "gouraud");

    // 缺值报错必须带 flag 名（用户唯一能立刻行动的信息）。逐个 valued flag 验。
    const char* valued[] = {"--key-color", "--key-dir", "--key-intensity", "--point-color",
                            "--point-pos", "--point-intensity", "--ambient", "--ambient-color",
                            "--attenuate-radius", "--shade"};
    for (const char* f : valued) {
        Args m{{f}};
        parse(m, ok, err);
        SR_ASSERT_FALSE(ok);
        if (err.find(f) == std::string::npos)
            std::printf("[cmdline] %s 缺值错误是：%s\n", f, err.c_str());
        SR_ASSERT(err.find(f) != std::string::npos);
    }
    // 三元组只给一个分量 ⇒ 第二个分量缺值，同样点名 flag（不是静默补 0）。
    Args partial{{"--key-color", "0.5"}};
    parse(partial, ok, err);
    SR_ASSERT_FALSE(ok);
    SR_ASSERT(err.find("--key-color") != std::string::npos);
}

SR_TEST(cmdline_shade_mode_parses_and_rejects_typo) {
    bool ok = false;
    std::string err;
    {
        Args a{{"--shade", "unlit"}};
        const auto o = parse(a, ok, err);
        SR_ASSERT(ok);
        SR_ASSERT(o.shade == "unlit");
    }
    {
        Args a{{"--shade", "gouraud"}};
        const auto o = parse(a, ok, err);
        SR_ASSERT(ok);
        SR_ASSERT(o.shade == "gouraud");
    }
    {
        Args a{{"--shade", "phong"}};
        const auto o = parse(a, ok, err);
        SR_ASSERT(ok);
        SR_ASSERT(o.shade == "phong");
    }
    {
        // 拼错必须响亮拒绝（与 --backend c 同形）：静默退回默认会让人以为拼对了。
        Args a{{"--shade", "phongg"}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--shade") != std::string::npos);
        SR_ASSERT(err.find("phongg") != std::string::npos);
    }
    {
        // 默认就是 phong（D19）：不给 --shade 时不是 unlit。
        Args a{{}};
        const auto o = parse(a, ok, err);
        SR_ASSERT(ok);
        SR_ASSERT(o.shade == "phong");
    }
}

SR_TEST(cmdline_light_defaults_match_d19_and_attenuate_radius_sentinel) {
    // 默认值是不饱和高光的前提（D19）。pointIntensity 从简报初稿 1.0 下调到 0.4 的
    // 推导见 test_scene 的 default_rig_on_the_lit_sphere_does_not_saturate。
    Args a{{}};
    bool ok = false;
    std::string err;
    const auto o = parse(a, ok, err);
    SR_ASSERT(ok);
    SR_ASSERT_NEAR(o.keyIntensity, 0.35f, 1e-6f);
    SR_ASSERT_NEAR(o.pointIntensity, 0.4f, 1e-6f);
    SR_ASSERT_FALSE(o.attenuate);          // D7 默认关
    SR_ASSERT_FALSE(o.pointPosGiven);      // 默认跟随 eye（D5）
    SR_ASSERT(o.attenuateRadius < 0.0f);   // 哨兵：默认 = bounds.radius()*3，由 buildLightRig 算
    // --attenuate-radius 0 / 负数在解析层就被拒（P97：不许到达 shading.h 的除法）。
    {
        Args z{{"--attenuate-radius", "0"}};
        parse(z, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--attenuate-radius") != std::string::npos);
    }
    {
        Args n{{"--attenuate-radius", "-2"}};
        parse(n, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--attenuate-radius") != std::string::npos);
    }
}

SR_TEST(cmdline_light_colors_reject_out_of_range_and_nan_at_parse) {
    // R103（P103 骑手，R100 同形）：--key-color 2 0 0 曾在解析时合法，buildLightRig 的
    // srgbToLinear 把它**静默改写**成 1 0 0（夹取 + NaN→0）—— 命令行是明确表达的意图，
    // 不许被下游悄悄改掉。三个颜色 flag 的分量必须在解析时就落在 [0,1]（sRGB 域），
    // NaN 同样拒绝（`!(v>=0 && v<=1)` 对 NaN 天然为真）。错误消息点名 flag 与允许范围。
    bool ok = false;
    std::string err;
    {
        Args a{{"--key-color", "2", "0", "0"}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--key-color") != std::string::npos);
        SR_ASSERT(err.find("[0, 1]") != std::string::npos);   // 允许范围要在消息里
    }
    {
        Args a{{"--point-color", "0", "-0.1", "0"}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--point-color") != std::string::npos);
        SR_ASSERT(err.find("[0, 1]") != std::string::npos);
    }
    {
        // NaN：strtof 接受 "nan"，srgbToLinear 会把它映射成 0 —— 必须在边界拒绝。
        Args a{{"--ambient-color", "nan", "0", "0"}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--ambient-color") != std::string::npos);
        SR_ASSERT(err.find("[0, 1]") != std::string::npos);
    }
    {
        // 边界 0 与 1 本身合法（闭区间）；三个 flag 都走同一条检查。
        Args a{{"--key-color", "0", "1", "0.5", "--point-color", "1", "0", "1",
                "--ambient-color", "0.5", "0.5", "0.5"}};
        const auto o = parse(a, ok, err);
        SR_ASSERT(ok);
        SR_ASSERT_NEAR(o.keyColor[0], 0.0f, 1e-6f);
        SR_ASSERT_NEAR(o.keyColor[1], 1.0f, 1e-6f);
        SR_ASSERT_NEAR(o.pointColor[2], 1.0f, 1e-6f);
    }
    {
        // --key-dir / --point-pos 是方向/坐标，**不是**颜色 ⇒ 不受 [0,1] 约束
        //（这条边界区分是故意的：R103 的界限来自 sRGB 域，不是审美上限）。
        Args a{{"--key-dir", "-2", "0", "0", "--point-pos", "9", "8", "7"}};
        const auto o = parse(a, ok, err);
        SR_ASSERT(ok);
        SR_ASSERT_NEAR(o.keyDir[0], -2.0f, 1e-6f);
        SR_ASSERT_NEAR(o.pointPos[0], 9.0f, 1e-6f);
    }
}

SR_TEST(cmdline_light_dir_and_pos_reject_non_finite_at_parse) {
    // D10（终审修复波，R103 同族）：R103 的 NaN 守卫只给了三个颜色 flag（[0,1] 检查
    // 顺带拒 NaN），--key-dir / --point-pos 在解析时仍接受 nan/inf（strtof 认得它们）。
    // 后果不是崩溃而是**静默黑屏**：--point-pos nan 0 0 + 衰减开 ⇒ pointGeom 的 att=NaN，
    // shadeDiffuseOnly 里 pointIntensity * ndl(0) * att(NaN) = NaN ⇒ clamp01 把 NaN 映成 0
    // ⇒ 整个 lit 模型全黑、无任何诊断。方向/坐标不是颜色 ⇒ 不受 [0,1] 约束（R103 的
    // 边界区分保留），但必须**有限**。消息与 R100 同形：点名 flag + 允许范围 + 收到的值。
    bool ok = false;
    std::string err;
    {
        Args a{{"--point-pos", "nan", "0", "0"}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--point-pos") != std::string::npos);
        SR_ASSERT(err.find("有限") != std::string::npos);
    }
    {
        // inf 同样非有限：只查 NaN（v != v）的守卫会漏掉它，这条是那个变异的落点。
        Args a{{"--key-dir", "0", "inf", "0"}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--key-dir") != std::string::npos);
    }
    {
        Args a{{"--key-dir", "0", "0", "-inf"}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--key-dir") != std::string::npos);
    }
    {
        // 第 2/3 分量也要查（不只第一个）：nan 藏在中间分量同样拒绝。
        Args a{{"--point-pos", "1", "nan", "3"}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--point-pos") != std::string::npos);
    }
    {
        // 边界区分保留：有限的方向/坐标不受 [0,1] 约束（负数、大数都合法）。
        Args a{{"--key-dir", "-2", "0", "0", "--point-pos", "9", "8", "7"}};
        const auto o = parse(a, ok, err);
        SR_ASSERT(ok);
        SR_ASSERT_NEAR(o.keyDir[0], -2.0f, 1e-6f);
        SR_ASSERT_NEAR(o.pointPos[0], 9.0f, 1e-6f);
    }
}

SR_TEST(cmdline_steppable_intensities_reject_above_three_at_parse) {
    // R100（P103）：--key-intensity 5 曾在解析时合法，第一次按 = 才被夹到 3 ——
    // 命令行是明确表达的意图，不许被静默改写（与 R99 同构）。>3 必须在**解析时**拒绝，
    // 错误消息点名 flag 与允许范围。按键步进的运行时夹钳 [0,3] 保留（那是另一个边界）。
    bool ok = false;
    std::string err;
    {
        Args a{{"--key-intensity", "5"}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--key-intensity") != std::string::npos);
        SR_ASSERT(err.find("3") != std::string::npos);   // 允许范围要在消息里
    }
    {
        // 点光强度走同一个 [0,3] 按键夹钳（[/] 键），同一条理由适用。
        Args a{{"--point-intensity", "5"}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--point-intensity") != std::string::npos);
        SR_ASSERT(err.find("3") != std::string::npos);
    }
    {
        // 边界 3 本身合法（夹钳区间是闭区间）。
        Args a{{"--key-intensity", "3", "--point-intensity", "3"}};
        const auto o = parse(a, ok, err);
        SR_ASSERT(ok);
        SR_ASSERT_NEAR(o.keyIntensity, 3.0f, 1e-6f);
        SR_ASSERT_NEAR(o.pointIntensity, 3.0f, 1e-6f);
    }
    {
        // --ambient 没有按键步进 ⇒ 没有 [0,3] 夹钳 ⇒ 5 是合法的线性乘子。
        // 这条边界区分是故意的：R100 的界限来自"运行时会被夹"，不是审美上限。
        Args a{{"--ambient", "5"}};
        const auto o = parse(a, ok, err);
        SR_ASSERT(ok);
        SR_ASSERT_NEAR(o.ambientIntensity, 5.0f, 1e-6f);
    }
}

SR_TEST(cmdline_bench_and_frames_last_wins_in_both_orders) {
    // P110：--bench N 设 frames=N（D21），--frames M 设 frames=M；两者都给时**后写的赢**
    // （与 cmdline_later_flags_win 同形）。两个顺序都钉住，避免某个 flag 静默覆盖另一个。
    bool ok; std::string err;
    {
        Args a{{"--bench", "60", "--frames", "3"}};
        const auto o = parse(a, ok, err);
        SR_ASSERT(ok);
        SR_ASSERT_EQ(o.bench, 60);
        SR_ASSERT_EQ(o.frames, 3);   // --frames 在后 ⇒ frames=3
        SR_ASSERT(o.offscreen);
    }
    {
        Args a{{"--frames", "3", "--bench", "60"}};
        const auto o = parse(a, ok, err);
        SR_ASSERT(ok);
        SR_ASSERT_EQ(o.bench, 60);
        SR_ASSERT_EQ(o.frames, 60);  // --bench 在后 ⇒ frames=60
        SR_ASSERT(o.offscreen);
    }
}

// ---- M7.11.2：调试视图旗标（--view / --wireframe / --backfaces / --timing）的解析与互斥 ----

SR_TEST(cmdline_debug_flag_defaults_are_off) {
    Args a{{}};   bool ok = false; std::string err;
    const auto o = parse(a, ok, err);
    SR_ASSERT(ok); SR_ASSERT(err.empty());
    SR_ASSERT_FALSE(o.viewGiven); SR_ASSERT_FALSE(o.wireframe);
    SR_ASSERT_FALSE(o.backfaces); SR_ASSERT_FALSE(o.timing);
}

SR_TEST(cmdline_parses_the_four_debug_flags) {
    Args a{{"--view", "overdraw", "--wireframe", "--backfaces", "--timing"}};
    bool ok = false; std::string err;
    const auto o = parse(a, ok, err);
    SR_ASSERT(ok); SR_ASSERT(err.empty());
    SR_ASSERT(o.viewGiven);
    SR_ASSERT_EQ(static_cast<int>(o.view), static_cast<int>(app::ViewMode::Overdraw));
    SR_ASSERT(o.wireframe); SR_ASSERT(o.backfaces); SR_ASSERT(o.timing);
}

SR_TEST(cmdline_distinguishes_explicit_default_view) {   // Review Focus 4
    Args a{{"--view", "color"}};
    bool ok = false; std::string err;
    const auto o = parse(a, ok, err);
    SR_ASSERT(ok); SR_ASSERT(err.empty());
    SR_ASSERT(o.viewGiven);                              // 值等于默认 ≠ 没给过
    SR_ASSERT_EQ(static_cast<int>(o.view), static_cast<int>(app::ViewMode::Color));
}

SR_TEST(cmdline_parses_the_sixth_view_tilebin) {
    // M8.6：TILEBIN 是 CLI 输入名（全称小写），HUD 缩写 OVERDRW 那一套不合并。
    Args a{{"--view", "tilebin"}};
    bool ok = false; std::string err;
    const auto o = parse(a, ok, err);
    SR_ASSERT(ok); SR_ASSERT(err.empty());
    SR_ASSERT(o.viewGiven);
    SR_ASSERT_EQ(static_cast<int>(o.view), static_cast<int>(app::ViewMode::TileBin));
}

SR_TEST(cmdline_rejects_unknown_view) {                  // Review Focus 3
    for (const char* bad : {"bogus", "OVERDRW", "wire", ""}) {
        Args a{{"--view", bad}};
        bool ok = false; std::string err;
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("color|depth|gray|normal|overdraw|tilebin") != std::string::npos);  // 必须列可取值
    }
    Args missing{{"--view"}};                            // 缺值也要报错
    bool ok = false; std::string err;
    parse(missing, ok, err);
    SR_ASSERT_FALSE(ok);
}

SR_TEST(cmdline_rejects_debug_flags_with_golden_entries) {   // Review Focus 1
    // golden 路径走 renderGoldenScene*，根本不读 g_viewMode ⇒ 让这些旗标"生效"等于静默忽略。
    struct Case { const char* flags[4]; };
    const Case cases[] = {
        {{"--view", "overdraw", "--golden-write", "x.bmp"}},
        {{"--wireframe", "--golden-write-textured", "x.bmp"}},
        {{"--timing", "--golden-write-lit", "x.bmp"}},
        {{"--backfaces", "--emit-checker-tga", "x.tga"}},
    };
    for (const auto& c : cases) {
        // flags[4] 只为最长的用例（--view <值> <入口> <路径> = 4 token）开；其余三条是
        // 3 token，聚合初始化把第 4 槽补成 nullptr。绝不能把 nullptr 塞进 vector<string>
        // （std::string(nullptr) 是 UB）⇒ 逐槽跳过空指针，断言语义与四条组合原样保留。
        std::vector<std::string> toks;
        for (const char* f : c.flags) if (f != nullptr) toks.push_back(f);
        Args a{std::move(toks)};
        bool ok = false; std::string err;
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(!err.empty());
        // 报错必须点名真实原因（cmdline.cpp 互斥块："golden 路径走 renderGoldenScene*"），
        // 否则文案退化成泛泛"参数冲突"仍然全绿（M7.11 T2 评审卫生，Review Focus 1 的下半场）。
        SR_ASSERT(err.find("renderGoldenScene") != std::string::npos);
    }
    // 反面对照：旗标 + 普通离屏是**合法**的（否则上一段可能只是"什么都报错"）
    Args fine{{"--view", "depth", "--offscreen", "--out", "x.bmp"}};
    bool ok = false; std::string err;
    parse(fine, ok, err);
    SR_ASSERT(ok); SR_ASSERT(err.empty());
}

SR_TEST(cmdline_timing_coexists_with_bench) {
    // 两者都是"要数字"的入口，口径不同（drawRange 分段 vs 整帧），不互斥。
    Args a{{"--bench", "10", "--timing"}};
    bool ok = false; std::string err;
    const auto o = parse(a, ok, err);
    SR_ASSERT(ok); SR_ASSERT(err.empty());
    SR_ASSERT(o.timing); SR_ASSERT_EQ(o.bench, 10);
}

// ---- M8.1：--dense 密集夹具旗标（spec §3.8 的 CLI 面）----

SR_TEST(cmdline_parses_dense_and_rejects_negative) {
    // 默认 0 = "没给"（关）：fps 门只在显式 --dense 时才走夹具。
    {
        Args a{{}};
        bool ok = false; std::string err;
        const auto o = parse(a, ok, err);
        SR_ASSERT(ok); SR_ASSERT(err.empty());
        SR_ASSERT_EQ(o.denseTriangles, 0);
    }
    // 正预算原样存。**不**隐含 --offscreen（与 --bench 不同）：--dense 的窗口模式同样
    // 有意义（肉眼验收与 fps 目测都在窗口里发生），离屏与否由用户自己说。
    {
        Args a{{"--dense", "8000"}};
        bool ok = false; std::string err;
        const auto o = parse(a, ok, err);
        SR_ASSERT(ok); SR_ASSERT(err.empty());
        SR_ASSERT_EQ(o.denseTriangles, 8000);
        SR_ASSERT_FALSE(o.offscreen);
    }
    // 负数：夹具预算没有"负三角形"这种语义，报错而不是静默当 0。
    {
        Args a{{"--dense", "-1"}};
        bool ok = false; std::string err;
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--dense") != std::string::npos);
    }
    // 非数字与缺值同样点名 --dense（房风同 --threads）。
    {
        Args a{{"--dense", "many"}};
        bool ok = false; std::string err;
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--dense") != std::string::npos);
    }
    {
        Args a{{"--dense"}};
        bool ok = false; std::string err;
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--dense") != std::string::npos);
    }
}

SR_TEST(cmdline_rejects_dense_above_the_budget_cap) {
    // 终审 Minor 4：--dense 有硬上限 2000000（验收预算 100000 的 20 倍）。没有它时
    // 一个巨大预算会让 makeDenseShells 请求数十 GB 并死在未捕获的 bad_alloc 上；
    // 边界值本身必须被接受（给"加壳数/调参"留余量，不许把合法的调参入口也拒掉）。
    bool ok = false;
    std::string err;
    {
        Args a{{"--dense", "2000001"}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--dense") != std::string::npos);
        SR_ASSERT(err.find("2000000") != std::string::npos);   // 点名上限
        SR_ASSERT(err.find("100000") != std::string::npos);    // 点名验收预算
    }
    {
        Args a{{"--dense", "2000000"}};
        const auto o = parse(a, ok, err);
        SR_ASSERT(ok);
        SR_ASSERT(err.empty());
        SR_ASSERT_EQ(o.denseTriangles, 2000000);
    }
}

SR_TEST(cmdline_rejects_dense_with_obj) {
    // 两个模型来源不能同时生效：main 的场景分支只能走一个，静默忽略另一个比报错危险
    //（spec §3.8 CLI 段）。报错必须点名**是哪两个旗标**（M7.11 的先例），两个顺序都要拒。
    bool ok = false;
    std::string err;
    Args a{{"--obj", "m.obj", "--dense", "8000"}};
    parse(a, ok, err);
    SR_ASSERT_FALSE(ok);
    SR_ASSERT(err.find("--dense") != std::string::npos);
    SR_ASSERT(err.find("--obj") != std::string::npos);
    Args b{{"--dense", "8000", "--obj", "m.obj"}};
    parse(b, ok, err);
    SR_ASSERT_FALSE(ok);
    SR_ASSERT(err.find("--dense") != std::string::npos);
    SR_ASSERT(err.find("--obj") != std::string::npos);
}

SR_TEST(cmdline_rejects_dense_with_golden_entries) {
    // golden/资产入口各有自己的场景函数（renderGoldenScene* / 不渲染），根本不读
    // denseTriangles ⇒ 同时给会让 --dense 被静默忽略（Ruling 38 同因）。
    bool ok = false;
    std::string err;
    Args a{{"--dense", "4000", "--golden-write", "g.bmp"}};
    parse(a, ok, err);
    SR_ASSERT_FALSE(ok);
    SR_ASSERT(err.find("--dense") != std::string::npos);
    SR_ASSERT(err.find("golden") != std::string::npos);
    Args b{{"--golden-write-lit", "g.bmp", "--dense", "4000"}};
    parse(b, ok, err);
    SR_ASSERT_FALSE(ok);
    SR_ASSERT(err.find("--dense") != std::string::npos);
    Args c{{"--emit-checker-tga", "c.tga", "--dense", "4000"}};
    parse(c, ok, err);
    SR_ASSERT_FALSE(ok);
    SR_ASSERT(err.find("--dense") != std::string::npos);
    SR_ASSERT(err.find("emit-checker-tga") != std::string::npos);
}

SR_TEST(cmdline_allows_dense_with_backend_and_view_flags) {
    // 反面对照（没有这条，上一段的拒绝可能只是"什么都报错"）：--dense 的全部用途就是
    // 与 --backend/--threads/--view/--wireframe/--timing 组合（spec §3.8 CLI 段），
    // 这些组合必须**原样通过**且字段各自生效。
    Args a{{"--dense", "4000", "--backend", "b", "--threads", "4",
            "--view", "overdraw", "--wireframe", "--timing",
            "--offscreen", "--out", "d.bmp"}};
    bool ok = false;
    std::string err;
    const auto o = parse(a, ok, err);
    SR_ASSERT(ok);
    SR_ASSERT(err.empty());
    SR_ASSERT_EQ(o.denseTriangles, 4000);
    SR_ASSERT(o.backend == "b");
    SR_ASSERT_EQ(o.threads, 4);
    SR_ASSERT(o.viewGiven);
    SR_ASSERT_EQ(static_cast<int>(o.view), static_cast<int>(app::ViewMode::Overdraw));
    SR_ASSERT(o.wireframe);
    SR_ASSERT(o.timing);
    SR_ASSERT(o.offscreen);
    SR_ASSERT(o.out == "d.bmp");
}

SR_TEST(cmdline_rejects_dense_with_fixture_overridden_flags) {
    // R-P19（修复轮 1 评审，控制器裁定按互斥报错而不是"注明"；终审 Minor 5 改正理由）：
    // 夹具钉死 phong + 三线性 + lit rig + fit 相机 + 默认剔除，下面这批旗标多数会被夹具的
    // 固定状态**无声吞掉**；--gradient 则会真的生效（Task 1.4 之后夹具不再自铺背景），并
    // 重新引入全屏渐变税、破坏 fps 门的可比性。回归的人会以为自己在测 gouraud/自定义光/
    // 渐变下的并行性能，这比 HUD 标签撒谎更危险。判例同 Ruling 38 / M7.11 Review Focus 1：
    // 静默忽略/归因失真必须报错，且文案点名是哪两个旗标冲突。
    // **逐个**覆盖（不只测代表）：每个被拒旗标 + --dense ⇒ 红，且 err 点名 --dense 与它。
    const std::vector<std::vector<std::string>> overridden = {
        {"--shade", "gouraud"},
        {"--key-color", "1", "0", "0"},
        {"--key-dir", "0", "1", "0"},
        {"--key-intensity", "0.5"},
        {"--point-color", "0", "1", "0"},
        {"--point-pos", "1", "2", "3"},
        {"--point-intensity", "0.2"},
        {"--ambient", "0.5"},
        {"--ambient-color", "1", "1", "0"},
        {"--attenuate"},
        {"--attenuate-radius", "2"},
        {"--backfaces"},
        {"--no-fit"},
        {"--gradient"},
        {"--yaw", "0.2"},
        {"--pitch", "0.1"},
        {"--distance", "3"},
    };
    for (const auto& extra : overridden) {
        std::vector<std::string> toks{"--dense", "4000"};
        toks.insert(toks.end(), extra.begin(), extra.end());
        Args a{std::move(toks)};
        bool ok = false;
        std::string err;
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        if (err.find("--dense") == std::string::npos || err.find(extra[0]) == std::string::npos) {
            std::printf("[dense-mutex] %s 的报错文案没点名冲突双方: %s\n", extra[0].c_str(), err.c_str());
        }
        SR_ASSERT(err.find("--dense") != std::string::npos);
        SR_ASSERT(err.find(extra[0]) != std::string::npos);
    }
    // "给了 = 给了"，与值是否等于默认无关（M7.11 Review Focus 4 的 viewGiven 判例）：
    // --shade phong --yaw 0 与默认值逐位相同，但意图被表达过，同样必须拒——否则判据
    // 退化成"和默认比数值"，而 --yaw 0 正是"我要正视"的显式声明。
    {
        Args a{{"--dense", "4000", "--shade", "phong", "--yaw", "0"}};
        bool ok = false;
        std::string err;
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--shade") != std::string::npos);
    }
    // M8.1 补波（去重）：同一旗标给多次，文案里该名字只列**一次**——报错是名字清单，
    // "--yaw / --yaw" 不加信息，反而让人怀疑解析器故障。删掉登记循环里的 find 去重，
    // 本断言红（变异见 wave-m81 报告）。
    {
        Args a{{"--dense", "4000", "--yaw", "0.2", "--yaw", "0.4"}};
        bool ok = false;
        std::string err;
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--yaw") != std::string::npos);
        SR_ASSERT(err.find("--yaw / --yaw") == std::string::npos);
    }
    // 反面对照（M7.11 既有判据：拒绝清单必须有对应的合法清单，否则"什么都报错"也全绿）：
    // --dense 与"夹具真的消费/不冲突"的旗标组合必须原样合法。
    {
        Args a{{"--dense", "4000", "--backend", "b", "--threads", "2", "--view", "overdraw",
                "--offscreen", "--frames", "2", "--width", "320", "--height", "180",
                "--out", "d.bmp", "--wireframe", "--timing"}};
        bool ok = false;
        std::string err;
        parse(a, ok, err);
        SR_ASSERT(ok);
        SR_ASSERT(err.empty());
    }
}

SR_TEST(cmdline_rejects_dense_with_view_normal) {
    // R-P21a（M8.1 补波，评审）：--view 六档里**只有 normal** 在 --dense 下是静默失效的，
    // 按 R-P19 同形处理（互斥报错、点名双方）。机制差异说清楚：color/depth/gray/overdraw
    // 经帧末 sink / overdraw 缓冲真实作用在夹具帧上（renderFrame 在夹具分支**之前**就按
    // plan.sink 接好 target.overdraw），而 NORMAL 靠 **FS 覆写**实现（view_mode.cpp
    // planView：Normal ⇒ {debugNormalFS, sink=Color 恒等}），夹具硬编 blinnPhongPerPixelFS
    // （dense_scene.cpp）不读帧计划 ⇒ 画面是 lit 球、HUD 第二行却写 VIEW NORMAL。
    // 正因为其余五档合法，--view 不能进 kDenseOverriddenFlags（那张表按**名字**登记会
    // 连五档一起杀掉）——这条守卫按**值**判，与旗标顺序无关。
    bool ok = false;
    std::string err;
    Args a{{"--dense", "4000", "--view", "normal"}};
    parse(a, ok, err);
    SR_ASSERT_FALSE(ok);
    SR_ASSERT(err.find("--dense") != std::string::npos);
    SR_ASSERT(err.find("--view normal") != std::string::npos);
    // 大小写不敏感是 parseViewMode 的输入契约（spec §4.2）⇒ 互斥判的是解析**后**的值；
    // --view 在前、--dense 在后同样拒（守卫在循环之后，与参数顺序无关）。
    Args b{{"--view", "NORMAL", "--dense", "4000"}};
    parse(b, ok, err);
    SR_ASSERT_FALSE(ok);
    SR_ASSERT(err.find("--dense") != std::string::npos);
    SR_ASSERT(err.find("--view normal") != std::string::npos);
    // 反面对照 1：**其余五档逐个**仍合法（不只测一个代表——没有这段，上一段可能只是
    // "任何 --view 都报错"）。
    for (const char* v : {"color", "depth", "gray", "overdraw", "tilebin"}) {
        std::vector<std::string> toks{"--dense", "4000", "--view", v};
        Args c{std::move(toks)};
        bool ok2 = false;
        std::string err2;
        parse(c, ok2, err2);
        if (!ok2) std::printf("[dense-view] --view %s 被误拒: %s\n", v, err2.c_str());
        SR_ASSERT(ok2);
        SR_ASSERT(err2.empty());
    }
    // 反面对照 2：门在 dense 侧——不带 --dense 时 normal 完全合法；显式 --dense 0
    // （= 关，与默认逐位同义）也不许触发这条守卫，否则默认离屏锚多一个行为变化点。
    {
        Args d{{"--view", "normal"}};
        const auto od = parse(d, ok, err);
        SR_ASSERT(ok);
        SR_ASSERT(err.empty());
        SR_ASSERT_EQ(static_cast<int>(od.view), static_cast<int>(app::ViewMode::Normal));
    }
    {
        Args e{{"--dense", "0", "--view", "normal"}};
        parse(e, ok, err);
        SR_ASSERT(ok);
        SR_ASSERT(err.empty());
    }
}

SR_TEST(cmdline_parses_flat_and_combines_with_backend_and_view) {
    // M9：--flat 与 --backend/--threads/--view（normal 除外）/--wireframe/--timing 可组合。
    Args a{{"--flat", "50000", "--backend", "c", "--threads", "4", "--view", "overdraw",
            "--wireframe", "--timing"}};
    bool ok = false; std::string err;
    const auto o = parse(a, ok, err);
    SR_ASSERT(ok); SR_ASSERT(err.empty());
    SR_ASSERT_EQ(o.flatTriangles, 50000);
    SR_ASSERT(o.backend == "c");
    SR_ASSERT_EQ(o.threads, 4);
    SR_ASSERT_EQ(static_cast<int>(o.view), static_cast<int>(app::ViewMode::Overdraw));
    SR_ASSERT(o.wireframe); SR_ASSERT(o.timing);
}

SR_TEST(cmdline_rejects_flat_with_conflicting_fixtures_and_flags) {
    // 两个夹具来源、OBJ、golden/资产入口、会被 flat 硬编码状态吞掉的旗标、--view normal。
    struct Case { std::vector<std::string> toks; const char* needle; };
    const Case cases[] = {
        {{"--flat", "4000", "--dense", "4000"}, "--dense 与 --flat"},
        {{"--flat", "4000", "--obj", "assets/obj/cube.obj"}, "--flat 与 --obj"},
        {{"--flat", "4000", "--golden-write", "x.bmp"}, "--flat 与 --golden-write"},
        {{"--flat", "4000", "--shade", "gouraud"}, "--flat 与 --shade"},
        {{"--flat", "4000", "--gradient"}, "--flat 与 --gradient"},
        {{"--flat", "4000", "--view", "normal"}, "--flat 与 --view normal"},
    };
    for (const Case& c : cases) {
        Args a{c.toks};
        bool ok = false; std::string err;
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find(c.needle) != std::string::npos);
    }
    // 反面对照：--flat 0 = 关，不触发任何夹具守卫。
    Args off{{"--flat", "0", "--view", "normal"}};
    bool ok = false; std::string err;
    parse(off, ok, err);
    SR_ASSERT(ok); SR_ASSERT(err.empty());
}

SR_TEST(cmdline_ssaa_domain_and_internal_size_cap) {
    bool ok = false;
    std::string err;
    {
        Args a{{}};
        const auto o = parse(a, ok, err);
        SR_ASSERT(ok);
        SR_ASSERT_EQ(o.ssaa, 1);
    }
    for (const char* v : {"2", "4"}) {
        Args a{{"--ssaa", v}};
        const auto o = parse(a, ok, err);
        SR_ASSERT(ok);
        SR_ASSERT_EQ(o.ssaa, v[0] == '2' ? 2 : 4);
    }
    for (const char* v : {"0", "3", "8"}) {
        Args a{{"--ssaa", v}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--ssaa") != std::string::npos);
        SR_ASSERT(err.find(v) != std::string::npos);
    }
    {
        Args a{{"--ssaa", "2x"}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--ssaa") != std::string::npos);
    }
    {
        Args a{{"--width", "8192", "--ssaa", "2"}};
        parse(a, ok, err);
        SR_ASSERT(ok);
    }
    {
        Args a{{"--width", "8193", "--ssaa", "2"}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--ssaa") != std::string::npos);
    }
    {
        Args a{{"--height", "4096", "--ssaa", "4"}};
        parse(a, ok, err);
        SR_ASSERT(ok);
    }
    {
        Args a{{"--height", "4097", "--ssaa", "4"}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
    }
}

SR_TEST(cmdline_rejects_ssaa_with_golden_and_asset_entries) {
    bool ok = false;
    std::string err;
    for (const char* flag : {"--golden-write", "--golden-write-textured", "--golden-write-obj",
                             "--golden-write-lit"}) {
        Args a{{"--ssaa", "2", flag, "out.bmp"}};
        if (std::string(flag) == "--golden-write-obj") {
            Args withObj{{"--ssaa", "2", flag, "out.bmp", "--obj", "assets/obj/cube.obj"}};
            parse(withObj, ok, err);
        } else {
            parse(a, ok, err);
        }
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--ssaa") != std::string::npos);
    }
    {
        Args a{{"--ssaa", "2", "--emit-checker-tga", "checker.tga"}};
        parse(a, ok, err);
        SR_ASSERT_FALSE(ok);
        SR_ASSERT(err.find("--ssaa") != std::string::npos);
    }
    {
        Args a{{"--ssaa", "1", "--golden-write", "out.bmp"}};
        parse(a, ok, err);
        SR_ASSERT(ok);
    }
}

SR_TEST(cmdline_allows_ssaa_with_fixtures_and_backends) {
    bool ok = false;
    std::string err;
    {
        Args a{{"--ssaa", "2", "--dense", "1000", "--backend", "b", "--threads", "2"}};
        parse(a, ok, err);
        SR_ASSERT(ok);
    }
    {
        Args a{{"--ssaa", "4", "--flat", "1000", "--backend", "c"}};
        parse(a, ok, err);
        SR_ASSERT(ok);
    }
}
