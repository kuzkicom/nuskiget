# Third-Party Notices & Runtime Dependency Inventory

**Copyright (c) 2026 Cyber System Technologies LLC**

FractureGet is dual-licensed under **GNU GPLv3 (`GPL-3.0-only`)** and the **Nuski Commercial License (`LicenseRef-Nuski-Commercial`)**, matching the Nuski framework.

## 1. Zero Bundled Third-Party C/C++ Libraries

FractureGet is written in standard C++20 and links or vendors zero third-party C/C++ networking, TLS, database, or UI libraries.

### Platform Runtime & OS System Dependencies
- **Linux `DT_NEEDED`**: `libstdc++.so.6`, `libm.so.6`, `libgcc_s.so.1`, `libc.so.6`
- **Linux runtime `dlopen`**: `libssl.so.3` / `libcrypto.so.3` (fallback `.so.1.1`), `libsecret-1.so.0`, plus Nuski's `libwayland-client.so.0`, `libxcb.so.1`, `libxkbcommon.so.0`, `libvulkan.so.1`
- **Windows OS SDK libraries**: `ws2_32`, `secur32`, `crypt32`, `bcrypt`, `advapi32`, `shell32`, `user32`, `gdi32`, plus Nuski's Win32/D3D12 OS SDK libraries
- **macOS OS frameworks**: `Security`, `Network`, `CoreFoundation`, `Foundation`, `AppKit`, `QuartzCore`, `CoreGraphics`, `Metal`

## 2. Derived Unicode & CLDR Data (`Unicode-3.0`)

FractureGet links the Nuski UI framework, which includes Unicode and CLDR data tables licensed under the **Unicode License v3 (`Unicode-3.0`)**:

> Copyright © 2004-2025 Unicode, Inc. All rights reserved.
> Licensed under the Unicode License v3 reproduced in `LICENSES/Unicode-3.0.txt`.
