cmake_minimum_required(VERSION 3.21)
project(UltimateInputEngine VERSION 1.0.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)

add_library(${PROJECT_NAME} SHARED
    src/main.cpp
    src/subtick/api.cpp
    src/subtick/runtime.cpp
    src/subtick/engine/subtick_engine.cpp
    src/subtick/engine/timeline.cpp
    src/subtick/hooks/game_layer.cpp
)
target_include_directories(${PROJECT_NAME} PRIVATE src/subtick src/subtick/include)
target_compile_definitions(${PROJECT_NAME} PRIVATE NOMINMAX)
if(NOT DEFINED ENV{GEODE_SDK} OR NOT EXISTS "$ENV{GEODE_SDK}/CMakeLists.txt")
    message(FATAL_ERROR "GEODE_SDK must point to a Geode SDK checkout.")
endif()
add_subdirectory("$ENV{GEODE_SDK}" "${CMAKE_CURRENT_BINARY_DIR}/geode")
setup_geode_mod(${PROJECT_NAME} DONT_INSTALL)
