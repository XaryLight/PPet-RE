# PPet - C++ 移植版
# 构建配置。
#
# 说明：
#   - 本 CMakeLists 聚焦「模型后端」这一层，渲染层与窗口层的实现由主协调者提供，
#     因此对尚未存在的源文件做了存在性判断，缺失时用占位实现顶上，
#     保证任何阶段都能 configure / build 成功。
#
# 【C++23】cmake_minimum_required 从 3.16 提到 3.20：CMake 从 3.20 才认识
# CXX_STANDARD=23 / cxx_std_23（3.16 只到 20）。CLion 自带 CMake 与主流发行版
# 均 ≥3.20，升级无感。
cmake_minimum_required(VERSION 3.20)
project(PPet LANGUAGES C CXX)

# ---------------------------------------------------------------------------
# 源码树一致性自检
#
# 背景：34da636 起目录调整为 src/{ui,tools} + api/。若本地只更新了部分文件
# （典型：CMakeLists.txt 停在旧版、src/ 已换成新版，或反之），configure 会抛出
# 一串 "Cannot find source file" / "No SOURCES given to target"，从报错本身很难
# 看出其实是版本不同步。这里在最前面给出可读的中文诊断。
#
# 注意：旧版 CMakeLists.txt 不含本段检查，因此它无法自检；那种情况请用
#       tools/check_sync.ps1 诊断，或直接同步到 origin/main。
# ---------------------------------------------------------------------------
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/tools/core/Log.cpp")
    message(FATAL_ERROR
        "源码目录结构与本 CMakeLists.txt 不匹配：找不到 src/tools/core/Log.cpp。\n"
        "本仓库自 34da636 起要求目录结构为 src/{ui,tools} + api/。\n"
        "常见原因：只更新了部分文件，或本地 src/ 目录未随仓库一起更新。\n"
        "修复（PowerShell）：\n"
        "  git fetch origin\n"
        "  git stash push -m ppet-local-backup\n"
        "  git reset --hard origin/main\n"
        "  Remove-Item -Recurse -Force cmake-build-debug\n"
        "然后重新 configure。也可运行 tools/check_sync.ps1 自动诊断。")
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/core" OR
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/model" OR
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/platform")
    message(WARNING
        "检测到旧目录 src/core、src/model 或 src/platform 仍存在。34da636 起这些目录"
        "已迁至 src/tools/ 与 api/，残留目录不会参与构建，确认其中没有你的本地文件后建议删除。")
endif()

# ---------------------------------------------------------------------------
# C++23 标准
#
# 为什么升级（不只是改个数字，代码里确实用到了 C++23/20 的现代设施）：
#   - std::source_location  —— 日志自动带上「文件:行号:函数」，无需手写 __FILE__；
#   - std::string::contains —— 替代 find(...) != npos，语义直白；
#   - std::to_underlying    —— 枚举转底层类型，不再 static_cast<int> 猜类型；
#   - std::unreachable      —— 标记逻辑上不可能到达的分支，帮助优化器与静态分析；
#   - std::expected / std::span 等按编译器可用性可选启用。
#
# 编译器下限：GCC 11 / Clang 14 / MSVC 19.32（VS 2022 17.2+）/ llvm-mingw clang 17+。
# 注意 libstdc++ 的差异：std::format 在 GCC 13 才落地、std::ranges::to 在 GCC 14，
# 为保证「Linux GCC 11 + Windows llvm-mingw(libc++)」都能一次编译通过，
# 跨平台代码只用上面这批广泛实现的特性，不依赖 <format> / <expected>。
# ---------------------------------------------------------------------------
if(NOT "cxx_std_23" IN_LIST CMAKE_CXX_COMPILE_FEATURES)
    message(FATAL_ERROR
        "当前编译器（${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}）"
        "或 CMake（${CMAKE_VERSION}）不支持 C++23。\n"
        "本项目要求 C++23：请升级到 GCC 11+ / Clang 14+ / MSVC 19.32+ / "
        "llvm-mingw clang 17+，并使用 CMake 3.20+。")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# 每个目标显式声明所需标准，避免第三方子目录/工具目标自带较低标准时反向降级。
add_compile_definitions(PPET_CXX_STANDARD=23)
message(STATUS "PPet：使用 C++23（编译器 ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}）")

# 在一串候选路径里挑第一个真实存在的文件，结果写回 OUT_VAR（找不到则写空串）。
#
# 为什么不用 find_library()/find_file()：
#   这两个命令受 CMAKE_FIND_ROOT_PATH 影响。交叉编译时若设置了
#   CMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY，搜索路径会被前缀到 sysroot 下，
#   于是「SDK 文件明明躺在源码目录里，find_library 却说找不到」。
#   Cubism SDK 恰恰是用户自己放进源码目录的，必须绕开这层改写。
function(ppet_pick_first_existing OUT_VAR)
    foreach(_p IN LISTS ARGN)
        if(_p AND EXISTS "${_p}")
            set(${OUT_VAR} "${_p}" PARENT_SCOPE)
            return()
        endif()
    endforeach()
    set(${OUT_VAR} "" PARENT_SCOPE)
endfunction()

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "构建类型" FORCE)
endif()

# ---------------------------------------------------------------------------
# Live2D Cubism 后端（可选）
#   - PPET_WITH_CUBISM      ：使用真实 Cubism SDK for Native（需自行下载）
#   - PPET_WITH_CUBISM_STUB ：使用仓库内置的 Cubism Core 桩（无需 SDK，仅供
#                             无 SDK 环境下验证 UI / 构建链路，不能加载真实模型）
#   两者都不开时，加载 Live2D 模型会给出「请启用 Cubism SDK」的友好提示。
#
# 自动识别：只要在 api/live2d/csdk/（或 third_party/Cubism/Core/）下检测到
# Live2DCubismCore.h，就自动开启真实 SDK 后端，无需手工传 CMake 选项。
# ---------------------------------------------------------------------------
# 区分「用户显式写了 -DPPET_WITH_CUBISM=ON/OFF」与「option() 的默认值 OFF」。
#
# 背景：option() 与 -D 传参在 CMakeCache.txt 里长得一模一样（都是 FOO:BOOL=OFF），
# 所以之前无法判断用户到底有没有明确关闭，只能一律 FORCE 覆盖 —— 结果就是
# 用户明明在 CLion 的 CMake options 里写了 -DPPET_WITH_CUBISM=OFF，
# 仍然被自动检测改成 ON，程序照样去链接 Cubism。
#
# 办法：在调用 option() 之前先问缓存里有没有这个变量。
#   - 命令行 -D 会在处理 CMakeLists.txt 之前就写入缓存 → 此时 CACHE{} 已定义；
#   - 首次 configure 且用户没传 -D → 缓存里没有 → option() 才刚创建默认值。
#
# 注意：这一段必须写在 option() 之前。option() 自己也会创建缓存项，
# 放在它后面判断就永远是「显式指定」了。
if(DEFINED CACHE{PPET_WITH_CUBISM})
    set(_ppet_cubism_explicit TRUE)
else()
    set(_ppet_cubism_explicit FALSE)
endif()

option(PPET_WITH_CUBISM "启用 Live2D 后端：需自行下载 Cubism SDK for Native 并放入 api/live2d/csdk" OFF)
option(PPET_WITH_CUBISM_STUB "使用内置 Cubism Core 桩（无需 SDK，仅供测试/验证构建链路）" OFF)
option(PPET_CUBISM_AUTODETECT "自动检测本机 Cubism SDK 并启用 Live2D 后端（显式设置 PPET_WITH_CUBISM 时以显式值为准）" ON)
set(PPET_CUBISM_ROOT "" CACHE PATH
    "Cubism SDK Core 目录所在位置（可指向 Core 目录本身或其上层）")

# 自动检测：SDK 已解压到 api/live2d/csdk/ 时自动启用，避免用户漏配 CMake 选项。
# 用户的显式设置（-DPPET_WITH_CUBISM=OFF/ON）优先级更高，不会被这里覆盖。
if(NOT PPET_WITH_CUBISM AND NOT PPET_WITH_CUBISM_STUB
   AND PPET_CUBISM_AUTODETECT AND NOT _ppet_cubism_explicit)
    foreach(_auto_root
            ${PPET_CUBISM_ROOT}
            ${PPET_CUBISM_ROOT}/Core
            ${CMAKE_CURRENT_SOURCE_DIR}/api/live2d/csdk/Core
            ${CMAKE_CURRENT_SOURCE_DIR}/api/live2d/csdk
            ${CMAKE_CURRENT_SOURCE_DIR}/src/csdk/Core
            ${CMAKE_CURRENT_SOURCE_DIR}/src/csdk
            ${CMAKE_CURRENT_SOURCE_DIR}/third_party/Cubism/Core)
        if(_auto_root AND EXISTS "${_auto_root}/include/Live2DCubismCore.h")
            set(PPET_WITH_CUBISM ON CACHE BOOL "启用 Live2D 后端：需自行下载 Cubism SDK for Native 并放入 api/live2d/csdk" FORCE)
            message(STATUS "检测到 Cubism SDK（${_auto_root}），自动启用 Live2D 后端")
            break()
        endif()
    endforeach()
elseif(NOT PPET_WITH_CUBISM AND _ppet_cubism_explicit)
    message(STATUS
        "Live2D 后端：PPET_WITH_CUBISM 被显式设为关闭（命令行 -D 或既有构建缓存），"
        "已跳过 SDK 自动检测。想开启请传 -DPPET_WITH_CUBISM=ON")
endif()

# 统一开启严格警告，尽早暴露问题。
#
# 【按编译器区分】（报告 4.2.1）
#   - GCC/Clang：-Wall -Wextra，本项目日常开发的主力告警配置；
#   - MSVC：不认识 -Wall/-Wextra（会当作未知开关 D9002 忽略，甚至刷警告），
#     改用等价的 /W3。刻意不用 /W4：nlohmann/stb/Cubism 等 header-only 第三方
#     头会在每个包含它们的 TU 里产生海量告警，反而淹没真实问题（zlib 这类
#     独立目标已在下方单独 /w 关闭）。想临时提级可用 -D CMAKE_CXX_FLAGS=/W4。
if(MSVC)
    add_compile_options(/W3)
else()
    add_compile_options(-Wall -Wextra)
endif()

include_directories(${CMAKE_CURRENT_SOURCE_DIR})
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/third_party)

# OpenGL 库要先找出来：渲染层（Renderer.cpp）要直接调用 GL 入口点，
# 所以它所在的 ppet_model 目标得自己链接，不能依赖平台层间接传递。
find_package(OpenGL REQUIRED)
find_package(Threads REQUIRED)
# Log.cpp 用 std::mutex / std::this_thread::get_id 保证多线程日志整行原子写出。
# 全局链接 Threads，让所有编译了 Log.cpp 的目标（主程序与各个测试程序）都拿到线程库。
link_libraries(Threads::Threads)

# ---------------------------------------------------------------------------
# 跨平台依赖解析：GLFW / GLEW / X11
# 原则：
#   - 优先使用已安装的包（vcpkg / 系统包管理器 / pkg-config）。
#   - GLFW 缺失时自动用 FetchContent 从源码构建，保证仓库“开箱即编”，
#     不要求各平台手工安装。
#   - X11 是 Linux 专属，绝不在 Windows/macOS 上进入链接命令，
#     否则会出现 “unable to find library -lX11”。
# ---------------------------------------------------------------------------

# GLFW：窗口与输入。找不到系统包时回退到源码构建。
set(PPET_GLFW_TARGET "")
find_package(glfw3 QUIET)
if(TARGET glfw)
    set(PPET_GLFW_TARGET glfw)
elseif(TARGET glfw3)
    set(PPET_GLFW_TARGET glfw3)
else()
    find_library(PPET_GLFW_LIB NAMES glfw glfw3)
    if(PPET_GLFW_LIB)
        set(PPET_GLFW_TARGET ${PPET_GLFW_LIB})
        # find_library 只给出库文件路径，不含头文件目录。
        # 这里补一次头文件搜索，否则 #include <GLFW/glfw3.h> 可能找不到。
        find_path(PPET_GLFW_INCLUDE_DIR NAMES GLFW/glfw3.h)
        if(PPET_GLFW_INCLUDE_DIR)
            include_directories(${PPET_GLFW_INCLUDE_DIR})
            message(STATUS "GLFW 头文件目录：${PPET_GLFW_INCLUDE_DIR}")
        endif()
    else()
        include(FetchContent)
        FetchContent_Declare(glfw
            GIT_REPOSITORY https://github.com/glfw/glfw.git
            GIT_TAG 3.3.10
            GIT_SHALLOW ON)
        set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
        set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
        set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
        FetchContent_MakeAvailable(glfw)
        set(PPET_GLFW_TARGET glfw)
    endif()
endif()

# GLEW：OpenGL 扩展入口点加载。
# 注意：不使用 find_package(GLEW)。部分 MinGW / CMake 组合（如实测 CMake 4.2 +
# llvm-mingw）下，FindGLEW.cmake 在无法创建 GLEW::GLEW 导入目标时会直接报错
# （get_target_property() called with non-existent target "GLEW::GLEW"）。
# GLEW 在三大平台都以裸库名 “GLEW” 可用（Windows 为 -lGLEW，Linux 为 -lGLEW），
# 直接按库名链接即可，与原仓库行为一致，且对 find_package 的版本/环境差异免疫。
set(PPET_GLEW_TARGET GLEW)

# 工具链只提供「静态」libGLEW.a（无 glew32.dll / 导入库）。若不定义 GLEW_STATIC，
# <GL/glew.h> 会把 __glewXxx 声明为 __declspec(dllimport)，要求从 DLL 导入，
# 从而导致 Windows 链接期 “undefined symbol: __declspec(dllimport) __glewXxx”。
# 因此必须全局声明静态链接。该宏在 Linux 上基本无副作用（dllimport 修饰仅 Windows 生效）。
add_compile_definitions(GLEW_STATIC)

# X11：仅 Linux 需要（点击穿透、托盘透明抠图等）。
set(PPET_X11_LIBRARIES "")
if(UNIX AND NOT APPLE)
    find_package(X11 REQUIRED)
    set(PPET_X11_LIBRARIES ${X11_LIBRARIES})
endif()

# ---------------------------------------------------------------------------
# 模型后端静态库
# ---------------------------------------------------------------------------
set(PPET_MODEL_SOURCES
    src/tools/core/FileIO.cpp
    src/tools/core/Log.cpp
    src/tools/model/SkinnedMesh.cpp
    src/tools/model/BoneMotion.cpp
    src/tools/model/pmx/PmxParser.cpp
    src/tools/model/pmx/PmxModel.cpp
    src/tools/model/vrm/GltfParser.cpp
    # US-009：glTF 解析器按职责拆分（共享常量见 GltfParserDetail.hpp）。
    #   GltfJsonUtil.hpp  JSON 取值辅助（header-only）
    #   GltfUri.cpp       Base64 / data URI / 百分号解码 / 目录解析
    #   GltfAccessors.cpp 组件类型 / 归一化读取 / buffer view 绑定 / sparse 覆盖
    src/tools/model/vrm/GltfUri.cpp
    src/tools/model/vrm/GltfAccessors.cpp
    src/tools/model/vrm/VrmImage.cpp
    src/tools/model/vrm/VrmModel.cpp
    # US-010：VRM 后端按职责拆分（共享常量与辅助见 VrmModelDetail.hpp）。
    #   VrmModel.cpp             构造 / Load / Render / GPU 资源 / 视口
    #   VrmModel.Build.cpp       网格 / 场景图 / 骨骼节点收集 / 材质 / 内嵌动画
    #   VrmModel.Rig.cpp         morph / humanoid / 表情 / 弹簧骨链
    #   VrmModel.Update.cpp      动画 / 待机 / 视线 / 眨眼 / 弹簧骨 / 蒙皮矩阵
    #   VrmModel.Capabilities.cpp 动作 / 触摸 / 表情 / VRMA 加载 / 诊断信息
    src/tools/model/vrm/VrmModel.Build.cpp
    src/tools/model/vrm/VrmModel.Rig.cpp
    src/tools/model/vrm/VrmModel.Update.cpp
    src/tools/model/vrm/VrmModel.Capabilities.cpp
    src/tools/model/MotionRecognizer.cpp
)

# ---------------------------------------------------------------------------
# zlib（vendored）
# ---------------------------------------------------------------------------
# 用于 ZIP 模型包的解压（inflate）。源码随仓库提供（third_party/zlib），
# 这样 Windows 上无需用户自行安装 zlib 依赖。
add_library(ppet_zlib STATIC
    third_party/zlib/adler32.c
    third_party/zlib/compress.c
    third_party/zlib/crc32.c
    third_party/zlib/deflate.c
    third_party/zlib/gzclose.c
    third_party/zlib/gzlib.c
    third_party/zlib/gzread.c
    third_party/zlib/gzwrite.c
    third_party/zlib/infback.c
    third_party/zlib/inffast.c
    third_party/zlib/inflate.c
    third_party/zlib/inftrees.c
    third_party/zlib/trees.c
    third_party/zlib/uncompr.c
    third_party/zlib/zutil.c
)
target_include_directories(ppet_zlib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib)
# 第三方代码不参与本项目的严格告警，避免大量无关警告淹没真正的编译错误。
if(MSVC)
    target_compile_options(ppet_zlib PRIVATE /w)
else()
    target_compile_options(ppet_zlib PRIVATE -w)
endif()

# 渲染层实现（主协调者提供）。缺失时用测试桩顶上，保证库仍可链接。
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/tools/render/Renderer.cpp)
    list(APPEND PPET_MODEL_SOURCES
        src/tools/render/Renderer.cpp
        src/tools/render/Camera.cpp
        src/tools/render/RenderUtils.cpp
    )
else()
    message(STATUS "src/tools/render/Renderer.cpp 尚未提供，使用测试桩 RendererStub.cpp")
    list(APPEND PPET_MODEL_SOURCES tools/test_stubs/RendererStub.cpp)
endif()

# Live2D Cubism 后端：开启真实 SDK 或桩时，把 live2d 源编入模型库。
if(PPET_WITH_CUBISM OR PPET_WITH_CUBISM_STUB)
    list(APPEND PPET_MODEL_SOURCES
        api/live2d/Live2DModel.cpp
        # US-011：Live2D 后端按职责拆分（共享 GL 辅助与 Impl 见 Live2DModelDetail.hpp）。
        #   Live2DModel.cpp        生命周期与对外能力
        #   Live2DModel.Setup.cpp  模型 / 贴图 / 动作 / 参数初始化（含 stb_image 实现）
        #   Live2DModel.Update.cpp 参数栈提交 / 物理 / 视线 / 眨眼 / 口型
        #   Live2DModel.Render.cpp 绘制顺序 / 遮罩 / 混合状态 / GL 资源释放
        api/live2d/Live2DModel.Setup.cpp
        api/live2d/Live2DModel.Update.cpp
        api/live2d/Live2DModel.Render.cpp
        api/live2d/Live2DMotion.cpp
        api/live2d/Live2DManifest.cpp
        api/live2d/Live2DPhysics.cpp
        api/live2d/CubismCoreAdapter.cpp
    )
endif()
if(PPET_WITH_CUBISM_STUB)
    # 桩实现提供与真实 SDK 同名同签名的 csm* 函数。
    list(APPEND PPET_MODEL_SOURCES
        tools/test_stubs/CubismStub/CubismStubCore.cpp)
endif()

add_library(ppet_model STATIC ${PPET_MODEL_SOURCES})
target_include_directories(ppet_model PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
# 渲染层直接调用 gl* 入口点，链接关系对外 PUBLIC，
# 这样测试目标只要链 ppet_model 就自动拿到 GL。
target_link_libraries(ppet_model PUBLIC ${PPET_GLEW_TARGET} ${OPENGL_LIBRARIES})

# Live2D 后端的头文件目录 / 库 / 编译宏，按所选模式配置。
if(PPET_WITH_CUBISM AND PPET_WITH_CUBISM_STUB)
    message(FATAL_ERROR "PPET_WITH_CUBISM 与 PPET_WITH_CUBISM_STUB 不能同时开启")
endif()

if(PPET_WITH_CUBISM)
    # 真实 Cubism SDK for Native 的 Core 目录（只含 include/ 与 lib/）。
    #
    # 支持多个放置位置，按优先级查找，第一个命中的生效：
    #   1. api/live2d/csdk/Core            —— 推荐：把 SDK 的 Core 目录解压到这里
    #   2. api/live2d/csdk                 —— 直接把 Core 的内容解压到这个目录
    #   3. third_party/Cubism/Core  —— 旧位置，保持兼容
    #   4. 外部路径 -DPPET_CUBISM_ROOT=<dir> —— 指向 Core 目录或其上层
    #
    # 这样「把 SDK 解压到 src/ 下即可被自动识别」，无需手工配置头文件路径。
    set(_cubism_root_candidates
        ${CMAKE_CURRENT_SOURCE_DIR}/api/live2d/csdk/Core
        ${CMAKE_CURRENT_SOURCE_DIR}/api/live2d/csdk
        ${CMAKE_CURRENT_SOURCE_DIR}/src/csdk/Core
        ${CMAKE_CURRENT_SOURCE_DIR}/src/csdk
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/Cubism/Core
    )
    if(PPET_CUBISM_ROOT)
        list(INSERT _cubism_root_candidates 0 ${PPET_CUBISM_ROOT})
        list(INSERT _cubism_root_candidates 1 ${PPET_CUBISM_ROOT}/Core)
    endif()

    set(CUBISM_CORE_INCLUDE_DIR "")
    set(CUBISM_CORE_ROOT "")
    foreach(_root IN LISTS _cubism_root_candidates)
        if(EXISTS "${_root}/include/Live2DCubismCore.h")
            set(CUBISM_CORE_INCLUDE_DIR "${_root}/include")
            set(CUBISM_CORE_ROOT "${_root}")
            break()
        endif()
    endforeach()

    if(NOT CUBISM_CORE_INCLUDE_DIR)
        message(FATAL_ERROR
            "未找到 Live2DCubismCore.h。请把 Cubism SDK for Native 解压到 "
            "api/live2d/csdk/（即 api/live2d/csdk/Core/include/Live2DCubismCore.h 存在），"
            "或用 -DPPET_CUBISM_ROOT=<Core 目录> 指定位置。")
    endif()

    if(WIN32)
        # Cubism SDK 5 for Windows 提供两套产物：
        #   静态库 lib/windows/x86_64/<VS版本号>/Live2DCubismCore_{MT,MD}.lib
        #   动态库 dll/windows/x86_64/Live2DCubismCore.dll + 同名 .lib 导入库
        #
        # 【为什么 MinGW 必须优先用 DLL】
        #   静态库是用 MSVC 编译的，内部引用了一批 MSVC CRT 专有符号
        #   （__security_cookie / __GSHandlerCheck / __imp___stdio_common_* 等），
        #   并通过 .drectve 里的 /DEFAULTLIB:"MSVCRT" 与 OLDNAMES 指令
        #   告诉链接器如何接 CRT。
        #   GNU ld（mingw-w64 / llvm-mingw 用的是 lld）无法完整解析这些指令，
        #   会出现两类错误：
        #     1) 缺少 __security_cookie 等符号 → undefined reference；
        #     2) SDK 的 lib 里同时存在 PlatformLogger.c 与 PlatformLogger_Win.c
        #        两套互斥实现（都定义 __local_stdio_printf_options），
        #        GNU ld 按需拉取静态库成员时会把两个都拉进来 → multiple definition。
        #   动态库方案把整个 Cubism Core 连同它的 MSVC 运行时依赖封进 DLL，
        #   链接时只需要一个干净的导入库，上述问题全部消失。
        #
        # MSVC 用户用静态库即可（MSVC 链接器能正确处理 .drectve）。
        #
        # DLL 导入库对两种工具链都可用，先把它找出来（存在与否后面再决定用不用）：
        #   dll/windows/x86_64/Live2DCubismCore.lib  ← 导入库
        #   dll/windows/x86_64/Live2DCubismCore.dll  ← 运行时真正的实现
        ppet_pick_first_existing(_cubism_import_library
            "${CUBISM_CORE_ROOT}/dll/windows/x86_64/Live2DCubismCore.lib"
            "${CUBISM_CORE_ROOT}/dll/windows/x86_64/liblive2dcubismcore.dll.a"
            "${CUBISM_CORE_ROOT}/dll/windows/Live2DCubismCore.lib"
            "${CUBISM_CORE_ROOT}/dll/Live2DCubismCore.lib")

        ppet_pick_first_existing(_cubism_runtime_dll
            "${CUBISM_CORE_ROOT}/dll/windows/x86_64/Live2DCubismCore.dll"
            "${CUBISM_CORE_ROOT}/dll/windows/Live2DCubismCore.dll"
            "${CUBISM_CORE_ROOT}/dll/Live2DCubismCore.dll")

        # 静态库子目录里的数字是 Visual Studio 版本号
        # （143=VS2022、142=VS2019、141=VS2017），取最高的即可。
        # 静态库文件名带 _MT / _MD 后缀：
        #   _MD = 动态 CRT（与 MSVC 运行库一致，最稳）
        #   _MT = 静态 CRT
        ppet_pick_first_existing(_cubism_static_library
            "${CUBISM_CORE_ROOT}/lib/windows/x86_64/143/Live2DCubismCore_MD.lib"
            "${CUBISM_CORE_ROOT}/lib/windows/x86_64/143/Live2DCubismCore_MT.lib"
            "${CUBISM_CORE_ROOT}/lib/windows/x86_64/143/Live2DCubismCore.lib"
            "${CUBISM_CORE_ROOT}/lib/windows/x86_64/142/Live2DCubismCore_MD.lib"
            "${CUBISM_CORE_ROOT}/lib/windows/x86_64/142/Live2DCubismCore_MT.lib"
            "${CUBISM_CORE_ROOT}/lib/windows/x86_64/142/Live2DCubismCore.lib"
            "${CUBISM_CORE_ROOT}/lib/windows/x86_64/141/Live2DCubismCore_MD.lib"
            "${CUBISM_CORE_ROOT}/lib/windows/x86_64/141/Live2DCubismCore_MT.lib"
            "${CUBISM_CORE_ROOT}/lib/windows/x86_64/141/Live2DCubismCore.lib"
            "${CUBISM_CORE_ROOT}/lib/windows/x86_64/Live2DCubismCore_MD.lib"
            "${CUBISM_CORE_ROOT}/lib/windows/x86_64/Live2DCubismCore_MT.lib"
            "${CUBISM_CORE_ROOT}/lib/windows/x86_64/Live2DCubismCore.lib")

        # 兼容 find_library 的老式命名（万一 SDK 目录结构有变化）。
        if(NOT _cubism_import_library)
            find_library(_cubism_import_library
                NAMES Live2DCubismCore
                PATHS ${CUBISM_CORE_ROOT}/dll
                PATH_SUFFIXES windows/x86_64 windows
                NO_DEFAULT_PATH)
        endif()
        if(NOT _cubism_static_library)
            find_library(_cubism_static_library
                NAMES Live2DCubismCore_MD Live2DCubismCore_MT Live2DCubismCore
                PATHS ${CUBISM_CORE_ROOT}/lib
                PATH_SUFFIXES windows/x86_64/143 windows/x86_64/142 windows/x86_64/141 windows/x86_64
                NO_DEFAULT_PATH)
        endif()

        if(MINGW)
            # MinGW / llvm-mingw：只能用 DLL 导入库。
            #
            # 这里绝对不能回退到 MSVC 静态库。用户的构建日志里出现过：
            #   ld.lld: error: could not open 'libLIBCMT.a': No such file or directory
            #   ld.lld: error: could not open 'libOLDNAMES.a': No such file or directory
            # 原因就是链接器拿到了 143/Live2DCubismCore_MT.lib，其 .drectve 里的
            # /DEFAULTLIB:"LIBCMT" / "OLDNAMES" 指令让 GNU ld 去解析 MSVC 专有库。
            # 与其让 lld 抛一堆天书，不如在这里直接说清楚怎么改。
            if(_cubism_import_library)
                set(CUBISM_CORE_LIBRARY "${_cubism_import_library}")
                if(NOT _cubism_runtime_dll)
                    message(FATAL_ERROR
                        "找到了 Cubism 导入库 ${_cubism_import_library}，"
                        "但没找到配套的 Live2DCubismCore.dll。\n"
                        "程序启动时 Windows 会因为找不到 DLL 直接退出，"
                        "退出码 0xC0000135（STATUS_DLL_NOT_FOUND）。\n"
                        "请把 ${CUBISM_CORE_ROOT}/dll/windows/x86_64/Live2DCubismCore.dll "
                        "补齐，或用 -DPPET_CUBISM_ROOT 指向完整的 SDK 目录。")
                endif()
                set(CUBISM_CORE_DLL "${_cubism_runtime_dll}")
                message(STATUS "Live2D 后端：MinGW —— 使用 Cubism Core 动态库导入库（${CUBISM_CORE_LIBRARY}）")
            else()
                if(_cubism_static_library)
                    set(_cubism_hint
                        "检测到 MSVC 静态库 ${_cubism_static_library}，但 MinGW/llvm-mingw 无法链接它。")
                else()
                    set(_cubism_hint "在 ${CUBISM_CORE_ROOT} 下既没找到 DLL 导入库，也没找到静态库。")
                endif()
                message(FATAL_ERROR
                    "${_cubism_hint}\n"
                    "MinGW/llvm-mingw 必须使用 Cubism SDK 的 DLL 导入库方案。\n"
                    "原因：SDK 的静态库（Live2DCubismCore_MT.lib / _MD.lib）由 MSVC 编译，"
                    "内部带有 /DEFAULTLIB:\"LIBCMT\"、/DEFAULTLIB:\"OLDNAMES\" 等链接指令，"
                    "GNU ld / lld 不认识，会报\n"
                    "    ld.lld: error: could not open 'libLIBCMT.a': No such file or directory\n"
                    "    ld.lld: error: could not open 'libOLDNAMES.a': No such file or directory\n"
                    "解决办法（任选其一）：\n"
                    "  1) 使用 SDK 自带的动态库：确认以下两个文件存在，"
                    "CMake 会自动把 DLL 拷到可执行文件旁边：\n"
                    "       ${CUBISM_CORE_ROOT}/dll/windows/x86_64/Live2DCubismCore.lib\n"
                    "       ${CUBISM_CORE_ROOT}/dll/windows/x86_64/Live2DCubismCore.dll\n"
                    "  2) 改用 MSVC 工具链构建（CLion 里换成 Visual Studio 的 generator）；\n"
                    "  3) 暂时不要 Live2D 后端：加 -DPPET_WITH_CUBISM=OFF"
                    "（显式关闭后不会再被自动检测覆盖）。")
            endif()
        else()
            # MSVC：优先静态库，链接器能正确处理 .drectve，且不需要额外拷 DLL。
            if(_cubism_static_library)
                set(CUBISM_CORE_LIBRARY "${_cubism_static_library}")
                message(STATUS "Live2D 后端：MSVC —— 使用 Cubism Core 静态库（${CUBISM_CORE_LIBRARY}）")
            elseif(_cubism_import_library)
                # 没找到静态库时退回 DLL 导入库（一样可用，只是运行时要带 DLL）。
                set(CUBISM_CORE_LIBRARY "${_cubism_import_library}")
                set(CUBISM_CORE_DLL "${_cubism_runtime_dll}")
                message(STATUS "Live2D 后端：MSVC —— 未找到静态库，改用 DLL 导入库（${CUBISM_CORE_LIBRARY}）")
            endif()
        endif()
    elseif(APPLE)
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)")
            set(_cubism_arch arm64)
        else()
            set(_cubism_arch x86_64)
        endif()
        ppet_pick_first_existing(_cubism_static_library
            "${CUBISM_CORE_ROOT}/lib/macos/${_cubism_arch}/libLive2DCubismCore.a"
            "${CUBISM_CORE_ROOT}/lib/macos/libLive2DCubismCore.a")
    else()
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)")
            set(_cubism_arch aarch64)
        else()
            set(_cubism_arch x86_64)
        endif()
        ppet_pick_first_existing(_cubism_static_library
            "${CUBISM_CORE_ROOT}/lib/linux/${_cubism_arch}/libLive2DCubismCore.a"
            "${CUBISM_CORE_ROOT}/lib/linux/libLive2DCubismCore.a")
    endif()
    if(NOT CUBISM_CORE_LIBRARY AND NOT CUBISM_CORE_DLL)
        # 兜底：SDK 目录结构非标准时，回到 find_library 传统查找。
        if(WIN32)
            set(_cubism_lib_names Live2DCubismCore_MD Live2DCubismCore_MT Live2DCubismCore)
            set(_cubism_lib_subdirs windows/x86_64/143 windows/x86_64/142 windows/x86_64/141 windows/x86_64)
        elseif(APPLE)
            set(_cubism_lib_names Live2DCubismCore)
            set(_cubism_lib_subdirs macos)
        else()
            set(_cubism_lib_names Live2DCubismCore)
            set(_cubism_lib_subdirs linux/x86_64)
        endif()
        find_library(CUBISM_CORE_LIBRARY
            NAMES ${_cubism_lib_names}
            PATHS ${CUBISM_CORE_ROOT}/lib
            PATH_SUFFIXES ${_cubism_lib_subdirs}
            NO_DEFAULT_PATH)
    endif()
    if(NOT CUBISM_CORE_LIBRARY)
        message(FATAL_ERROR
            "未找到 Cubism Core 库（libLive2DCubismCore.a / Live2DCubismCore_MT.lib / "
            "Live2DCubismCore.lib）。请确认 ${CUBISM_CORE_ROOT}/lib 下的平台子目录"
            "与你的工具链匹配。")
    endif()

    target_include_directories(ppet_model PUBLIC ${CUBISM_CORE_INCLUDE_DIR})
    target_link_libraries(ppet_model PUBLIC ${CUBISM_CORE_LIBRARY})
    target_compile_definitions(ppet_model PUBLIC PPET_WITH_CUBISM)

    # Cubism Core 4.x 与 5.x/6.x 的绘制顺序 API 名字不同：
    #   旧版：csmGetDrawableRenderOrders(model)
    #   新版：csmGetRenderOrders(model)
    # 直接写死任何一个都会在另一种 SDK 上编译失败（undeclared identifier）。
    # 这里读头文件内容判断实际提供的是哪个，再定义对应的宏。
    file(READ "${CUBISM_CORE_INCLUDE_DIR}/Live2DCubismCore.h" _cubism_core_header)
    if(_cubism_core_header MATCHES "csmGetRenderOrders")
        target_compile_definitions(ppet_model PUBLIC PPET_CUBISM_HAS_RENDER_ORDERS)
        message(STATUS "Live2D 后端：检测到 Cubism Core 绘制顺序 API = csmGetRenderOrders")
    elseif(_cubism_core_header MATCHES "csmGetDrawableRenderOrders")
        target_compile_definitions(ppet_model PUBLIC PPET_CUBISM_HAS_DRAWABLE_RENDER_ORDERS)
        message(STATUS "Live2D 后端：检测到 Cubism Core 绘制顺序 API = csmGetDrawableRenderOrders（Core 4.x）")
    else()
        message(FATAL_ERROR
            "Cubism Core 头文件中既没有 csmGetRenderOrders 也没有 csmGetDrawableRenderOrders，"
            "无法确定绘制顺序 API。请使用 Cubism SDK for Native 4.x 及以上版本。")
    endif()

    message(STATUS "Live2D 后端：启用真实 Cubism SDK（${CUBISM_CORE_LIBRARY}）")
elseif(PPET_WITH_CUBISM_STUB)
    target_include_directories(ppet_model PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_stubs/CubismStub)
    target_compile_definitions(ppet_model PUBLIC PPET_WITH_CUBISM_STUB)
    # 桩同时提供新旧两个绘制顺序 API，与真实 SDK 6.x 一致，
    # 因此按新版宏处理。
    target_compile_definitions(ppet_model PUBLIC PPET_CUBISM_HAS_RENDER_ORDERS)
    message(STATUS "Live2D 后端：使用内置 Cubism Core 桩（无需 SDK）")
endif()

# ---------------------------------------------------------------------------
# 平台层静态库（窗口 / 托盘 / 开机启动 / 外部链接 / 文件对话框）
# ---------------------------------------------------------------------------
set(PPET_PLATFORM_SOURCES
    src/tools/platform/Window.cpp
    # US-002：Tray.cpp 只保留平台中立的公共前置（PNG 解码 + 公共方法），
    # 各平台实现按下方 if 分支只编译一个 TU。
    src/tools/platform/Tray.cpp
    src/tools/platform/TrayMenuTree.cpp
    src/tools/platform/AutoStart.cpp
    src/tools/platform/OpenExternal.cpp
    src/tools/platform/FileDialog.cpp
    src/tools/platform/GlobalCursorTracker.cpp
    src/tools/platform/WindowGeometry.cpp
    src/tools/platform/CrashHandler.cpp
)

# US-002：托盘三平台 TU 按目标平台择一编译（改 Win 分支不会重编 X11）。
if(WIN32)
    list(APPEND PPET_PLATFORM_SOURCES src/tools/platform/Tray.Win32.cpp)
elseif(APPLE)
    list(APPEND PPET_PLATFORM_SOURCES src/tools/platform/Tray.Mac.mm)
else()
    list(APPEND PPET_PLATFORM_SOURCES src/tools/platform/Tray.X11.cpp)
endif()

# MSVC CRT 兼容层：历史遗留的安全网。
#
# Cubism SDK for Native 只提供 MSVC 编译的 .lib，这些库引用了
# __security_cookie / __security_check_cookie / __GSHandlerCheck /
# __isa_available 等 MSVC UCRT 专有符号，MinGW 的 CRT 不提供，
# 直接链接会得到 undefined reference（程序无法启动）。
#
# 现在的策略是：MinGW 一律走 DLL 导入库（见上面的 if(MINGW) 分支），
# 根本不会去链接 MSVC 静态库，所以正常情况下这个文件不会被编译。
# 保留它是为了在有人手工把静态库塞进链接命令时仍有一层兜底。
#
# 注意：
#   - 用动态库（DLL 导入库）时不需要本文件，DLL 内部已解决全部依赖；
#   - 用 MSVC 编译时也不需要，文件内部有 #error 保护避免与 MSVC CRT 冲突。
if(MINGW AND PPET_WITH_CUBISM AND NOT CUBISM_CORE_DLL)
    list(APPEND PPET_PLATFORM_SOURCES src/tools/platform/MsvcCrtCompat.cpp)
    message(STATUS "Live2D 后端：启用 MSVC CRT 兼容层（MinGW + Cubism 静态库）")
endif()

add_library(ppet_platform STATIC ${PPET_PLATFORM_SOURCES})
target_include_directories(ppet_platform PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(ppet_platform PUBLIC ${PPET_GLFW_TARGET} ${PPET_GLEW_TARGET} ${OPENGL_LIBRARIES} ${PPET_X11_LIBRARIES})

if(UNIX AND NOT APPLE)
    # XShape：Linux 下的点击穿透（输入区域）与托盘图标透明抠图。
    target_link_libraries(ppet_platform PRIVATE Xext)
    target_link_libraries(ppet_platform PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)

    # Xft（可选）：用于绘制托盘菜单文字。核心 X 字体无法显示中文，
    # 缺少 Xft 时托盘菜单会退化为「仅 ASCII 可读」。
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        # 托盘菜单直接调用了 fontconfig 的 API（FcFontMatch / FcDefaultSubstitute 等），
        # 因此 fontconfig 必须单独链接，不能依赖 xft 的间接依赖。
        pkg_check_modules(PPET_XFT QUIET xft)
        pkg_check_modules(PPET_FONTCONFIG QUIET fontconfig)
        pkg_check_modules(PPET_FREETYPE QUIET freetype2)
    endif()
    if(PPET_XFT_FOUND AND PPET_FONTCONFIG_FOUND)
        message(STATUS "找到 Xft：Linux 托盘菜单将支持中文显示")
        target_compile_definitions(ppet_platform PUBLIC PPET_HAS_XFT)
        target_include_directories(ppet_platform PRIVATE ${PPET_XFT_INCLUDE_DIRS}
                                   ${PPET_FONTCONFIG_INCLUDE_DIRS}
                                   ${PPET_FREETYPE_INCLUDE_DIRS})
        target_link_libraries(ppet_platform PRIVATE ${PPET_XFT_LIBRARIES}
                              ${PPET_FONTCONFIG_LIBRARIES} ${PPET_FREETYPE_LIBRARIES})
        target_link_directories(ppet_platform PRIVATE ${PPET_XFT_LIBRARY_DIRS}
                                ${PPET_FONTCONFIG_LIBRARY_DIRS}
                                ${PPET_FREETYPE_LIBRARY_DIRS})
    else()
        message(STATUS "未找到 Xft：Linux 托盘菜单文字将退化为核心 X 字体（不支持中文）")
    endif()
endif()

if(WIN32)
    # dwmapi   ：真透明（DwmExtendFrameIntoClientArea）
    # shell32  ：托盘图标与 ShellExecute
    # comdlg32 ：文件选择对话框
    # advapi32 ：开机启动注册表
    target_link_libraries(ppet_platform PRIVATE dwmapi shell32 comdlg32 advapi32)
endif()

if(APPLE)
    # 窗口层使用 Cocoa，需要以 Objective-C++ 编译。
    # Tray.Mac.mm 扩展名已是 Objective-C++，无需在此设置；公共 Tray.cpp 不含 Cocoa。
    set_source_files_properties(src/tools/platform/Window.cpp PROPERTIES LANGUAGE OBJCXX)
    target_link_libraries(ppet_platform PRIVATE "-framework Cocoa"
                          "-framework ApplicationServices")
endif()

# ---------------------------------------------------------------------------
# Qt 6（设置界面）
# ---------------------------------------------------------------------------
# 设置界面改用 Qt 6 Widgets 实现（独立 QDialog 窗口），取代原先的 Dear ImGui。
# 这样原生控件 / 中文 / 高 DPI 天然支持，且不再需要第二个 GL 上下文。
#
# 提供 Qt6 安装路径的方式（任选其一）：
#   - 把 Qt6 的 cmake 目录加进 CMAKE_PREFIX_PATH，例如：
#       Windows (llvm-mingw): -DCMAKE_PREFIX_PATH="C:/Qt/6.7.2/llvm-mingw_64/lib/cmake"
#       macOS              : -DCMAKE_PREFIX_PATH="~/Qt/6.7.2/macos/lib/cmake"
#   - Linux 通常由发行包（qt6-base-dev）提供，无需手动设置。
find_package(Qt6 REQUIRED COMPONENTS Widgets)

# ---------------------------------------------------------------------------
# Compiler/：文案翻译器
#
# 把 Compiler/i18n/*.json 里的界面文案「翻译」成 C++ 内嵌表
# （constexpr 表 + X 宏），生成到构建目录下的 src/tools/core/I18nStrings.inl。
#
# 这样中英文文案只有一份来源（JSON），不再在 src/tools/core/I18n.cpp 里手抄两遍；
# 生成器还会在构建期校验「文案键 ↔ struct Strings 成员」一一对应，
# 拼错键、少翻译都会立刻报错，而不是等到界面上出现空白。
# ---------------------------------------------------------------------------
if(CMAKE_CROSSCOMPILING)
    # 生成器必须跑在宿主机上。交叉编译时借 wine 运行；没有 wine 就明确报错，
    # 而不是让构建走到一半才失败。
    find_program(PPET_WINE_EXECUTABLE wine)
    if(PPET_WINE_EXECUTABLE)
        set(CMAKE_CROSSCOMPILING_EMULATOR ${PPET_WINE_EXECUTABLE})
    else()
        message(FATAL_ERROR
            "交叉编译时无法运行文案翻译器（它必须跑在宿主机上）。\n"
            "请安装 wine 并把它加进 PATH，或在宿主机上先跑一次生成器：\n"
            "    cmake --build <build> --target ppet_i18n_gen_run")
    endif()
endif()

add_executable(ppet_i18n_gen
    Compiler/i18n_gen/i18n_gen.cpp
    Compiler/i18n_gen/main.cpp
)
target_include_directories(ppet_i18n_gen PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/Compiler/i18n_gen
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party)

set(PPET_I18N_ZH ${CMAKE_CURRENT_SOURCE_DIR}/Compiler/i18n/zh-CN.json CACHE FILEPATH
    "中文文案源文件（.json 或 .csv）")
set(PPET_I18N_EN ${CMAKE_CURRENT_SOURCE_DIR}/Compiler/i18n/en-US.json CACHE FILEPATH
    "英文文案源文件（.json 或 .csv）")
set(PPET_I18N_STRUCT_HEADER ${CMAKE_CURRENT_SOURCE_DIR}/src/tools/core/I18n.hpp CACHE FILEPATH
    "struct Strings 所在的头文件（用于校验文案键与成员一一对应）")
set(PPET_I18N_GEN_DIR ${CMAKE_BINARY_DIR}/generated)
set(PPET_I18N_INL ${PPET_I18N_GEN_DIR}/src/tools/core/I18nStrings.inl)

add_custom_command(
    OUTPUT ${PPET_I18N_INL}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${PPET_I18N_GEN_DIR}/src/tools/core
    COMMAND ppet_i18n_gen
            --out ${PPET_I18N_INL}
            --struct ${PPET_I18N_STRUCT_HEADER}
            --zh ${PPET_I18N_ZH}
            --en ${PPET_I18N_EN}
    DEPENDS ppet_i18n_gen ${PPET_I18N_ZH} ${PPET_I18N_EN} ${PPET_I18N_STRUCT_HEADER}
    COMMENT "翻译界面文案：Compiler/i18n/*.json -> src/tools/core/I18nStrings.inl"
    VERBATIM)
add_custom_target(ppet_i18n_gen_run DEPENDS ${PPET_I18N_INL})
message(STATUS "文案翻译器：${PPET_I18N_ZH} + ${PPET_I18N_EN} -> ${PPET_I18N_INL}")

# ---------------------------------------------------------------------------
# 主程序
# ---------------------------------------------------------------------------
set(PPET_CORE_SOURCES
    src/tools/core/Config.cpp
    src/tools/core/Doctor.cpp
    src/tools/core/I18n.cpp
    src/tools/core/IniConfig.cpp
    src/tools/core/RuntimeStatsExport.cpp
    src/tools/core/LanguageDetect.cpp
    src/tools/core/Log.cpp
    src/tools/core/ModelPackage.cpp
    src/tools/core/ZipArchive.cpp
    src/tools/core/WindowPlacement.cpp
    src/tools/plugin/PluginManager.cpp
    src/tools/plugin/DynamicPluginLoader.cpp
    src/tools/model/Model.cpp
    src/tools/app/App.cpp
    # US-008：App 按职责切分为多个 TU（共享约定见 AppInternal.hpp）。
    #   App.cpp       生命周期 / 初始化 / 配置应用 / 台词口型 / 窗口几何
    #   App.Model.cpp 模型缓存目录 / 加载编排 / 错误报告
    #   App.Tray.cpp  托盘菜单重建 / 回调处理 / 模型切换 / 配置保存
    #   App.Frame.cpp 渲染上下文 / 帧证据 / 输入 / 主循环分步 / 软限帧
    src/tools/app/App.Model.cpp
    src/tools/app/App.Tray.cpp
    src/tools/app/App.Frame.cpp
    # 模型加载编排纯逻辑（US-004）：路径清理/错误分类/配置写回，可独立单测。
    src/tools/app/ModelLoader.cpp
    # 对话编排（US-005）：台词库/气泡状态机/说话边沿，纯逻辑可独立单测。
    src/tools/app/DialogueDirector.cpp
    # 外部台词包（US-012）：<配置目录>/dialogues/<lang>.json 解析与降级。
    src/tools/agent/DialoguePack.cpp
    # 托盘菜单树构建器（US-003）：纯逻辑，从 App 抽出，可独立单测。
    src/tools/app/TrayMenuBuilder.cpp
    # 交互式控制台：stdin 读取线程 + 命令执行器。
    src/tools/app/Console.cpp
    src/tools/app/AppConsole.cpp
    # 控制台格式化纯函数（报告 2.3.1）：从 AppConsole 剥离，可独立单测。
    src/tools/app/ConsoleFormat.cpp
    # 渲染帧抓图：stb_image_write 的实现宏只在这个翻译单元定义一次，
    # 因此只编入 ppet 主程序，不放进 ppet_model（避免与其它测试目标重复定义）。
    src/tools/render/FrameCapture.cpp
    src/ui/SettingsPanel.cpp
    src/ui/SettingsPanel.hpp
    src/ui/DebugPanel.cpp
    src/ui/DebugPanel.hpp
    src/ui/BubbleWidget.cpp
    src/ui/BubbleWidget.hpp
    src/ui/ErrorDialog.cpp
    src/ui/ErrorDialog.hpp
)

add_executable(ppet ${PPET_CORE_SOURCES} src/tools/main.cpp)
target_link_libraries(ppet PRIVATE ppet_model ppet_platform ppet_zlib Qt6::Widgets)
set_target_properties(ppet PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)


# MinGW + Cubism 动态库方案：把 Live2DCubismCore.dll 拷到可执行文件旁边，
# 否则程序启动时会因找不到 DLL 而失败。
if(CUBISM_CORE_DLL AND EXISTS "${CUBISM_CORE_DLL}")
    add_custom_command(TARGET ppet POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CUBISM_CORE_DLL}" "$<TARGET_FILE_DIR:ppet>"
        COMMENT "拷贝 Cubism Core 动态库到可执行文件目录")
    message(STATUS "Live2D 后端：将自动拷贝 ${CUBISM_CORE_DLL} 到输出目录")
endif()

# ---------------------------------------------------------------------------
# MinGW / llvm-mingw 运行时 DLL 部署
#
# 现象：程序双击就闪退，CLion 显示
#   "进程已结束，退出代码为 3221225781 (0xc0000135)"
# 0xC0000135 = STATUS_DLL_NOT_FOUND，含义是「Windows 加载器找不到某个依赖 DLL」。
# 这跟 Cubism 无关时，通常是 MinGW 运行库没跟 exe 放在一起：
#   libgcc_s_seh-1.dll / libstdc++-6.dll / libwinpthread-1.dll
#
# 这些 DLL 一般就在编译器（clang++.exe / x86_64-w64-mingw32-g++.exe）旁边，
# 所以构建后顺手把它们拷到 exe 所在目录，省得用户自己找。
# ---------------------------------------------------------------------------
if(MINGW)
    set(_ppet_mingw_runtime_dlls "")
    get_filename_component(_ppet_cc_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
    get_filename_component(_ppet_c_dir "${CMAKE_C_COMPILER}" DIRECTORY)
    foreach(_rt_name libgcc_s_seh-1.dll libgcc_s_dw2-1.dll libstdc++-6.dll libwinpthread-1.dll)
        string(MAKE_C_IDENTIFIER "_ppet_rt_${_rt_name}" _rt_var)
        find_file(${_rt_var}
            NAMES ${_rt_name}
            PATHS ${_ppet_cc_dir} ${_ppet_c_dir}
            NO_DEFAULT_PATH)
        if(${_rt_var})
            list(APPEND _ppet_mingw_runtime_dlls "${${_rt_var}}")
        endif()
    endforeach()
    if(_ppet_mingw_runtime_dlls)
        foreach(_rt_dll IN LISTS _ppet_mingw_runtime_dlls)
            add_custom_command(TARGET ppet POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${_rt_dll}" "$<TARGET_FILE_DIR:ppet>"
                COMMENT "拷贝 MinGW 运行时 DLL（${_rt_dll}）到可执行文件目录")
        endforeach()
        message(STATUS "MinGW：运行时 DLL 将随程序一起部署（${_ppet_mingw_runtime_dlls}）")
    else()
        message(WARNING
            "没能在编译器目录找到 MinGW 运行时 DLL（libgcc_s_seh-1.dll / libstdc++-6.dll / "
            "libwinpthread-1.dll）。若程序启动时报 0xC0000135（STATUS_DLL_NOT_FOUND），"
            "请把这些 DLL 从工具链 bin 目录拷到 exe 旁边，或改用静态链接。")
    endif()
endif()

# ---------------------------------------------------------------------------
# ASAN 图形用例的第三方库泄漏抑制
#
# 在 Ubuntu 22.04（GitHub Actions runner）上，Mesa 23.x / GLX 与 Qt 在进程
# 退出时会留下静态缓存，触发 LeakSanitizer 并使退出码变为 1 —— 于是渲染
# 本身 PASS 的用例被 CTest 误判为失败。该泄漏来自外部动态库而非 PPet 代码
# （本地 Ubuntu 24.04 / Mesa 25.x 不复现）。这里仅对这类图形用例关闭泄漏
# 检测，保留 ASAN 的越界/UBSAN 能力；纯逻辑用例不受影响，仍能捕获 PPet
# 自身引入的内存泄漏。
# ---------------------------------------------------------------------------
if(CMAKE_CXX_FLAGS MATCHES "fsanitize=address" OR
   CMAKE_CXX_FLAGS_DEBUG MATCHES "fsanitize=address")
    set(PPET_ASAN_BUILD ON)
else()
    set(PPET_ASAN_BUILD OFF)
endif()

function(ppet_no_leak_check _test)
    if(PPET_ASAN_BUILD)
        set_property(TEST ${_test} APPEND PROPERTY
            ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
    endif()
endfunction()

# ---------------------------------------------------------------------------
# 平台层冒烟测试
# ---------------------------------------------------------------------------
# Window.cpp 现在会写 [WINDOW] 日志（Q4 的 DPI 尺寸诊断），因此链接
# ppet_platform 静态库的可执行目标必须同时提供 Log.cpp 的实现。
add_executable(ppet_platform_smoke
    tools/platform_smoke.cpp
    src/tools/core/Log.cpp
)
target_link_libraries(ppet_platform_smoke PRIVATE ppet_platform)

# 有 xvfb-run 时用它提供虚拟显示（无人值守环境下也能跑完整的图形路径）；
# 否则直接运行，测试程序在没有显示时会以退出码 2 表示「跳过图形检查」。
find_program(PPET_XVFB_RUN xvfb-run)
if(PPET_XVFB_RUN)
    add_test(NAME platform_smoke
             COMMAND ${PPET_XVFB_RUN} -a $<TARGET_FILE:ppet_platform_smoke>
             WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
else()
    add_test(NAME platform_smoke
             COMMAND ppet_platform_smoke
             WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
endif()
set_tests_properties(platform_smoke PROPERTIES SKIP_RETURN_CODE 2)
ppet_no_leak_check(platform_smoke)

# ---------------------------------------------------------------------------
# 渲染层冒烟测试
# ---------------------------------------------------------------------------
# 真实创建 GLFW 上下文 + GLEW，编译着色器、绘制网格，
# 再用 glReadPixels 把像素读回来做断言。
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tools/render_smoke.cpp)
    add_executable(ppet_render_smoke
        tools/render_smoke.cpp
        src/tools/core/FileIO.cpp
        src/tools/render/Renderer.cpp
        src/tools/render/Camera.cpp
        src/tools/render/RenderUtils.cpp
    )
    target_include_directories(ppet_render_smoke PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(ppet_render_smoke PRIVATE ${PPET_GLEW_TARGET} ${PPET_GLFW_TARGET} ${OPENGL_LIBRARIES})
endif()

# 端到端集成测试：真实模型文件 -> 模型后端 -> 渲染层 -> glReadPixels。
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tools/render_integration.cpp)
    add_executable(ppet_render_integration
        tools/render_integration.cpp
        src/tools/core/FileIO.cpp
        src/tools/model/SkinnedMesh.cpp
        src/tools/model/BoneMotion.cpp
        src/tools/model/pmx/PmxParser.cpp
        src/tools/model/pmx/PmxModel.cpp
        src/tools/model/vrm/GltfParser.cpp
        src/tools/model/vrm/GltfUri.cpp
        src/tools/model/vrm/GltfAccessors.cpp
        src/tools/model/vrm/VrmImage.cpp
        src/tools/model/vrm/VrmModel.cpp
        src/tools/model/vrm/VrmModel.Build.cpp
        src/tools/model/vrm/VrmModel.Rig.cpp
        src/tools/model/vrm/VrmModel.Update.cpp
        src/tools/model/vrm/VrmModel.Capabilities.cpp
        src/tools/render/Renderer.cpp
        src/tools/render/Camera.cpp
        src/tools/render/RenderUtils.cpp
    )
    target_include_directories(ppet_render_integration PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(ppet_render_integration PRIVATE ${PPET_GLEW_TARGET} ${PPET_GLFW_TARGET} ${OPENGL_LIBRARIES})
endif()

if(UNIX AND NOT APPLE)
    # 最小化的「系统托盘宿主」模拟器，用于在无人值守环境中验证 Linux 托盘实现。
    add_executable(ppet_fake_tray tools/x11_fake_tray.cpp)
    target_link_libraries(ppet_fake_tray PRIVATE X11)
endif()

# ---------------------------------------------------------------------------
# 设置界面冒烟测试（Qt 6）
# ---------------------------------------------------------------------------
# 设置界面是独立 Qt 窗口，验证：QApplication 可用、对话框创建成功、
# Show/Hide/Toggle 可见性切换、PumpEvents/Refresh 不崩溃。
# 用 offscreen 平台插件运行，无需真实显示；没有该插件时跳过（退出码 2）。
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tools/settings_panel_smoke.cpp)
    add_executable(ppet_settings_panel_smoke
        tools/settings_panel_smoke.cpp
        src/ui/SettingsPanel.cpp
        src/tools/core/I18n.cpp
        src/tools/core/Log.cpp
        # SettingsPanel 批量导入会调用 model_loader::DiscoverLive2DModels。
        src/tools/app/ModelLoader.cpp
    )
    target_include_directories(ppet_settings_panel_smoke PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(ppet_settings_panel_smoke PRIVATE Qt6::Widgets)
endif()

# 模型调试/诊断面板冒烟测试（Qt 6）：验证窗口生命周期、伪造诊断快照刷新、
# 200 ms 节流、语言切换重绘、复制摘要按钮。同样用 offscreen 插件运行。
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tools/debug_panel_smoke.cpp)
    add_executable(ppet_debug_panel_smoke
        tools/debug_panel_smoke.cpp
        src/ui/DebugPanel.cpp
        src/tools/core/RuntimeStatsExport.cpp
        src/tools/core/I18n.cpp
        src/tools/core/Log.cpp
    )
    target_include_directories(ppet_debug_panel_smoke PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(ppet_debug_panel_smoke PRIVATE Qt6::Widgets)
endif()

# 台词气泡窗口冒烟测试：验证无边框气泡的显隐、文本与定位。
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tools/bubble_widget_smoke.cpp)
    add_executable(ppet_bubble_widget_smoke
        tools/bubble_widget_smoke.cpp
        src/ui/BubbleWidget.cpp
    )
    target_include_directories(ppet_bubble_widget_smoke PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(ppet_bubble_widget_smoke PRIVATE Qt6::Widgets)
endif()

# 设置面板截图工具：用真实 Qt 控件渲染并抓取 PNG，用于 README 配图。
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tools/settings_panel_screenshot.cpp)
    add_executable(ppet_settings_panel_screenshot
        tools/settings_panel_screenshot.cpp
        src/ui/SettingsPanel.cpp
        src/tools/core/I18n.cpp
        src/tools/core/Log.cpp
        # SettingsPanel 批量导入会调用 model_loader::DiscoverLive2DModels。
        src/tools/app/ModelLoader.cpp
    )
    target_include_directories(ppet_settings_panel_screenshot PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(ppet_settings_panel_screenshot PRIVATE Qt6::Widgets)
endif()

# ---------------------------------------------------------------------------
# 统一渲染验证工具（T1）
#
# 对一个模型走「加载 -> 渲染 N 帧 -> glReadPixels -> 截图 PNG -> JSON 报告」，
# 支持 .vrm / .pmx / .zip（PMX 包）/ .model3.json / .moc3 / 目录。
# Windows 真机验收脚本 tools/windows_verify.ps1 会对三类模型各跑一次并汇总。
# ---------------------------------------------------------------------------
add_executable(ppet_render_verify
    tools/render_verify.cpp
    src/tools/model/Model.cpp
    src/tools/core/ModelPackage.cpp
    src/tools/core/ZipArchive.cpp
    src/tools/core/Log.cpp
)
target_link_libraries(ppet_render_verify PRIVATE
    ppet_model
    ppet_zlib
    ${PPET_GLEW_TARGET}
    ${PPET_GLFW_TARGET}
    ${OPENGL_LIBRARIES})
if(NOT MSVC)
    set_source_files_properties(tools/render_verify.cpp
                                PROPERTIES COMPILE_OPTIONS "-w")
endif()

# 功能验证工具：同一模型在 中性 / 表情 / 口型 / 动作 四状态下各渲染一遍，
# 每个状态重新加载模型以消除待机动画干扰，再与中性帧做像素差异对比。
# 支持 PMX / VRM / Live2D，用于「表情、口型、动作是否真的生效」的截图验收。
add_executable(ppet_feature_verify
    tools/feature_verify.cpp
    src/tools/model/Model.cpp
    src/tools/core/ModelPackage.cpp
    src/tools/core/ZipArchive.cpp
    src/tools/core/Log.cpp
)
target_link_libraries(ppet_feature_verify PRIVATE
    ppet_model
    ppet_zlib
    ${PPET_GLEW_TARGET}
    ${PPET_GLFW_TARGET}
    ${OPENGL_LIBRARIES})
target_include_directories(ppet_feature_verify PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb)
if(NOT MSVC)
    set_source_files_properties(tools/feature_verify.cpp
                                PROPERTIES COMPILE_OPTIONS "-w")
endif()

# Live2D 渲染验证工具：仅真实 Cubism SDK 模式下构建（桩无法加载真实模型）。
# 用隐藏 GLFW 窗口 + GLEW 渲染一个兼容的 Live2D 模型，读回像素并合成 PNG。
if((PPET_WITH_CUBISM OR PPET_WITH_CUBISM_STUB) AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tools/live2d_verify.cpp)
    add_executable(ppet_live2d_verify tools/live2d_verify.cpp)
    # 验证工具自己创建 GLFW 窗口 + GLEW 上下文，因此需要直接链接 GL/GLFW。
    target_link_libraries(ppet_live2d_verify PRIVATE
        ppet_model
        ${PPET_GLEW_TARGET}
        ${PPET_GLFW_TARGET}
        ${OPENGL_LIBRARIES})
    # stb_image_write 用于把渲染结果导出成 PNG 做人工确认。
    target_include_directories(ppet_live2d_verify PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb)
    # 第三方头文件的告警不参与本项目的严格告警。
    if(NOT MSVC)
        set_source_files_properties(tools/live2d_verify.cpp
                                    PROPERTIES COMPILE_OPTIONS "-w")
    endif()
endif()

# ---------------------------------------------------------------------------
# 测试
# ---------------------------------------------------------------------------
enable_testing()

# 报告 3.5.4：把「单源文件 + 标准 CTest 注册」的重复样板抽成函数。
#   ppet_add_simple_test(<name> <source>...)
#     -> add_executable(ppet_<name> <source>...)
#     -> add_test(NAME <name>_unit COMMAND ppet_<name> WORKING_DIRECTORY 源码根)
# 需要额外链接库、编译选项、CTest 参数或属性的测试（fuzz / smoke / 多后端）
# 仍显式书写，避免把特殊配置藏进函数里。
function(ppet_add_simple_test name)
    add_executable(ppet_${name}_test ${ARGN})
    add_test(NAME ${name}_unit
             COMMAND ppet_${name}_test
             WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
endfunction()

add_executable(ppet_pmx_test tools/pmx_test.cpp)
target_link_libraries(ppet_pmx_test PRIVATE ppet_model)

# IModel 能力查询 / 统一口型入口 / 工厂注册表（报告 2.3.4）。
# Model.cpp 不在 ppet_model 库里（很多轻量测试刻意不编译它），故此处显式编入。
add_executable(ppet_model_capability_test
    tools/model_capability_test.cpp
    src/tools/model/Model.cpp)
target_link_libraries(ppet_model_capability_test PRIVATE ppet_model)
add_test(NAME model_capability_unit
         COMMAND ppet_model_capability_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# ZIP 模型包导入测试：解压、定位模型、幂等性与非法输入。
add_executable(ppet_zip_test
    tools/zip_test.cpp
    src/tools/core/FileIO.cpp
    src/tools/core/Log.cpp
    src/tools/core/ModelPackage.cpp
    src/tools/core/ZipArchive.cpp
)
target_link_libraries(ppet_zip_test PRIVATE ppet_zlib)

# 中文路径处理测试：验证 UTF-8 路径在文件读写、目录遍历、解压定位各层都不被
# 系统 ANSI 代码页破坏（Windows 上尤其关键）。
add_executable(ppet_unicode_path_test
    tools/unicode_path_test.cpp
    src/tools/core/FileIO.cpp
    src/tools/core/Log.cpp
    src/tools/core/ModelPackage.cpp
    src/tools/core/ZipArchive.cpp
)
target_link_libraries(ppet_unicode_path_test PRIVATE ppet_zlib)

add_executable(ppet_pmx_fuzz tools/pmx_fuzz.cpp src/tools/model/pmx/PmxParser.cpp)
target_link_libraries(ppet_pmx_fuzz PRIVATE ppet_model)

add_executable(ppet_pmx_dump tools/pmx_dump.cpp)
target_link_libraries(ppet_pmx_dump PRIVATE ppet_model)

add_executable(ppet_vrm_test tools/vrm_test.cpp)
target_link_libraries(ppet_vrm_test PRIVATE ppet_model)

add_executable(ppet_vrm_fuzz tools/vrm_fuzz.cpp)
target_link_libraries(ppet_vrm_fuzz PRIVATE ppet_model)

# 缺陷 2.6.1：把两个模糊测试接入 CTest（此前只 add_executable 未 add_test，
# CI 根本不跑）。用合法样本 + 少量迭代做快速回归，深度 fuzz 仍可手动加大次数。
add_test(NAME pmx_fuzz_unit
         COMMAND ppet_pmx_fuzz ${CMAKE_CURRENT_SOURCE_DIR}/tools/testdata/test.pmx 200
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME vrm_fuzz_unit
         COMMAND ppet_vrm_fuzz ${CMAKE_CURRENT_SOURCE_DIR}/tools/testdata/test.vrm 200
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

add_executable(ppet_vrm_dump tools/vrm_dump.cpp)
target_link_libraries(ppet_vrm_dump PRIVATE ppet_model)

# 测试素材由脚本生成，测试前先跑一次确保数据存在。
add_custom_target(ppet_testdata
    COMMAND ${CMAKE_COMMAND} -E echo "生成 PMX 测试素材"
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_test_pmx.py
    COMMAND ${CMAKE_COMMAND} -E echo "生成 VRM 测试素材"
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_test_vrm.py
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
)

add_dependencies(ppet_pmx_test ppet_testdata)
add_dependencies(ppet_pmx_fuzz ppet_testdata)
add_dependencies(ppet_vrm_test ppet_testdata)
add_dependencies(ppet_vrm_fuzz ppet_testdata)

add_test(NAME pmx_unit
         COMMAND ppet_pmx_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

add_test(NAME vrm_unit
         COMMAND ppet_vrm_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# 结构化日志测试：时间精度、字段完整性、级别阈值、UTF-8、多线程原子写出。
add_executable(ppet_log_test
    tools/log_test.cpp
    src/tools/core/Log.cpp
)
add_test(NAME log_unit
         COMMAND ppet_log_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# 模型显示名：默认名 / 重名序号 / 非法字节路径不抛异常（Windows __char_to_wide 回归）。
ppet_add_simple_test(model_naming tools/model_naming_test.cpp)

# 配置落盘：默认路径必须是可写目录（回归 %APPDATA% 指向不可写盘导致写不出去）、
# Save/Load 往返保真、写入失败带系统级错误原因（不再吞掉 GetLastError / errno）。
add_executable(ppet_config_test
    tools/config_test.cpp
    src/tools/core/Config.cpp
    src/tools/core/FileIO.cpp
    src/tools/core/Log.cpp
)
target_include_directories(ppet_config_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME config_unit
         COMMAND ppet_config_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# 自检模块（--doctor）：配置/模型/后端/日志目录体检，纯逻辑可无 GUI 单测。
add_executable(ppet_doctor_test
    tools/doctor_test.cpp
    src/tools/core/Doctor.cpp
    src/tools/core/Config.cpp
    src/tools/core/FileIO.cpp
    src/tools/core/Log.cpp
    src/tools/agent/DialoguePack.cpp  # US-012：Doctor 的台词包检查项
)
target_include_directories(ppet_doctor_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME doctor_unit
         COMMAND ppet_doctor_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# 语言检测（--lang 覆盖 + 系统语言自动检测），纯逻辑单测。
add_executable(ppet_language_detect_test
    tools/language_detect_test.cpp
    src/tools/core/LanguageDetect.cpp
)
target_include_directories(ppet_language_detect_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME language_detect_unit
         COMMAND ppet_language_detect_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# 分场景自适应帧率（纯逻辑，header-only）。
add_executable(ppet_adaptive_fps_test tools/adaptive_fps_test.cpp)
target_include_directories(ppet_adaptive_fps_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME adaptive_fps_unit
         COMMAND ppet_adaptive_fps_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# P0 安全边界回归：ZIP 炸弹/EOCD 回绕/CRC 篡改/非法配置不崩溃。
add_executable(ppet_p0_security_test
    tools/p0_security_test.cpp
    src/tools/core/ZipArchive.cpp
    src/tools/core/Config.cpp
    src/tools/core/FileIO.cpp
    src/tools/core/Log.cpp
)
target_include_directories(ppet_p0_security_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(ppet_p0_security_test PRIVATE ppet_zlib)
add_test(NAME p0_security_unit
         COMMAND ppet_p0_security_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# IO 错误诊断（Q3）：系统错误码 + 中文原因提示，保证 create_directories /
# WriteFile 失败时不再只留一句「无法创建目录」。纯头文件、零依赖，三配置均可跑。
add_executable(ppet_io_error_test tools/io_error_test.cpp)
target_include_directories(ppet_io_error_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME io_error_unit
         COMMAND ppet_io_error_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# 长期运行稳定性：帧计数饱和 / 无符号差值 / dt 钳制 / 相位精度。
ppet_add_simple_test(stability tools/stability_test.cpp)

# 矩阵/数值稳定性（报告 2.5.5）：极端坐标钳制 / 向量溢出 / 可逆性 / 投影除零。
add_executable(ppet_math_stability_test tools/math_stability_test.cpp)
target_include_directories(ppet_math_stability_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME math_stability_unit
         COMMAND ppet_math_stability_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# morph 权重钳制与法线归一化（报告 3.4.11）：SkinnedMesh.cpp 只依赖 header-only
# 数学库，直接编入本目标，避免引入 ppet_model 的 GL/Qt 重量级依赖。
add_executable(ppet_morph_normal_test
    tools/morph_normal_test.cpp
    src/tools/model/SkinnedMesh.cpp)
target_include_directories(ppet_morph_normal_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME morph_normal_unit
         COMMAND ppet_morph_normal_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# 运行时指标导出（报告 4.2.3）：JSON/CSV 序列化纯逻辑，零 Qt 依赖。
add_executable(ppet_runtime_stats_export_test
    tools/runtime_stats_export_test.cpp
    src/tools/core/RuntimeStatsExport.cpp)
target_include_directories(ppet_runtime_stats_export_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME runtime_stats_export_unit
         COMMAND ppet_runtime_stats_export_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# 控制台命令队列：有界队列、丢弃计数、每帧消费上限。
add_executable(ppet_console_queue_test
    tools/console_queue_test.cpp
    src/tools/app/Console.cpp
    # Console.cpp 启动控制台时会注册 Logger::SetStderrCallback（定义在 Log.cpp），
    # 该测试独立编译 Console.cpp，必须同时链接 Log.cpp，否则链接失败。
    src/tools/core/Log.cpp
)
add_test(NAME console_queue_unit
         COMMAND ppet_console_queue_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# 崩溃诊断：区分 PPet 主程序与第三方 overlay 注入 DLL（GamePP / RTSS 等）。
add_executable(ppet_crash_classify_test
    tools/crash_classify_test.cpp
    src/tools/platform/CrashHandler.cpp
)
add_test(NAME crash_classify_unit
         COMMAND ppet_crash_classify_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# 结构化模型加载错误：分类推断 / 明细 / 建议（纯头文件，无需链接模型层）。
ppet_add_simple_test(model_error tools/model_error_test.cpp)

# 窗口位置钳制：透明窗口被拖到桌面外后靠它救回，含多显示器负坐标场景。
ppet_add_simple_test(window_layout tools/window_layout_test.cpp)

# 帧像素证据：纯统计函数，无需 GL 上下文。「正常渲染」结论靠它兜底。
ppet_add_simple_test(frame_evidence tools/frame_evidence_test.cpp)

# Live2D 动作调度：纯逻辑状态机（Idle 待机循环 / HitArea 互动 / 优先级 / fade），
# 不依赖 Cubism SDK，三种 CMake 配置均可编译运行。
ppet_add_simple_test(motion_director tools/motion_director_test.cpp)

# PMX/VRM 表情管理：纯逻辑状态机（参考 VRM-VPet 的 ExpressionManager），
# 覆盖别名解析 / 预设过渡 / 自动眨眼叠层 / 动作表情叠层淡出 / 二元量化 / 时间轴。
ppet_add_simple_test(expression_director tools/expression_director_test.cpp)

# 语言功能：台词库 / 气泡状态机 / 口型同步（参考 FULASKA 的 phrases/bubble/mouth）。
ppet_add_simple_test(dialogue_system tools/dialogue_system_test.cpp)

# Live2D 运行时分层：参数栈仲裁 / 姿态总线 / 三通道视线 / 待机导演 /
# 待机小表情 / 多边形热区 / 口型导演（参考 FULASKA SPEC 的 L0–L5 与分层）。
ppet_add_simple_test(live2d_stage tools/live2d_stage_test.cpp)

# 控制台指令解析（纯逻辑，零依赖）。
ppet_add_simple_test(console_command tools/console_command_test.cpp)

# App 控制台格式化纯函数（报告 2.3.1 God Object 拆分）：
# 10 个字符串/配置格式化函数 + debug 诊断渲染，均可脱离 App 单测。
add_executable(ppet_console_format_test
    tools/console_format_test.cpp
    src/tools/app/ConsoleFormat.cpp)
add_test(NAME console_format_unit
         COMMAND ppet_console_format_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# 动作队列（官方 MotionQueueManager 语义：交叉淡入淡出 + EasingSine）与
# 渲染计划（官方 OpenGL 渲染器的决策层）：都是纯逻辑、零依赖，直接单测。
ppet_add_simple_test(motion_queue tools/motion_queue_test.cpp)

ppet_add_simple_test(render_plan tools/render_plan_test.cpp)

# Live2D 部件不透明度合并（Q1）：把 PartOpacity 曲线从「丢弃」改为逐帧写入，
# 修复同一 moc3 里两套互斥身体被同时渲染。纯头文件、零依赖，三配置均可跑。
add_executable(ppet_part_opacity_plan_test tools/part_opacity_plan_test.cpp)
target_include_directories(ppet_part_opacity_plan_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME part_opacity_plan_unit
         COMMAND ppet_part_opacity_plan_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# stub 配置下的 Part API 可测性（报告 2.2.7）：真实 SDK 与桩都实现 csmGetPart*
# 后，PartOpacity 曲线写入 Core 的整条链路可在无 SDK 环境单测。
if(PPET_WITH_CUBISM_STUB)
    add_executable(ppet_stub_part_api_test tools/stub_part_api_test.cpp)
    target_link_libraries(ppet_stub_part_api_test PRIVATE ppet_model)
    target_include_directories(ppet_stub_part_api_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    add_test(NAME stub_part_api_unit
             COMMAND ppet_stub_part_api_test
             WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
endif()

# 高 DPI 视口解析（Q4）：把 framebuffer 物理像素与窗口逻辑尺寸分离，
# 修复 x2.13 / x1.06 缩放下渲染图被固定 840x600 客户区截断。纯头文件、零依赖。
add_executable(ppet_dpi_layout_test tools/dpi_layout_test.cpp)
target_include_directories(ppet_dpi_layout_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME dpi_layout_unit
         COMMAND ppet_dpi_layout_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# 渲染倍率 / 窗口尺寸（Q2）：倍率变化时窗口等比调整且不被桌面限制压扁，
# 修复「window 固定 437x600，1.0x -> 2.0x 后渲染图被截断」。纯头文件、零依赖。
add_executable(ppet_window_fit_test tools/window_fit_test.cpp)
target_include_directories(ppet_window_fit_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME window_fit_unit
         COMMAND ppet_window_fit_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# 真实内容帧 / 动态像素比：按模型真实渲染像素推算窗口比例与居中 contain fit，
# 验证横向宽幅内容在方形窗口里不被截断（需求 3）。纯头文件、零依赖。
ppet_add_simple_test(live2d_frame tools/live2d_frame_test.cpp)

# 控制台 action <idx> 索引解析：名字与数字索引统一解析为动作目标，
# 索引与 `action list` 的 Idx 列一致。纯头文件、零依赖。
ppet_add_simple_test(console_motion_idx tools/console_motion_idx_test.cpp)

# 分区坐标映射：NormalizedFromRegion 与 RegionFromPoint 互为反查。
# 纯逻辑、零依赖（只含 Model.hpp 头），直接单测。
add_executable(ppet_model_region_test tools/model_region_test.cpp)
add_test(NAME region_unit
         COMMAND ppet_model_region_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# 视线追踪策略（需求 7）：全屏追踪开关 -> 光标源判定 / 最大偏转角度钳制。
# 纯逻辑、零依赖，直接单测。
ppet_add_simple_test(tracking_policy tools/tracking_policy_test.cpp)

# 插件系统（需求 6）：注册 / 启用禁用 / 事件分发 / 兴趣过滤。
# 纯逻辑、零依赖，直接单测。
add_executable(ppet_plugin_test
    tools/plugin_test.cpp
    src/tools/plugin/PluginManager.cpp
)
add_test(NAME plugin_unit
         COMMAND ppet_plugin_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# 插件行为契约（缺陷 5）：状态覆盖仲裁 / 动作池收集排序 / 事件拦截 / ABI 版本。
# 纯逻辑、零依赖，直接单测。
add_executable(ppet_plugin_behavior_test
    tools/plugin_behavior_test.cpp
    src/tools/plugin/PluginManager.cpp
)
add_test(NAME plugin_behavior_unit
         COMMAND ppet_plugin_behavior_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# 动态插件加载（报告 2.3.3）：把一个测试插件编译成 MODULE 库，验证
# ABI 校验 / dlopen 加载 / 目录扫描 / 注册 / 卸载生命周期。
add_library(ppet_test_plugin MODULE tools/test_plugin.cpp)
target_include_directories(ppet_test_plugin PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
set_target_properties(ppet_test_plugin PROPERTIES PREFIX "")
add_executable(ppet_dynamic_plugin_test
    tools/dynamic_plugin_test.cpp
    src/tools/plugin/DynamicPluginLoader.cpp
    src/tools/plugin/PluginManager.cpp)
target_include_directories(ppet_dynamic_plugin_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(ppet_dynamic_plugin_test PRIVATE ${CMAKE_DL_LIBS})
add_dependencies(ppet_dynamic_plugin_test ppet_test_plugin)
if(WIN32)
    set(_ppet_test_plugin_lib "$<TARGET_FILE:ppet_test_plugin>")
else()
    set(_ppet_test_plugin_lib "$<TARGET_FILE:ppet_test_plugin>")
endif()
add_test(NAME dynamic_plugin_unit
         COMMAND ppet_dynamic_plugin_test ${_ppet_test_plugin_lib}
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# VRM 动作识别（需求 4）：从 humanoid 骨骼 / glTF 动画 / 弹簧骨推导
# 「该 VRM 模型能做什么基础动作」（nod/shake/wave、待机）。纯逻辑、零依赖。
ppet_add_simple_test(vrm_motion_profile tools/vrm_motion_profile_test.cpp)

# VRM 动作调度器（缺陷 3）：动作源仲裁 + 回退链（外部 glTF/VRMA 优先，程序化兜底）。
# 纯逻辑、零依赖。
ppet_add_simple_test(vrm_motion_director tools/vrm_motion_director_test.cpp)

# VRMA 解析（缺陷 3 收尾）：骨骼名规范化 / 别名匹配 / 轨道提取。
# VrmaClip.hpp 的匹配函数是纯逻辑，但 LoadVrma 复用 GltfParser.cpp，故链接 ppet_model。
add_executable(ppet_vrma_loader_test tools/vrma_loader_test.cpp)
target_link_libraries(ppet_vrma_loader_test PRIVATE ppet_model)
add_test(NAME vrma_loader_unit
         COMMAND ppet_vrma_loader_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# 分区触摸响应（案例「摸头 / 点击」互动）：head/body/leg/left/right -> 差异化
# 骨骼动作 + 临时表情叠层。纯逻辑、零依赖。
ppet_add_simple_test(touch_response tools/touch_response_test.cpp)

# 凝视跟随（参考 dsh-plugin-vrmpet3d / STVrmPet 的动作交互）：均匀 ramp 起停、
# 鼠标静止休眠、最后方向记忆、头部预算让位、NaN 防御。纯逻辑、零依赖。
ppet_add_simple_test(gaze_follow tools/gaze_follow_test.cpp)

# 弹簧骨积分器（VRM 自然物理）：verlet + stiffness 回正力 + 1-dragForce 阻尼 +
# 重力 dt + 骨长约束 + NaN 防御。纯逻辑、零依赖。
ppet_add_simple_test(spring_integrator tools/spring_integrator_test.cpp)

# VRM MToon 描边宽度单位换算（0.x world *0.1 / 1.0 直接用米）。纯逻辑、零依赖。
ppet_add_simple_test(outline_width tools/outline_width_test.cpp)

# 真实 VRM 模型探针（手动运行，需传入 .vrm 路径）：验证 VRM 0.x MToon 材质与弹簧骨。
add_executable(ppet_qianli_probe tools/qianli_probe.cpp)
target_link_libraries(ppet_qianli_probe PRIVATE ppet_model)

# 智能动作识别（需求 2）：按文件名 / 动作组识别 idle / touch / expression
# 并产出「区域 -> 触摸动作」映射。纯逻辑、零依赖。
add_executable(ppet_motion_recognizer_test
    tools/motion_recognizer_test.cpp
    src/tools/model/MotionRecognizer.cpp
)
add_test(NAME motion_recognizer_unit
         COMMAND ppet_motion_recognizer_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# 程序化待机动画（呼吸 / 重心 / 头部 / 手臂 / 腿部）：IdleAnimator 是纯头文件，
# 零外部依赖，直接单测。
ppet_add_simple_test(idle_animator tools/idle_animator_test.cpp)

# 行为状态机 + 交互累积器：把散落的触摸/拖拽/挂起触发统一成跨帧状态，
# 并在「区域→动作」之上加一层触摸累积（强度 / 变体）。两者都是纯逻辑头文件。
ppet_add_simple_test(behavior_state_machine tools/behavior_state_machine_test.cpp)
ppet_add_simple_test(touch_accumulator tools/touch_accumulator_test.cpp)

# 触摸反应变体选择器：把累积器输出映射成 Normal/Intensified/Fatigued/Confused
# 四类反应，纯逻辑头文件。
ppet_add_simple_test(touch_reaction_selector tools/touch_reaction_selector_test.cpp)

# 窗口坐姿控制器（缺陷 4）：光标靠近窗口上边缘防抖坐下 / 窗口丢失站起 / 锚点
# 跟随。纯逻辑头文件，不依赖平台层。
ppet_add_simple_test(window_sitting_controller tools/window_sitting_controller_test.cpp)

# US-001：托盘菜单树扁平化算法（平台中立纯逻辑）。TrayMenuTree.cpp 只依赖
# Tray.hpp 的类型，不碰平台 API / GL，故三个配置都能编译并单测。
ppet_add_simple_test(tray_menu_tree
    tools/tray_menu_tree_test.cpp
    src/tools/platform/TrayMenuTree.cpp)

# US-003：托盘菜单树构建器（纯逻辑，从 App 抽出）。TrayMenuBuilder.cpp 只依赖
# Config/I18n/Tray 的纯结构定义，不碰 Qt/GL/平台 API，三个配置均可单测。
ppet_add_simple_test(tray_menu_builder
    tools/tray_menu_builder_test.cpp
    src/tools/app/TrayMenuBuilder.cpp)

# US-004：模型加载编排纯逻辑（路径清理/错误分类/配置写回）。
ppet_add_simple_test(model_loader
    tools/model_loader_test.cpp
    src/tools/app/ModelLoader.cpp)

# US-005：对话编排（对话框状态机/说话边沿/气泡开关），纯逻辑。
ppet_add_simple_test(dialogue_director
    tools/dialogue_director_test.cpp
    src/tools/app/DialogueDirector.cpp)

# US-012：外部台词包（JSON 解析 / 白名单校验 / 上限截断 / 非法 UTF-8 净化 / 降级）。
ppet_add_simple_test(dialogue_pack
    tools/dialogue_pack_test.cpp
    src/tools/agent/DialoguePack.cpp
    src/tools/core/FileIO.cpp)

# US-013：英文内置台词库 + 语言切换重载 + 运行期追加（纯逻辑）。
ppet_add_simple_test(dialogue_language
    tools/dialogue_language_test.cpp
    src/tools/agent/DialoguePack.cpp
    src/tools/app/DialogueDirector.cpp
    src/tools/core/FileIO.cpp)

# US-006：窗口几何与拖拽编排（纯逻辑，复用 Math/WindowFit）。
ppet_add_simple_test(window_placement
    tools/window_placement_test.cpp
    src/tools/core/WindowPlacement.cpp)

# 内置骨骼动作（VRM-VPet 风格：点头 / 摇头 / 挥手）：播放器 + 关键帧插值，
# 纯逻辑，不依赖渲染层。
add_executable(ppet_bone_motion_test
    tools/bone_motion_test.cpp
    src/tools/model/BoneMotion.cpp
)
add_test(NAME bone_motion_unit
         COMMAND ppet_bone_motion_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# 动画过渡原语（报告：动画播放间自然过渡）：缓动曲线 + 权重守恒 crossfade。
# 纯逻辑，不依赖渲染层。
add_executable(ppet_transition_easing_test
    tools/transition_easing_test.cpp
    src/tools/model/BoneMotion.cpp
)
add_test(NAME transition_easing_unit
         COMMAND ppet_transition_easing_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# Live2D 物理（头发摇曳）：解析 physics3.json + 摆锤求解。
# 纯逻辑，不依赖 Cubism SDK，三种 CMake 配置均可编译运行。
add_executable(ppet_live2d_physics_test
    tools/live2d_physics_test.cpp
    api/live2d/Live2DPhysics.cpp
)
add_test(NAME live2d_physics_unit
         COMMAND ppet_live2d_physics_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# Live2D 动作分组与待机回归：验证「空名动作组按文件名推断」「Meta.Loop 循环」
# 「Segments 解析」三件事，防止待机动画再次变成「完全不动」。
# 纯逻辑（不链接 ppet_model），三种 CMake 配置均可编译运行。
add_executable(ppet_live2d_motion_group_test
    tools/live2d_motion_group_test.cpp
    api/live2d/Live2DMotion.cpp
    src/tools/core/FileIO.cpp
)
target_include_directories(ppet_live2d_motion_group_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME live2d_motion_group_unit
         COMMAND ppet_live2d_motion_group_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# Live2D manifest/motion 解析：验证 HitAreas 与 FadeIn/FadeOut 元数据真被解析，
# 是动作调度器的数据源。直接编译所需 .cpp（不链接 ppet_model，避免与 Cubism
# 后端配置耦合），三种配置均可运行。
add_executable(ppet_live2d_manifest_test
    tools/live2d_manifest_test.cpp
    api/live2d/Live2DManifest.cpp
    api/live2d/Live2DMotion.cpp
    src/tools/core/FileIO.cpp
)
add_test(NAME live2d_manifest_unit
         COMMAND ppet_live2d_manifest_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# 模型加载失败弹窗冒烟测试（Qt 6 / offscreen）。
add_executable(ppet_error_dialog_smoke
    tools/error_dialog_smoke.cpp
    src/ui/ErrorDialog.cpp
    src/tools/core/I18n.cpp
    src/tools/core/Log.cpp
)
target_link_libraries(ppet_error_dialog_smoke PRIVATE Qt6::Widgets)
add_test(NAME error_dialog_smoke
         COMMAND $<TARGET_FILE:ppet_error_dialog_smoke>
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
set_tests_properties(error_dialog_smoke PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    SKIP_RETURN_CODE 2)
# ASAN 下本用例会在退出期被 LeakSanitizer 判为泄漏，但栈全部落在第三方：
# QLabel::setHtml -> QTextDocument -> QFontEngineMultiFontConfig -> libfontconfig
# 的 FcFontMatch/FcFontRenderPrepare 字体回退缓存（fontconfig 进程级缓存，
# 退出时并不释放）。与项目代码无关，且在基线提交上同样复现。
# 与 6 个 GL 图形用例同一处理：只关泄漏检测，ASAN 的越界/UAF 检测仍然生效。
ppet_no_leak_check(error_dialog_smoke)

# ---------------------------------------------------------------------------
# 文案翻译器（Compiler/i18n_gen）的单元测试
# ---------------------------------------------------------------------------
add_executable(ppet_i18n_gen_test
    Compiler/i18n_gen/i18n_gen.cpp
    Compiler/i18n_gen/i18n_gen_test.cpp
)
target_include_directories(ppet_i18n_gen_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/Compiler/i18n_gen
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
add_test(NAME i18n_gen_unit
         COMMAND ppet_i18n_gen_test
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# 端到端检查：真实的文案源文件能不能被翻译器正确处理，
# 并且与构建时生成的 .inl 内容一致（防止有人改了 JSON 却忘了重建）。
add_test(NAME i18n_gen_project
         COMMAND ppet_i18n_gen
                 --out ${PPET_I18N_INL}
                 --struct ${PPET_I18N_STRUCT_HEADER}
                 --zh ${PPET_I18N_ZH}
                 --en ${PPET_I18N_EN}
                 --check
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# 渲染层冒烟测试必须跑在真实 GL 上下文里，所以优先用 xvfb-run 提供虚拟显示；
# 没有 xvfb 时直接运行，测试程序在没有显示时会以退出码 2 表示「跳过图形检查」。
if(TARGET ppet_render_smoke)
    if(PPET_XVFB_RUN)
        add_test(NAME render_smoke
                 COMMAND ${PPET_XVFB_RUN} -a $<TARGET_FILE:ppet_render_smoke>
                 WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
    else()
        add_test(NAME render_smoke
                 COMMAND ppet_render_smoke
                 WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
    endif()
    set_tests_properties(render_smoke PROPERTIES SKIP_RETURN_CODE 2)
    ppet_no_leak_check(render_smoke)
endif()

# 端到端集成测试同样需要真实的 GL 上下文与测试素材。
if(TARGET ppet_render_integration)
    if(PPET_XVFB_RUN)
        add_test(NAME render_integration
                 COMMAND ${PPET_XVFB_RUN} -a $<TARGET_FILE:ppet_render_integration>
                 WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
    else()
        add_test(NAME render_integration
                 COMMAND ppet_render_integration
                 WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
    endif()
    set_tests_properties(render_integration PROPERTIES SKIP_RETURN_CODE 2)
    ppet_no_leak_check(render_integration)
endif()

# 设置界面冒烟测试（Qt）：用 offscreen 平台插件运行，无需真实显示。
if(TARGET ppet_settings_panel_smoke)
    add_test(NAME settings_panel_smoke
             COMMAND $<TARGET_FILE:ppet_settings_panel_smoke>
             WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
    # QT_QPA_PLATFORM=offscreen：不依赖 X / 显示器；
    # SKIP_RETURN_CODE 2：offscreen 插件不可用或 QApplication 初始化失败时跳过。
    set_tests_properties(settings_panel_smoke PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        SKIP_RETURN_CODE 2)
endif()

if(TARGET ppet_debug_panel_smoke)
    add_test(NAME debug_panel_smoke
             COMMAND $<TARGET_FILE:ppet_debug_panel_smoke>
             WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
    set_tests_properties(debug_panel_smoke PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        SKIP_RETURN_CODE 2)
    # 同 error_dialog_smoke：诊断面板用 QLabel::setHtml 渲染富文本，退出期
    # libfontconfig 的字体回退缓存会被 LeakSanitizer 记账（第三方泄漏，基线即存在）。
    ppet_no_leak_check(debug_panel_smoke)
endif()

if(TARGET ppet_bubble_widget_smoke)
    add_test(NAME bubble_widget_smoke
             COMMAND $<TARGET_FILE:ppet_bubble_widget_smoke>
             WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
    set_tests_properties(bubble_widget_smoke PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        SKIP_RETURN_CODE 2)
endif()

# ZIP 模型包导入测试：需要一个测试用 zip。
# 测试包由 tools/gen_test_zip.py 生成（含一个最小 PMX 与一张贴图），
# 生成后再运行导入测试。
set(PPET_TEST_ZIP ${CMAKE_CURRENT_BINARY_DIR}/testdata/model_package.zip)
if(TARGET ppet_zip_test)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND AND
       EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_test_zip.py)
        add_test(NAME zip_package_test
                 COMMAND ${Python3_EXECUTABLE}
                         ${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_test_zip.py
                         ${PPET_TEST_ZIP})
        set_tests_properties(zip_package_test PROPERTIES
            FIXTURES_SETUP ppet_zip_fixture)

        add_test(NAME zip_import_test
                 COMMAND $<TARGET_FILE:ppet_zip_test> ${PPET_TEST_ZIP}
                 WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
        set_tests_properties(zip_import_test PROPERTIES
            FIXTURES_REQUIRED ppet_zip_fixture
            SKIP_RETURN_CODE 2)
    endif()
endif()

# PMX 模型包（.zip）专项测试
#
# PMX 文件不内嵌图形数据，只记录贴图路径，因此 .zip 是它的一等公民导入方式。
# 测试覆盖：完整包 / 缺贴图诊断 / 贴图大小写不一致 / 贴图在子目录。
add_executable(ppet_pmx_package_test
    tools/pmx_package_test.cpp
    src/tools/core/ModelPackage.cpp
    src/tools/core/ZipArchive.cpp
    src/tools/core/Log.cpp
)
target_link_libraries(ppet_pmx_package_test PRIVATE ppet_model ppet_zlib)

find_package(Python3 COMPONENTS Interpreter QUIET)
set(PPET_PMX_ZIP_DIR ${CMAKE_CURRENT_BINARY_DIR}/testdata/pmx_zip)
if(Python3_Interpreter_FOUND AND
   EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_test_pmx_zip.py)
    add_test(NAME pmx_package_gen
             COMMAND ${Python3_EXECUTABLE}
                     ${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_test_pmx_zip.py
                     ${PPET_PMX_ZIP_DIR})
    set_tests_properties(pmx_package_gen PROPERTIES
        FIXTURES_SETUP ppet_pmx_zip_fixture)

    add_test(NAME pmx_package_test
             COMMAND $<TARGET_FILE:ppet_pmx_package_test> ${PPET_PMX_ZIP_DIR})
    set_tests_properties(pmx_package_test PROPERTIES
        FIXTURES_REQUIRED ppet_pmx_zip_fixture
        SKIP_RETURN_CODE 2)
endif()

# 中文路径测试：无需外部素材，可直接运行。
if(TARGET ppet_unicode_path_test)
    add_test(NAME unicode_path_test
             COMMAND $<TARGET_FILE:ppet_unicode_path_test>
             WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
endif()

# 渲染验证工具自身也进 ctest：对仓库自带素材跑一次
# 「加载 -> 渲染 -> glReadPixels -> 判定」，需要 xvfb 提供虚拟显示。
# Linux 真机/Windows 上的完整三类模型验收见 tools/windows_verify.ps1。
if(TARGET ppet_render_verify AND PPET_XVFB_RUN)
    foreach(_rv IN ITEMS pmx vrm)
        add_test(NAME render_verify_${_rv}
                 COMMAND ${PPET_XVFB_RUN} -a $<TARGET_FILE:ppet_render_verify>
                         --model ${CMAKE_CURRENT_SOURCE_DIR}/tools/testdata/test.${_rv}
                         --shot ${CMAKE_CURRENT_BINARY_DIR}/verify_${_rv}.png
                         --report ${CMAKE_CURRENT_BINARY_DIR}/verify_${_rv}.json
                         --width 320 --height 400 --frames 10
                 WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
        set_tests_properties(render_verify_${_rv} PROPERTIES SKIP_RETURN_CODE 2)
        ppet_no_leak_check(render_verify_${_rv})
    endforeach()

    # 清屏契约回归：复现「漏清屏 -> 帧缓冲零像素，但间接指标全绿」这一真实 bug，
    # 断言清屏组出图、漏清屏组零像素，钉死主循环每帧 ClearTransparent() 的必要性。
    add_test(NAME render_verify_clear_contract
             COMMAND ${CMAKE_COMMAND}
                     -DRENDER_VERIFY=$<TARGET_FILE:ppet_render_verify>
                     -DMODEL=${CMAKE_CURRENT_SOURCE_DIR}/tools/testdata/test.pmx
                     -DOUTDIR=${CMAKE_CURRENT_BINARY_DIR}/clear_contract
                     -DXVFB=${PPET_XVFB_RUN}
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/verify_clear_contract.cmake
             WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
    ppet_no_leak_check(render_verify_clear_contract)
endif()

# ---------------------------------------------------------------------------
# 文案翻译器的消费方登记
#
# src/tools/core/I18n.cpp 会 include 生成出来的 src/tools/core/I18nStrings.inl，
# 因此凡是编译了 I18n.cpp 的目标，都需要：
#   1) 依赖 ppet_i18n_gen_run —— 保证 .inl 已经生成；
#   2) 把生成目录加进头文件搜索路径。
#
# 这里统一扫描全部目标来登记，避免以后新增目标时漏掉（漏了就是
# "fatal error: src/tools/core/I18nStrings.inl: No such file or directory"）。
# ---------------------------------------------------------------------------
# 显式登记函数：新增「直接编译 I18n.cpp」的目标时可主动调用，避免依赖下方扫描。
function(ppet_register_i18n_consumer _target)
    add_dependencies(${_target} ppet_i18n_gen_run)
    target_include_directories(${_target} PRIVATE ${PPET_I18N_GEN_DIR})
    set_property(GLOBAL APPEND PROPERTY PPET_I18N_CONSUMERS ${_target})
endfunction()

# 扫描兜底：按「文件名」而非完整路径字符串匹配（报告 2.3.6）。
# 原来用 "src/tools/core/I18n.cpp" 精确匹配 SOURCES，路径写法一变（./、换目录、
# 生成器表达式）就静默漏登记，表现为编译期找不到 .inl。这里改为 basename 匹配。
get_property(_ppet_all_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
set(_ppet_i18n_consumer_count 0)
foreach(_ppet_t IN LISTS _ppet_all_targets)
    get_target_property(_ppet_t_sources ${_ppet_t} SOURCES)
    if(NOT _ppet_t_sources)
        continue()
    endif()
    set(_ppet_has_i18n FALSE)
    foreach(_src IN LISTS _ppet_t_sources)
        if(_src STREQUAL "_ppet_t_sources-NOTFOUND")
            continue()
        endif()
        get_filename_component(_src_name "${_src}" NAME)
        if(_src_name STREQUAL "I18n.cpp")
            set(_ppet_has_i18n TRUE)
            break()
        endif()
    endforeach()
    if(_ppet_has_i18n)
        ppet_register_i18n_consumer(${_ppet_t})
        math(EXPR _ppet_i18n_consumer_count "${_ppet_i18n_consumer_count} + 1")
    endif()
endforeach()

# 防静默失效：若一个消费者都没登记到，说明扫描逻辑已失效（例如 I18n.cpp 被
# 移走或改名），立刻显性失败，而不是等到某个 TU 报 "No such file"。
if(_ppet_i18n_consumer_count EQUAL 0)
    message(FATAL_ERROR
        "文案翻译器消费者登记失败：没有任何目标编译 I18n.cpp，"
        "内嵌表 I18nStrings.inl 可能不会被生成。请检查 I18n.cpp 的路径或显式调用 "
        "ppet_register_i18n_consumer(<target>)。")
endif()
message(STATUS "文案翻译器：共登记 ${_ppet_i18n_consumer_count} 个消费者目标（basename 匹配 + 零命中断言）")
