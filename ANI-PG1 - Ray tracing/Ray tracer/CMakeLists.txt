cmake_minimum_required(VERSION 3.20)
project(RayTracer VERSION 1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

file(GLOB_RECURSE HEADERS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/external/*.h"
)
file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/external/*.cpp"
)
add_executable(raytracer ${SOURCES} ${HEADERS} 
    "${CMAKE_CURRENT_SOURCE_DIR}/external/TBIG.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/external/TBRDF.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/external/TCubeMap.cpp"
)

if(MSVC)
    target_compile_options(raytracer PRIVATE /W4 /permissive- /O2)
else()
    target_compile_options(raytracer PRIVATE -Wall -Wextra -Wpedantic -O2)
endif()

target_include_directories(raytracer PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/external"
)

add_custom_target(run
    COMMAND $<TARGET_FILE:raytracer>
    DEPENDS raytracer
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    COMMENT "Running RayTracer..."
)