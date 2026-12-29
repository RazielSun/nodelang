#!/usr/bin/env bash
# Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.
# Packages the extension as a .vsix with the nodelang CLI built from this checkout in bin/. The CLI is native, so a
# package runs on the platform it was built on; --target names that platform in the package (vsce targets:
# linux-x64, win32-x64, darwin-arm64, ...). No Marketplace: install with `code --install-extension <file>`.
#   package.sh [--target <vsce target>] [--out <dir>]      (default out: ./dist)
# Exit: 0 ok, 1 a step failed, 2 usage or a missing tool.
set -eu
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TARGET=""; OUT="$HERE/dist"
while [ "$#" -gt 0 ]; do
	case "$1" in
		--target) TARGET="$2"; shift 2 ;;
		--out) OUT="$2"; shift 2 ;;
		*) sed -n '3,7p' "$0" | sed 's/^# \{0,1\}//'; exit 2 ;;
	esac
done
for tool in node npm cmake; do
	command -v "$tool" >/dev/null 2>&1 || { echo "package: '$tool' not found" >&2; exit 2; }
done
BUILD="$(mktemp -d)"
trap 'rm -rf "$BUILD"' EXIT
CLI="$("$HERE/scripts/build_cli.sh" "$BUILD")"
cd "$HERE"
rm -rf bin && mkdir -p bin
case "$CLI" in *.exe) cp "$CLI" bin/nodelang.exe ;; *) cp "$CLI" bin/nodelang && chmod 755 bin/nodelang ;; esac
npm ci --no-audit --no-fund --loglevel=error
npm run compile
# Relative links in README.md are written from this folder; on the extension's page they point into the repository.
BASE="$(node -p "const r=require('./package.json').repository; r.url.replace(/\.git$/,'')")"
DIR="$(node -p "require('./package.json').repository.directory")"
mkdir -p "$OUT"
NAME="nodelang-vscode-$(node -p "require('./package.json').version")${TARGET:+-$TARGET}.vsix"
npx --no-install vsce package ${TARGET:+--target "$TARGET"} --out "$OUT/$NAME" \
	--baseContentUrl "$BASE/blob/HEAD/$DIR" --baseImagesUrl "$BASE/raw/HEAD/$DIR"
echo "$OUT/$NAME"
