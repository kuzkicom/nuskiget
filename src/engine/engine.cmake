# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC

add_library(ng_engine_core STATIC
  src/engine/extent_map.cpp
  src/engine/bandwidth_limiter.cpp
  src/engine/rules_and_site_manager.cpp
  src/engine/scheduler.cpp)
target_include_directories(ng_engine_core PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_LIST_DIR}")
target_link_libraries(ng_engine_core PUBLIC Nuski::core PRIVATE ng_warnings)
ng_assert_no_forbidden_deps(ng_engine_core)

add_library(ng_engine STATIC
  src/engine/job_supervisor.cpp
  src/engine/live_download_engine.cpp)
target_link_libraries(ng_engine PUBLIC ng_engine_core ng_core ng_storage ng_net Nuski::core
  PRIVATE ng_warnings)
ng_assert_no_forbidden_deps(ng_engine)
