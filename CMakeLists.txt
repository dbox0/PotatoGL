cmake_minimum_required(VERSION 3.24)
project(Potato LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(PROJECT_IS_TOP_LEVEL AND NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

include(FetchContent)

option(POTATO_BUILD_EDITOR "Build the ImGui editor; games open it on their project" ON)
option(POTATO_BUILD_SAMPLES "Build the sample games in samples/" ${PROJECT_IS_TOP_LEVEL})
option(POTATO_BUILD_TESTS "Build the headless tests in tests/ (run with ctest)" OFF)
option(POTATO_HOT_RELOAD "Editor builds: scripts in a shared library the editor reloads when they change (Linux)" ON)

# SDL3 and glm use an installed package if found, otherwise they are downloaded.
# A downloaded SDL3 is built static so no DLL has to sit next to the executable.
set(SDL_SHARED OFF CACHE BOOL "")
set(SDL_STATIC ON CACHE BOOL "")
set(SDL_TEST_LIBRARY OFF CACHE BOOL "")
FetchContent_Declare(SDL3
    GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
    GIT_TAG release-3.4.20
    GIT_SHALLOW TRUE
    FIND_PACKAGE_ARGS CONFIG)
FetchContent_Declare(glm
    GIT_REPOSITORY https://github.com/g-truc/glm.git
    GIT_TAG 1.0.3
    GIT_SHALLOW TRUE
    FIND_PACKAGE_ARGS)

# SOURCE_SUBDIR points at a missing dir so their own CMakeLists are skipped
FetchContent_Declare(cgltf
    GIT_REPOSITORY https://github.com/jkuhlmann/cgltf.git
    GIT_TAG v1.15
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR none)
FetchContent_Declare(ufbx
    GIT_REPOSITORY https://github.com/ufbx/ufbx.git
    GIT_TAG v0.23.1
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR none)
FetchContent_Declare(stb
    URL https://github.com/nothings/stb/archive/6b5799bae8a1fe3792691ef4b72ae26434c3e799.tar.gz
    SOURCE_SUBDIR none)
FetchContent_Declare(imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG v1.93.0-docking
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR none)
FetchContent_Declare(imguizmo
    GIT_REPOSITORY https://github.com/CedricGuillemet/ImGuizmo.git
    GIT_TAG 5b473bc30438dc128520b90b688745bca85c4a91
    SOURCE_SUBDIR none)

FetchContent_Declare(EnTT
    GIT_REPOSITORY https://github.com/skypjack/entt.git
    GIT_TAG v4.0.0
    GIT_SHALLOW TRUE)

FetchContent_Declare(json
    URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz)

# Jolt Physics. Its CMakeLists lives in Build/. Only the library: no samples, tests or viewer.
# The debug renderer (JPH_DEBUG_RENDERER) is compiled in with the editor, which draws it in
# the Scene view, and left out of player-only builds. Floating point stays strict: Jolt
# breaks under -ffast-math.
set(TARGET_UNIT_TESTS OFF CACHE BOOL "")
set(TARGET_HELLO_WORLD OFF CACHE BOOL "")
set(TARGET_PERFORMANCE_TEST OFF CACHE BOOL "")
set(TARGET_SAMPLES OFF CACHE BOOL "")
set(TARGET_VIEWER OFF CACHE BOOL "")
set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "")
set(OVERRIDE_CXX_FLAGS OFF CACHE BOOL "")
set(DOUBLE_PRECISION OFF CACHE BOOL "")
set(CPP_RTTI_ENABLED ON CACHE BOOL "")
set(CPP_EXCEPTIONS_ENABLED ON CACHE BOOL "")
set(USE_STATIC_MSVC_RUNTIME_LIBRARY OFF CACHE BOOL "")
set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "")
# Jolt gates its debug renderer on its own config names (Debug, Release), which miss
# RelWithDebInfo; the "distribution" switch turns it on for every config instead.
set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
set(DEBUG_RENDERER_IN_DISTRIBUTION ${POTATO_BUILD_EDITOR} CACHE BOOL "" FORCE)
set(PROFILER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "")
set(ENABLE_OBJECT_STREAM OFF CACHE BOOL "")
set(ENABLE_INSTALL OFF CACHE BOOL "")
# No GPU compute backends: they pull in Vulkan / DirectX / Metal
set(JPH_USE_VK OFF CACHE BOOL "")
set(JPH_USE_DX12 OFF CACHE BOOL "")
set(JPH_USE_MTL OFF CACHE BOOL "")
set(JPH_USE_CPU_COMPUTE OFF CACHE BOOL "")
# The default x86 instruction sets (AVX2, FMA, F16C, LZCNT, BMI) are all on Haswell, the
# minimum target; they're compiled into the engine too, since Jolt exports them.
FetchContent_Declare(JoltPhysics
    GIT_REPOSITORY https://github.com/jrouwe/JoltPhysics.git
    GIT_TAG v5.7.0
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR Build)

FetchContent_MakeAvailable(SDL3 glm cgltf ufbx stb EnTT json JoltPhysics)

# LTO for optimized builds, so script hooks inline into the runner's loops across files.
# Set after the dependencies so only targets defined below get it.
include(CheckIPOSupported)
check_ipo_supported(RESULT POTATO_IPO_SUPPORTED OUTPUT IPO_ERROR LANGUAGES C CXX)
set(POTATO_IPO_SUPPORTED ${POTATO_IPO_SUPPORTED} CACHE INTERNAL "")
if(POTATO_IPO_SUPPORTED)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO ON)
endif()

# glad 2.0.8, GL 4.3 core, no extensions. Regenerate with:
#   python -m glad --api "gl:core=4.3" --extensions "" --reproducible --out-path src/third_party/glad c
add_library(glad STATIC src/third_party/glad/src/gl.c)
target_include_directories(glad SYSTEM PUBLIC src/third_party/glad/include)

add_library(cgltf STATIC src/third_party/cgltf_impl.c)
target_include_directories(cgltf SYSTEM PUBLIC ${cgltf_SOURCE_DIR})

add_library(ufbx STATIC ${ufbx_SOURCE_DIR}/ufbx.c)
target_include_directories(ufbx SYSTEM PUBLIC ${ufbx_SOURCE_DIR})

add_library(stb_image STATIC src/third_party/stb_image_impl.c src/third_party/stb_truetype_impl.c)
target_include_directories(stb_image SYSTEM PUBLIC ${stb_SOURCE_DIR})


set(WARNING_FLAGS "$<IF:$<STREQUAL:${CMAKE_CXX_COMPILER_FRONTEND_VARIANT},MSVC>,/W4;/permissive-,-Wall;-Wextra;-Wpedantic>")
set(POTATO_WARNING_FLAGS "${WARNING_FLAGS}" CACHE INTERNAL "")
set(POTATO_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}" CACHE INTERNAL "")

# Public SDK headers for user scripts: #include <Potato/Math.h>
add_library(PotatoMath INTERFACE
        src/potato/Potato/Math.h
        src/potato/Potato/Math/Easing.h
        src/potato/Potato/Math/Interpolation.h
        src/potato/Potato/Math/Trig.h
        src/potato/Potato/Math/Types.h)
add_library(Potato::Math ALIAS PotatoMath)
target_include_directories(PotatoMath INTERFACE src/potato)
target_link_libraries(PotatoMath INTERFACE glm::glm)
target_compile_features(PotatoMath INTERFACE cxx_std_20)

# Public SDK headers for user scripts: #include <Potato/Core.h> (Time, ...)
add_library(PotatoCore INTERFACE
        src/potato/Potato/Core.h
        src/potato/Potato/Core/Time.h)
add_library(Potato::Core ALIAS PotatoCore)
target_include_directories(PotatoCore INTERFACE src/potato)
target_compile_features(PotatoCore INTERFACE cxx_std_20)

# Everything except the editor; must never link imgui
add_library(PotatoEngine STATIC
        src/potato/Potato/Game.h
        src/potato/Potato/Potato.h
        src/potato/Potato/Script.h
        src/engine/anim/AnimAsset.cpp
        src/engine/anim/AnimAsset.h
        src/engine/anim/AnimGraph.cpp
        src/engine/anim/AnimGraph.h
        src/engine/anim/AnimGraphPlayer.cpp
        src/engine/anim/AnimGraphPlayer.h
        src/engine/anim/AnimationSystem.cpp
        src/engine/anim/AnimationSystem.h
        src/engine/anim/Clip.h
        src/engine/anim/Ik.cpp
        src/engine/anim/Ik.h
        src/engine/anim/Pose.cpp
        src/engine/anim/Pose.h
        src/engine/anim/Skeleton.h
        src/engine/app/App.cpp
        src/engine/app/App.h
        src/engine/app/CameraController.cpp
        src/engine/app/CameraController.h
        src/engine/app/Game.h
        src/engine/app/Overlay.h
        src/engine/app/PlayMode.h
        src/engine/app/ProjectConfig.h
        src/engine/app/Settings.cpp
        src/engine/app/Settings.h
        src/engine/assets/AssetCache.cpp
        src/engine/assets/AssetCache.h
        src/engine/assets/AssetTypes.cpp
        src/engine/assets/AssetTypes.h
        src/engine/assets/Environment.cpp
        src/engine/assets/Environment.h
        src/engine/assets/FbxLoader.cpp
        src/engine/assets/FbxLoader.h
        src/engine/assets/GltfLoader.cpp
        src/engine/assets/GltfLoader.h
        src/engine/assets/Image.cpp
        src/engine/assets/Image.h
        src/engine/assets/Material.cpp
        src/engine/assets/Material.h
        src/engine/assets/Model.cpp
        src/engine/assets/ModelMeta.cpp
        src/engine/assets/ModelMeta.h
        src/engine/assets/Model.h
        src/engine/assets/Primitives.cpp
        src/engine/assets/Primitives.h
        src/engine/assets/SpriteMeta.cpp
        src/engine/assets/SpriteMeta.h
        src/engine/core/InplaceFunction.h
        src/engine/core/EngineTime.h
        src/engine/core/EventBus.h
        src/engine/core/Input.h
        src/engine/core/LogCapture.cpp
        src/engine/core/LogCapture.h
        src/engine/core/Pack.cpp
        src/engine/core/Pack.h
        src/engine/core/Paths.cpp
        src/engine/core/Paths.h
        src/engine/core/Prefs.cpp
        src/engine/core/Prefs.h
        src/engine/input/InputActions.cpp
        src/engine/input/InputActions.h
        src/engine/physics/Physics.cpp
        src/engine/physics/Physics.h
        src/engine/physics/PhysicsWorld.cpp
        src/engine/reflect/ComponentRegistry.h
        src/engine/gfx/DrawCommand.h
        src/engine/gfx/DrawData.h
        src/engine/gfx/GeometryBuffer.cpp
        src/engine/gfx/GeometryBuffer.h
        src/engine/gfx/GpuProfiler.cpp
        src/engine/gfx/GpuProfiler.h
        src/engine/gfx/IndirectBuffer.cpp
        src/engine/gfx/IndirectBuffer.h
        src/engine/gfx/LightData.h
        src/engine/gfx/MaterialData.h
        src/engine/gfx/OutlineMask.cpp
        src/engine/gfx/OutlineMask.h
        src/engine/gfx/PickBuffer.cpp
        src/engine/gfx/PickBuffer.h
        src/engine/gfx/RenderTarget.cpp
        src/engine/gfx/RenderTarget.h
        src/engine/gfx/Shader.cpp
        src/engine/gfx/Shader.h
        src/engine/gfx/ShadowMap.cpp
        src/engine/gfx/ShadowMap.h
        src/engine/gfx/RangeAllocator.h
        src/engine/gfx/SkinnedGeometry.cpp
        src/engine/gfx/SkinnedGeometry.h
        src/engine/gfx/TextureArray.cpp
        src/engine/gfx/TextureArray.h
        src/engine/gfx/Vertex.h
        src/engine/render/LightClusters.cpp
        src/engine/render/LightClusters.h
        src/engine/render/Renderer.cpp
        src/engine/render/Renderer.h
        src/engine/render/UIRenderer.cpp
        src/engine/render/UIRenderer.h
        src/engine/scene/Camera.cpp
        src/engine/scene/Camera.h
        src/engine/scene/ComponentReflection.cpp
        src/engine/scene/ComponentReflection.h
        src/engine/scene/Components.h
        src/engine/scene/Prefab.cpp
        src/engine/scene/Prefab.h
        src/engine/scene/SaveGame.cpp
        src/engine/scene/SaveGame.h
        src/engine/scene/Scene.cpp
        src/engine/scene/Scene.h
        src/engine/scene/SceneSerializer.cpp
        src/engine/scene/SceneSerializer.h
        src/engine/scene/TagsAndLayers.cpp
        src/engine/scene/TagsAndLayers.h
        src/engine/scene/Transform.cpp
        src/engine/scene/Transform.h
        src/engine/script/GameObject.h
        src/engine/script/ScriptContext.h
        src/engine/script/ScriptRegistry.h
        src/engine/script/ScriptHotReload.cpp
        src/engine/script/ScriptHotReload.h
        src/engine/script/ScriptModule.cpp
        src/engine/script/ScriptModule.h
        src/engine/script/ScriptRunner.cpp
        src/engine/script/Coroutine.h
        src/engine/script/EventListeners.h
        src/engine/script/ScriptRunner.h
        src/engine/script/Scheduler.cpp
        src/engine/script/Scheduler.h
        src/engine/ui/Font.cpp
        src/engine/ui/Font.h
        src/engine/ui/UiComponents.h
        src/engine/ui/UiHitTest.cpp
        src/engine/ui/UiHitTest.h
        src/engine/ui/UiLayout.cpp
        src/engine/ui/UiLayout.h
        src/engine/ui/UiReflection.cpp
        src/engine/ui/UiReflection.h
        src/engine/ui/UiSystems.cpp
        src/engine/ui/UiSystems.h
        src/engine/ui/UiText.cpp
        src/engine/ui/UiText.h)
add_library(Potato::Engine ALIAS PotatoEngine)
target_include_directories(PotatoEngine PUBLIC src src/potato)
target_link_libraries(PotatoEngine PUBLIC glad EnTT::EnTT SDL3::SDL3 glm::glm Potato::Math Potato::Core PRIVATE cgltf ufbx stb_image nlohmann_json::nlohmann_json Jolt)
# Jolt's headers as system headers, so the engine's warning flags skip them. Its compile
# definitions and instruction-set flags still come through the Jolt target.
target_include_directories(PotatoEngine SYSTEM PRIVATE ${joltphysics_SOURCE_DIR})
target_compile_features(PotatoEngine PUBLIC cxx_std_20)
# Debug and editor builds read the engine's shaders and built-in assets from the source tree,
# so shader edits hot reload. Games do the same for their project (potato_add_game).
target_compile_definitions(PotatoEngine PRIVATE "$<$<OR:$<CONFIG:Debug>,$<BOOL:${POTATO_BUILD_EDITOR}>>:POTATO_ENGINE_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/\">")
target_compile_options(PotatoEngine PRIVATE ${WARNING_FLAGS})

if(POTATO_BUILD_EDITOR)
    FetchContent_MakeAvailable(imgui imguizmo)
    add_library(imgui STATIC
            ${imgui_SOURCE_DIR}/imgui.cpp
            ${imgui_SOURCE_DIR}/imgui_demo.cpp
            ${imgui_SOURCE_DIR}/imgui_draw.cpp
            ${imgui_SOURCE_DIR}/imgui_tables.cpp
            ${imgui_SOURCE_DIR}/imgui_widgets.cpp
            ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp
            ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
            ${imguizmo_SOURCE_DIR}/src/ImGuizmo.cpp)
    target_include_directories(imgui SYSTEM PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends ${imguizmo_SOURCE_DIR}/src)
    target_link_libraries(imgui PUBLIC SDL3::SDL3)

    add_library(PotatoEditor STATIC
            src/editor/AnimatorPanel.cpp
            src/editor/AnimatorPanel.h
            src/editor/AnimationViewer.cpp
            src/editor/AnimationViewer.h
            src/editor/AssetOps.cpp
            src/editor/AssetOps.h
            src/editor/CanvasPanel.cpp
            src/editor/ChildProcess.cpp
            src/editor/ChildProcess.h
            src/editor/CanvasPanel.h
            src/editor/ConsolePanel.cpp
            src/editor/ConsolePanel.h
            src/editor/DebugPanel.cpp
            src/editor/DebugPanel.h
            src/editor/DragDrop.h
            src/editor/EditCommands.cpp
            src/editor/EditCommands.h
            src/editor/EditHistory.cpp
            src/editor/EditHistory.h
            src/editor/Editor.cpp
            src/editor/Editor.h
            src/editor/InputActionsPanel.cpp
            src/editor/InputActionsPanel.h
            src/editor/InspectorPanel.cpp
            src/editor/ModelImport.cpp
            src/editor/ModelImport.h
            src/editor/InspectorPanel.h
            src/editor/PostProcessPanel.cpp
            src/editor/PostProcessPanel.h
            src/editor/BuildGamePanel.cpp
            src/editor/BuildGamePanel.h
            src/editor/ShadowsPanel.cpp
            src/editor/ShadowsPanel.h
            src/editor/ProfilerPanel.cpp
            src/editor/ProfilerPanel.h
            src/editor/ProjectPanel.cpp
            src/editor/ProjectPanel.h
            src/editor/SceneActions.cpp
            src/editor/SceneActions.h
            src/editor/SceneDialogs.cpp
            src/editor/SceneDialogs.h
            src/editor/SceneGizmos.cpp
            src/editor/SceneGizmos.h
            src/editor/SceneHierarchyPanel.cpp
            src/editor/SceneHierarchyPanel.h
            src/editor/SceneViewPanel.cpp
            src/editor/SceneViewPanel.h
            src/editor/ScriptRebuild.cpp
            src/editor/ScriptRebuild.h
            src/editor/Selection.h
            src/editor/ThumbnailCache.cpp
            src/editor/ThumbnailCache.h
            src/editor/ViewportPanel.cpp
            src/editor/ViewportPanel.h)
    add_library(Potato::Editor ALIAS PotatoEditor)
    target_link_libraries(PotatoEditor PUBLIC PotatoEngine PRIVATE imgui nlohmann_json::nlohmann_json)
    target_compile_options(PotatoEditor PRIVATE ${WARNING_FLAGS})
endif()

# Packaging: PotatoPack writes a game's release folder (see docs/Building.md)
add_library(PotatoPackLib STATIC src/tools/PackBuilder.cpp src/tools/PackBuilder.h)
target_link_libraries(PotatoPackLib PUBLIC PotatoEngine PRIVATE nlohmann_json::nlohmann_json stb_image)
target_include_directories(PotatoPackLib PUBLIC src/tools)
target_compile_options(PotatoPackLib PRIVATE ${WARNING_FLAGS})
add_executable(PotatoPack src/tools/PotatoPack.cpp)
target_link_libraries(PotatoPack PRIVATE PotatoPackLib)
target_compile_options(PotatoPack PRIVATE ${WARNING_FLAGS})

include(cmake/PotatoGame.cmake)

if(POTATO_BUILD_SAMPLES)
    add_subdirectory(samples/Sandbox)
endif()

if(POTATO_BUILD_TESTS)
    enable_testing()
    add_executable(PhysicsTests tests/PhysicsTests.cpp)
    target_link_libraries(PhysicsTests PRIVATE PotatoEngine)
    target_compile_options(PhysicsTests PRIVATE ${WARNING_FLAGS})
    add_test(NAME PhysicsTests COMMAND PhysicsTests)
    add_executable(InputTests tests/InputTests.cpp)
    target_link_libraries(InputTests PRIVATE PotatoEngine)
    target_compile_options(InputTests PRIVATE ${WARNING_FLAGS})
    add_test(NAME InputTests COMMAND InputTests)
    add_executable(SaveGameTests tests/SaveGameTests.cpp)
    target_link_libraries(SaveGameTests PRIVATE PotatoEngine)
    target_compile_options(SaveGameTests PRIVATE ${WARNING_FLAGS})
    add_test(NAME SaveGameTests COMMAND SaveGameTests)
    add_executable(SchedulerTests tests/SchedulerTests.cpp)
    target_link_libraries(SchedulerTests PRIVATE PotatoEngine)
    target_compile_options(SchedulerTests PRIVATE ${WARNING_FLAGS})
    add_test(NAME SchedulerTests COMMAND SchedulerTests)
    add_executable(PackTests tests/PackTests.cpp)
    target_link_libraries(PackTests PRIVATE PotatoPackLib)
    target_compile_options(PackTests PRIVATE ${WARNING_FLAGS})
    add_test(NAME PackTests COMMAND PackTests)
    # Script libraries swapped under a live scene (see cmake/PotatoGame.cmake: hot reload)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_VERSION VERSION_GREATER_EQUAL 3.27)
        add_executable(HotReloadTests tests/HotReloadTests.cpp)
        target_link_libraries(HotReloadTests PRIVATE PotatoEngine)
        target_compile_options(HotReloadTests PRIVATE ${WARNING_FLAGS})
        set_target_properties(HotReloadTests PROPERTIES ENABLE_EXPORTS ON)
        target_link_options(HotReloadTests PRIVATE
                "LINKER:--whole-archive" "$<TARGET_FILE:PotatoEngine>" "LINKER:--no-whole-archive")
        foreach(version 0 1 2)
            add_library(HotReloadMoverV${version} MODULE tests/hotreload/Mover.cpp src/launcher/ScriptLibrary.cpp)
            target_link_libraries(HotReloadMoverV${version} PRIVATE "$<COMPILE_ONLY:PotatoEngine>")
            target_compile_definitions(HotReloadMoverV${version} PRIVATE MOVER_VERSION=${version})
            target_compile_options(HotReloadMoverV${version} PRIVATE
                    -Wno-unused-parameter "$<$<CXX_COMPILER_ID:GNU>:-fno-gnu-unique>")
            add_dependencies(HotReloadTests HotReloadMoverV${version})
            target_compile_definitions(HotReloadTests PRIVATE
                    "MOVER_V${version}=\"$<TARGET_FILE:HotReloadMoverV${version}>\"")
        endforeach()
        target_compile_definitions(HotReloadTests PRIVATE "HOTRELOAD_DIR=\"${CMAKE_CURRENT_BINARY_DIR}\"")
        add_test(NAME HotReloadTests COMMAND HotReloadTests)
    endif()
endif()
