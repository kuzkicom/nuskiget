# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
add_library(fg_storage STATIC
  src/storage/sidecar_meta.cpp
  src/storage/disk_executor.cpp
  src/storage/motw.cpp
  src/storage/catalog_store.cpp
  src/storage/import_export.cpp)
target_link_libraries(fg_storage PUBLIC fg_core Nuski::core Nuski::store PRIVATE fg_warnings)
if(WIN32)
  target_sources(fg_storage PRIVATE src/storage/file_sink_win.cpp src/storage/credential_vault_win.cpp)
  target_link_libraries(fg_storage PRIVATE advapi32)
else()
  target_sources(fg_storage PRIVATE src/storage/file_sink_posix.cpp)
  if(APPLE)
    target_sources(fg_storage PRIVATE src/storage/credential_vault_mac.mm)
    target_link_libraries(fg_storage PRIVATE "-framework Security" "-framework Foundation")
  else()
    target_sources(fg_storage PRIVATE src/storage/credential_vault_linux.cpp)
    target_link_libraries(fg_storage PRIVATE ${CMAKE_DL_LIBS})
  endif()
endif()
fg_assert_no_forbidden_deps(fg_storage)
