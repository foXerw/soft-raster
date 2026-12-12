cmake_minimum_required(VERSION 3.24)
project(soft_raster VERSION 0.0.1 LANGUAGES CXX)

# ---------------------------------------------------------------------------
# 全局约定（对应设计文档 §5 的 C1 / C1′ / C2 / C3）
#   - C++20，不启用编译器扩展（-std 而非 -std=gnu++）
#   - 构建期不联网：本文件不出现 FetchContent；find_package(Threads) 只在本机查找线程库、不联网
#   - MSVC 是主路径；g++ 侧用 -DSR_BUILD_APP=OFF 只构建核心库与测试
# ---------------------------------------------------------------------------
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(SR_BUILD_APP "Build the Win32 application target" ON)
option(SR_BUILD_TESTS "Build the unit/golden test targets" ON)
# M9：AVX2 只作用于 SIMD 内核 TU（simd_pixel.cpp），不给全局 /arch:AVX2 或 -mavx2。
# A/B 的标量 TU 代码生成必须不变（A/B 锚与 golden 在两个构建下都要过）。
option(SR_SIMD_AVX2 "Build Backend C SIMD kernel with AVX2" OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "" FORCE)
endif()

# 线程支持（R-P8，M8 Task 0.3）：真实需求来自 std::thread——目前是测试里的并发用例，
# M8 Task 3.1 起 core 的线程池也会用它。core 现有的 std::atomic 计数器不需要这条：
# 无锁的 atomic<int64_t> 在 MSVC 与 g++ 两侧都不必链线程库（旧注释把因果记错了）。
# find_package(Threads) 只在本机查找（上方约定"不联网"不被打破：它不下载任何东西）。
# 挂 core 的 PUBLIC 上，app/tests 随 core 自动拿到，Task 3.1 建线程池时不必再碰链接配置。
find_package(Threads REQUIRED)

# 头文件根目录 = src/，因此源码内写成 #include "render/color.h" 这种形式。
add_library(soft_raster_core STATIC
  src/version.cpp
  src/render/color.cpp
  src/render/render_target.cpp
  src/render/patterns.cpp
  src/loader/bmp_writer.cpp
  src/loader/tga_writer.cpp
  src/loader/mtl.cpp
  src/loader/obj.cpp
  src/render/overlay_font.cpp
  src/render/raster_scalar.cpp
  src/render/sink.cpp
  src/render/viewport.cpp
  src/render/clipping.cpp
  src/render/triangle_setup.cpp
  src/render/builtin_shaders.cpp
  src/render/render_backend.cpp
  src/render/texture.cpp
  src/render/sampler.cpp
  src/scene/mesh.cpp
  src/scene/golden_scene.cpp
  src/render/wireframe.cpp   # M7.1：屏幕空间线步进器（新文件必须手工列，core 不用 GLOB）
  src/scene/dense_scene.cpp   # M8.1：密集 overdraw 夹具几何（纯 std，无 Win32，守 C4）
  src/scene/flat_scene.cpp    # M9：--flat 分层四边形夹具（像素/覆盖主导）
  src/render/thread_pool.cpp   # M8.3：固定大小线程池（非模板部分；Threads::Threads 已在 R-P8 链上）
  src/render/tile_bin.cpp   # M8.4：几何产物 arena + 每 tile 提交顺序列表（新文件必须手工列，理由见 tests 侧注释）
  src/render/backend_b.cpp   # M8.4：tiled 后端（分箱 + tile pass）；geometry_pass.h 是 header-only，不加 .cpp 条目
  src/render/backend_c.cpp   # M9：tiled + 8×8 微 tile 的 SIMD 后端
  src/render/simd_pixel.cpp  # M9：SSE2 覆盖/深度/属性（Task 6 的 AVX2 只编译本 TU）
  src/render/ssaa.cpp        # M10：线性 box resolve + 内部/输出双目标（无 Win32）
)
target_include_directories(soft_raster_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(soft_raster_core PUBLIC Threads::Threads)

# M9：AVX2 只编译 simd_pixel.cpp（源文件级 flags），A/B 的标量 TU 不受影响。
if(SR_SIMD_AVX2)
  if(MSVC)
    set_source_files_properties(src/render/simd_pixel.cpp PROPERTIES
      COMPILE_OPTIONS "/arch:AVX2" COMPILE_DEFINITIONS "SR_SIMD_AVX2")
  else()
    set_source_files_properties(src/render/simd_pixel.cpp PROPERTIES
      COMPILE_OPTIONS "-mavx2" COMPILE_DEFINITIONS "SR_SIMD_AVX2")
  endif()
endif()

# 项目版本与构建配置要能被代码读到：性能表与 golden 都必须能归因到具体构建。
# SR_BUILD_CONFIG 用 $<CONFIG> 而不是靠 NDEBUG 猜 —— 多配置生成器下 NDEBUG 只在
# Release 与 RelWithDebInfo 都有定义，靠它区分会把两种构建标成同一个名字。
target_compile_definitions(soft_raster_core PRIVATE
  SR_VERSION="${PROJECT_VERSION}"
  SR_BUILD_CONFIG="$<CONFIG>"
)

if(MSVC)
  # /utf-8 是必需的：源码注释里有中文，默认代码页会把它读成乱码并触发 C4819。
  target_compile_options(soft_raster_core PRIVATE /W4 /utf-8 /MP /EHsc)
endif()
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  # -ffp-contract=off：见 C1′。GCC 默认 fast 会把插值融合成 FMA，与 MSVC 结果不同。
  target_compile_options(soft_raster_core PRIVATE -Wall -Wextra -ffp-contract=off)
endif()

# ---------------------------------------------------------------------------
# 图片加载（C2 的落点）：第三方头只出现在这一个目标里。
#   - soft_raster_core 不链接它，因此 core 无法感知 stb（grep 检查见 M4 notes）
#   - app 与 tests 各自链它一次，避免把 image_stb.cpp 抄进两个源文件列表
# ---------------------------------------------------------------------------
add_library(soft_raster_loader STATIC
  src/loader/image_stb.cpp
  src/loader/image_tga.cpp
  src/loader/model.cpp
  src/loader/obj_scene.cpp   # M5.7 锚 3 场景：要 LoadedModel，所以进 loader 不进 core（C4）
)
target_link_libraries(soft_raster_loader PUBLIC soft_raster_core)
target_include_directories(soft_raster_loader PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_include_directories(soft_raster_loader PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
if(MSVC)
  target_compile_options(soft_raster_loader PRIVATE /W4 /utf-8 /MP /EHsc)
endif()
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  target_compile_options(soft_raster_loader PRIVATE -Wall -Wextra -ffp-contract=off)
endif()

# ---------------------------------------------------------------------------
# 测试
#   每个 tests/unit/*.cpp 都必须直接列进 add_executable 的源文件列表：
#   harness 靠静态初始化自注册，若把测试做成静态库，链接器会把"没人引用"的
#   整个翻译单元丢掉，于是那个文件里的用例静默地一条都不跑。
# ---------------------------------------------------------------------------
if(SR_BUILD_TESTS)
  enable_testing()
  add_executable(soft_raster_tests
    tests/harness.cpp
    tests/main.cpp
    tests/unit/test_smoke.cpp
    tests/unit/test_version.cpp
    tests/unit/test_color.cpp
    tests/unit/test_render_target.cpp
    tests/unit/test_patterns.cpp
    tests/unit/test_bmp.cpp
    tests/unit/test_overlay_font.cpp
    tests/unit/test_vec.cpp
    tests/unit/test_mat.cpp
    tests/unit/test_transform.cpp
    tests/unit/test_plane_eq.cpp
    tests/unit/test_raster_scalar.cpp
    tests/unit/test_mesh.cpp
    tests/unit/test_bbox.cpp
    tests/unit/test_viewport.cpp
    tests/unit/test_clipping.cpp
    tests/unit/test_triangle_setup.cpp
    tests/unit/test_pipeline_integration.cpp
    tests/unit/test_draw_range.cpp
    tests/unit/test_interpolate.cpp
    tests/unit/test_depth.cpp
    tests/unit/test_vertex_color.cpp
    tests/unit/test_sink.cpp
    tests/unit/test_camera.cpp
    tests/unit/test_fit.cpp
    tests/unit/test_input.cpp
    tests/unit/test_texture.cpp
    tests/unit/test_sampler.cpp
    tests/unit/test_sampler_bilinear.cpp
    tests/unit/test_sampler_mip.cpp
    tests/unit/test_texture_pipeline.cpp
    tests/unit/test_texture_gen.cpp
    tests/unit/test_golden_scene_textured.cpp
    tests/unit/test_image_stb.cpp
    tests/unit/test_image_tga.cpp
    tests/unit/test_tga_writer.cpp
    tests/unit/test_mtl.cpp
    tests/unit/test_obj.cpp
    tests/unit/test_obj_golden.cpp
    tests/unit/test_model.cpp
    tests/unit/test_scene.cpp
    tests/unit/test_lit_shaders.cpp   # M6.1：plumbing；M6.3/M6.4 的 lit shader 用例也进这里
    tests/unit/test_shading.cpp       # M6.2：光照本体的解析单测（D20）
    tests/unit/test_golden_lit.cpp    # M6.8：lit golden 的量化断言与参考图守卫
    tests/golden/golden.cpp
    src/app/cmdline.cpp
    tests/unit/test_cmdline.cpp
    # M5.6：scene.cpp 不含 Win32（cmdline.cpp 先例），load/refit 的行为直接单测。
    src/app/scene.cpp
    # M6.5：view_mode.cpp 不含 Win32（同一先例），视图路由表直接单测（D23）。
    src/app/view_mode.cpp
    tests/unit/test_view_mode.cpp
    tests/unit/test_wireframe.cpp   # M7.1：漏列不会报错，只会让这个 TU 静默贡献 0 条用例
    tests/unit/test_dense_scene.cpp   # M8.1：密集夹具几何（同样必须手工列，理由同上）
    tests/unit/test_thread_pool.cpp   # M8.3：线程池行为契约（同样必须手工列，理由同上）
    tests/unit/test_tile_bin.cpp   # M8.4：分箱容器的保序/不漏/不重（同样必须手工列，理由同上）
    tests/unit/test_flat_scene.cpp   # M9：--flat 分层四边形夹具（同样必须手工列，理由同上）
    tests/unit/test_simd_pixel.cpp   # M9：SSE2 覆盖/深度 vs 标量（同样必须手工列，理由同上）
    tests/unit/test_ssaa.cpp         # M10：线性 resolve / SsaaTarget 尺寸与别名（同样必须手工列）
    tests/unit/test_backend_parity.cpp   # M8.4：A vs B@1 逐字节 parity（漏列 ⇒ 静默 0 条，Step 4 用 --only 确认真跑）
  )
  target_link_libraries(soft_raster_tests PRIVATE soft_raster_core soft_raster_loader)
  target_include_directories(soft_raster_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
  # golden 参考图的路径由这里注入：CTest 的 cwd 是 build/，相对路径会指错地方。
  target_compile_definitions(soft_raster_tests PRIVATE SR_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

  if(MSVC)
    target_compile_options(soft_raster_tests PRIVATE /W4 /utf-8 /MP /EHsc)
  endif()

  # g++ 侧把运行时静态链进测试可执行文件。原因：这台机器上 PATH 同时有 Git 的
  # /mingw64/bin 与 MSYS2 的 /c/msys64/ucrt64/bin，动态链接出来的 exe 会去找
  # libstdc++-6.dll / libgcc_s_*-1.dll，而 CTest 起进程用的是 Windows PATH —— 找不到时
  # 症状是 CTest 报 **Timeout**（进程根本没能启动），非常容易误判成测试里死了循环。
  # -static 之后没有外部运行时 DLL，两侧都能跑。
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_link_options(soft_raster_tests PRIVATE -static)
  endif()

  add_test(NAME unit COMMAND soft_raster_tests)

  # golden 测试在 Task 3.5 注册（届时 assets/golden/ 才有参考图）。
endif()

# ---------------------------------------------------------------------------
# 应用（Win32 + GDI）。只有 src/app/main.cpp 存在时才创建目标 —— 它在 Task 0.6
# 出现，这样前几个任务可以独立配置通过。
# ---------------------------------------------------------------------------
if(SR_BUILD_APP AND WIN32 AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/app/main.cpp)
  file(GLOB SR_APP_SOURCES CONFIGURE_DEPENDS src/app/*.cpp)
  add_executable(soft-raster ${SR_APP_SOURCES})
  target_link_libraries(soft-raster PRIVATE soft_raster_core soft_raster_loader)
  target_compile_definitions(soft-raster PRIVATE SR_VERSION="${PROJECT_VERSION}")
  set_target_properties(soft-raster PROPERTIES
    VS_DEBUGGER_WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
  if(MSVC)
    target_compile_options(soft-raster PRIVATE /W4 /utf-8 /MP /EHsc /Zi)
  endif()
  # shell32（M5.6）：CommandLineToArgvW（UTF-8 argv 桥，D18）与 DragAcceptFiles/
  # DragQueryFileW/DragFinish（拖放 .obj）。
  target_link_libraries(soft-raster PRIVATE user32 gdi32 shell32)
endif()
