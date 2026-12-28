# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
add_library(fg_ui STATIC
  src/ui/appearance.cpp
  src/ui/icons.cpp
  src/ui/jet_block_map.cpp
  src/ui/workbench_window.cpp
  src/ui/panels.cpp
  src/ui/dialogs/dialogs.cpp
  src/ui/dialogs/folder.cpp
  src/ui/dialogs/library.cpp
  src/ui/dialogs/grabber.cpp
  src/ui/drop_zone_window.cpp
  src/platform/tray_adapter.cpp
  src/platform/notification_helper.cpp
  src/platform/clipboard_monitor.cpp
  src/platform/safe_open_and_scanner.cpp)
target_link_libraries(fg_ui PUBLIC fg_core Nuski::app Nuski::ui Nuski::dock Nuski::canvas
  Nuski::desktop Nuski::devtools Nuski::agent Nuski::dialogs PRIVATE fg_warnings)
if(WIN32)
  target_link_libraries(fg_ui PRIVATE shell32 user32 winmm advapi32)
elseif(APPLE)
  target_link_libraries(fg_ui PRIVATE "-framework AppKit" "-framework Foundation")
endif()
