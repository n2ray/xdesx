cmake_minimum_required(VERSION 3.16)
project(xdesx-compute-fix CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# SPIRV-Tools is a build+link dependency only; no Vulkan headers are involved.
# The optimizer lives in libSPIRV-Tools-opt, the validator/serializer in
# libSPIRV-Tools, so both are linked.  SPIRV_TOOLS_STATIC prefers the archives,
# which keeps the guest runtime free of a libSPIRV-Tools.so dependency.
option(SPIRV_TOOLS_STATIC "link the SPIRV-Tools static archives" OFF)

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  pkg_check_modules(SPIRV_TOOLS QUIET SPIRV-Tools)
endif()
if(SPIRV_TOOLS_FOUND)
  set(SPIRV_TOOLS_INCLUDE_DIRS ${SPIRV_TOOLS_INCLUDE_DIRS})
else()
  find_path(SPIRV_TOOLS_INCLUDE_DIRS spirv-tools/libspirv.hpp)
endif()

if(SPIRV_TOOLS_STATIC)
  find_file(SPIRV_TOOLS_CORE_LIB NAMES libSPIRV-Tools.a)
  find_file(SPIRV_TOOLS_OPT_LIB NAMES libSPIRV-Tools-opt.a)
  if(NOT SPIRV_TOOLS_CORE_LIB OR NOT SPIRV_TOOLS_OPT_LIB)
    message(FATAL_ERROR "SPIRV_TOOLS_STATIC: static archives not found")
  endif()
else()
  find_library(SPIRV_TOOLS_CORE_LIB NAMES SPIRV-Tools libSPIRV-Tools)
  find_library(SPIRV_TOOLS_OPT_LIB NAMES SPIRV-Tools-opt libSPIRV-Tools-opt)
endif()
if(NOT SPIRV_TOOLS_INCLUDE_DIRS OR NOT SPIRV_TOOLS_CORE_LIB OR NOT SPIRV_TOOLS_OPT_LIB)
  message(FATAL_ERROR "SPIRV-Tools (headers + core + opt libraries) not found")
endif()

add_library(xdesx-compute-fix SHARED compute-fix.cpp)
target_include_directories(xdesx-compute-fix PRIVATE ${SPIRV_TOOLS_INCLUDE_DIRS})
target_compile_options(xdesx-compute-fix PRIVATE
  -fPIC -fvisibility=hidden -fvisibility-inlines-hidden -Wall -Wextra)
target_link_libraries(xdesx-compute-fix PRIVATE
  ${SPIRV_TOOLS_OPT_LIB} ${SPIRV_TOOLS_CORE_LIB})
set_target_properties(xdesx-compute-fix PROPERTIES
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON)
