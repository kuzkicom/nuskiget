# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC

add_executable(test_nmhost tests/unit/test_nmhost.cpp)
target_link_libraries(test_nmhost PRIVATE fg_nmhost_lib Nuski::core fg_warnings)
add_test(NAME test_nmhost COMMAND test_nmhost $<TARGET_FILE:fractureget-nmhost>)
