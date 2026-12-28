# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
add_executable(test_workbench_audit tests/ui/test_workbench_audit.cpp)
target_link_libraries(test_workbench_audit PRIVATE fg_ui fg_warnings)
add_test(NAME workbench_audit COMMAND test_workbench_audit)
