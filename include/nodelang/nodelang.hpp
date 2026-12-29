// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// nodelang — the NodeLang text format as a dependency-free C++17 library.
//
// Engine-agnostic by design (no engine headers, no allocator/exception requirements beyond std::string/vector):
// engine wrappers, command-line tools and tests all use this one parser. Hosts own the
// meaning of node types, pins and params; the library only knows syntax.
//
//   # comment
//   param Density: "Float" = 0.5            graph parameter      (any host type string)
//   input Surface: "Surface"                graph input pin      (optional = "Label")
//   output Points: "Point" = "Points Out"   graph output pin
//   pts   = SurfaceSampler(input.Surface, PointsPerSquaredMeter: 0.05)   @pos(120, 40)
//   keep  = DensityFilter(pts.Out, LowerBound: 0.4)
//   output keep -> Points
//   intro = node(trigger: Start) """              0.4: verbatim body for a domain sub-language
//   Commander: Squad, this is Command. #line:ekxaae
//   """
//   sm = state_machine(entry: Idle) {             0.3: blocks (own name scope) ...
//     Idle -> Move (when: "Speed > 10", blend: 0.2)   ... and edge statements
//   }
//
// Offsets are UTF-8 BYTES into the input; line/column are 1-based (column in bytes). Hosts that index text
// differently (UTF-16 in an editor or an engine's string type) convert spans at the boundary.

#pragma once

#include "nodelang/config.hpp"
#include "nodelang/version.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace NODELANG_NAMESPACE
{
	/** Optional first-line header:  #! nodelang <M>.<m> [dialect [N]]   (dialect: identifier with optional dots; N: the
	 *  dialect's own version, a whole number >= 1, independent of the grammar version M.m; API 2.3).
	 *  A `#!` line anywhere else is an ordinary comment. A malformed header, or one newer than
	 *  supported_major.supported_minor, yields exactly one diagnostic and no declarations. */
	struct version_header
	{
		bool present = false;
		int major = 0, minor = 0;
		std::string dialect;   // may be empty
		int dialect_version = 0;  // 0 = not written
		int line = 0;          // 1 when present
	};
	inline constexpr int supported_major = 0, supported_minor = 5;

	struct Span { uint32_t start = 0, end = 0, line = 1, column = 1; };

	/** 0.5: Expr, Tuple, List, Map and Path are shapes the parser recognises without any schema; the dialect decides
	 *  where each is allowed.
	 *  Expr  — an unquoted value that is more than one token: `text` is its source, trimmed.
	 *  Tuple — `(1, 2, 3)`, every item a number.   List — `[a, b]`.   Map — `{k: v}`, `keys[i]` names `items[i]`.
	 *  Path  — an unquoted `/`-leading token such as `/Game/A/B`; `text` as written. */
	enum class ValueKind : uint8_t { Ident, Number, String, Bool, Expr, Tuple, List, Map, Path };

	struct Value
	{
		ValueKind kind = ValueKind::Ident;
		std::string text;       // Number: raw ("0.50"), String: unescaped, Bool: true/false, Ident: "a" or "a.Pin"
		double number = 0;      // Number: the value of `text`, parsed independently of the C locale
		std::string ref_node;   // Ident: before the first '.'
		std::string ref_pin;    // Ident: after the first '.'
		Span span;
		bool is_ident() const { return kind == ValueKind::Ident; }
		std::vector<Value> items;       // Tuple, List, Map
		std::vector<std::string> keys;  // Map: one per item
		bool is_empty_slot() const { return kind == ValueKind::Ident && text == "_"; }
		bool is_composite() const { return kind == ValueKind::Tuple || kind == ValueKind::List || kind == ValueKind::Map; }
	};

	struct Arg
	{
		std::string key;        // empty = positional
		Span key_span;
		Value value;
		Span span;
		bool named() const { return !key.empty(); }
	};

	/** Node:      name = Type(args) [@pos] [{ ... }]
	 *  Anonymous: Type[(args)] { ... }            (sections: inputs { }, graph(output: x) { })
	 *  Edge:      from -> to [(args)] [{ ... }]     (state-machine transitions, flow edges) */
	enum class StatementKind : uint8_t { Node, Anonymous, Edge };

	struct Statement
	{
		StatementKind kind = StatementKind::Node;
		std::string name, type;          // Edge: name = from, type empty
		std::string to;                  // Edge only
		std::vector<Arg> args;
		std::optional<std::pair<double, double>> pos;
		std::vector<Statement> children; // block contents (own scope for names)
		/** 0.4: verbatim body after the header:  name = Type(args) """ ... """   (a domain sub-language, e.g. dialogue
		 *  screenplay). Indentation of the closing fence is removed from every line; each line ends with '\n'. */
		std::optional<std::string> body;
		/** 0.5: the `##` lines directly above the statement, prefix and one following space removed, joined by '\n'. */
		std::string doc;
		Span body_span;                  // line/column of the first body line (map domain diagnostics with it)
		uint32_t body_indent = 0;        // bytes of the closing fence's indentation, removed from every body line
		Span span, name_span, type_span, to_span;
	};

	struct Output { Value source; std::string pin; Span span; };
	struct ParamDecl { std::string name; Value type; std::optional<Value> value; Span span; };
	struct PinDecl { std::string name; Value type; std::string label; Span span; };
	/** Stable `nodelang check --json` codes (GRAMMAR.md), chosen where the diagnostic is raised, never from its text. */
	enum class DiagCode : uint8_t
	{
		header = 1,           // NL0001 malformed or unsupported `#!` header
		unterminated = 2,     // NL0002 unterminated string or """ block
		unexpected_char = 3,  // NL0003 unexpected lexical character
		grammar = 4,          // NL0004 every other grammar diagnostic
	};
	/** "NL0001" ... "NL0004". */
	const char* diag_code_id(DiagCode code);

	struct Diag { bool error = true; std::string message; Span span; DiagCode code = DiagCode::grammar; };

	struct Document
	{
		version_header header;
		std::vector<Statement> statements;
		std::vector<Output> outputs;
		std::vector<ParamDecl> params;
		std::vector<PinDecl> input_pins, output_pins;
		std::vector<Diag> diags;

		bool has_errors() const;
		const Statement* find(std::string_view name) const;
	};

	/** Parse with error recovery: a broken statement never drops the rest. Never throws (except std::bad_alloc).
	 *  A leading UTF-8 BOM is skipped: a header may follow it; offsets still index `utf8` (they count the BOM) while
	 *  line 1 columns start after it, as an editor shows them. */
	Document parse(std::string_view utf8);

	/** Canonical document spelling. Bodies are preserved byte for byte; the line ending of the first line and a leading
	 *  UTF-8 BOM are kept. */
	std::string format_document(std::string_view utf8);

	/** Graph analysis for tools (graph view, navigation). Lexical only: the grammar's scope rules (blocks open a scope; an
	 *  anonymous section's names stay visible beside it; a block's own args see its children first; a node never refers
	 *  to itself), never a dialect's meaning — whether a wire is a pin is the dialect's call (GRAMMAR.md). */
	enum class RefKind : uint8_t
	{
		Wire,  // an Ident arg (or a list/tuple/map item) naming a node in scope, or `input.X`
		Edge,  // an edge statement `from -> to` (`*` = the block's any-source)
		Read,  // a name inside an expression (NLX syntax: `a-b` is subtraction), or a quoted `when:` of 0.3/0.4 files
	};

	struct AnalysisNode
	{
		std::string id;                 // `graph/Main/Idle`, `inputs`, `param:Density`, `input:Surface`, `output:Points`, `graph/Main/*`; `#2`… when repeated
		std::string kind;               // node | block | any | param | input | output
		std::vector<uint32_t> path;     // statement: indexes into Document::statements / children; empty otherwise
		Span span;                      // the whole statement / declaration
		Span name_span;
		uint32_t end_line = 0;          // last line of the statement (its block's closing brace)
	};

	struct Reference
	{
		RefKind kind = RefKind::Wire;
		std::string source, target;     // AnalysisNode ids; a Read targets the reading node (an edge's: its block)
		std::string key;                // Wire: the arg key, map keys joined with '.' (`vars.ShouldDoIKTrace`)
		std::string name;               // the name as written (`Stride`, `input.Surface`, `Speed`)
		std::vector<uint32_t> statement;// where it is written (the edge statement's own path for Edge / its Reads)
		Span span;                      // where the source is named (Wire, Read); for an Edge, the `to` name
		Span from_span;                 // Edge only: the `from` name (empty for `*`)
	};

	/** An edge end naming nothing in scope; `input.X` naming no input. Other unknown names are dialect values. */
	struct Unresolved { std::string name; std::vector<uint32_t> statement; Span span; };

	struct Analysis
	{
		std::vector<AnalysisNode> nodes;
		std::vector<Reference> refs;
		std::vector<Unresolved> unresolved;
	};

	/** `utf8` is the text `doc` was parsed from (spans of names inside expressions are computed from it). */
	Analysis analyze(const Document& doc, std::string_view utf8);

	/** `nodelang graph --json`: {"schema":"nodelang.graph/1","dump":<to_json with messages>,"nodes":[…],"refs":[…],
	 *  "unresolved":[…]}. Spans as {"line","column","length"} in bytes (UTF-8); editors convert. */
	std::string analysis_json(const Document& doc, const Analysis& analysis);

	/** Canonical JSON dump of the syntax tree — the conformance format shared with other implementations (TS). */
	std::string to_json(const Document& doc, bool with_messages = false);

	namespace write
	{
		/** The grammar's NUMBER (what the lexer reads as one token): `-1.5`, `.5`, `2e3`; not `+5`, `-`, `.`. */
		bool is_number(std::string_view s);
		bool is_ident(std::string_view s);
		std::string sanitize_ident(std::string_view label);
		std::string quote(std::string_view s);
		/** "(X=2000.000000,Y=0.500000)" -> "(X=2000,Y=0.5)"; numbers inside quotes and identifiers untouched. */
		std::string trim_float_zeros(std::string_view s);
	}
}
