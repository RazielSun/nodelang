#!/usr/bin/env bash
# Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.
# Installs the NodeLang VS Code extension on Linux and Mac: npm ci, compile, build the nodelang CLI, then link the
# extension into ~/.vscode/extensions. The CLI goes to Saved/NodeLang/bin of the Unreal project that holds this folder,
# else to bin/ here. Dialect extensions run this script first.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
command -v npm >/dev/null || { echo "install: npm not found" >&2; exit 2; }
command -v cmake >/dev/null || { echo "install: cmake not found (needed for the nodelang CLI)" >&2; exit 2; }

BIN="$HERE/bin"
DIR="$HERE"
while [ "$DIR" != / ]; do
	if compgen -G "$DIR/*.uproject" >/dev/null; then BIN="$DIR/Saved/NodeLang/bin"; break; fi
	DIR="$(dirname "$DIR")"
done

( cd "$HERE" && npm ci && npm run compile )

BUILD="$(mktemp -d)"
trap 'rm -rf "$BUILD"' EXIT
cmake -S "$HERE/../.." -B "$BUILD" -DCMAKE_BUILD_TYPE=Release -DNODELANG_TOOLS=ON >/dev/null
cmake --build "$BUILD" --target nodelang_cli >/dev/null
mkdir -p "$BIN"
cp "$BUILD/nodelang_cli" "$BIN/nodelang"

EXTENSIONS="${VSCODE_EXTENSIONS:-$HOME/.vscode/extensions}"
rm -f "$EXTENSIONS/local.nodelang-vscode"  # the link name before the extension had a publisher
TARGET="$EXTENSIONS/razielsun.nodelang-vscode"
mkdir -p "$EXTENSIONS"
ln -sfn "$HERE" "$TARGET"
echo "installed: $TARGET -> $HERE"
echo "nodelang:  $BIN/nodelang"
