cmake_minimum_required(VERSION 3.22)
project(VideoApp VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
if(MSVC)
  add_compile_options(/utf-8 /W3 /EHsc /permissive-)
  add_compile_definitions(_USE_MATH_DEFINES NOMINMAX)
else()
  add_compile_options(-Wall -Wextra)
endif()

option(VA_BUILD_TESTS "Tests bauen" ON)

# --- Qt 6
find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets OpenGL OpenGLWidgets Network Multimedia Concurrent)
if(VA_BUILD_TESTS)
  find_package(Qt6 REQUIRED COMPONENTS Test)
endif()

# --- GLM (Mathematik): Systempaket oder aus GitHub
find_package(glm QUIET)
if(NOT glm_FOUND AND NOT TARGET glm::glm)
  include(FetchContent)
  FetchContent_Declare(glm GIT_REPOSITORY https://github.com/g-truc/glm.git GIT_TAG 1.0.1 GIT_SHALLOW TRUE)
  FetchContent_MakeAvailable(glm)
endif()
if(NOT TARGET glm::glm)
  add_library(glm::glm INTERFACE IMPORTED)
  if(TARGET glm)
    target_link_libraries(glm::glm INTERFACE glm)
  else()
    set_target_properties(glm::glm PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "${GLM_INCLUDE_DIRS}")
  endif()
endif()

# --- FFmpeg
include(cmake/FindFFmpeg.cmake)

add_subdirectory(src/core)
add_subdirectory(src/media)
add_subdirectory(src/render)
add_subdirectory(src/app)
add_subdirectory(src/cli)

if(VA_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
