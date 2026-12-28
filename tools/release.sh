#!/bin/sh
# SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
# SPDX-License-Identifier: GPL-3.0-or-later

# Builds the release files into dist/: starts the tool of the same name in the shared core,
# components/lgal_core/tools/, where it is described.
exec "$(dirname "$0")/../components/lgal_core/tools/release.sh" "$@"
