#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
set -eu
cd "$(dirname "$0")"
target="$HOME/.local/lib/nuskiget"
apps="$HOME/.local/share/applications"
icons="$HOME/.local/share/icons/hicolor/512x512/apps"
mkdir -p "$target" "$apps" "$icons" "$HOME/.local/bin"
cp -R nuskiget nuskiget-nmhost assets extensions LICENSE LICENSES legal LICENSING.md COMMERCIAL-LICENSE.md THIRD_PARTY_NOTICES.md README.md "$target/"
ln -sf "$target/nuskiget" "$HOME/.local/bin/nuskiget"
cp assets/icons/nuskiget_icon.png "$icons/nuskiget.png"
while IFS= read -r line; do
    case "$line" in
        Exec=*) printf 'Exec="%s/nuskiget"\n' "$target" ;;
        *) printf '%s\n' "$line" ;;
    esac
done < nuskiget.desktop > "$apps/nuskiget.desktop"
printf 'Installed NuskiGet in %s\n' "$target"
