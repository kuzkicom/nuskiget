# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
add_executable(test_core_storage tests/unit/test_core_storage.cpp)
target_link_libraries(test_core_storage PRIVATE ng_storage ng_warnings)
add_test(NAME test_core_storage COMMAND test_core_storage)
