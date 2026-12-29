# NodeLang grammar (0.5)

The contract for every implementation. This library is the reference; `spec/corpus/*.ng` with golden `*.json` dumps is the
conformance suite.

A change here means:
1. update the library;
2. add corpus files;
3. regenerate the goldens (`nodelang_tests spec/corpus --update`) and review the diff;
4. run CTest with GCC, Clang and MSVC.

```ebnf
file        = { line } ;
line        = [ statement | decl | output ] [ comment ] NEWLINE ;
comment     = "#" { any char except NEWLINE } ;

decl        = ( "param" | "input" | "output" ) IDENT ":" type [ "=" value ] ;      (* top level only *)
type        = IDENT | STRING ;
output      = "output" ref [ "->" IDENT ] ;                                         (* top level only *)

statement   = [ doc ] ( node | anon | edge ) ;
doc         = { "##" { any char except NEWLINE } NEWLINE } ;                        (* 0.5: lines starting with "##" directly above *)
node        = IDENT "=" IDENT ( args [ pos ] [ body ] [ block ] | body [ block ] | block ) ;   (* 0.5: () optional before a body or block *)
body        = '"""' NEWLINE { any line } INDENT? '"""' [ NEWLINE ] ;                    (* 0.4 verbatim; closing-fence indentation stripped *)
                                                                                    (* the closing fence is alone on its line: a block after a body opens on the next line *)
anon        = IDENT ( args [ block ] | block ) ;                                    (* sections: inputs { }, graph(output: x) { } *)
edge        = ( IDENT | "*" ) "->" IDENT [ args ] [ body ] [ block ] ;              (* "*" = any source *)

header      = "#!" "nodelang" DIGITS "." DIGITS [ DIALECT [ DIGITS ] ] ;            (* first line only; DIALECT = IDENT { "." IDENT } *)
                                                                                    (* M.m = grammar version; the last number = the dialect's own version (>= 1), API 2.3 *)
block       = "{" { line } "}" ;                                                    (* own scope for node names *)

args        = "(" [ arg { "," arg } [ "," ] ] ")" ;                                (* newlines allowed inside *)
arg         = [ IDENT ":" ] value ;                                                 (* key may be dotted: Sub.Param *)
pos         = "@pos" "(" NUMBER "," NUMBER ")" ;

value       = ref | NUMBER | STRING | "true" | "false" | PATH | tuple | list | map | expr ;
ref         = IDENT ;                                                               (* "a" or "a.Pin"; "_" = empty slot *)
tuple       = "(" NUMBER { "," NUMBER } [ "," ] ")" ;                               (* 0.5: (100, 75, 60) *)
list        = "[" [ value { "," value } [ "," ] ] "]" ;                             (* 0.5: [Speaker, Downed] *)
map         = "{" [ key ":" value { "," key ":" value } [ "," ] ] "}" ;             (* 0.5: {Speed: 2}; only in value position *)
key         = IDENT | STRING ;
expr        = token { token } ;                                                     (* 0.5: more than one token, up to the next "," or ")"
                                                                                       at bracket depth 0; () [] {} balanced; a line break at depth 0, or
                                                                                       a line that starts a statement, ends it; the source text is kept *)

IDENT       = ( letter | "_" ) { letter | digit | "_" | "-" idchar } { "." ( letter | "_" ) { letter | digit | "_" | "-" idchar } } ;   (* 0.4: kebab-case; "-" never before ">" *)
NUMBER      = [ "-" ] ( digits [ "." digits ] | "." digits ) [ ( "e" | "E" ) [ "+" | "-" ] digits ] ;
STRING      = '"' { char | "\" any } '"' ;                                          (* \n \r \t, \x = x; single line *)
PATH        = "/" idchar { idchar | "/" | "." | "-" } ;                             (* 0.5: /Game/A/B, /Game/A/B.B; the dialect resolves and validates *)
```

### Value shapes (0.5)

The parser recognises **shapes, never meanings**: whether `when:` takes an expression or `path:` a path is the dialect's
schema. A single token keeps its 0.4 kind (`when: Falling` is an `Ident`), so a dialect that wants an expression
accepts `Ident`, `Number`, `String` and `Expr`. A parenthesis whose items are all numbers is a `Tuple`; any other
parenthesis is part of an `Expr`. `{` is a map only where a value is expected; after a statement header it opens a block.
Operator characters (`< > ! + % / - .`), `$` names and NLX single-quoted strings (`'Bob, the second'`, one token, so
its commas and brackets do not end the value) are tokens only so an `Expr` can hold them; outside a value they are a
grammar error.

### NodeLang text vs NLX expressions

One file, two lexers. They agree on strings (`\n \r \t` escapes since API 2.3) and differ on purpose here:

| | NodeLang (this grammar) | NLX (`when:` strings, [NLX.md](NLX.md)) |
|---|---|---|
| identifiers | kebab-case allowed (`is-falling`) | no `-` (it is subtraction): `is-falling` reads `is - falling`; FNodeLangEnvironment::AddName lists such names in GetWarnings() |
| numbers | `.5`, `5.` and `5.0` | digits on both sides of the point (`0.5`, `5.0`): `5.` would make the range `1..5` ambiguous |
| strings | double quotes | single quotes inside the double-quoted NodeLang string |

## Semantics fixed by the language (hosts decide everything else)

- **Positional args are inputs.** The host maps them to its pins or ports in order.
- **Named args are params, with one exception:** a named arg is a wire when its value is an identifier naming a declared node (or `input`) and the host has a pin with that key.
- **Strings are always literals.** An identifier that names a node is always a reference. Exporters quote literals that would collide with node names.
- **Duplicate node names** are an error within one scope (file or block). Blocks open a new scope.

## Error recovery

The parser never throws and keeps everything it can:
- a `name =` / `a -> b` / `{` / `}` on a fresh line inside unclosed `( )` closes the statement as "missing ')'";
- a bad `@pos` keeps the node;
- an unclosed block reports where it was opened;
- an unexpected `}` at top level is skipped.

## Versions

- **0.1** — statements, positional and named args, `@pos`, `output x`.
- **0.2** — `param` / `input` / `output` declarations, `output x -> Pin`, dotted keys (PCG).
- **0.3** — blocks, anonymous sections, edges, `*`.
- **0.4** — verbatim bodies `""" … """` (for example a screenplay), kebab-case identifiers.
- **0.5** — unquoted expressions, `()` optional before a block or body, tuples, lists, maps and asset paths,
  `##` doc comments. Every 0.4 file parses to the same tree; strings are still literals.

## Expressions

`when:` / `criteria:` style values hold NLX expressions, specified in [NLX.md](NLX.md) — unquoted since 0.5 (an `Expr`
value, its text handed to NLX as is), quoted before. The envelope grammar above does not parse NLX; it only finds where
an expression ends.

## CLI diagnostic codes

`nodelang check --json` uses stable envelope codes: `NL0001` malformed or unsupported header, `NL0002` unterminated text, `NL0003` unexpected lexical character, and `NL0004` all other grammar diagnostics (an unexpected `}` included).
The parser sets the code where it raises the diagnostic (`nodelang::Diag::code`); editing a
message never changes its code.

## Encoding and numbers

- Source is UTF-8. A leading UTF-8 BOM is not text: the `#!` header may follow it, offsets count it and line 1 columns
  start after it. `nodelang fmt` keeps it.
- `NUMBER` is read and printed independently of the C locale (`LC_NUMERIC`): `0.5` is one half everywhere.
