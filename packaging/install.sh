#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
set -eu
cd "$(dirname "$0")"
target="$HOME/.local/lib/fractureget"
apps="$HOME/.local/share/applications"
icons="$HOME/.local/share/icons/hicolor/512x512/apps"
mkdir -p "$target" "$apps" "$icons" "$HOME/.local/bin"
cp -R fractureget fractureget-nmhost assets extensions LICENSE LICENSES legal LICENSING.md COMMERCIAL-LICENSE.md THIRD_PARTY_NOTICES.md README.md "$target/"
ln -sf "$target/fractureget" "$HOME/.local/bin/fractureget"
cp assets/icons/fractureget_icon.png "$icons/fractureget.png"
while IFS= read -r line; do
    case "$line" in
        Exec=*) printf 'Exec="%s/fractureget"\n' "$target" ;;
        *) printf '%s\n' "$line" ;;
    esac
done < fractureget.desktop > "$apps/fractureget.desktop"
printf 'Installed FractureGet in %s\n' "$target"
