# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC

add_library(fg_app_ipc STATIC src/app/ipc_bridge.cpp)
target_link_libraries(fg_app_ipc PUBLIC fg_nmhost_lib fg_core Nuski::core PRIVATE fg_warnings)
fg_assert_no_forbidden_deps(fg_app_ipc)

add_library(fg_app_controller STATIC src/app/app_controller.cpp)
target_link_libraries(fg_app_controller PUBLIC fg_app_ipc fg_ui PRIVATE fg_warnings)

add_executable(fractureget src/app/main.cpp)
target_link_libraries(fractureget PRIVATE fg_app_controller fg_app_ipc fg_engine fg_ui fg_nmhost_lib fg_core
  fg_storage fg_net Nuski::app Nuski::agent fg_warnings)
target_compile_definitions(fractureget PRIVATE FG_VERSION="${PROJECT_VERSION}")
add_dependencies(fractureget fractureget-nmhost)
add_custom_command(TARGET fractureget POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_SOURCE_DIR}/assets"
          "$<TARGET_FILE_DIR:fractureget>/assets"
  VERBATIM)
