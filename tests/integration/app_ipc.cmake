# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC

add_executable(test_app_ipc tests/integration/test_app_ipc.cpp)
target_link_libraries(test_app_ipc PRIVATE ng_app_controller ng_app_ipc ng_engine ng_warnings)
add_dependencies(test_app_ipc nuskiget nuskiget-nmhost)
add_test(NAME test_app_ipc COMMAND test_app_ipc
  $<TARGET_FILE:nuskiget> $<TARGET_FILE:nuskiget-nmhost>)
set_tests_properties(test_app_ipc PROPERTIES TIMEOUT 60
  ENVIRONMENT_MODIFICATION "DISPLAY=unset:;WAYLAND_DISPLAY=unset:;DBUS_SESSION_BUS_ADDRESS=unset:")
