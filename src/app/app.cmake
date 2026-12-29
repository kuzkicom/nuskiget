# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC

add_library(ng_app_ipc STATIC src/app/ipc_bridge.cpp)
target_link_libraries(ng_app_ipc PUBLIC ng_nmhost_lib ng_core Nuski::core PRIVATE ng_warnings)
ng_assert_no_forbidden_deps(ng_app_ipc)

add_library(ng_app_controller STATIC src/app/app_controller.cpp)
target_link_libraries(ng_app_controller PUBLIC ng_app_ipc ng_ui PRIVATE ng_warnings)

add_executable(nuskiget src/app/main.cpp)
target_link_libraries(nuskiget PRIVATE ng_app_controller ng_app_ipc ng_engine ng_ui ng_nmhost_lib ng_core
  ng_storage ng_net Nuski::app Nuski::agent ng_warnings)
target_compile_definitions(nuskiget PRIVATE NG_VERSION="${PROJECT_VERSION}")
add_dependencies(nuskiget nuskiget-nmhost)
add_custom_command(TARGET nuskiget POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_SOURCE_DIR}/assets"
          "$<TARGET_FILE_DIR:nuskiget>/assets"
  VERBATIM)
