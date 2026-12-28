# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
$ErrorActionPreference = 'Stop'
$Target = Join-Path $env:LOCALAPPDATA 'Programs\FractureGet'
New-Item -ItemType Directory -Force -Path $Target | Out-Null
foreach ($Name in 'fractureget.exe','fractureget-nmhost.exe','extensions','assets','LICENSE','LICENSES','legal','LICENSING.md','COMMERCIAL-LICENSE.md','THIRD_PARTY_NOTICES.md','README.md') {
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot $Name) -Destination $Target -Recurse -Force
}
$Programs = [Environment]::GetFolderPath('Programs')
$Shortcut = (New-Object -ComObject WScript.Shell).CreateShortcut((Join-Path $Programs 'FractureGet.lnk'))
$Shortcut.TargetPath = Join-Path $Target 'fractureget.exe'
$Shortcut.WorkingDirectory = $Target
$Shortcut.Save()
Write-Output "FractureGet installed in $Target"
