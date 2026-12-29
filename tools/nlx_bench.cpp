// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// NLX compile / evaluate benchmark: time and heap allocations per operation for animation- and
// dialogue-style expressions over environments of growing size. Std-only like the library; build it with
// CMake (CTest runs it briefly). Output: one row per (environment size, phase).
// Exits 1 when evaluate allocates.
//   nlx_bench [iterations]
#include "nodelang/nodelang.hpp"
#include "nodelang/nlx.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <string>
#include <vector>

static std::atomic<long long> g_allocs{ 0 };
void* operator new(std::size_t n) { g_allocs.fetch_add(1, std::memory_order_relaxed); if (void* p = std::malloc(n ? n : 1)) return p; throw std::bad_alloc(); }
void* operator new[](std::size_t n) { g_allocs.fetch_add(1, std::memory_order_relaxed); if (void* p = std::malloc(n ? n : 1)) return p; throw std::bad_alloc(); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace nx = nodelang::nlx;

static nx::environment make_env(int extra, bool icase)
{
	nx::environment e;
	e.word_compare_aliases = true;
	e.dollar_names = true;
	e.case_insensitive_names = icase;
	nx::type num; num.kind = nx::type_kind::number;
	nx::type bl; bl.kind = nx::type_kind::bool_;
	nx::type str; str.kind = nx::type_kind::string;
	nx::type opt_num = num; opt_num.optional = true;
	uint16_t slot = 0;
	// filler first: the names the expressions use sit at the end (worst case for a linear lookup)
	for (int i = 0; i < extra; ++i) e.names.push_back({ "$filler_fact_" + std::to_string(i), (i % 2) ? num : bl, slot++ });
	for (const char* n : { "Falling", "ShouldMove" }) e.names.push_back({ n, bl, slot++ });
	for (const char* n : { "VerticalSpeed", "time_remaining", "Speed", "$trust", "$day" }) e.names.push_back({ n, num, slot++ });
	e.names.push_back({ "$mood", str, slot++ });
	e.names.push_back({ "$maybe", opt_num, slot++ });
	nx::env_enum st; st.name = "State"; st.values = { "Idle", "Walk", "Run", "Jump", "Fall" }; e.enums.push_back(st);
	nx::type state; state.kind = nx::type_kind::enum_; state.enum_id = 0;
	e.names.push_back({ "$state", state, slot++ });
	uint16_t id = 0;
	for (int i = 0; i < extra / 8; ++i) { nx::env_function f; f.name = "filler_fn_" + std::to_string(i); f.id = id++; f.params.push_back({ num }); f.result = num; e.functions.push_back(f); }
	{ nx::env_function f; f.name = "Dist"; f.id = id++; f.params.push_back({ num }); f.result = num; e.functions.push_back(f); }
	{ nx::env_function f; f.name = "HasTag"; f.id = id++; nx::env_parameter p; p.t = str; p.literal_string = true; f.params.push_back(p); f.result = bl; e.functions.push_back(f); }
	return e;
}

static const char* k_exprs[] = {
	"not Falling",
	"ShouldMove and time_remaining ge 0.1",
	"ShouldMove and not Falling and time_remaining gt 0.05",
	"Falling and VerticalSpeed lt -100 or Speed > 300",
	"$trust >= 3 and $mood == 'angry' and $day in [1, 2, 3, 5, 8]",
	"$state == Run or $state == Jump and Dist(Speed) > 10",
	"HasTag('enemy') and $maybe != none and $day in 1..30",
	"(Speed - VerticalSpeed) * 2 / 3 % 7 > 1 and not (Falling or ShouldMove)",
};

static bool call(void*, uint16_t, const nx::value* args, uint8_t argc, nx::value& out)
{
	out = nx::value();
	if (argc == 1 && args[0].kind == nx::type_kind::number) { out.kind = nx::type_kind::number; out.n = args[0].n < 0 ? -args[0].n : args[0].n; return true; }
	out.kind = nx::type_kind::bool_; out.b = true; return true;
}

int main(int argc, char** argv)
{
	const int iterations = argc > 1 ? std::atoi(argv[1]) : 2000;
	using clock = std::chrono::steady_clock;
	std::printf("%-8s %-6s %-10s %12s %14s\n", "env", "icase", "phase", "ns/op", "allocs/op");
	for (const int extra : { 0, 256, 2048 })
	{
		for (const bool icase : { false, true })
		{
			const nx::environment env = make_env(extra, icase);
			const size_t n_expr = sizeof(k_exprs) / sizeof(k_exprs[0]);
			std::vector<nx::program> programs(n_expr);
			// compile: parse + check + emit, everything a host pays per expression
			long long a0 = g_allocs.load();
			auto t0 = clock::now();
			for (int it = 0; it < iterations; ++it)
			{
				for (size_t k = 0; k < n_expr; ++k)
				{
					nx::ast a; std::vector<nx::diagnostic> d; nx::program p;
					if (!nx::parse_and_check(k_exprs[k], env, a, d) || !nx::compile(a, env, p, d)) { std::printf("FAIL compile %s\n", k_exprs[k]); return 1; }
					if (it == 0) programs[k] = std::move(p);
				}
			}
			const double compile_ns = std::chrono::duration<double, std::nano>(clock::now() - t0).count() / (double(iterations) * n_expr);
			const double compile_allocs = double(g_allocs.load() - a0) / (double(iterations) * n_expr);
			std::printf("%-8d %-6s %-10s %12.0f %14.1f\n", extra, icase ? "yes" : "no", "compile", compile_ns, compile_allocs);
			// the host path (an engine wrapper): the environment hash is computed once and passed in
			const uint64_t hash = nx::environment_hash(env);
			a0 = g_allocs.load();
			t0 = clock::now();
			for (int it = 0; it < iterations; ++it)
			{
				for (size_t k = 0; k < n_expr; ++k)
				{
					nx::ast a; std::vector<nx::diagnostic> d; nx::program p;
					if (!nx::parse_and_check(k_exprs[k], env, a, d) || !nx::compile(a, env, hash, p, d)) { std::printf("FAIL compile %s\n", k_exprs[k]); return 1; }
				}
			}
			const double host_ns = std::chrono::duration<double, std::nano>(clock::now() - t0).count() / (double(iterations) * n_expr);
			const double host_allocs = double(g_allocs.load() - a0) / (double(iterations) * n_expr);
			std::printf("%-8d %-6s %-10s %12.0f %14.1f\n", extra, icase ? "yes" : "no", "compile+h", host_ns, host_allocs);

			// evaluate: the VM over a prepared view, slots and stack owned by the caller
			std::vector<nx::value> slots(env.names.size());
			for (size_t s = 0; s < slots.size(); ++s) { slots[s].kind = env.names[s].t.kind; slots[s].n = double(s % 7); slots[s].b = s % 2; }
			std::vector<nx::program_view> views; for (const nx::program& p : programs) views.push_back(nx::make_view(p));
			nx::value stack[64]; nx::eval_context ctx; ctx.slots = slots.data(); ctx.slot_count = slots.size(); ctx.call = &call; ctx.stack = stack; ctx.stack_capacity = 64;
			const int eval_iterations = iterations * 100;
			long long sink = 0;
			a0 = g_allocs.load();
			t0 = clock::now();
			for (int it = 0; it < eval_iterations; ++it)
				for (const nx::program_view& v : views) { nx::value out; nx::span sp; if (nx::evaluate(v, ctx, out, sp) == nx::eval_status::ok) sink += out.b; }
			const double eval_ns = std::chrono::duration<double, std::nano>(clock::now() - t0).count() / (double(eval_iterations) * n_expr);
			const long long eval_alloc_count = g_allocs.load() - a0;
			const double eval_allocs = double(eval_alloc_count) / (double(eval_iterations) * n_expr);
			std::printf("%-8d %-6s %-10s %12.1f %14.2f   (sink %lld)\n", extra, icase ? "yes" : "no", "evaluate", eval_ns, eval_allocs, sink);
			// The contract (docs/NLX.md): evaluate runs in caller-owned slots and stack and never allocates.
			if (eval_alloc_count != 0) { std::printf("FAIL evaluate allocated %lld times (env %d, icase %s)\n", eval_alloc_count, extra, icase ? "yes" : "no"); return 1; }
		}
	}
	return 0;
}
