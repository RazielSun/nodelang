#!/usr/bin/env bash
# Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.
# Tests the extension inside a real VS Code (test/editor): diagnostics, formatting, the graph view and navigation on a
# scratch copy of the examples. Downloads VS Code once into .vscode-test/. Needs a display: on a headless Linux run it
# under `xvfb-run -a`.
#   run_editor_tests.sh                       the extension from this folder, with a CLI built from this checkout
#   run_editor_tests.sh --packaged <vsix>     an installed package (package.sh), with the CLI it carries
#   run_editor_tests.sh --pictures            redraw docs/images/graph.png
# Exit: 0 ok, 1 a check failed, 2 usage or a missing tool.
set -eu
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
case "${1:-}" in
	"") ;;
	--pictures) [ "$#" -eq 1 ] || exit 2 ;;
	--packaged) [ "$#" -eq 2 ] && [ -f "$2" ] || { echo "run_editor_tests: --packaged needs a .vsix" >&2; exit 2; }
		set -- --packaged "$(cd "$(dirname "$2")" && pwd)/$(basename "$2")" ;;
	*) sed -n '3,9p' "$0" | sed 's/^# \{0,1\}//'; exit 2 ;;
esac
for tool in node npm cmake; do
	command -v "$tool" >/dev/null 2>&1 || { echo "run_editor_tests: '$tool' not found" >&2; exit 2; }
done
BUILD="$(mktemp -d)"
trap 'rm -rf "$BUILD"' EXIT
[ "${1:-}" = --packaged ] || { NODELANG_CLI="$("$HERE/scripts/build_cli.sh" "$BUILD")"; export NODELANG_CLI; }
cd "$HERE"
[ -d node_modules ] || npm ci --no-audit --no-fund --loglevel=error
npm run compile
node out/test/editor/run.js "$@"
