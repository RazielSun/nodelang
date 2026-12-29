#!/usr/bin/env bash
# Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.
# Builds the nodelang CLI (Release) from the repository that holds this extension and prints its path.
# Works with single- and multi-config generators (Visual Studio puts it in Release/), so on Windows too (Git Bash).
#   scripts/build_cli.sh <build dir>
set -eu
[ "$#" -eq 1 ] || { echo "usage: build_cli.sh <build dir>" >&2; exit 2; }
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
cmake -S "$ROOT" -B "$1" -DCMAKE_BUILD_TYPE=Release -DNODELANG_TOOLS=ON >/dev/null
cmake --build "$1" --config Release --target nodelang_cli --parallel 4 >/dev/null
for cli in "$1/nodelang_cli" "$1/nodelang_cli.exe" "$1/Release/nodelang_cli.exe"; do
	if [ -f "$cli" ]; then
		command -v cygpath >/dev/null 2>&1 && cli="$(cygpath -m "$cli")"  # Node on Windows needs a Windows path
		echo "$cli"; exit 0
	fi
done
echo "build_cli: no nodelang_cli in $1" >&2; exit 1
