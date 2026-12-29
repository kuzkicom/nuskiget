# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC

add_executable(test_extent_simulator tests/unit/test_extent_simulator.cpp)
target_link_libraries(test_extent_simulator PRIVATE ng_engine_core ng_warnings)
add_test(NAME test_extent_simulator COMMAND test_extent_simulator)
