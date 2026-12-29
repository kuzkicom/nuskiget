# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC

find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
  add_test(NAME download_cli COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/integration/test_release.py" $<TARGET_FILE:nuskiget>)
  set_tests_properties(download_cli PROPERTIES TIMEOUT 120)
endif()

find_program(NG_NODE_EXECUTABLE NAMES node nodejs)
if(NG_NODE_EXECUTABLE)
  add_test(NAME browser_handoff COMMAND "${NG_NODE_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/integration/test_extension.js")
endif()
