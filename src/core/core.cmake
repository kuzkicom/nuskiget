# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
add_library(ng_core STATIC
  src/core/redacting_log.cpp
  src/core/pathsafe.cpp
  src/core/batch_generator.cpp
  src/core/url_utils.cpp)
target_include_directories(ng_core PUBLIC include src)
target_link_libraries(ng_core PUBLIC Nuski::core PRIVATE ng_warnings)
ng_assert_no_forbidden_deps(ng_core)
