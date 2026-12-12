#pragma once
// 场景持有者（M5.6）：app 的"画什么 + 从哪看 + 出了什么错"状态。
//
// **本文件不含任何 Win32 头**（cmdline.cpp 先例，C4 的例外处理同形）：它只认识
// loader/scene 的概念，因此能被 tests 目标直接链接（CMakeLists 的 tests 源列表里
// 有 scene.cpp），load/refit 的行为可以逐条单测。Win32 那一半（按键、拖放消息）
// 留在 win32_window.cpp，由窗口冒烟与产品方肉眼门兜底。
//
// 与 loader 的分工：loadModel/drawModel（M5.4）管"一个模型怎么读进来、怎么画"；
// 这里管"哪个模型在画面上、失败了画面不许空"。失败保留旧模型是 A1（半加载比
// 没有更糟）在 app 层的对应物：看不见模型比看见错误更糟，但看见**空白**比两者都糟。
#include <filesystem>
#include <memory>
#include <string>

#include "app/cmdline.h"      // AppOptions（buildLightRig / resetLights / shadeHudLine 的原始输入）
#include "app/view_mode.h"    // ViewMode / planView（planFrame 组合着色与视图，M6.5 机制不动）
#include "loader/model.h"
#include "math/mat.h"
#include "render/lights.h"    // LightRig / MaterialShade / litDefaultMaterialShade
#include "render/pipeline.h"  // VertexUniforms / FragmentUniforms / setNormalMatrix / shader fn 类型
#include "scene/camera.h"
#include "scene/mesh.h"

namespace app {

// M6.6：着色模式（与 M6.5 的 ViewMode 正交 —— 视图管"看哪个缓冲/法线"，着色管"怎么算颜色"）。
// 默认 Phong（D19）。Unlit 必须逐字节复现 M4/M5 的老画面（app 通路的回归锚）。
enum class ShadeMode : uint8_t { Unlit, Gouraud, Phong };

// 着色模式 → "用哪个 VS + 哪个默认 FS + HUD 名字"。P101：默认 FS 只在这里写一份，
// renderFrame 把它喂给 planView 当 defaultFS，视图不覆写时原样透传 —— 不再在提交点
// 用三元值重述 planView 已经保证的事。
struct ShadePlan {
    sr::VertexShaderFn vertexShader;
    sr::FragmentShaderFn fragmentShader;   // 该模式的默认 FS（视图覆写前）
    const char* name;                      // "UNLIT"/"GOURAUD"/"PHONG"（ASCII，位图字体）
};
ShadePlan planShade(ShadeMode mode);
// 3 键循环：Phong → Gouraud → Unlit → Phong（从默认按一下就到 Gouraud，肉眼门要用）。
ShadeMode cycleShadeMode(ShadeMode mode);
ShadeMode parseShadeMode(const std::string& s);   // parseCmdline 已校验；未知 defensive 回 Phong

// M6.6（控制器 (d)1）：把"着色模式"与"视图"组合成**一份**帧计划，VS 与 FS 成对从这里出。
// 此前 renderFrame 从 shadePlan 取 VS、从 planView 取 FS —— "模式"在 app 层裂成两个旋钮。
// planFrame 内部调 planShade + planView（M6.5 视图机制原样不动），提交点只消费这一份：
// vertexShader 与 fragmentShader 永远来自同一个计划，不会各改各的。drawModel 的两个
// override 接缝（vsOverride/fsOverride）也由这一份成对喂入。
struct FramePlan {
    sr::VertexShaderFn vertexShader;        // 着色模式的 VS
    sr::FragmentShaderFn fragmentShader;    // 视图覆写后的 FS（无覆写 = 着色默认 FS）
    sr::DebugViewSink::View sink;           // 帧末 sink（M6.5）
    // M8.6：旧字段 viewName 删除。HUD 第二行的视图名现在由 app::viewHudLabel(view, backendB)
    // 产生——TILEBIN 在 Backend A 下要追加 "NO BINS"，这不是 planFrame 知道的输入；
    // 保留一个只有测试读的副本正是 P101 删除"休眠覆写 bool"时消灭的失效类别。
};
FramePlan planFrame(ShadeMode shade, ViewMode view);

// 程序生成的兜底立方体（model == nullptr 时的 M2–M4 老画面）。进程内单例，与
// goldenCheckerTexture 同一条纪律：窗口里看到的兜底模型与测试里断言的是同一个对象。
// makeCube/applyPositionColors 都是 core，本 TU 仍不含 Win32。
const sr::Mesh& fallbackCube();

struct SceneState {
    std::unique_ptr<sr::LoadedModel> model;   // nullptr = 画程序生成的立方体（M2–M4 的老画面）
    sr::OrbitCamera camera;
    float nearPlane = 0.1f;
    float farPlane = 100.0f;
    // fitEnabled 只门控"载入成功后的**自动** refit"（由调用方检查）；F 键是显式手动
    // 请求，总是 refit。--no-fit 的语义是"载入后不自动调整相机"（usage 原文），
    // 不是"禁止 fit"—— 按 F 的人在抱怨模型太大/出屏，不是在请求被拒绝。
    bool fitEnabled = true;
    std::string errorLine;   // 空 = 无错误；成功载入清空；失败写新值（HUD 第二行整行给它）
    std::string modelLabel = "CUBE";   // HUD 用：文件名（UTF-8）或 "CUBE"，跟着画面上的模型走
    // 最近一次**可信**请求载入的路径（过了 .obj 后缀守卫；R 重载"同一个 path"用，内容级
    // 失败后也可重试）。坏后缀/空路径不覆盖它（P26/P27：R 不该重试一个后缀永远不会变好的
    // 请求）。empty = 从未有过可信请求。
    std::filesystem::path requested;

    // ---- M6.6：光照的单一真源（Ruling 97）----
    // rig 是 app 层**唯一**的 LightRig：renderFrame 的两个阶段都从它取指针，绝不在别处
    // 再建第二份。于是 test_scene 能断言 vu.lights == fu.lights == &scene.rig —— 把
    // "调用方把同一个对象挂到两个阶段"从约定变成可测的不变式（M6.1 的 RecordingBackend
    // 只证明了 drawModel 拷贝一致，证明不了调用方）。
    sr::LightRig rig;
    // R99：启动基线 = 由 AppOptions 构造出来的那个 rig（命令行给的值；没给才是内置默认）。
    // 0 键与 R 重载都恢复**它**，不是内置默认 —— 用户 --key-intensity 2 是明确意图，
    // 按 0 撤销的是自己的按键调整，不该把命令行抹掉。initSceneLighting 在载入时快照。
    sr::LightRig baselineRig;
    // 程序几何（model == nullptr）的逐帧材质：litDefaultMaterialShade 的副本（D15）。
    // 导入模型由 drawModel 逐组覆写，不用这一份。
    sr::MaterialShade proceduralMat = sr::litDefaultMaterialShade();
    ShadeMode shade = ShadeMode::Phong;
    // P98：setNormalMatrix 的 bool 返回从此有消费者 —— 奇异 ⇒ 置位，HUD 第三行显示
    // "NM DEGENERATE"（"该看到什么必须在画面上"；helper 的 stderr 在窗口会话里会被藏住）。
    bool normalMatrixDegenerate = false;
    // 点光位置是否来自 --point-pos（true ⇒ 世界固定；false ⇒ 每帧跟随 camera.eye()，D5）。
    bool pointPosFromCmdline = false;
    // 物体模型矩阵。今天恒为单位阵（旋转在轨道相机），但持有在这里让"奇异 model ⇒
    // normalMatrixDegenerate"这条路径可被单测触达，也给将来逐帧变化的 model 一个家。
    sr::Mat4 modelMatrix = sr::Mat4::identity();

    // 成功：换上**新建**的模型、清 errorLine、更新 label，返回 true。
    // 失败：旧 model 原样保留（先建新的再换指针，绝不先 reset()），只写 errorLine。
    // 两道守卫：入口守 .obj 后缀（大小写不敏感，argv 与拖放共用，非 .obj ⇒ 错误行，
    // 不静默忽略，A4）；loadModel 成功后守**零面**（评审 Important 1：loader 问"解析
    // 对了吗"——零面文件解析意义上合法；app 问"画面有没有东西可看"——零三角形 ⇒
    // 空屏，所以在这里判失败）。自动 refit 不在这里做 —— load 不知道窗口尺寸，
    // 由调用方在成功后按 fitEnabled 决定 refit(w,h)。
    bool load(const std::filesystem::path& obj);

    // 按当前窗口尺寸重 fit：动 distance/target/near/far 与 dolly 的夹钳区间
    // （min/maxDistance，Ruling 73：fit 是 distance 的第二个写者，夹钳必须知道 fit 的
    // 尺度）；yaw/pitch 从当前相机继承（fitCamera 的保证，D15：按 F 的人不是为了被
    // 重置视角）。model == nullptr 或退化包围盒 ⇒ 不动作（六个字段一个都不碰）。
    void refit(int width, int height);

    // 0 键（R99）：两盏灯强度 + 衰减开关恢复**启动基线** baselineRig（= 命令行构造的 rig）。
    // 内置默认只在"命令行什么都没给"时作为基线出现，不再是任何按键的直接目标。
    // 只恢复可按键步进的三个量（keyIntensity/pointIntensity/attenuate）；颜色/方向/半径/
    // 视点相关项不动（eyeWorld/pointPosWorld 每帧由 prepareFrameUniforms 刷新）。
    void resetLights();
};

// 从命令行原始值（sRGB 域）组装 LightRig：颜色经 decodeLightColor 解码**一次**（D5），
// keyDir 归一化，pointPos/eyeWorld 取 cam.eye()（--point-pos 覆盖 pointPos），
// attenuateRadius 默认 = bounds.radius()*3（空盒/退化 ⇒ 1.0，Ruling 49），
// 且 P97：radius 恒 >0（解析层已拒 <=0，这里再夹一道，绝不让 0 到达 shading.h 的除法）。
sr::LightRig buildLightRig(const AppOptions& o, const sr::BBox& bounds, const sr::OrbitCamera& cam);

// D24：强度**加法**步进 ±delta，夹到 [0,3] ⇒ 0 可达（"只留一盏灯"真能按出来）。
// 乘法步进永远到不了 0，且上/下不对称 —— 那是第一版的错误。
void stepIntensity(float& value, float delta);

// 组装一帧的 uniforms（Ruling 97 的可测接缝）：先刷新 rig 的视点相关项（eyeWorld，
// 以及非 --point-pos 时的 pointPosWorld），再填 model/view/proj/normalMatrix，并把
// vu.lights/fu.lights 都指向 &scene.rig、vu.mat/fu.mat 都指向 &scene.proceduralMat。
// normalMatrix 走 setNormalMatrix（P91 单一实现），其成败记进 scene.normalMatrixDegenerate（P98）。
// 采样/贴图/baseColor 由各提交分支自己填（那是 app 全局旋钮，不属于场景状态）。
void prepareFrameUniforms(SceneState& scene, int width, int height,
                          sr::VertexUniforms& vu, sr::FragmentUniforms& fu);

// D10：HUD 第三行。光色被 sRGB 解码过一次 ⇒ **输入值与线性值都显示**（只显示一个会让人
// 算错期望）。强度取 rig 的当前值（按键步进后的活值），颜色原始值取 AppOptions。
// normalMatrixDegenerate ⇒ 追加 "NM DEGENERATE"。纯字符串组装，可单测。
std::string shadeHudLine(const AppOptions& o, const SceneState& scene);

// P110（M6.9 从 main.cpp 移入）：载入入口与光照组装本来住在 Win32 TU（main.cpp），
// 单测够不着，"失败载入不复位光/模式"只能靠肉眼门。它们只碰 scene/load/printf/refit
// 与 buildLightRig/parseShadeMode（全在本 TU 已有），不含 Win32 ⇒ 移进来变成可测单元。
// 行为逐字保留（见 main.cpp 调用点），移动本身不改语义。
bool loadObjIntoScene(SceneState& scene, const std::filesystem::path& objPath, int width,
                      int height);
void initSceneLighting(SceneState& scene, const AppOptions& o);
// R/拖放共用的"重载 + 条件重应用光照"门（P103）：**只有成功载入才** initSceneLighting。
// 失败的载入没有换模型，不得把用户步进过的光强/切过的着色模式抹回命令行值。
// 收进一个函数让这道门可被单测钉住（此前是 main.cpp 里两处重复的 if）。
void reloadObjScene(SceneState& scene, const AppOptions& o, const std::filesystem::path& objPath,
                    int width, int height);

// 修复轮 1 · 评审 Important #1：`--dense` 在画时 HUD 第二行的模型标签必须是 "DENSE"。
// modelLabel 的字段注释写着"跟着画面上的模型走"（scene.h 的 SceneState::modelLabel），
// 而 dense 分支不改 scene.model（仍为 nullptr），照默认值显示 "CUBE" ⇒ 标签撒谎——
// M7 的 BACK 位、R-P19 与它是同一条"标签不许撒谎/静默忽略比报错危险"规矩的三兄弟。
// 赋值收在**被 tests 链接的本 TU**（main.cpp 不在 tests 链接范围），于是"删掉赋值"被
// dense_scene_hud_label_says_dense_not_cube 断言级抓到，肉眼验收不再是这条规矩的唯一
// 守门人。denseTriangles==0 时一个字段都不碰（立方体/OBJ 路径的标签归各自管）。
void setDenseFixtureLabel(SceneState& scene, const AppOptions& o);

// M9：`--flat` 在画时 HUD 第二行的模型标签 = "FLAT"（理由与 setDenseFixtureLabel 同）。
void setFlatFixtureLabel(SceneState& scene, const AppOptions& o);

// R-P21b（M8.1 补波，评审）：HUD 第一行的 BACK 位 = "B 键真的改了画面"。只有程序立方体
// 兑现这个承诺：drawModel 自建 PipelineState 用默认 cull、不读 g_showBackfaces（设计 §8 Q2，
// 带 --obj 不亮的既有判例）；--dense 夹具同样硬编 backfaceCull=true（dense_scene.cpp）⇒
// 按 B 画面不动，此时亮 BACK 就是标签撒谎。判定抽成纯函数收进**本 TU**（shadeHudLine /
// timingHudLine / prepareFrameUniforms 的先例：main.cpp 不在 tests 链接范围，抽出来
// "删掉 dense 排除"才可被单测抓红，而不是只靠窗口肉眼门）。main.cpp 只调它拼字符串。
bool backfaceHudBit(bool modelLoaded, bool denseActive, bool showBackfaces);

// M8.6（spec D11/G3）/M9：窗口里 N 键的后端梯子。状态 = 后端模式 + 请求线程数
//（0 = auto/all）。纯函数收在可单测的 TU；main.cpp 只负责把结果写回 globals 并调 setThreads。
// 梯子固定 A → B@1 → B@2 → B@4 → B@auto → A；C 是 CLI-only，按 N 从 C 回 A（off-ladder reset，
// 不新增第七档，M9 spec §3.5）。M9 的 C 不改变 M8 的 A/B 梯子。
struct BackendChoice {
    BackendMode mode = BackendMode::A;
    unsigned threads = 0;
};
BackendChoice nextBackendChoice(BackendChoice current);

// HUD 第一行的后端标签。A 下线程数无意义 ⇒ 只写 "BACKEND A"；B/C@0 写 "THR auto"——
// 写 "THR 0" 会让"用满逻辑核"看起来像"零线程"（标签不许撒谎）。
std::string backendHudTag(BackendChoice choice);

// M10：窗口 HUD 第一行的 SSAA 档位标签（"SSAA 1X"/"SSAA 2X"/"SSAA 4X"）。
// 1× 也显示——窗口里"关着"是用户需要读到的状态；非法值只可能来自 bug，显示 "?"。
std::string ssaaHudTag(int factor);

// B 键的回显（M8.6/C2）：dense 夹具硬编 backfaceCull=true、不读 g_showBackfaces，
// 所以在 dense 下按 B 画面不会变；文案必须说出来，不能只写"只作用于程序立方体"。
std::string backfacesToggleMessage(bool enabled, bool denseActive);

// M7.6：分阶段耗时的 HUD 文本。M8.5 起格式为
// "TIMING V … C … S … R … T … ms  CPU … ms"：前五段是 drawRange 的四段划分 + 总时间，
// 尾段 CPU = msRasterCpu（spec D9 的聚合 CPU 时间，rasterCpu / R ≈ 有效并行度）。
// 纯字符串组装（shadeHudLine 先例：main.cpp 只负责画），空 FrameStats 也是合法输入 ——
// HUD 在 stats 还没写时也得能画。口径见 scene.cpp 定义处注释（与 --bench 表一致）。
std::string timingHudLine(const sr::FrameStats& stats);

}  // namespace app
