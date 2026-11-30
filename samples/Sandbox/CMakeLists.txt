cmake_minimum_required(VERSION 3.24)
project(Sandbox LANGUAGES C CXX)

# Built from the SDK's own build (POTATO_BUILD_SAMPLES), or standalone: cmake -S samples/Sandbox -B build.
# A game in its own repository does the same with its SDK checkout, or with FetchContent:
#   FetchContent_Declare(Potato GIT_REPOSITORY <url> GIT_TAG <tag>)
#   FetchContent_MakeAvailable(Potato)
if(NOT TARGET Potato::Engine)
    set(POTATO_SDK "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "Potato SDK checkout")
    if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
        set(CMAKE_BUILD_TYPE RelWithDebInfo)
    endif()
    add_subdirectory("${POTATO_SDK}" potato)
endif()

file(GLOB_RECURSE SANDBOX_SOURCES CONFIGURE_DEPENDS src/*.cpp src/*.h)
potato_add_game(Sandbox SOURCES ${SANDBOX_SOURCES})
target_include_directories(Sandbox_code PRIVATE src)
