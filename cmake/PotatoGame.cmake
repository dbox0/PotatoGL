# potato_add_game(<target> SOURCES <files>... [PROJECT_DIR <dir>])
#
# Builds a game executable from its sources plus every .cpp/.h under <dir>/assets (scripts
# made in the editor; new files are picked up on the next build). PROJECT_DIR defaults to
# the calling CMakeLists.txt's folder and must hold assets/. One source defines main() and
# calls potato::run(). With POTATO_BUILD_EDITOR the executable opens the editor on the project.
#
# The engine's shaders and built-in assets and the project's assets are copied next to the
# executable on every build. Debug and editor builds read the source trees instead.
function(potato_add_game target)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "PROJECT_DIR" "SOURCES")
    if(NOT ARG_PROJECT_DIR)
        set(ARG_PROJECT_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    endif()
    cmake_path(ABSOLUTE_PATH ARG_PROJECT_DIR NORMALIZE)
    if(NOT ARG_PROJECT_DIR MATCHES "/$")
        string(APPEND ARG_PROJECT_DIR "/")
    endif()

    file(GLOB_RECURSE scripts CONFIGURE_DEPENDS "${ARG_PROJECT_DIR}assets/*.cpp" "${ARG_PROJECT_DIR}assets/*.h")

    # OBJECT so REGISTER_SCRIPT registrars aren't dropped by the linker
    add_library(${target}_code OBJECT ${ARG_SOURCES} ${scripts})
    target_link_libraries(${target}_code PUBLIC Potato::Engine)
    target_include_directories(${target}_code PRIVATE "${ARG_PROJECT_DIR}assets")
    # Hooks that ignore their ScriptContext are normal in scripts; don't warn about them
    target_compile_options(${target}_code PRIVATE ${POTATO_WARNING_FLAGS}
            "$<IF:$<STREQUAL:${CMAKE_CXX_COMPILER_FRONTEND_VARIANT},MSVC>,/wd4100,-Wno-unused-parameter>")

    add_executable(${target} "${POTATO_SDK_DIR}/src/launcher/Run.cpp")
    target_link_libraries(${target} PRIVATE ${target}_code Potato::Engine)
    if(POTATO_BUILD_EDITOR)
        target_link_libraries(${target} PRIVATE Potato::Editor)
        target_compile_definitions(${target} PRIVATE POTATO_WITH_EDITOR)
    endif()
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
