# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
# The process launcher and browser bridge resolve their siblings at runtime.
install(TARGETS fractureget fractureget-nmhost RUNTIME DESTINATION .)
install(DIRECTORY assets LICENSES legal DESTINATION .)
install(FILES README.md LICENSE LICENSING.md COMMERCIAL-LICENSE.md THIRD_PARTY_NOTICES.md DESTINATION .)
foreach(browser chromium firefox)
  install(FILES extension/background.js extension/content_links.js extension/popup.html extension/popup.js
          DESTINATION extensions/${browser})
  install(FILES extension/manifest.${browser}.json DESTINATION extensions/${browser} RENAME manifest.json)
endforeach()
if(WIN32)
  install(FILES packaging/Install.ps1 DESTINATION .)
elseif(NOT APPLE)
  install(PROGRAMS packaging/install.sh DESTINATION .)
  install(FILES packaging/fractureget.desktop DESTINATION .)
endif()
