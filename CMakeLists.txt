# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
cmake_minimum_required(VERSION 3.24)
project(FractureGet VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(APPLE)
  if(POLICY CMP0156)
    cmake_policy(SET CMP0156 NEW)
  endif()
  if(POLICY CMP0179)
    cmake_policy(SET CMP0179 NEW)
  endif()
  enable_language(OBJCXX)
  set(CMAKE_OBJCXX_STANDARD 20)
  set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
endif()

option(FG_BUILD_TESTS "Build FractureGet automated test suite" ON)
option(FG_BUILD_SPIKES "Build Phase 0 platform verification spikes" ON)
set(FG_SANITIZER "OFF" CACHE STRING "Sanitizer mode: OFF, ASAN_UBSAN, TSAN")

add_library(fg_warnings INTERFACE)
if(MSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  target_compile_options(fg_warnings INTERFACE /W4 /utf-8 /permissive-)
  target_compile_definitions(fg_warnings INTERFACE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
else()
  target_compile_options(fg_warnings INTERFACE -Wall -Wextra -Wpedantic)
  if(FG_SANITIZER STREQUAL "ASAN_UBSAN")
    target_compile_options(fg_warnings INTERFACE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(fg_warnings INTERFACE -fsanitize=address,undefined)
  elseif(FG_SANITIZER STREQUAL "TSAN")
    target_compile_options(fg_warnings INTERFACE -fsanitize=thread -fno-omit-frame-pointer)
    target_link_options(fg_warnings INTERFACE -fsanitize=thread)
  endif()
endif()

if(UNIX AND NOT APPLE)
  target_compile_definitions(fg_warnings INTERFACE _FILE_OFFSET_BITS=64)
endif()

include(cmake/NuskiDeps.cmake)
fg_resolve_nuski()

# Helper: verify headless targets never pull Nuski::ui or Nuski::net
function(fg_assert_no_forbidden_deps target_name)
  get_target_property(_libs ${target_name} LINK_LIBRARIES)
  get_target_property(_iface ${target_name} INTERFACE_LINK_LIBRARIES)
  set(_all "${_libs};${_iface}")
  foreach(_forbid IN ITEMS Nuski::ui nuski_ui Nuski::net nuski_net Nuski::app nuski_app)
    if("${_all}" MATCHES "(^|;)${_forbid}(;|$)")
      message(FATAL_ERROR "Isolation violation: target '${target_name}' must not link '${_forbid}'")
    endif()
  endforeach()
endfunction()

# Modular sub-fragments (added as phases land)
foreach(_frag
  src/core/core.cmake
  src/net/net.cmake
  src/storage/storage.cmake
  src/engine/engine.cmake
  src/ui/ui.cmake
  src/nmhost/nmhost.cmake
  src/app/app.cmake)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_frag}")
    include("${CMAKE_CURRENT_SOURCE_DIR}/${_frag}")
  endif()
endforeach()

include(CTest)
if(FG_BUILD_SPIKES AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/spikes/spikes.cmake")
  include("${CMAKE_CURRENT_SOURCE_DIR}/tests/spikes/spikes.cmake")
endif()
if(FG_BUILD_TESTS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/tests.cmake")
  include("${CMAKE_CURRENT_SOURCE_DIR}/tests/tests.cmake")
endif()

include(cmake/Release.cmake)
