# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
add_library(fg_core STATIC
  src/core/redacting_log.cpp
  src/core/pathsafe.cpp
  src/core/batch_generator.cpp
  src/core/url_utils.cpp)
target_include_directories(fg_core PUBLIC include src)
target_link_libraries(fg_core PUBLIC Nuski::core PRIVATE fg_warnings)
fg_assert_no_forbidden_deps(fg_core)
