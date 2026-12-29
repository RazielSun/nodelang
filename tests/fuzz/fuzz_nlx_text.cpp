// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// libFuzzer target for NLX source text (CMake: -DNODELANG_FUZZ=ON, Clang). Leading `#` lines are skipped, so the
// spec/nlx/*.nlx cases are useful seeds. Each input is checked against two environments, one with every option on.
// Any input: no crash, every diagnostic span inside the text. Accepted text: the program the compiler wrote passes
// verify_structure, evaluates to a status, and the formatter is idempotent.
#include "../../src/nodelang.cpp"   // the whole library in this translation unit, so all of it is instrumented

#include <cstdint>
#include <cstdlib>
#include <string_view>
#include <vector>

namespace nx = nodelang::nlx;

namespace
{
	void require(bool condition) { if (!condition) std::abort(); }

	nx::type of(nx::type_kind kind, bool optional = false)
	{
		nx::type t;
		t.kind = kind;
		t.optional = optional;
		return t;
	}

	nx::environment make_environment(bool every_option)
	{
		nx::environment env;
		env.dollar_names = every_option;
		env.word_compare_aliases = every_option;
		env.case_insensitive_names = every_option;
		env.enums = { { "Intent", { "Idle", "Engage", "Flee" } } };
		nx::type intent = of(nx::type_kind::enum_);
		nx::type numbers = of(nx::type_kind::list);
		numbers.elem = nx::type_kind::number;
		env.names = {
			{ "Falling", of(nx::type_kind::bool_), 0 }, { "Speed", of(nx::type_kind::number), 1 },
			{ "Label", of(nx::type_kind::string), 2 }, { "Name", of(nx::type_kind::name), 3 }, { "Intent", intent, 4 },
			{ "Target", of(nx::type_kind::ref), 5 }, { "Maybe", of(nx::type_kind::number, true), 6 },
			{ every_option ? "$gold" : "Gold", of(nx::type_kind::number), 7 },
		};
		nx::env_parameter number_param{ of(nx::type_kind::number), false, {} };
		nx::env_parameter literal_param{ of(nx::type_kind::string), true, {} };
		env.functions = {
			{ "abs", 0, { number_param }, of(nx::type_kind::number) },
			{ "max", 1, { number_param, number_param }, of(nx::type_kind::number) },
			{ "has", 2, { literal_param }, of(nx::type_kind::bool_) },
		};
		return env;
	}

	bool call(void*, uint16_t fn, const nx::value* args, uint8_t argc, nx::value& out)
	{
		if (fn == 2) { out.kind = nx::type_kind::bool_; out.b = argc == 1; return true; }
		out.kind = nx::type_kind::number;
		out.n = argc > 0 ? args[0].n : 0;
		return fn != 1 || argc == 2;
	}

	void run(std::string_view text, const nx::environment& env)
	{
		nx::ast tree;
		std::vector<nx::diagnostic> diags;
		nx::program program;
		const bool accepted = nx::parse_and_check(text, env, tree, diags) && nx::compile(tree, env, program, diags);
		for (const nx::diagnostic& diag : diags) require(diag.where.offset + diag.where.length <= text.size());
		if (!accepted) return;

		std::string why;
		require(nx::verify_structure(nx::make_view(program), why));
		nx::value slots[8];
		const nx::type_kind kinds[8] = { nx::type_kind::bool_, nx::type_kind::number, nx::type_kind::string, nx::type_kind::name,
			nx::type_kind::enum_, nx::type_kind::ref, nx::type_kind::none, nx::type_kind::number };
		for (int i = 0; i < 8; ++i) slots[i].kind = kinds[i];
		std::vector<nx::value> stack(program.max_stack);
		nx::eval_context context;
		context.slots = slots;
		context.slot_count = 8;
		context.call = call;
		context.stack = stack.data();
		context.stack_capacity = stack.size();
		nx::value out;
		nx::span where;
		(void)nx::evaluate(program, context, out, where);

		const std::string once = nx::format_expression(text, env);
		require(nx::format_expression(once, env) == once);
	}
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
	static const nx::environment plain = make_environment(false), every_option = make_environment(true);
	std::string_view text(reinterpret_cast<const char*>(data), size);
	while (!text.empty() && text.front() == '#')
	{
		const size_t end = text.find('\n');
		text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
	}
	run(text, plain);
	run(text, every_option);
	return 0;
}
