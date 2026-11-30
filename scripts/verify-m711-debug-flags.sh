#!/usr/bin/env bash
# =============================================================================
# verify-m711-debug-flags.sh — M7.11 调试旗标 → 全局接线的可重跑**关系**校验
#
# 来历：M7.11 终审 Important #1——旗标生效性的证据此前只活在 gitignored 的
# 任务报告里，仓库内没有可重跑的守卫；M8 的后端一致性工作要靠这些视图，
# 没有守卫就等于把灯留在黑房间里。
#
# 设计口径：**只断言图像之间的关系，不断言绝对哈希**。绝对 md5 随构建配置
# （Debug/Release、MSVC/g++）与机器合法漂移，写成哈希表会让脚本在正常环境下
# 假红；"t == a"、"ov0 != ov1" 这类关系式才是本里程碑真正的不变式。
# 唯一涉及的绝对值（关闭态锚 a）只作信息打印、**不做硬断言**（见下）。
#
# 前置条件：已构建 build/Debug/soft-raster.exe。**不接入 CMake/CTest**——它需要
# 一个已构建的可执行文件，与构建系统零耦合是刻意的（终审修复波裁定）。
# 用法（从仓库根）：bash scripts/verify-m711-debug-flags.sh
# 临时 BMP 写在仓库外（mktemp -d），退出时清理，不落盘任何参考图。
# =============================================================================
set -u

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
exe="$root/build/Debug/soft-raster.exe"
if [ ! -x "$exe" ]; then
    echo "FAIL  找不到 $exe —— 先 cmake --build build --config Debug" >&2
    exit 2
fi

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

fail=0
declare -A MD5

run() {  # run <name> [旗标...]：跑一次 640×360 单帧离屏出图，记录 md5 与 stdout
    local name="$1"; shift
    local out="$tmp/$name.bmp"
    if ! "$exe" --offscreen --frames 1 --width 640 --height 360 --out "$out" "$@" \
            >"$tmp/$name.txt" 2>&1; then
        echo "FAIL  exec($name)：退出码非 0"
        sed 's/^/        /' "$tmp/$name.txt"
        fail=1
        return
    fi
    if [ ! -s "$out" ]; then
        echo "FAIL  exec($name)：没有产出 BMP"
        fail=1
        return
    fi
    MD5[$name]="$(md5sum "$out" | cut -d' ' -f1)"
}

# 三个 expect_* 都先取守：set -u 下若某次 run 失败导致 MD5 键缺失（微型补波复审：
# 旧版 expect_eq 直接展开 ${MD5[$2]} 会以 unbound variable 死在中途），响亮记 FAIL 再返回。
expect_eq() {  # expect_eq <A> <B> <一行理由>
    if ! [[ -v MD5[$1] && -v MD5[$2] ]]; then
        echo "FAIL  $1 == $2   # $3   [前置运行失败，缺 md5]"
        fail=1
        return
    fi
    if [ "${MD5[$1]}" = "${MD5[$2]}" ]; then
        echo "PASS  $1 == $2   # $3"
    else
        echo "FAIL  $1 == $2   # $3   [${MD5[$1]} vs ${MD5[$2]}]"
        fail=1
    fi
}

expect_ne() {  # expect_ne <A> <B> <一行理由>
    if ! [[ -v MD5[$1] && -v MD5[$2] ]]; then
        echo "FAIL  $1 != $2   # $3   [前置运行失败，缺 md5]"
        fail=1
        return
    fi
    if [ "${MD5[$1]}" != "${MD5[$2]}" ]; then
        echo "PASS  $1 != $2   # $3"
    else
        echo "FAIL  $1 != $2   # $3   [${MD5[$1]} == ${MD5[$2]}]"
        fail=1
    fi
}

expect_stdout() {  # expect_stdout <name> <固定字符串> <理由>：防止"图像等式"因旗标被整体忽略而空转成立
    if [ ! -f "$tmp/$1.txt" ]; then
        echo "FAIL  $1 的 stdout 含 '$2'   # $3   [缺 stdout 捕获文件]"
        fail=1
        return
    fi
    # -F 是修过的守卫（微型补波 Important #1）：旧版 BRE 把 "[timing]" 读成字符类
    # {t,i,m,n,g}，任何含这些字母的行（如 [offscreen] 汇总行）都命中 ⇒ 守卫恒真。
    if grep -qF "$2" "$tmp/$1.txt"; then
        echo "PASS  $1 的 stdout 含 '$2'   # $3"
    else
        echo "FAIL  $1 的 stdout 含 '$2'   # $3"
        fail=1
    fi
}

# ---- 12 次运行（关系与 plan Task 3 Step 5 的命令块一一同名）----
run a
run d --view depth
run g --view gray
run w --wireframe
run t --timing
run o1 --view overdraw
run o2 --view overdraw
run ov0 --view overdraw
run ov1 --view overdraw --backfaces
run b0 --backfaces
run b1 --backfaces --obj "$root/assets/obj/twomats.obj"
run b2 --obj "$root/assets/obj/twomats.obj"

# ---- 关系断言 ----
echo "---- relations ----"
expect_eq t a  "W1：--timing 离屏只打印、不画像素，同一帧必须逐字节不变"
expect_stdout t "[timing]" "若旗标被整体忽略，t==a 也会空转成立——必须真打印了才算接线"

# b0 == a 是**预期 no-op**，几何原因：COLOR 视图 depthTest=true，兜底立方体是
# 闭凸网格 ⇒ 背面片元必然被同一立方体的正面挡住、在写色之前就被拒绝，关掉
# 剔除看不见任何像素差（M2 notes §4 与 M7.11 Task 3 实测同一结论）。
# 旗标"真生效"的证据不是这条，而是下面的 ov0 != ov1：overdraw 在覆盖处计数
# （src/render/render_backend.cpp:86，发生在 :95-100 的深度拒绝**之前**），
# 放进来的背面片元照样让计数变亮。
expect_eq b0 a "COLOR 下 --backfaces 是几何必然的 no-op（生效证据见 ov0 != ov1）"

# 带 --obj 时 --backfaces 同样是 no-op：drawModel 走默认 cull，不读
# g_showBackfaces（src/app/main.cpp:65 行内注释与 B 键回显文案都声明了这个作用域）。
expect_eq b1 b2 "导入模型路径不读 --backfaces（只作用 fallback-cube 的设计 §8 Q2）"
expect_stdout b2 "已载入" "obj 必须真载入成功，否则 b1==b2 只是两张兜底立方体在比"

expect_eq o1 o2 "确定性：同一命令两次跑出逐字节相同的 BMP"
expect_ne ov0 ov1 "--backfaces 的真实生效证据：overdraw 数覆盖片元、深度拒了也计"
expect_ne a d "视图旗标真生效：depth 与关闭态不同"
expect_ne a g "视图旗标真生效：gray 与关闭态不同"
expect_ne a w "线框旗标真生效：wireframe 与关闭态不同"

# ---- 信息行（**不是断言**）----
echo "---- info ----"
# 关闭态锚的绝对 md5 在这里预期为 4d988faaa4e2541e85ed5e6a2f7ee214，但这只对该
# 组合成立（Debug + MSVC + 640×360 + frames 1）：Release 与 g++ 后端合法不同，
# 故本脚本**不硬断言**它，只打印供人眼对照。
echo "info  关闭态锚 a 实测 md5 = ${MD5[a]:-缺}（仅 Debug+MSVC+640×360 下预期 4d988faaa4e2541e85ed5e6a2f7ee214，不硬断言）"
for k in a d g w t o1 o2 ov0 ov1 b0 b1 b2; do
    echo "      $k = ${MD5[$k]:-缺}"
done

if [ "$fail" -ne 0 ]; then
    echo "RESULT: FAIL"
    exit 1
fi
echo "RESULT: PASS"
