# Contributing

Issues and pull requests are welcome. The scope is the NodeLang format, NLX, this library, its command-line tool and the
VS Code extension. Dialects (what a node type means) and engine wrappers live in repositories of their own.

- **A bug:** open an issue with the smallest `.ng` text or expression that shows it, what you expected, and the compiler and
  platform. A crash on hostile input is a security report: see [SECURITY.md](SECURITY.md).
- **A wrapper for another engine:** keep it in a repository of its own and open a pull request that adds it to the list in
  [README.md](README.md).
- **A change to the language** (grammar or NLX): open an issue first. Other implementations follow `spec/`.

## Making a change

1. The library stays std-only C++17: no exceptions, no dependency, no engine's name or type, no allocation in `evaluate`.
2. Add a test. Parser cases go to `spec/corpus/` as a `.ng` file with its expected `.json`
   (`nodelang_tests spec/corpus --update` writes it; review the diff); NLX cases to `spec/nlx/`; the rest to
   `tests/run_tests.cpp`. Every fixed bug gets a case.
3. Run the checks below. CI repeats them with GCC, Clang, AppleClang and MSVC, Debug and Release, and under sanitizers.
4. Describe a visible change in [CHANGELOG.md](CHANGELOG.md) under *Unreleased* (breaking changes under their own heading,
   with what users must do), and in `docs/` when it changes the language.
5. In the pull request, say what you ran and what you could not check.

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DNODELANG_WERROR=ON && cmake --build build && ctest --test-dir build
cmake -S . -B asan -DCMAKE_BUILD_TYPE=Debug -DNODELANG_SANITIZE=ON && cmake --build asan && ctest --test-dir asan
cmake -S . -B fuzz -DCMAKE_CXX_COMPILER=clang++ -DNODELANG_FUZZ=ON && cmake --build fuzz && ctest --test-dir fuzz -R fuzz_
editors/vscode/run_tests.sh          # when you touch the extension; run_editor_tests.sh needs a display
```

## Style

Follow the code around you: tabs, braces on their own line in C++, `snake_case` in the NLX API, comments that say why.
[.editorconfig](.editorconfig) sets whitespace. Every source file starts with the one-line copyright and licence comment.

## Releasing

The version lives in `include/nodelang/version.hpp`. A release moves *Unreleased* in `CHANGELOG.md` under a heading
`## X.Y.Z - YYYY-MM-DD` and pushes the tag `vX.Y.Z`; the `release` workflow checks that the three agree, builds the VS Code
packages and opens a draft GitHub release.

**Where a pull request goes.** This repository is exported from a private one, where nodelang is developed. Pull requests
are welcome: a merged one is applied there and comes back with the next export, so its commit here may be replaced by
the export's.

Contributions are licensed under [MIT](LICENSE).
