# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC

add_library(fg_nmhost_lib STATIC
  src/nmhost/nmhost_framing.cpp
  src/nmhost/browser_installer.cpp)
target_include_directories(fg_nmhost_lib PUBLIC "${CMAKE_CURRENT_LIST_DIR}")
target_link_libraries(fg_nmhost_lib PUBLIC Nuski::core PRIVATE fg_warnings)
fg_assert_no_forbidden_deps(fg_nmhost_lib)

add_executable(fractureget-nmhost src/nmhost/nmhost_main.cpp)
target_link_libraries(fractureget-nmhost PRIVATE fg_nmhost_lib Nuski::core fg_warnings)
fg_assert_no_forbidden_deps(fractureget-nmhost)
