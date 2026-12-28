# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC

add_executable(test_live_engine tests/integration/test_live_engine.cpp)
target_link_libraries(test_live_engine PRIVATE fg_engine fg_warnings)
add_test(NAME test_live_engine COMMAND test_live_engine)
add_test(NAME test_live_engine_offline COMMAND test_live_engine --offline)
set_tests_properties(test_live_engine test_live_engine_offline PROPERTIES
  TIMEOUT 60 ENVIRONMENT_MODIFICATION "DBUS_SESSION_BUS_ADDRESS=unset:")
# The live pause/resume check measures a 100 ms deadline. Run it without
# concurrent rendering audits or transfers competing for the same worker.
set_tests_properties(test_live_engine PROPERTIES SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
