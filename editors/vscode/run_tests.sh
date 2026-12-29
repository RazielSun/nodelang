#!/usr/bin/env bash
# Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.
# Tests the VS Code extension without VS Code or a display: builds the nodelang CLI from this checkout (the tests read its
# `graph --json` output), then npm ci + npm test (type-check and unit tests). Linux, macOS, Windows (Git Bash).
# In a real VS Code: run_editor_tests.sh.
# Exit: 0 ok, 1 a check failed, 2 a required tool is missing.
set -eu
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
for tool in node npm cmake; do
	command -v "$tool" >/dev/null 2>&1 || { echo "run_tests: '$tool' not found" >&2; exit 2; }
done
BUILD="$(mktemp -d)"
trap 'rm -rf "$BUILD"' EXIT
NODELANG_CLI="$("$HERE/scripts/build_cli.sh" "$BUILD")"
export NODELANG_CLI
cd "$HERE"
npm ci --no-audit --no-fund --loglevel=error
npm test
