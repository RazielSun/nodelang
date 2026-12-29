// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// NLX — the typed, terminating, side-effect-free expression language that lives inside NodeLang strings.
//
// Std-only C++17, no exceptions, no RTTI. The contract (grammar, types, diagnostics, environment, bytecode) is
// docs/NLX.md; the conformance corpus is spec/nlx/. A consumer declares an `environment` (names,
// functions, enums, flags); the library parses, type-checks, compiles to flat bytecode and evaluates it with a
// stateless VM that allocates nothing.
//
// Spans are UTF-8 byte offsets and lengths inside the expression string.

#pragma once

#include "nodelang/config.hpp"
#include "nodelang/version.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace NODELANG_NAMESPACE
{
namespace nlx
{
	enum class type_kind : uint8_t { bool_, number, string, name, enum_, ref, none, list };

	struct type
	{
		type_kind kind = type_kind::none;
		uint16_t enum_id = 0;                 // index into environment::enums when kind (or elem of a list) is enum_
		type_kind elem = type_kind::none;     // list element kind
		bool optional = false;                // the value may be `none` (declared by the environment)
	};
	inline bool operator==(const type& a, const type& b) { return a.kind == b.kind && a.enum_id == b.enum_id && a.elem == b.elem && a.optional == b.optional; }
	inline bool operator!=(const type& a, const type& b) { return !(a == b); }

	struct span { uint32_t offset = 0, length = 0; };

	struct diagnostic { uint16_t code = 0; span where; std::string message; };

	// Stable diagnostic codes: never renumbered, never reused. Templates: diagnostic_template().
	namespace code
	{
		inline constexpr uint16_t unexpected_char = 1, unterminated_string = 2, invalid_escape = 3, word_operator = 4, syntax = 5,
			invalid_number = 6, dollar_disabled = 7, unknown_name = 8, unknown_function = 9, no_overload = 10, literal_required = 11,
			literal_no_match = 12, ambiguous_overload = 13, unknown_enum_value = 14, binary_type_mismatch = 15, not_bool = 16,
			optional_misuse = 17, constant_zero_divisor = 18, alias_disabled = 19, bad_in_operand = 20, number_not_finite = 21,
			empty_expression = 23, too_deep = 25, list_misplaced = 26, list_result = 27, not_constant = 28, unary_type_mismatch = 29,
			none_not_optional = 30;
	}
	const char* diagnostic_template(uint16_t code);   // nullptr for an unknown code
	std::string diagnostic_id(uint16_t code);          // "NLX0008"

	// ---- environment ---------------------------------------------------------------------------------------------

	struct env_name { std::string name; type t; uint16_t slot = 0; };
	struct env_parameter { type t; bool literal_string = false; std::string required_string; };
	struct env_function { std::string name; uint16_t id = 0; std::vector<env_parameter> params; type result; };
	struct env_enum { std::string name; std::vector<std::string> values; };

	struct environment
	{
		uint32_t schema_version = 1;
		std::vector<env_name> names;            // declaration order is identity
		std::vector<env_function> functions;    // one entry per overload
		std::vector<env_enum> enums;
		bool dollar_names = false;              // accept `$name` (the `$` is part of the declared name)
		bool word_compare_aliases = false;      // accept lt le gt ge eq ne as comparison operators
		// Names, enum values and function names match ignoring ASCII case (`Speed` finds a declared `speed`). An exact
		// spelling wins over a case-folded one; keywords (and, true, none...) stay case-sensitive. For hosts whose names are
		// case-insensitive identities (interned engine names), which must reject declarations that differ only in case. Compile-time
		// lookup only: it changes neither the bytecode nor the canonical text / hash (the program means the same slots and
		// ids either way).
		bool case_insensitive_names = false;
	};

	constexpr uint16_t bytecode_version = 1;

	NODELANG_RUNTIME_API uint64_t environment_hash(const environment&);           // FNV-1a 64 over the canonical serialization
	NODELANG_RUNTIME_API std::string environment_canonical(const environment&);   // exactly the bytes hashed
	std::string type_to_string(const type&, const environment&);

	// ---- typed AST -----------------------------------------------------------------------------------------------

	enum class node_kind : uint8_t
	{
		number, boolean, string, none, name, enum_value, call, neg, not_, and_, or_,
		add, sub, mul, div, mod, eq, ne, lt, le, gt, ge, in_list, in_range, list
	};

	struct ast_node
	{
		node_kind kind = node_kind::none;
		type t;
		span where;
		std::string text;            // number: raw spelling; string: unescaped; name/call/enum_value: identifier
		double number = 0;
		bool boolean = false;
		int32_t index = -1;          // name: slot; call: function id; enum_value: value ordinal
		std::vector<int32_t> kids;   // node indices
	};

	struct ast
	{
		std::vector<ast_node> nodes;
		int32_t root = -1;
	};

	// Syntax only: fills `out` with untyped nodes. Used by the formatter.
	bool parse(std::string_view src, const environment&, ast& out, std::vector<diagnostic>& diags);
	// Syntax and types. false when any diagnostic was produced.
	bool parse_and_check(std::string_view src, const environment&, ast& out, std::vector<diagnostic>& diags);
	std::string dump_ast(const ast&, const environment&);   // typed s-expression, deterministic

	// ---- bytecode ------------------------------------------------------------------------------------------------

	enum class opcode : uint8_t
	{
		push_const, load_slot, call, neg, not_, add, sub, mul, div, mod, eq, ne, lt, le, gt, ge,
		in_list, in_range, jump_if_false_keep, jump_if_true_keep
	};
	const char* opcode_name(uint8_t code);

	// string/name: id = index into the program's string table (deduplicated; an id >= the table size is foreign text
	// and never equals anything); enum_: id = declaration ordinal; ref: id = index into the caller's ref table.
	struct value { type_kind kind = type_kind::none; bool b = false; double n = 0; uint32_t id = 0; };

	// a: slot / function id / member count; b: constant index / argc / jump target / first member constant.
	struct op { uint8_t code = 0; uint16_t a = 0; uint32_t b = 0; span where; };

	struct program
	{
		uint16_t version = bytecode_version;
		uint64_t env_hash = 0;
		type result;
		std::vector<op> ops;
		std::vector<value> constants;
		std::vector<std::string> strings;
		std::vector<span> spans;       // parallel to ops
		uint16_t max_stack = 0;
	};

	struct program_view
	{
		uint16_t version = 0;
		uint64_t env_hash = 0;
		type result;
		const op* ops = nullptr;
		size_t op_count = 0;
		const value* constants = nullptr;
		size_t constant_count = 0;
		const std::string_view* strings = nullptr;   // may be null: the VM compares ids only
		size_t string_count = 0;
		uint16_t max_stack = 0;
	};

	bool compile(const ast&, const environment&, program& out, std::vector<diagnostic>&);
	// The same with the environment's hash precomputed by the host (environment_hash builds the canonical text:
	// O(environment) time and allocations per call, which dominated compiling against large environments).
	bool compile(const ast&, const environment&, uint64_t env_hash, program& out, std::vector<diagnostic>&);
	std::string dump_json(const program&);
	NODELANG_RUNTIME_API program_view make_view(const program&);   // `strings` stays null; string_count is set

	struct eval_context
	{
		const value* slots = nullptr;
		size_t slot_count = 0;
		bool (*call)(void* user, uint16_t fn, const value* args, uint8_t argc, value& out) = nullptr;
		void* user = nullptr;
		value* stack = nullptr;
		size_t stack_capacity = 0;
		// When not 0, the program's env_hash must equal it (bad_program otherwise), so a standalone evaluation
		// cannot run a program compiled against another environment.
		uint64_t env_hash = 0;
	};
	enum class eval_status : uint8_t { ok, div_zero, call_failed, stack_overflow, bad_program, not_finite };
	NODELANG_RUNTIME_API const char* eval_status_name(eval_status);

	// The structure a VM run relies on, checked once when a program is loaded: known opcodes, constants present,
	// constant indices and in_list / in_range ranges inside the table (in_range bounds are numbers, in_list ranges do not
	// share constants), forward jumps inside the program with one depth at each target, no stack underflow, at most max_stack deep, one value at the end. Environment-bound facts (slots,
	// function ids, the hash) stay with evaluate. False with a reason in `why` for a program the VM must not run.
	NODELANG_RUNTIME_API bool verify_structure(const program_view&, std::string& why);
	NODELANG_RUNTIME_API eval_status evaluate(const program&, const eval_context&, value& out, span& error_span);
	NODELANG_RUNTIME_API eval_status evaluate(const program_view&, const eval_context&, value& out, span& error_span);

	// Canonical spacing, redundant parentheses dropped, aliases rewritten to symbols. Idempotent. On a syntax error the
	// source is returned unchanged.
	std::string format_expression(std::string_view src, const environment&);
}
}
