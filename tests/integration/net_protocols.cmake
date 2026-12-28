# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
add_executable(test_net_protocols tests/integration/test_net_protocols.cpp)
target_link_libraries(test_net_protocols PRIVATE fg_net fg_warnings)
add_test(NAME test_net_protocols COMMAND test_net_protocols)
add_test(NAME test_net_offline COMMAND test_net_protocols --offline)
set_tests_properties(test_net_protocols test_net_offline PROPERTIES TIMEOUT 30)
