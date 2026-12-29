// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// A small dialect: reads quest.ng, compiles the `when:` conditions and evaluates them against a game state.
//   quest <file.ng>
#include "nodelang/nlx.hpp"
#include "nodelang/nodelang.hpp"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace nlx = nodelang::nlx;

namespace
{
	enum slot : uint16_t { slot_has_lamp, slot_courage, slot_count };

	/** What a condition may read. The host owns the names; NodeLang only checks and compiles against them. */
	nlx::environment make_environment()
	{
		nlx::environment env;
		nlx::type boolean, number;
		boolean.kind = nlx::type_kind::bool_;
		number.kind = nlx::type_kind::number;
		env.names = { { "HasLamp", boolean, slot_has_lamp }, { "Courage", number, slot_courage } };
		return env;
	}

	bool compile_condition(const std::string& text, const nlx::environment& env, nlx::program& out, std::string& error)
	{
		nlx::ast tree;
		std::vector<nlx::diagnostic> diags;
		if (nlx::parse_and_check(text, env, tree, diags) && nlx::compile(tree, env, out, diags) && out.result.kind == nlx::type_kind::bool_) return true;
		error = diags.empty() ? "not a condition" : diags.front().message;
		return false;
	}

	/** Runs in the caller's memory and allocates nothing. */
	bool is_open(const nlx::program& condition, const nlx::value (&slots)[slot_count])
	{
		nlx::value stack[32];
		nlx::eval_context context;
		context.slots = slots;
		context.slot_count = slot_count;
		context.stack = stack;
		context.stack_capacity = 32;
		nlx::value result;
		nlx::span where;
		return nlx::evaluate(condition, context, result, where) == nlx::eval_status::ok && result.b;
	}
}

int main(int argc, char** argv)
{
	if (argc != 2) { std::fprintf(stderr, "usage: quest <file.ng>\n"); return 2; }
	std::ifstream file(argv[1], std::ios::binary);
	if (!file) { std::fprintf(stderr, "cannot read %s\n", argv[1]); return 2; }
	const std::string text{ std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };

	const nodelang::Document doc = nodelang::parse(text);
	for (const nodelang::Diag& diag : doc.diags) std::fprintf(stderr, "%s:%u: %s\n", argv[1], diag.span.line, diag.message.c_str());
	if (doc.has_errors()) return 1;
	if (doc.header.dialect != "quest") { std::fprintf(stderr, "%s: not a quest file\n", argv[1]); return 1; }

	const nlx::environment env = make_environment();
	nlx::value state[slot_count];
	state[slot_has_lamp].kind = nlx::type_kind::bool_;
	state[slot_courage].kind = nlx::type_kind::number;
	state[slot_courage].n = 7;

	int open = 0;
	for (const nodelang::Statement& step : doc.statements)
	{
		if (step.type != "Step") { std::fprintf(stderr, "%s:%u: unknown node type %s\n", argv[1], step.type_span.line, step.type.c_str()); return 1; }
		bool ready = true;
		for (const nodelang::Arg& arg : step.args)
		{
			if (arg.key != "when") continue;
			nlx::program condition;
			std::string error;
			if (!compile_condition(arg.value.text, env, condition, error)) { std::fprintf(stderr, "%s:%u: %s\n", argv[1], arg.span.line, error.c_str()); return 1; }
			ready = is_open(condition, state);
		}
		std::printf("%-5s %s\n", step.name.c_str(), ready ? "open" : "locked");
		open += ready;
	}
	return open == 3 ? 0 : 1;   // Courage is 7, so every condition holds
}
