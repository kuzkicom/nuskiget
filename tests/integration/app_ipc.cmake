# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC

add_executable(test_app_ipc tests/integration/test_app_ipc.cpp)
target_link_libraries(test_app_ipc PRIVATE fg_app_controller fg_app_ipc fg_engine fg_warnings)
add_dependencies(test_app_ipc fractureget fractureget-nmhost)
add_test(NAME test_app_ipc COMMAND test_app_ipc
  $<TARGET_FILE:fractureget> $<TARGET_FILE:fractureget-nmhost>)
set_tests_properties(test_app_ipc PROPERTIES TIMEOUT 60
  ENVIRONMENT_MODIFICATION "DISPLAY=unset:;WAYLAND_DISPLAY=unset:;DBUS_SESSION_BUS_ADDRESS=unset:")
