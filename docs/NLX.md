# NLX — the NodeLang expression language

NLX is the typed, terminating, side-effect-free expression language that lives inside NodeLang strings (`when: "Falling and Speed > 100"`).
It is implemented once, in this library (`include/nodelang/nlx.hpp`, `src/nlx.cpp`, `src/nlx_runtime.cpp`). NodeLang knows syntax and types only; every consumer declares an
**environment** (names, functions, enums, flags) and owns what they mean.

Conformance: `spec/nlx/` holds `ok_*.nlx` / `err_*.nlx` expressions with `*.golden.json` and the `env_*.json` environments they name. CTest runs the corpus. Envelope grammar: [GRAMMAR.md](GRAMMAR.md).

## Grammar

```
expr   := or
or     := and ('or' and)*
and    := not ('and' not)*
not    := 'not' not | cmp
cmp    := sum (('==' | '!=' | '<' | '<=' | '>' | '>=') sum | 'in' (list | range))?
sum    := prod (('+' | '-') prod)*
prod   := unary (('*' | '/' | '%') unary)*
unary  := '-' unary | atom
atom   := number | 'true' | 'false' | 'none' | string | name | call | '(' expr ')' | list
call   := name '(' (expr (',' expr)*)? ')'
name   := ['$'] ident ('.' ident)*       '$' only when the environment sets dollar_names
list   := '[' (expr (',' expr)*)? ']'
range  := sum '..' sum                   inclusive on both ends
string := '\'' ... '\''                  single quotes
```

Precedence is Python's: `or` < `and` < `not` < comparison < `+ -` < `* / %` < unary `-`. `not` binds looser than a comparison (`not a == b` is `not (a == b)`).
Comparison does not chain. Whitespace (including newlines) separates tokens and is otherwise ignored; there are no comments.

- `in` takes a list or an inclusive `a..b` range. List members and range bounds must be constants (literals, enum values, or constant number arithmetic); they compile to fixed program data.
- Numbers are decimal with optional fraction and exponent, finite `double`s. `-` is the unary operator, never part of a literal.
- A `$` is part of the name: an environment declares `$gold` and the expression writes `$gold`. Without `dollar_names` a `$` is `NLX0007`.
- Identifiers are `[A-Za-z_][A-Za-z0-9_]*`, dotted segments allowed. `and or not in true false none` are reserved.
- Migration aliases `lt le gt ge eq ne` are comparison operators only when the environment sets `word_compare_aliases` (XML sources where `<` must be escaped). The formatter rewrites them to symbols.

## Types

`bool`, `number`, `string`, `name`, `enum<E>`, `ref`, `none`, and `list<T>` for `in` lists and criteria lists only.

| Type | Written as | Notes |
|---|---|---|
| bool | `true`, `false`, a bool name | |
| number | `3`, `0.15`, `1e3` | finite double |
| string | `'text'` | a string literal is also accepted where a `name` is expected |
| name | a name, or a string literal in a `name` position | interned text |
| enum<E> | a bare value such as `Engage` | only resolved against a declared enum |
| ref | a `ref` name or function result | compared by identity only |
| none | `none` | see below |
| list<T> | `[a, b]` | only after `in`, or as the whole expression (a criteria list) |

Rules:
1. **Truthiness is bool only.** `and`, `or`, `not` take bool; a number used as a condition is `NLX0016`. Write `Range > 0`.
2. **`none` is allowed only where a declaration says optional**, and only with `==` / `!=`. An optional value anywhere else (arithmetic, ordering, `in`, `and`, a non-optional parameter) is `NLX0017`. `none` against a value that is not optional is `NLX0030`.
3. **Enums.** A bare identifier on the right of `==` / `!=` or inside an `in` list is resolved against the left side's enum first, then as an ordinary name. A value the enum lacks is `NLX0014`.
4. **Strings** are single-quoted. The escapes are `\\`, `\'`, `\n`, `\r`, `\t`; any other escape is `NLX0003`.
5. **`&&`, `||`, `!`** are rejected with a word-operator hint (`NLX0004`). `!=` is the only use of `!`.
6. **Division and modulo by zero.** A divisor that folds to a constant zero fails compilation (`NLX0018`). At runtime the VM returns `eval_status::div_zero`. Modulo is C `fmod`.
7. **Numbers are finite doubles.** A literal that overflows is `NLX0021`; an arithmetic result that is not finite returns `eval_status::not_finite`.
8. **No side effects.** No assignment, loops, user functions, randomness or hidden state; every expression terminates. Functions are pure from the language's point of view.
9. **Nesting** deeper than 128 is `NLX0025`.

Calls resolve against the environment's overloads. An overload matches on arity, parameter types and any required string literal. A parameter marked literal rejects a
dynamic expression even if its runtime type is string (`NLX0011`); a literal that equals no declared overload is `NLX0012`. When several overloads fit, the one matching more required
literals wins; a tie is `NLX0013`. Required literals are a generic constraint: NodeLang knows no fact or role semantics (a dialect may use them for a typed `fact('Key', Role)`).

## Diagnostics

Every diagnostic is `{ code, span, message }`. The span is a byte offset and length **inside the expression string** (UTF-8 bytes), so a consumer maps it to a file position through the
NodeLang line map. Codes are stable: never renumbered, never reused. Message templates use `%1`..`%3`; a hint such as ` (did you mean 'x'?)` is the nearest declared name within edit distance 2.
Parsing stops at the first syntax error; the checker reports every independent type error.

| Code | Name | Template | When |
|---|---|---|---|
| `NLX0001` | unexpected_char | `unexpected character '%1'%2` | a character that starts no token: the whole UTF-8 code point (span and text) with the hint ` (NLX names and operators are ASCII; other text goes in quotes)` for non-ASCII; a NUL byte is shown as `\0` |
| `NLX0002` | unterminated_string | `unterminated string` | no closing quote; span runs to the end of the expression |
| `NLX0003` | invalid_escape | `invalid escape '\%1' (allowed: \\ \' \n \r \t)` | span covers the backslash and the next byte |
| `NLX0004` | word_operator | `'%1' is not an NLX operator; write '%2'` | `&&`, `||` and `!` are rejected with a word hint |
| `NLX0005` | syntax | `unexpected %1; expected %2` | parser expected something else |
| `NLX0006` | invalid_number | `invalid number '%1'` | digits followed by identifier characters |
| `NLX0007` | dollar_disabled | `'$' names are not enabled in this environment` | `$` used while the environment has `dollar_names` off |
| `NLX0008` | unknown_name | `unknown name '%1'%2` | name not declared; hint is the nearest declared name within edit distance 2 |
| `NLX0009` | unknown_function | `unknown function '%1'%2` | no function of that name; same hint rule |
| `NLX0010` | no_overload | `no overload of '%1' accepts (%2)` | name exists but no overload fits arity or argument types |
| `NLX0011` | literal_required | `parameter %1 of '%2' requires a string literal, not a dynamic expression` | a parameter that requires a string literal was given a dynamic expression |
| `NLX0012` | literal_no_match | `no overload of '%1' accepts the literal %2` | every overload has a required literal and none equals the given one |
| `NLX0013` | ambiguous_overload | `call to '%1' is ambiguous between function ids %2` | several overloads fit equally well (same literal specificity) |
| `NLX0014` | unknown_enum_value | `unknown value '%1' for enum '%2'%3` | right side of `==`/`!=`/`in` is not a value of the left side enum |
| `NLX0015` | binary_type_mismatch | `cannot apply '%1' to %2 and %3` | operand types do not fit the operator |
| `NLX0016` | not_bool | `expected bool but found %1` | `and`, `or`, `not` take bool only |
| `NLX0017` | optional_misuse | `'%1' may be none; only '== none' and '!= none' accept an optional value` | an optional value used anywhere but `==`/`!=` |
| `NLX0018` | constant_zero_divisor | `'%1' by a constant zero` | divisor folds to a constant zero |
| `NLX0019` | alias_disabled | `'%1' is a migration alias that is not enabled here; write '%2'` | `lt le gt ge eq ne` used while aliases are off |
| `NLX0020` | bad_in_operand | `'in' expects a list or a range of constants` | `in` not followed by a list or an `a..b` range |
| `NLX0021` | number_not_finite | `number '%1' is not finite` | literal overflows a double |
| `NLX0023` | empty_expression | `empty expression` | nothing but whitespace |
| `NLX0025` | too_deep | `expression is nested too deeply` | more than 128 nested parentheses, `not` or unary minus |
| `NLX0026` | list_misplaced | `a list is allowed only after 'in' or as the whole expression` | list literal outside `in` and not the whole expression |
| `NLX0027` | list_result | `a list result cannot be compiled to a single value` | `compile` was given a list-valued expression; compile its members |
| `NLX0028` | not_constant | `list and range members must be constants` | a list or range member is not a constant |
| `NLX0029` | unary_type_mismatch | `cannot apply '%1' to %2` | unary minus on a non-number |
| `NLX0030` | none_not_optional | `'none' can only be compared with a value declared optional` | `none` compared with a value not declared optional |

## Environment

An environment is plain consumer data:

- **names**: ordered; each has a spelling, a type (with `optional`) and a slot (the index into the evaluation slot array);
- **functions**: ordered; one entry per overload with an id, parameters (type, `literal_string`, optional `required_string`), a result type and an optional-result flag;
- **enums**: ordered, each with ordered values; an enum value's identity is its ordinal;
- **flags**: `dollar_names`, `word_compare_aliases`;
- **lookup option** `case_insensitive_names`: names, enum values and function names match ignoring ASCII case; an exact spelling wins over a folded one, every spelling of a function name is one overload set, keywords stay case-sensitive. It is not part of the canonical text or the hash (the bytecode is the same either way). It is for hosts whose names ignore case; such a host must reject declarations that differ only in case.

### Canonical serialization and hash

Schema version 1. UTF-8 text, one record per line, in this order: the header `nlx-env 1`, the flags line, every `enum`, every `name`, every `fn`.
Strings are single-quoted with `\\ \' \n \r \t` and `\xNN` for other control bytes; types are `bool number string name ref none enum<'E'> list<T>` with a trailing `?` when optional;
a literal parameter is `string!` or `string!='Key'`. The hash is **FNV-1a 64** (offset `14695981039346656037`, prime `1099511628211`) over those bytes. It never uses `GetTypeHash`, pointers or map iteration order:
a builder fed from an unordered map must sort into an explicit declaration order first. **Declaration order is identity**: reordering names, functions or enums changes the bytes and the hash, as does any signature or literal-constraint change.

## Program layout

A compiled program stores the bytecode format version (`1`), the environment hash, the result type, the ops, the constants, the string table and the spans.

| Op | `a` | `b` | Effect |
|---|---|---|---|
| `push_const` | | constant index | push |
| `load_slot` | slot | | push `slots[a]` |
| `call` | function id | argument count | pop `b` args, push the host result |
| `neg` `not` | | | unary |
| `add sub mul div mod eq ne lt le gt ge` | | | pop two, push one |
| `in_list` | member count | first member constant | pop one, push bool |
| `in_range` | 2 | first of two bound constants | pop one, push bool |
| `jump_if_false_keep` `jump_if_true_keep` | | target op index | `and` / `or`: jump keeping the top when it decides the result, otherwise pop |

`program::max_stack` is computed at compile time; the VM uses only the caller's stack buffer and allocates nothing. Evaluation is stateless: slots, the host call hook and the stack are passed in.
`evaluate(program_view)` takes non-owning pointers so a wrapper can point at reflected arrays without copying; `evaluate(program)` wraps it.

Values: `string`/`name` carry an index into the program string table (deduplicated, so equal text is an equal index; an index outside the table is foreign text and equals nothing);
`enum` carries the declaration ordinal; `ref` carries an index into the caller's own table; `none` has no payload.
An unknown bytecode version, a malformed program, or a program compiled for another environment fails closed (`bad_program`) and never executes. Statuses: `ok`, `div_zero`, `call_failed`, `stack_overflow`, `bad_program`, `not_finite`.

## Formatter and dumps

`format_expression` prints canonical spacing, drops redundant parentheses and rewrites aliases to symbols. It is idempotent and preserves the typed AST (both checked over the whole corpus).
`dump_ast` prints the typed AST as an s-expression; `dump_json` prints the program. Both are deterministic and are what the goldens contain.

## Corpus format

`spec/nlx/<name>.nlx`: `#env <env_*.json>` and zero or more `#slots a=1 b=true Intent=Engage Label=#3 Maybe=none` header lines, then the expression. Slot values are given by the declared type;
`#N` is a string/name/ref index. Each `#slots` line is one evaluation. `ok_*` must compile, `err_*` must not. The golden holds either the result type, typed AST, formatted text, program and evaluation results,
or the diagnostics (`code`, `offset`, `length`, `message`). Environment JSON lists `enums`, `names` (slot = position), `functions` (`params` as type strings or `{type, literal, required}`) with a test-only `fake` implementation.
Regenerate with `nodelang_tests <spec/corpus> --update` and review the diff.

## CLI diagnostics

NLX consumers keep their own semantic codes. The generic `nodelang check --json` envelope reports parser diagnostics with the stable `NL0001`–`NL0004` codes documented in [GRAMMAR.md](GRAMMAR.md).
