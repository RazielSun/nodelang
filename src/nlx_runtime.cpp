// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// NLX runtime: environment identity (canonical text, hash) and the stateless VM. Everything a game needs to run
// compiled programs, and nothing that parses. Built into the same binary as nlx.cpp by nodelang.cpp, or alone (a
// runtime-only library or engine module) with NODELANG_RUNTIME_API exporting it to the compiler binary.
#include "nodelang/nlx.hpp"
#include "nlx_common.hpp"

#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

// Constant folding (here) and the VM (nlx_runtime.cpp) give the same results in /fp:fast and -ffast-math builds as in
// precise ones: no reassociation or contraction inside the library, and finiteness / zero tests read the bits (numbers.hpp).
#if defined(_MSC_VER) || defined(__clang__)
#pragma float_control(precise, on, push)
#endif

namespace NODELANG_NAMESPACE
{
namespace nlx
{

namespace
{
	bool values_equal(const value& l, const value& r, size_t string_count)
	{
		if (l.kind == type_kind::none || r.kind == type_kind::none) return l.kind == r.kind;
		const bool ls = l.kind == type_kind::string || l.kind == type_kind::name, rs = r.kind == type_kind::string || r.kind == type_kind::name;
		if (ls && rs) return l.id < string_count && r.id < string_count && l.id == r.id;
		if (l.kind != r.kind) return false;
		switch (l.kind)
		{
		case type_kind::bool_: return l.b == r.b;
		case type_kind::number: return l.n == r.n;
		default: return l.id == r.id;
		}
	}
}

// ---- environment identity ------------------------------------------------------------------------------------------

std::string environment_canonical(const environment& env)
{
	using detail::quote_str;
	using detail::canon_type;
	std::string s = "nlx-env " + std::to_string(env.schema_version) + "\n";
	s += std::string("flags dollar=") + (env.dollar_names ? "1" : "0") + " alias=" + (env.word_compare_aliases ? "1" : "0") + "\n";
	for (const env_enum& e : env.enums)
	{
		s += "enum " + quote_str(e.name);
		for (const std::string& v : e.values) s += " " + quote_str(v);
		s += "\n";
	}
	for (const env_name& n : env.names) s += "name " + std::to_string(n.slot) + " " + quote_str(n.name) + " " + canon_type(n.t, env) + "\n";
	for (const env_function& f : env.functions)
	{
		s += "fn " + std::to_string(f.id) + " " + quote_str(f.name) + " (";
		for (size_t k = 0; k < f.params.size(); ++k)
		{
			if (k) s += ",";
			const env_parameter& p = f.params[k];
			s += canon_type(p.t, env);
			if (p.literal_string) { s += "!"; if (!p.required_string.empty()) s += "=" + quote_str(p.required_string); }
		}
		s += ") " + canon_type(f.result, env) + "\n";
	}
	return s;
}

uint64_t environment_hash(const environment& env)
{
	const std::string s = environment_canonical(env);
	uint64_t h = 14695981039346656037ull;
	for (const char c : s) { h ^= static_cast<uint8_t>(c); h *= 1099511628211ull; }
	return h;
}

// ---- VM ------------------------------------------------------------------------------------------------------------

program_view make_view(const program& p)
{
	program_view v;
	v.version = p.version; v.env_hash = p.env_hash; v.result = p.result;
	v.ops = p.ops.data(); v.op_count = p.ops.size();
	v.constants = p.constants.data(); v.constant_count = p.constants.size();
	v.strings = nullptr; v.string_count = p.strings.size();
	v.max_stack = p.max_stack;
	return v;
}

const char* eval_status_name(eval_status s)
{
	switch (s)
	{
	case eval_status::ok: return "ok"; case eval_status::div_zero: return "div_zero"; case eval_status::call_failed: return "call_failed";
	case eval_status::stack_overflow: return "stack_overflow"; case eval_status::bad_program: return "bad_program"; case eval_status::not_finite: return "not_finite";
	}
	return "?";
}


namespace
{
	/** Stack effect of one op, or false for a malformed operand (indices against the constant table, jump targets). */
	bool op_effect(const program_view& v, const op& o, size_t pc, size_t& depth, std::string& why)
	{
		auto need = [&](size_t n) { if (depth < n) { why = "stack underflow at op " + std::to_string(pc); return false; } return true; };
		switch (static_cast<opcode>(o.code))
		{
		case opcode::push_const:
			if (o.b >= v.constant_count) { why = "constant index out of range at op " + std::to_string(pc); return false; }
			++depth; return true;
		case opcode::load_slot: ++depth; return true;
		case opcode::call:
			if (o.b > 255) { why = "argc over 255 at op " + std::to_string(pc); return false; }
			if (!need(o.b)) return false;
			depth = depth - o.b + 1;
			return true;
		case opcode::neg: case opcode::not_: return need(1);
		case opcode::add: case opcode::sub: case opcode::mul: case opcode::div: case opcode::mod:
		case opcode::eq: case opcode::ne: case opcode::lt: case opcode::le: case opcode::gt: case opcode::ge:
			if (!need(2)) return false;
			--depth;
			return true;
		case opcode::in_list:
			if (o.b > v.constant_count || o.a > v.constant_count - o.b) { why = "in_list range outside the constants"; return false; }
			return need(1);
		case opcode::in_range:
			if (o.b > v.constant_count || v.constant_count - o.b < 2 || v.constants[o.b].kind != type_kind::number
				|| v.constants[o.b + 1].kind != type_kind::number) { why = "in_range bounds are not two number constants"; return false; }
			return need(1);
		case opcode::jump_if_false_keep: case opcode::jump_if_true_keep:
			if (o.b > v.op_count || o.b <= pc) { why = "jump not forward inside the program at op " + std::to_string(pc); return false; }
			return need(1);
		}
		why = "unknown opcode " + std::to_string(o.code);
		return false;
	}
}

bool verify_structure(const program_view& v, std::string& why)
{
	why.clear();
	if (v.version != bytecode_version) { why = "bytecode version " + std::to_string(v.version); return false; }
	if ((v.op_count && !v.ops) || (v.constant_count && !v.constants)) { why = "missing ops or constants"; return false; }
	// Depth along the straight line; a taken jump keeps its operand, the fall-through pops it and the right side pushes
	// one back, so the depth at a target must equal the depth recorded at the jump.
	// `expected` holds that depth per pc (allocated at the first jump), so the pass stays linear in the program's size.
	constexpr size_t unset = static_cast<size_t>(-1);
	std::vector<size_t> expected;
	size_t depth = 0;
	// The compiler gives every list constants of its own, so all lists together fit in the table. Without this bound a
	// forged program scans the whole table at every op.
	size_t list_members = 0;
	for (size_t pc = 0; pc < v.op_count; ++pc)
	{
		if (!expected.empty() && expected[pc] != unset && expected[pc] != depth) { why = "jump target depth mismatch at op " + std::to_string(pc); return false; }
		const op& o = v.ops[pc];
		if (!op_effect(v, o, pc, depth, why)) return false;
		const opcode code = static_cast<opcode>(o.code);
		if (code == opcode::in_list && (list_members += o.a) > v.constant_count) { why = "in_list ranges overlap at op " + std::to_string(pc); return false; }
		if (code == opcode::jump_if_false_keep || code == opcode::jump_if_true_keep)
		{
			if (expected.empty()) expected.assign(v.op_count + 1, unset);
			if (expected[o.b] != unset && expected[o.b] != depth) { why = "jump target depth mismatch at op " + std::to_string(o.b); return false; }
			expected[o.b] = depth;
			--depth;
		}
		if (depth > v.max_stack) { why = "deeper than max_stack at op " + std::to_string(pc); return false; }
	}
	if (!expected.empty() && expected[v.op_count] != unset && expected[v.op_count] != depth) { why = "jump to the end at another depth"; return false; }
	if (v.op_count && depth != 1) { why = "ends with " + std::to_string(depth) + " values"; return false; }
	return true;
}

eval_status evaluate(const program& p, const eval_context& ctx, value& out, span& error_span)
{
	return evaluate(make_view(p), ctx, out, error_span);
}

eval_status evaluate(const program_view& v, const eval_context& ctx, value& out, span& error_span)
{
	error_span = {};
	if (v.version != bytecode_version || (v.op_count && !v.ops) || (v.constant_count && !v.constants)
		|| (ctx.env_hash && ctx.env_hash != v.env_hash)) return eval_status::bad_program;
	if (v.max_stack > ctx.stack_capacity || !ctx.stack) return eval_status::stack_overflow;
	value* st = ctx.stack;
	size_t sp = 0;
	size_t pc = 0;
	const size_t cap = v.max_stack;
	auto bad = [&](const op& o) { error_span = o.where; return eval_status::bad_program; };
	while (pc < v.op_count)
	{
		const op& o = v.ops[pc++];
		switch (static_cast<opcode>(o.code))
		{
		case opcode::push_const:
			if (o.b >= v.constant_count || sp >= cap) return bad(o);
			st[sp++] = v.constants[o.b]; break;
		case opcode::load_slot:
			if (o.a >= ctx.slot_count || !ctx.slots || sp >= cap) return bad(o);
			st[sp++] = ctx.slots[o.a]; break;
		case opcode::call:
		{
			if (!ctx.call || o.b > sp || o.b > 255) { error_span = o.where; return ctx.call ? eval_status::bad_program : eval_status::call_failed; }
			value r;
			if (!ctx.call(ctx.user, o.a, st + (sp - o.b), static_cast<uint8_t>(o.b), r)) { error_span = o.where; return eval_status::call_failed; }
			sp -= o.b;
			if (sp >= cap) return bad(o);
			st[sp++] = r; break;
		}
		case opcode::neg:
			if (sp < 1 || st[sp - 1].kind != type_kind::number) return bad(o);
			st[sp - 1].n = -st[sp - 1].n; break;
		case opcode::not_:
			if (sp < 1 || st[sp - 1].kind != type_kind::bool_) return bad(o);
			st[sp - 1].b = !st[sp - 1].b; break;
		case opcode::add: case opcode::sub: case opcode::mul: case opcode::div: case opcode::mod:
		{
			if (sp < 2 || st[sp - 1].kind != type_kind::number || st[sp - 2].kind != type_kind::number) return bad(o);
			const double r = st[sp - 1].n, l = st[sp - 2].n;
			double res = 0;
			switch (static_cast<opcode>(o.code))
			{
			case opcode::add: res = l + r; break; case opcode::sub: res = l - r; break; case opcode::mul: res = l * r; break;
			case opcode::div: if (num::is_zero(r)) { error_span = o.where; return eval_status::div_zero; } res = l / r; break;
			default: if (num::is_zero(r)) { error_span = o.where; return eval_status::div_zero; } res = std::fmod(l, r); break;
			}
			if (!num::is_finite(res)) { error_span = o.where; return eval_status::not_finite; }
			--sp; st[sp - 1] = value(); st[sp - 1].kind = type_kind::number; st[sp - 1].n = res; break;
		}
		case opcode::eq: case opcode::ne:
		{
			if (sp < 2) return bad(o);
			const bool e = values_equal(st[sp - 2], st[sp - 1], v.string_count);
			--sp; st[sp - 1] = value(); st[sp - 1].kind = type_kind::bool_; st[sp - 1].b = static_cast<opcode>(o.code) == opcode::eq ? e : !e; break;
		}
		case opcode::lt: case opcode::le: case opcode::gt: case opcode::ge:
		{
			if (sp < 2 || st[sp - 1].kind != type_kind::number || st[sp - 2].kind != type_kind::number) return bad(o);
			const double r = st[sp - 1].n, l = st[sp - 2].n;
			bool res = false;
			switch (static_cast<opcode>(o.code))
			{
			case opcode::lt: res = l < r; break; case opcode::le: res = l <= r; break; case opcode::gt: res = l > r; break; default: res = l >= r; break;
			}
			--sp; st[sp - 1] = value(); st[sp - 1].kind = type_kind::bool_; st[sp - 1].b = res; break;
		}
		case opcode::in_list:
		{
			if (sp < 1 || o.b > v.constant_count || o.a > v.constant_count - o.b) return bad(o);
			bool found = false;
			for (uint32_t k = 0; k < o.a && !found; ++k) found = values_equal(st[sp - 1], v.constants[o.b + k], v.string_count);
			st[sp - 1] = value(); st[sp - 1].kind = type_kind::bool_; st[sp - 1].b = found; break;
		}
		case opcode::in_range:
		{
			if (sp < 1 || st[sp - 1].kind != type_kind::number || o.b > v.constant_count || v.constant_count - o.b < 2) return bad(o);
			const double x = st[sp - 1].n;
			const bool in = x >= v.constants[o.b].n && x <= v.constants[o.b + 1].n;
			st[sp - 1] = value(); st[sp - 1].kind = type_kind::bool_; st[sp - 1].b = in; break;
		}
		case opcode::jump_if_false_keep: case opcode::jump_if_true_keep:
		{
			// The emitter only jumps forward; a backward target (a corrupt or hand-made asset) would loop forever.
			if (sp < 1 || st[sp - 1].kind != type_kind::bool_ || o.b > v.op_count || o.b < pc) return bad(o);
			const bool jump = st[sp - 1].b == (static_cast<opcode>(o.code) == opcode::jump_if_true_keep);
			if (jump) pc = o.b; else --sp;
			break;
		}
		default: return bad(o);
		}
	}
	if (sp != 1) return eval_status::bad_program;
	// The value must have the program's declared result type (none only when the result is optional); a forged
	// program or a host callee that returned another type is not an `ok` with a foreign value. A program without a result
	// type (none, hand-made) is not checked.
	if (v.result.kind != type_kind::none && st[0].kind != v.result.kind && !(v.result.optional && st[0].kind == type_kind::none)) return eval_status::bad_program;
	out = st[0];
	return eval_status::ok;
}

}
}

#if defined(_MSC_VER) || defined(__clang__)
#pragma float_control(pop)
#endif
