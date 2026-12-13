cmake_minimum_required(VERSION 3.21)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)

project(Veloce VERSION 0.1.0)

file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS src/main.cpp src/core/*.cpp)

if (WIN32)
    file(GLOB_RECURSE BACKEND_SOURCES CONFIGURE_DEPENDS src/backend/windows/*.cpp)
elseif (ANDROID)
    file(GLOB_RECURSE BACKEND_SOURCES CONFIGURE_DEPENDS src/backend/android/*.cpp)
else()
    file(GLOB_RECURSE BACKEND_SOURCES CONFIGURE_DEPENDS src/backend/unsupported/*.cpp)
endif()
list(APPEND SOURCES ${BACKEND_SOURCES})

# Set up the mod binary
add_library(${PROJECT_NAME} SHARED ${SOURCES})

set(VELOCE_BRANCH unknown)
set(VELOCE_COMMIT unknown)
find_package(Git QUIET)
if (Git_FOUND)
    set(GIT_HERE ${GIT_EXECUTABLE} -c safe.directory=${CMAKE_CURRENT_SOURCE_DIR} -C ${CMAKE_CURRENT_SOURCE_DIR})
    execute_process(COMMAND ${GIT_HERE} rev-parse --abbrev-ref HEAD
        OUTPUT_VARIABLE GIT_BRANCH RESULT_VARIABLE GIT_BRANCH_RESULT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    execute_process(COMMAND ${GIT_HERE} rev-parse --short HEAD
        OUTPUT_VARIABLE GIT_COMMIT RESULT_VARIABLE GIT_COMMIT_RESULT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if (GIT_BRANCH_RESULT EQUAL 0)
        set(VELOCE_BRANCH ${GIT_BRANCH})
    endif()
    if (GIT_COMMIT_RESULT EQUAL 0)
        set(VELOCE_COMMIT ${GIT_COMMIT})
    endif()
endif()
if (EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/.git/logs/HEAD)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/.git/logs/HEAD)
endif()
set_source_files_properties(src/core/Overlay.cpp PROPERTIES COMPILE_DEFINITIONS
    "VELOCE_BRANCH=\"${VELOCE_BRANCH}\";VELOCE_COMMIT=\"${VELOCE_COMMIT}\"")

if (NOT DEFINED ENV{GEODE_SDK})
    message(FATAL_ERROR "Unable to find Geode SDK! Please define GEODE_SDK environment variable to point to Geode")
else()
    message(STATUS "Found Geode: $ENV{GEODE_SDK}")
endif()

add_subdirectory($ENV{GEODE_SDK} ${CMAKE_CURRENT_BINARY_DIR}/geode)

# Set up dependencies, resources, and link Geode.
setup_geode_mod(${PROJECT_NAME})

if (ANDROID)
    target_link_libraries(${PROJECT_NAME} EGL mediandk android)
elseif (WIN32)
    target_link_libraries(${PROJECT_NAME} mfplat mfreadwrite mfuuid strmiids d3d10 d3d11 dxgi ole32 opengl32)
endif()
