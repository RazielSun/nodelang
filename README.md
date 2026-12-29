# nodelang

[![ci](https://github.com/RazielSun/nodelang/actions/workflows/ci.yml/badge.svg)](https://github.com/RazielSun/nodelang/actions/workflows/ci.yml)

NodeLang is a text format for node graphs: dialogue, state machines, quests, animation and any other graph that people and
tools should be able to read, diff and merge. This library is its reference implementation, in std-only C++17:

- a **document parser** with error recovery, a formatter and graph analysis (`nodelang/nodelang.hpp`);
- **NLX**, the typed expression language inside NodeLang conditions: a compiler to bytecode and a VM that allocates
  nothing (`nodelang/nlx.hpp`);
- the `nodelang` command-line tool and a [VS Code extension](editors/vscode/README.md) with a live graph view.

It has no dependency, throws no exceptions and knows no engine. The library knows syntax and types; a *dialect*, your code,
gives the nodes their meaning. **Beta:** before 1.0 a minor version may change the API (see
[Versioning and compatibility](#versioning-and-compatibility)).

```
#! nodelang 0.5 quest

note = Step("Read the note")
key = Step("Find the key", after: note, when: HasLamp or Courage > 5)
door = Step("Open the door", after: key, reward: 50)
```

![The quest file in VS Code, beside its graph](docs/images/graph.png)

```cpp
#include "nodelang/nodelang.hpp"

const nodelang::Document doc = nodelang::parse(text);          // never throws; a broken line never drops the rest
for (const nodelang::Diag& d : doc.diags) report(d.span.line, d.message);
for (const nodelang::Statement& step : doc.statements)          // your dialect decides what "Step" means
	add_step(step.name, step.type, step.args);
```

[examples/quest.cpp](examples/quest.cpp) is the whole program: it reads this file, compiles each `when:` condition against
the names the game declares and evaluates it.

## Why

Visual editors store graphs in formats made for the editor: binary assets, or JSON and XML with generated ids and
coordinates. Two people cannot merge them, a review cannot read them, and a script cannot write them without the editor.
NodeLang keeps the graph as text that reads like code:

- **Diffs and merges line by line.** One statement per node; references are names, not ids; positions are optional.
- **One syntax, many graphs.** A header line (`#! nodelang 0.5 quest`) names the dialect; the dialect owns node types and
  meaning, so a dialogue tool and an animation graph share the parser, the formatter, the checks and the editor support.
- **Conditions are checked, not strings.** NLX expressions (`HasLamp or Courage > 5`) are type-checked at import against the
  names your host declares, compiled to a small bytecode, and evaluated in the game without allocating.
- **Tools agree.** The formatter has one canonical spelling, `check --json` has stable diagnostic codes, and `spec/` is a
  conformance corpus with golden outputs.

## Who it is not for

- You want a **general-purpose scripting language**: use Lua, Wren or AngelScript. NLX is deliberately only expressions —
  no loops, no assignment, no user functions.
- You want to **draw** graphs for documentation: DOT or Mermaid have the layouts and renderers.
- Your graphs **never leave one visual editor** and nobody diffs or generates them: the editor's own format is fine.
- You need **a stable 1.0 API, a C interface or bindings** for other languages today: none of these exist yet.
- You need an implementation **in another language**: this C++ library is the only one; other tools read the CLI's JSON.

## Alternatives

| | Where it is better than nodelang | Where nodelang differs |
|---|---|---|
| [KDL](https://kdl.dev) | A finished node-document language with a 2.0 spec and implementations in many languages. | References between nodes, graph analysis, an expression language, dialect headers and a graph view; KDL is a document tree with no notion of wiring. |
| [Graphviz DOT](https://graphviz.org/doc/info/lang.html), [Mermaid](https://mermaid.js.org) | Mature layout and rendering, known everywhere. | DOT and Mermaid describe drawings; NodeLang describes data a game reads, with typed values and checked conditions. |
| [Ink](https://github.com/inkle/ink), [Yarn Spinner](https://yarnspinner.dev) | Complete narrative languages with runtimes, localisation and writer tooling. | Generic: dialogue is one dialect among others (state machines, quests); you bring the runtime meaning. |
| JSON, YAML, XML graph files; engine text formats (Godot `.tscn`, Unity YAML) | Every language can read them; no new syntax to learn. | Written for people: no ids or editor noise, a formatter, line-precise diagnostics. |
| [Lua](https://www.lua.org), [Wren](https://wren.io), [AngelScript](https://www.angelcode.com/angelscript/) | Full languages; far more expressive than NLX. | NLX cannot loop or have side effects, is type-checked against the host before the game runs, and its VM allocates nothing. |
| [CEL](https://cel.dev) | A specified, typed, non-Turing-complete expression language with several implementations. | NLX is one C++17 file set with no dependency (CEL-C++ needs Abseil and Protocol Buffers) and lives inside the graph format. |
| [ExprTk](https://github.com/ArashPartow/exprtk), [muparser](https://github.com/beltoforion/muparser) | Fast, rich math expression evaluators. | NLX is about game conditions: booleans, enums, names, optional values, host functions, compile-time types. |

## Use it

**CMake, as a subfolder or with FetchContent.** The library adds two targets and nothing else: tools, tests and install
rules are off, and warnings never become errors in your build (a test, `subdirectory`, checks this).

```cmake
add_subdirectory(nodelang)          # or FetchContent_Declare(nodelang GIT_REPOSITORY ... GIT_TAG v0.6.0) + FetchContent_MakeAvailable
target_link_libraries(my_importer PRIVATE nodelang::nodelang)   # parser and NLX compiler
target_link_libraries(my_game PRIVATE nodelang::runtime)        # only runs compiled programs
```

**CMake, installed.** `cmake --install build --prefix <dir>`, then `find_package(nodelang 0.6 REQUIRED)` with
`CMAKE_PREFIX_PATH=<dir>`. The `package` test installs and builds [examples/](examples/CMakeLists.txt) this way.

**Any other build system.** Compile `src/nodelang.cpp` with `include/` on the include path. That one file is the whole
library; do not add the other sources. To put the VM in a binary of its own, compile `src/nlx_runtime.cpp` there and
`src/nodelang.cpp`, with `NODELANG_SPLIT_RUNTIME` defined, in the other.

Settings live in one header of yours, named by `NODELANG_USER_CONFIG`, or on the command line; see
[config.hpp](include/nodelang/config.hpp).

| Macro | Meaning |
|---|---|
| `NODELANG_NAMESPACE` | the namespace of this copy (default `nodelang`); set it when two copies end up in one binary (the `two_copies` test) |
| `NODELANG_SPLIT_RUNTIME` | `src/nodelang.cpp` leaves the runtime half to `src/nlx_runtime.cpp` |
| `NODELANG_RUNTIME_API` | the export / import macro of the runtime half when it lives in a shared library |

A macro must have the same value everywhere the headers are included. `NODELANG_VERSION_NUM` in
[version.hpp](include/nodelang/version.hpp) tells versions apart in `#if`.

### CMake options

| Option | Default | Effect |
|---|---|---|
| `NODELANG_TOOLS` | on when top level | the CLI, the example, the benchmark and the tests |
| `NODELANG_INSTALL` | on when top level | install rules and the CMake package |
| `NODELANG_WERROR` | off | warnings are errors for the library's own targets |
| `NODELANG_SANITIZE` | off | everything built with AddressSanitizer and UndefinedBehaviorSanitizer (GCC, Clang) |
| `NODELANG_FUZZ` | off | libFuzzer targets in `tests/fuzz` and short `fuzz_*` tests (Clang) |

## Supported compilers and platforms

C++17, no exceptions needed (the library builds with `-fno-exceptions`), CMake 3.20 or newer for the CMake build.

| Compiler | Versions CI builds | Platform |
|---|---|---|
| GCC | 11 and 14 | Linux |
| Clang | 14 and 18 (with libstdc++) | Linux |
| AppleClang | the one on GitHub's `macos-latest` (with libc++) | macOS (arm64) |
| MSVC | Visual Studio 2022 | Windows (x64) |

CI also builds Debug, C++20, and a sanitizer configuration. Other compilers that implement C++17 should work but are not
tested. With libc++ before floating-point `std::from_chars`, a locale-independent fallback reads and prints numbers; a test
checks it gives the same bits.

## Command line

```
nodelang <file.ng|->                  the syntax tree as JSON
nodelang graph --json <file.ng|->     the tree plus resolved node references
nodelang check --json <file>...       one JSON diagnostic per line
nodelang fmt [--check] <file>...      format in place, or report; `fmt -` formats stdin
nodelang --version
```

stdout carries only the result, stderr messages for people. Exit codes: 0 ok, 1 the input has errors, 2 usage or I/O failure.

## VS Code extension

[editors/vscode](editors/vscode/README.md): highlighting, diagnostics, formatting, navigation and a live graph view, with
an API for dialect extensions. It is not on the Marketplace: run `editors/vscode/install.sh` (or `install.ps1`) to build
and install it from source, or install a `.vsix` from a GitHub release with `code --install-extension`.

## Build and test

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DNODELANG_WERROR=ON
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

What the tests cover:

| CTest | Checks |
|---|---|
| `library` | every `spec/corpus/*.ng` against its golden JSON dump; every NLX case in `spec/nlx` (dump, diagnostics, bytecode, evaluation); every diagnostic code has a case; formatter idempotence; environment hashing; `verify_structure` against forged programs; number reading and printing; locale independence; graph analysis; mutation fuzzing of documents, expressions and bytecode |
| `evaluate_allocates_nothing` | the VM allocates no memory (a counting `operator new`) |
| `cli_dump`, `cli_fmt`, `cli_check_json` | the command-line tool against the goldens in `spec/` |
| `example`, `examples_formatted` | the quest example runs, and is formatted |
| `two_copies` | two copies with different namespaces link into one binary |
| `subdirectory`, `package` | `add_subdirectory` from a parent project; install plus `find_package` |
| `fuzz_document`, `fuzz_nlx_text`, `fuzz_nlx_program` | with `NODELANG_FUZZ`: libFuzzer under ASan and UBSan for a set time |

The extension has its own tests (`editors/vscode/run_tests.sh`, and `run_editor_tests.sh` in a real VS Code). Not tested:
big-endian machines, 32-bit targets, and compilers outside the table.

## Wrapping it for an engine

A wrapper lives in a repository of its own and carries a copy of this one.

| Engine | Wrapper |
|---|---|
| Unreal Engine 5.8, 5.9 | [UnrealNodeLang](https://github.com/RazielSun/UnrealNodeLang) |

What the Unreal wrapper does, a wrapper for another engine does too:

1. **Two modules**: the runtime half in the game, the compiler half in the importer or editor.
2. **Strings**: spans are UTF-8 byte offsets; convert them where your text type indexes differently.
3. **An environment** (`nlx::environment`): the names, functions and enums a condition may use. If your engine's names ignore case,
   set `case_insensitive_names` and reject declarations that differ only in case.
4. **Compile at import, evaluate in the game.** `nlx::program` is plain data: store its fields in your asset format, with
   `bytecode_version` and `env_hash`. After loading call `nlx::verify_structure` once, before the first `evaluate`: it rejects a
   damaged program.
5. **Evaluate** through `nlx::program_view` over your own arrays, with a stack you own (`max_stack` values). Host functions go
   through one callback, `eval_context::call`.

There is no C interface yet, and no ready binary format for programs.

## Versioning and compatibility

Four numbers, each guarding something else. Bumping one never implies another.

| Number | Where | Now | What a change breaks |
|---|---|---|---|
| Library | `NODELANG_VERSION_*` in [version.hpp](include/nodelang/version.hpp), `find_package(nodelang 0.6)` | 0.6.0 | **sources** that use the C++ API. Semantic versioning; before 1.0 a minor version may break, a patch never does. |
| Grammar `M.m` | the file header `#! nodelang 0.5 ...`; `supported_major` / `supported_minor` | 0.5 | **text files**: a parser rejects a file newer than it supports (NL0001); older files keep parsing. |
| Bytecode | `nlx::bytecode_version` | 1 | **stored programs**: evaluate fails closed on another version; recompile from the source text. |
| Environment schema | `nlx::environment::schema_version` | 1 | the canonical text and hash of environments, so programs stored with `env_hash`. |

Breaking changes are listed under their own heading in [CHANGELOG.md](CHANGELOG.md), with what to do. Experimental: the
`nodelang graph --json` schema (`nodelang.graph/1`) and the VS Code extension's dialect API.

## Documents

- [docs/GRAMMAR.md](docs/GRAMMAR.md): the NodeLang grammar, version 0.5
- [docs/NLX.md](docs/NLX.md): the expression language, its diagnostics and bytecode
- The public headers [nodelang.hpp](include/nodelang/nodelang.hpp) and [nlx.hpp](include/nodelang/nlx.hpp) are the API reference
- `spec/`: the conformance corpus for other implementations
- [CHANGELOG.md](CHANGELOG.md), [CONTRIBUTING.md](CONTRIBUTING.md), [SECURITY.md](SECURITY.md)

## Licence

MIT, see [LICENSE](LICENSE). The library has no third-party code. The VS Code extension ships elkjs (EPL-2.0) unmodified:
[THIRD_PARTY_NOTICES.md](editors/vscode/THIRD_PARTY_NOTICES.md).
