# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC

file(GLOB _ng_test_frags CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/*.cmake"
  "${CMAKE_CURRENT_SOURCE_DIR}/tests/integration/*.cmake"
  "${CMAKE_CURRENT_SOURCE_DIR}/tests/ui/*.cmake")
list(SORT _ng_test_frags)
foreach(_frag IN LISTS _ng_test_frags)
  include("${_frag}")
endforeach()
