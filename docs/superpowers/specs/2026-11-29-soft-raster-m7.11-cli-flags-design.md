# M7.11 设计：调试视图的命令行入口 + 计时口径澄清

**里程碑**：M7.11（M7 的收尾补丁，不是新能力）
**日期**：2026-11-29　**分支**：`feat/m7.11-cli`（待建）　**依赖**：M7 已合并进 `main`（`25bcab4` / `ac27a5c`）

---

## 1. 意图与为什么

M7 交付了 overdraw 视图、真线框、分阶段计时 HUD。但它们的**开启方式只有窗口按键**：
`g_viewMode` / `g_wireframe` / `g_showTiming` 三个全局只在 `runWindow` 的按键处理里被改
（`src/app/main.cpp:470-493`，W/B/T/V 四段；设计时原值 `446-460`），而 `runOffscreen` 用默认值跑 `renderFrame`。后果是：

| 事实（设计时核实；行号已在 2026-11-30 终审修复波按 HEAD `089a64e` 重锚） | 后果 |
|---|---|
| 离屏路径永远 `g_viewMode == Color`、`g_wireframe == false`（指 M7.11 落地前） | **开启的三条路径没有任何机器覆盖**，全靠 §7.2 肉眼门（产品方已点头，但那是一次人肉判断，不可重跑） |
| `--bench` 只打印 `[bench]` 表，不碰视图 | 想在 CI 里回归"OVERDRW 画面长什么样"目前**做不到**，连命令都给不出 |
| `cmdline.cpp:301-309` 的 `--shade` 是现成的"枚举旗标 + 校验 + 报错文案"先例（设计时原值 `274-282`） | 加旗标有既有形状可抄，不必发明新机制 |

**为什么现在做**：M8 要做 tile 后端与性能工作，而 tile 后端的验收方式之一是"与 Backend A
逐像素一致"。如果 overdraw/线框这些**读同一批缓冲**的视图不能在命令行复现，M8 的一致性测试
就只能覆盖 COLOR 视图，等于给后端替换留了一个没灯的房间。

## 2. 目标 / 非目标 / 反目标

**目标**
1. `--view <color|depth|gray|normal|overdraw>`：离屏与窗口都生效，值经 `parseViewMode` 解析
   （**新函数，放在 `view_mode.h/.cpp`**，因为它不含 Win32、可单测，且名字/路由的单一真源在那儿）。
2. `--wireframe`（布尔）：离屏与窗口都生效。
3. `--backfaces`（布尔）：只作用于程序立方体（与 `B` 键同一语义，见 §4.4）。
4. `--timing`（布尔）：窗口模式 = 与 `T` 键一致地画 HUD 第 4 行；**离屏模式 = 打印到 stdout，不画进像素**（§4.1 的 W1 裁定）。
5. 每个旗标都有 `--help` 条目、解析层单测、以及一条"旗标真生效"的证据（§5）。

**非目标**
- **不新增任何 golden 参考图**，也不重生成既有三张（M5/M6 的"不新增参考图"先例；新参考图会冻结画面且必须先经肉眼验收）。
- 不改 HUD 第二行的按键提示文字，不给窗口加新交互。
- 不碰窗口模式的按键语义（`V/W/B/T` 保持 M7 的样子）。
- M8 的任何性能工作。

**反目标（技术上跑通也算失败）**
- **让离屏输出依赖墙钟**：`--timing` 若在离屏画进像素，同一命令两次跑出的 BMP 就不同，
  "可逐字节回归"这个 M7.11 立身的理由当场作废。
- **休眠旗标**：解析出来却没人读的选项。本仓库的现役教材是 `input.h` 的 `windowResized`
  （有声明、每帧被清零、从不赋值也从不读，499 条用例对它全绿）。每个新选项必须有可见消费者 + 断言。
- **破坏 M7 的关闭态锚**：默认不加旗标时，离屏帧必须仍是 `4d988faaa4e2541e85ed5e6a2f7ee214`，
  三条 golden md5 不变。这条锚是"M7 关闭 == M6"的唯一应用层机器证据，M7.11 不能把它变成历史。
- **与 golden 入口混用**：`--view/--wireframe/--backfaces/--timing` 与四个
  `--golden-write*` / `--emit-checker-tga` 入口**互斥**，冲突时响亮报错——Ruling 38 的理由原样适用
  （"忘了指定"的默认值会让错的画面看起来一切正常）。
- **假注释**：新注释与 `--help` 文案必须与落地代码一致。

## 3. 约束（继承）

- **C4**：`<windows.h>` 只在 `src/app/`。`parseViewMode` 进 `view_mode.cpp`（该 TU 已被 tests 链接，M6.5 先例）。
- **零警告地板**：MSVC `/W4 /utf-8`、GNU `-Wall -Wextra -ffp-contract=off`。
- **新文件必须手工列进 CMakeLists**（本里程碑**不新增文件**，只改既有文件。终审修复波 2026-11-30 放宽的唯一例外：`scripts/verify-m711-debug-flags.sh`——黑盒 CLI 关系校验、不进构建系统，理由见计划 Global Constraints 同条）。
- **行数中性**：改既有注释时保持行数（`docs/guide` 对 `main.cpp` 有 **31 处出现 / 29 个不同的 (文件:行号) 对**，口径 `docs/guide/*.md`、`src/app/` 前缀与裸文件名两种写法都计入，命令 `grep -o 'main\.cpp:[0-9]\+' docs/guide/*.md | wc -l`（对数再 `| sort -u`）；`docs/notes/` 另有 **18 处**（`cf843a8` 上实测快照，口径含 `tests/main.cpp` 的同名命中、已计入；该数随 notes 追加而增长，只作参考、判据是命令本身：`grep -rho 'main\.cpp:[0-9][0-9,-]*' docs/notes/ | wc -l`）。旧值"34 条"不可复现、修复波首稿的"17 处"也被自身追加作废（微型补波改正）；`cmdline.cpp` 有若干 `file:line` 引用）。
- **用例数口径 = 测试二进制打印的执行条数**（起点 505）。
- **肉眼门前不得生成参考图**（纪律 ④）；Release 验证一律 `--clean-first`（纪律 ③）。

## 4. 方案

### 4.1 `--timing` 在离屏怎么办（唯一的产品方级取舍，已定 W1）

- **W1｜离屏打印到 stdout，不画像素（选定）**：`renderFrame` 的第 4 行绘制条件从
  `if (g_showTiming)` 改成 `if (g_showTiming && !offscreen)`；离屏在**渲染循环结束之后**打印一行
  累计值（`main.cpp:385-391`：`std::printf("[timing] %s…", timingHudLine(benchStats))`，
  `FrameStats::merge` 是 `+=`，故 N>1 时这行是累计而非均值，行内已注明"每帧均值见 `--bench`"）。
  落地时曾把本句误写成"帧循环里逐帧打印"——那会打 N 行，违反"必须是一行"的自定硬要求；
  **实现是对的，本句已按实现改正**，下个代理勿拿旧措辞去"修"现在正确的代码。
  - 好处：锚与确定性都保住；诊断信息仍然拿得到（`--timing` 的用途本来就是"看数字"，而数字在终端更好读）。
  - 代价：离屏 BMP 与窗口画面在"有没有第 4 行"上**故意不同**。这必须在 `--help` 与 README 里写明，
    否则将来有人把它当 bug 修掉。
- **W2｜画进像素，比对时跳过 HUD 条带（否决）**：M5 用过"跳过矩形"的先例，而 M6 明确判定
  "抄 M5 的排除矩形会静默漏掉标签差"，并为此**不跳任何矩形**。再开一个跳过矩形是倒退。
- **W3｜加 `--hud-strip-clip` 之类的裁剪旗标（否决）**：为一个问题发明第二个问题。

### 4.2 `--view` 的值从哪里解析

新增 `bool parseViewMode(const std::string&, app::ViewMode& out)` 放在 `src/app/view_mode.h/.cpp`，
**名字与 `planView` 用同一份真源**：字符串取小写后与 `"color"/"depth"/"gray"/"normal"/"overdraw"`
对应（HUD 显示名仍是 `COLOR/.../OVERDRW`，那是给人看的，两套不合并的理由写进注释：位图字体只有
ASCII、且 `OVERDRW` 是 7 字符的宽度预算）。非法值 ⇒ `p.fail(...)` 并列出可取值（`--shade` 先例同形）。

**为什么不复用 `planView(...).name`**：那是大写缩写，拿它当输入会把"显示名"变成"接口名"，
将来改显示（比如 `OVERDRW` → `OVERDRAW`）就会静默改 CLI 契约。注释里写清这条。

### 4.3 选项怎么进到 `renderFrame`

`runOffscreen` 在渲染循环之前把选项落到三个全局（`g_viewMode` / `g_wireframe` / `g_showTiming`，
`--backfaces` 落 `g_showBackfaces`），**窗口模式同样生效**（旗标是初值，按键仍然可以在运行时改）。
理由：同一命令在两种模式下画面应当同源；否则 `--view overdraw --offscreen` 与
`--view overdraw`（窗口）看到的是两种东西，回归就失去意义。

**不做**"把全局改成参数穿进 `renderFrame`"的重构：那会牵动 M7 刚定型的 `planFrame` 调用点与
`drawRange` 的门，收益只是洁癖，代价是一轮 golden 复核。记为可选后续。

### 4.4 `--backfaces` 的语义要说实话

`g_showBackfaces` 只被 fallback-cube 分支读（`main.cpp:203`），`drawModel` 自建 `PipelineState`
用默认 cull（设计 §8 Q2 裁定）。所以 `--backfaces` 与 `B` 键一样**只对程序立方体有效**：
带 `--obj` 时它必须不产生画面变化，且 `--help` 与 README 要直说（否则又是一个"标签撒谎"）。

### 4.5 计时口径澄清（不改像素）

- `--help` 里 `--timing` 与 `--bench` 两行写清：`T`/`--timing` 第 4 行的 `T` = **drawRange 时间**
  （四段划分它），第一行的 `N MS` = **整帧**（含 clear/HUD/sink），`--bench` 的 `total` 同前者口径。
  这三者的关系 `src/render/stats.h:31-38` 已经写了，`--help` 只是把它搬到用户看得见的地方。
- README 的运行块加一条同口径说明。
- **不改 HUD 第一行/第 4 行的文字**（动像素 = 破锚）。

### 4.6 互斥与校验

`--view/--wireframe/--backfaces/--timing` 与五个 golden/资产入口互斥；`--view` 值非法、
`--view` 与 `--bench` 共存（bench 是离屏性能表，与视图正交 ⇒ **允许**，写进注释免得下个代理误加守卫）。

## 5. 验收

1. **自动**：MSVC Debug 与 g++ 各全绿零警告；用例数 505 → 增加（以实测报，不预设）。
2. **锚不变**：不加任何新旗标时，离屏帧仍是 `4d988faaa4e2541e85ed5e6a2f7ee214`；三条 golden md5 不变。
3. **确定性**：`--view overdraw --wireframe` 连跑两次，两次 BMP 的 md5 相同。
4. **生效性**（不是"没崩"）：`--view overdraw --wireframe --offscreen` 与默认离屏帧**必须不同**；
   `--view depth` 与 `--view gray` 互不相同；`--backfaces` 带 `--obj` 时**逐字节相同**
   （这条把 §4.4 的作用域变成可执行断言）。
   **§5.4 的实测更正（Task 3）**：原写"`--backfaces` 在无 `--obj` 时与默认不同"是**错的**——
   COLOR 视图 `depthTest=true`，闭凸立方体的背面必然被正面挡住，关掉剔除**在 COLOR 下不可能产生
   像素差**（M2 notes §4 早已自证同一件事）。生效性改用两个**看得见**的证据：`--view overdraw
   --backfaces` 与 `--view overdraw` 的 md5 不同（overdraw 数覆盖片元、含被深度拒掉的 ⇒ 背面可见），
   以及 `--bench` 的片元计数不同（实测 15014 → 22820）。选 overdraw 而非 COLOR 差当锚的理由：
   开放网格的背面本来就可能可见，用 COLOR 差会让断言对夹具形状敏感。
5. **`--timing` 不污染像素**：带 `--timing` 的离屏 BMP 与不带的**逐字节相同**，且 stdout 多出计时行。
6. 解析层单测：每个旗标的合法值、非法值（含报错文案断言）、互斥冲突、默认值。

## 6. 留给 builder 的（minor）

`--help` 的措辞与列对齐、stdout 计时行的前缀（建议 `[timing]`，与 `[bench]`/`[view]` 同族）、
测试里 `--view` 全五个值的循环写法、`parseViewMode` 用出参还是返回值（建议 `bool` + 出参，同 `parseShadeMode` 风格的例外：`parseShadeMode` 是"非法回默认"，这里要"非法报错"，**必须不同**——注释写清）。
