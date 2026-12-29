# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC

add_library(ng_nmhost_lib STATIC
  src/nmhost/nmhost_framing.cpp
  src/nmhost/browser_installer.cpp)
target_include_directories(ng_nmhost_lib PUBLIC "${CMAKE_CURRENT_LIST_DIR}")
target_link_libraries(ng_nmhost_lib PUBLIC Nuski::core PRIVATE ng_warnings)
ng_assert_no_forbidden_deps(ng_nmhost_lib)

add_executable(nuskiget-nmhost src/nmhost/nmhost_main.cpp)
target_link_libraries(nuskiget-nmhost PRIVATE ng_nmhost_lib Nuski::core ng_warnings)
ng_assert_no_forbidden_deps(nuskiget-nmhost)
