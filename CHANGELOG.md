# Changelog

The library's versions (`include/nodelang/version.hpp`). The VS Code extension has its own:
[editors/vscode/CHANGELOG.md](editors/vscode/CHANGELOG.md). Breaking changes have their own heading with what to do.

## Unreleased

## 0.6.0 - 2026-12-29

The first public release. Grammar 0.5, bytecode 1, environment schema 1.

### Breaking changes

- `kVersionMajor` / `kVersionMinor` are removed. The grammar version is `supported_major` / `supported_minor`; the library's
  version is `NODELANG_VERSION_*` in `nodelang/version.hpp`.

### Added

- Two CMake targets, `nodelang::runtime` and `nodelang::nodelang`, and an installable package for `find_package`.
- As part of another project the library builds no tools and no tests; warnings are errors only with `NODELANG_WERROR`.
- `nodelang/config.hpp` holds the settings; `NODELANG_USER_CONFIG` names a header of yours that sets them.
- `nodelang/version.hpp` (`NODELANG_VERSION_NUM` for `#if`) and `nodelang --version`.
- `NODELANG_SANITIZE` (ASan and UBSan) and `NODELANG_FUZZ` (libFuzzer targets for documents, NLX text and stored programs).
- CTest runs every check: the goldens of the command-line tool, `add_subdirectory` and `find_package` consumers, the example.
- `editors/vscode`: highlighting, diagnostics, formatting, navigation and a graph view.

### Fixed

- `nlx::verify_structure` is linear in the program's size and rejects `in_list` ranges that share constants.
- An unexpected UTF-8 character cut off by the end of the input no longer gets a diagnostic span past the end (found by
  `fuzz_document`).
