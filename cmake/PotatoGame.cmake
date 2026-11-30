# potato_add_game(<target> SOURCES <files>... [PROJECT_DIR <dir>])
#
# Builds a game executable from its sources plus every .cpp/.h under <dir>/assets (scripts
# made in the editor; new files are picked up on the next build). PROJECT_DIR defaults to
# the calling CMakeLists.txt's folder and must hold assets/. One source defines main() and
# calls potato::run(). With POTATO_BUILD_EDITOR the executable opens the editor on the project.
#
# The engine's shaders and built-in assets and the project's assets are copied next to the
# executable on every build. Debug and editor builds read the source trees instead.
#
# <target>_package writes a release folder, ${CMAKE_BINARY_DIR}/package/<target>/: the player
# executable (no editor) and data.pak with every shader and asset. With POTATO_BUILD_EDITOR a
# separate <target>Player executable is built for it. MAX_TEXTURE_SIZE <px> shrinks material
# textures bigger than that while packaging. See docs/Building.md.
#
# Hot reload (POTATO_HOT_RELOAD, editor builds on Linux, CMake 3.27+): the scripts under
# assets/ go into a separate shared library, <target>_scripts, instead of the executable.
# The editor rebuilds and reloads it in Edit mode when a script changes. The executable exports
# the engine's symbols for it (ENABLE_EXPORTS, whole engine archive). Game sources (SOURCES)
# stay in the executable: they can use script types' inline members but not call functions
# defined in a script's .cpp. The player and non-editor builds link the scripts in as before.
function(potato_add_game target)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "PROJECT_DIR;MAX_TEXTURE_SIZE" "SOURCES")
    if(NOT ARG_MAX_TEXTURE_SIZE)
        set(ARG_MAX_TEXTURE_SIZE 0)
    endif()
    if(NOT ARG_PROJECT_DIR)
        set(ARG_PROJECT_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    endif()
    cmake_path(ABSOLUTE_PATH ARG_PROJECT_DIR NORMALIZE)
    if(NOT ARG_PROJECT_DIR MATCHES "/$")
        string(APPEND ARG_PROJECT_DIR "/")
    endif()

    file(GLOB_RECURSE scripts CONFIGURE_DEPENDS "${ARG_PROJECT_DIR}assets/*.cpp" "${ARG_PROJECT_DIR}assets/*.h")

    set(hot_reload OFF)
    if(POTATO_BUILD_EDITOR AND POTATO_HOT_RELOAD AND CMAKE_SYSTEM_NAME STREQUAL "Linux"
            AND CMAKE_VERSION VERSION_GREATER_EQUAL 3.27)
        set(hot_reload ON)
    endif()
    # Hooks that ignore their ScriptContext are normal in scripts; don't warn about them
    set(script_flags ${POTATO_WARNING_FLAGS}
            "$<IF:$<STREQUAL:${CMAKE_CXX_COMPILER_FRONTEND_VARIANT},MSVC>,/wd4100,-Wno-unused-parameter>")

    # OBJECT so REGISTER_SCRIPT registrars aren't dropped by the linker. With hot reload the
    # scripts aren't in it; they get the same include folders and definitions below.
    if(hot_reload)
        add_library(${target}_code OBJECT ${ARG_SOURCES})
    else()
        add_library(${target}_code OBJECT ${ARG_SOURCES} ${scripts})
    endif()
    target_link_libraries(${target}_code PUBLIC Potato::Engine)
    target_include_directories(${target}_code PRIVATE "${ARG_PROJECT_DIR}assets")
    target_compile_options(${target}_code PRIVATE ${script_flags})

    add_executable(${target} "${POTATO_SDK_DIR}/src/launcher/Run.cpp")
    target_link_libraries(${target} PRIVATE ${target}_code Potato::Engine)
    set(player ${target})
    if(POTATO_BUILD_EDITOR)
        target_link_libraries(${target} PRIVATE Potato::Editor)
        target_compile_definitions(${target} PRIVATE POTATO_WITH_EDITOR)
        # The same game without the editor, for packaging; only built by <target>_package
        set(player ${target}Player)
        add_executable(${player} EXCLUDE_FROM_ALL "${POTATO_SDK_DIR}/src/launcher/Run.cpp")
        target_link_libraries(${player} PRIVATE ${target}_code Potato::Engine)
        target_compile_options(${player} PRIVATE ${POTATO_WARNING_FLAGS})
    endif()

    if(hot_reload)
        # The scripts, loaded by the editor at startup and reloaded when they change. Compiled
        # against the engine's headers but not linked to it: the executable provides the engine,
        # so there's one copy of its state.
        add_library(${target}_scripts MODULE ${scripts} "${POTATO_SDK_DIR}/src/launcher/ScriptLibrary.cpp")
        target_link_libraries(${target}_scripts PRIVATE "$<COMPILE_ONLY:Potato::Engine>")
        target_include_directories(${target}_scripts PRIVATE "${ARG_PROJECT_DIR}assets"
                "$<TARGET_PROPERTY:${target}_code,INCLUDE_DIRECTORIES>")
        target_compile_definitions(${target}_scripts PRIVATE "$<TARGET_PROPERTY:${target}_code,COMPILE_DEFINITIONS>")
        # GCC marks inline statics STB_GNU_UNIQUE, which makes a library impossible to unload
        target_compile_options(${target}_scripts PRIVATE ${script_flags} "$<$<CXX_COMPILER_ID:GNU>:-fno-gnu-unique>")
        # No LTO: it only slows the rebuild a script change waits for
        set_target_properties(${target}_scripts PROPERTIES PREFIX "lib"
                INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO OFF)
        # Every script includes it; precompiled, a one-script change rebuilds in about a second
        target_precompile_headers(${target}_scripts PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:<Potato/Script.h$<ANGLE-R>>")

        # Every engine symbol, exported, even ones only scripts use
        get_target_property(engine_target Potato::Engine ALIASED_TARGET)
        set_target_properties(${target} PROPERTIES ENABLE_EXPORTS ON)
        target_link_options(${target} PRIVATE
                "LINKER:--whole-archive" "$<TARGET_FILE:${engine_target}>" "LINKER:--no-whole-archive")
        add_dependencies(${target} ${target}_scripts)
        target_compile_definitions(${target} PRIVATE
                "POTATO_SCRIPT_LIBRARY=\"$<TARGET_FILE:${target}_scripts>\""
                "POTATO_SCRIPT_TARGET=\"${target}_scripts\"")

        # The player links them in
        target_sources(${player} PRIVATE ${scripts})
        target_include_directories(${player} PRIVATE "${ARG_PROJECT_DIR}assets"
                "$<TARGET_PROPERTY:${target}_code,INCLUDE_DIRECTORIES>")
        target_compile_definitions(${player} PRIVATE "$<TARGET_PROPERTY:${target}_code,COMPILE_DEFINITIONS>")
        target_compile_options(${player} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:-Wno-unused-parameter>")
    endif()
    set(package_dir "${CMAKE_BINARY_DIR}/package/${target}")
    add_custom_target(${target}_package
            COMMAND PotatoPack
                    --engine "${POTATO_SDK_DIR}" --project "${ARG_PROJECT_DIR}" --out "${package_dir}"
                    --exe "$<TARGET_FILE:${player}>" --name "${target}"
                    --max-texture-size ${ARG_MAX_TEXTURE_SIZE}
            DEPENDS PotatoPack ${player}
            COMMENT "Packaging ${target} into ${package_dir}"
            VERBATIM)
    # The editor's File > Build Game runs <target>_package; Rebuild & Restart runs <target>
    target_compile_definitions(${target} PRIVATE
            "POTATO_CMAKE_COMMAND=\"${CMAKE_COMMAND}\""
            "POTATO_BINARY_DIR=\"${CMAKE_BINARY_DIR}\""
            "POTATO_BUILD_CONFIG=\"$<CONFIG>\""
            "POTATO_PACKAGE_TARGET=\"${target}_package\""
            "POTATO_GAME_TARGET=\"${target}\""
            "POTATO_PACKAGE_DIR=\"${package_dir}\"")
    target_compile_definitions(${target} PRIVATE
            "$<$<OR:$<CONFIG:Debug>,$<BOOL:${POTATO_BUILD_EDITOR}>>:POTATO_PROJECT_DIR=\"${ARG_PROJECT_DIR}\">")
    target_compile_options(${target} PRIVATE ${POTATO_WARNING_FLAGS})
    if(POTATO_IPO_SUPPORTED)
        set_target_properties(${target} ${target}_code PROPERTIES
                INTERPROCEDURAL_OPTIMIZATION_RELEASE ON
                INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO ON)
    endif()

    # Project assets copied last, so they override built-ins of the same name
    if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.26)
        set(copy copy_directory_if_different)
    else()
        set(copy copy_directory)
    endif()
    add_custom_target(${target}_resources ALL
            COMMAND ${CMAKE_COMMAND} -E ${copy} "${POTATO_SDK_DIR}/shaders" "$<TARGET_FILE_DIR:${target}>/shaders"
            COMMAND ${CMAKE_COMMAND} -E ${copy} "${POTATO_SDK_DIR}/assets" "$<TARGET_FILE_DIR:${target}>/assets"
            COMMAND ${CMAKE_COMMAND} -E ${copy} "${ARG_PROJECT_DIR}assets" "$<TARGET_FILE_DIR:${target}>/assets"
            COMMENT "Copying ${target} shaders and assets")
    add_dependencies(${target} ${target}_resources)
endfunction()
