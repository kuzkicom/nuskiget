# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC

add_library(fg_engine_core STATIC
  src/engine/extent_map.cpp
  src/engine/bandwidth_limiter.cpp
  src/engine/rules_and_site_manager.cpp
  src/engine/scheduler.cpp)
target_include_directories(fg_engine_core PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_LIST_DIR}")
target_link_libraries(fg_engine_core PUBLIC Nuski::core PRIVATE fg_warnings)
fg_assert_no_forbidden_deps(fg_engine_core)
