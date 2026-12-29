// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// Dependency-free test runner:
//   1. golden: every spec/corpus/*.ng must dump exactly to its *.json (snapshot reviewed in git; --update rewrites)
//   2. unit checks for the writer helpers
//   3. smoke fuzz: mutated corpus inputs must never crash and every span must stay inside the input
#include "nodelang/nlx.hpp"
#include "nodelang/nodelang.hpp"
#include "../src/numbers.hpp"   // The from_chars path and the fallback are compared directly

#include <chrono>
#include <clocale>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <new>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <cmath>
#include <cstring>
#include <random>
#include <set>
#include <sstream>
#include <string>

namespace fs = std::filesystem;
static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

static std::string read(const fs::path& p) { std::ifstream f(p, std::ios::binary); std::stringstream s; s << f.rdbuf(); return s.str(); }

static bool spans_ok(const nodelang::Document& d, size_t n)
{
	auto ok = [&](const nodelang::Span& s) { return s.start <= s.end && s.end <= n + 1 && s.line >= 1; };
	for (const auto& st : d.statements) { if (!ok(st.span) || !ok(st.name_span)) return false; for (const auto& a : st.args) if (!ok(a.span) || !ok(a.value.span)) return false; }
	for (const auto& dg : d.diags) if (!ok(dg.span)) return false;
	return true;
}

// ---- NLX: allocation counter (the evaluation row asserts the VM never allocates) -----------------------------------
static size_t g_new_calls = 0;
void* operator new(size_t n) { ++g_new_calls; void* p = std::malloc(n ? n : 1); if (!p) std::abort(); return p; }
void* operator new[](size_t n) { ++g_new_calls; void* p = std::malloc(n ? n : 1); if (!p) std::abort(); return p; }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }
void operator delete[](void* p, size_t) noexcept { std::free(p); }

// ---- NLX: corpus runner ---------------------------------------------------------------------------------------------
// spec/nlx/<name>.nlx:  `#env <env_*.json>` and `#slots a=1 b=true` header lines, then the expression (to end of file,
// one trailing newline dropped). <name>.golden.json is the expected dump; `ok_*` must compile, `err_*` must not.
namespace nlxtest
{
	namespace nx = nodelang::nlx;

	struct json
	{
		enum kind_t { null_, bool_, num, str, arr, obj } kind = null_;
		bool b = false; double n = 0; std::string s;
		// An object as two parallel vectors: a vector of pair<string, json> inside json does not compile with Clang in C++20.
		std::vector<json> a; std::vector<std::string> keys; std::vector<json> values;
		const json* get(const char* k) const { for (size_t i = 0; i < keys.size(); ++i) if (keys[i] == k) return &values[i]; return nullptr; }
		std::string str_or(const char* k, const char* d = "") const { const json* j = get(k); return j && j->kind == str ? j->s : d; }
	};

	struct json_parser
	{
		const std::string& t; size_t i = 0; bool ok = true;
		explicit json_parser(const std::string& text) : t(text) {}
		void ws() { while (i < t.size() && (t[i] == ' ' || t[i] == '\n' || t[i] == '\r' || t[i] == '\t')) ++i; }
		bool lit(const char* w) { const size_t n = std::strlen(w); if (t.compare(i, n, w) == 0) { i += n; return true; } return false; }
		json value()
		{
			json v; ws();
			if (i >= t.size()) { ok = false; return v; }
			const char c = t[i];
			if (c == '{')
			{
				++i; v.kind = json::obj; ws();
				if (i < t.size() && t[i] == '}') { ++i; return v; }
				while (ok)
				{
					ws(); json k = value(); if (k.kind != json::str) { ok = false; break; }
					ws(); if (i >= t.size() || t[i] != ':') { ok = false; break; } ++i;
					json x = value(); v.keys.push_back(k.s); v.values.push_back(std::move(x)); ws();
					if (i < t.size() && t[i] == ',') { ++i; continue; }
					if (i < t.size() && t[i] == '}') { ++i; break; }
					ok = false;
				}
			}
			else if (c == '[')
			{
				++i; v.kind = json::arr; ws();
				if (i < t.size() && t[i] == ']') { ++i; return v; }
				while (ok)
				{
					v.a.push_back(value()); ws();
					if (i < t.size() && t[i] == ',') { ++i; continue; }
					if (i < t.size() && t[i] == ']') { ++i; break; }
					ok = false;
				}
			}
			else if (c == '"')
			{
				++i; v.kind = json::str;
				while (i < t.size() && t[i] != '"')
				{
					if (t[i] == '\\' && i + 1 < t.size())
					{
						++i; const char e = t[i];
						v.s += e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r' : e;
					}
					else v.s += t[i];
					++i;
				}
				if (i >= t.size()) ok = false; else ++i;
			}
			else if (lit("true")) { v.kind = json::bool_; v.b = true; }
			else if (lit("false")) { v.kind = json::bool_; }
			else if (lit("null")) { v.kind = json::null_; }
			else
			{
				char* end = nullptr; v.n = std::strtod(t.c_str() + i, &end);
				if (end == t.c_str() + i) { ok = false; return v; }
				v.kind = json::num; i = static_cast<size_t>(end - t.c_str());
			}
			return v;
		}
	};

	struct fake { uint16_t id; std::string spec; };
	struct test_env { nx::environment env; std::vector<fake> fakes; bool ok = false; };

	bool parse_type(std::string s, const nx::environment& env, nx::type& t)
	{
		t = nx::type();
		if (!s.empty() && s.back() == '?') { t.optional = true; s.pop_back(); }
		auto simple = [](const std::string& w, nx::type_kind& k) {
			static const std::pair<const char*, nx::type_kind> table[] = { { "bool", nx::type_kind::bool_ }, { "number", nx::type_kind::number },
				{ "string", nx::type_kind::string }, { "name", nx::type_kind::name }, { "ref", nx::type_kind::ref }, { "none", nx::type_kind::none } };
			for (const auto& e : table) if (w == e.first) { k = e.second; return true; }
			return false;
		};
		if (s.rfind("enum:", 0) == 0)
		{
			for (size_t i = 0; i < env.enums.size(); ++i) if (env.enums[i].name == s.substr(5)) { t.kind = nx::type_kind::enum_; t.enum_id = static_cast<uint16_t>(i); return true; }
			return false;
		}
		if (s.rfind("list:", 0) == 0) { t.kind = nx::type_kind::list; return simple(s.substr(5), t.elem); }
		return simple(s, t.kind);
	}

	test_env load_env(const fs::path& file)
	{
		test_env te;
		const std::string text = read(file);
		json_parser jp(text);
		const json root = jp.value();
		if (!jp.ok || root.kind != json::obj) return te;
		if (const json* d = root.get("dollar_names")) te.env.dollar_names = d->b;
		if (const json* d = root.get("word_compare_aliases")) te.env.word_compare_aliases = d->b;
		if (const json* d = root.get("case_insensitive_names")) te.env.case_insensitive_names = d->b;
		if (const json* es = root.get("enums"))
			for (const json& e : es->a) { nx::env_enum en; en.name = e.str_or("name"); if (const json* vs = e.get("values")) for (const json& v : vs->a) en.values.push_back(v.s); te.env.enums.push_back(en); }
		if (const json* ns = root.get("names"))
			for (const json& n : ns->a)
			{
				nx::env_name en; en.name = n.str_or("name"); en.slot = static_cast<uint16_t>(te.env.names.size());
				if (!parse_type(n.str_or("type"), te.env, en.t)) return te;
				te.env.names.push_back(en);
			}
		if (const json* fs_ = root.get("functions"))
			for (const json& f : fs_->a)
			{
				nx::env_function ef; ef.name = f.str_or("name"); ef.id = static_cast<uint16_t>(f.get("id") ? f.get("id")->n : 0);
				if (const json* ps = f.get("params"))
					for (const json& p : ps->a)
					{
						nx::env_parameter ep;
						if (p.kind == json::str) { if (!parse_type(p.s, te.env, ep.t)) return te; }
						else
						{
							if (!parse_type(p.str_or("type"), te.env, ep.t)) return te;
							if (const json* l = p.get("literal")) ep.literal_string = l->b;
							ep.required_string = p.str_or("required");
						}
						ef.params.push_back(ep);
					}
				if (!parse_type(f.str_or("result", "none"), te.env, ef.result)) return te;
				te.fakes.push_back({ ef.id, f.str_or("fake") });
				te.env.functions.push_back(std::move(ef));
			}
		te.ok = true;
		return te;
	}

	std::string vtext(const nx::value& v)
	{
		switch (v.kind)
		{
		case nx::type_kind::bool_: return v.b ? "true" : "false";
		case nx::type_kind::number: { char b[64]; for (int p = 1; p <= 17; ++p) { std::snprintf(b, sizeof b, "%.*g", p, v.n); if (std::strtod(b, nullptr) == v.n) break; } return b; }
		case nx::type_kind::string: return "str#" + std::to_string(v.id);
		case nx::type_kind::name: return "name#" + std::to_string(v.id);
		case nx::type_kind::enum_: return "enum#" + std::to_string(v.id);
		case nx::type_kind::ref: return "ref#" + std::to_string(v.id);
		default: return "none";
		}
	}

	bool call_fake(void* user, uint16_t fn, const nx::value* args, uint8_t argc, nx::value& out)
	{
		const auto* fakes = static_cast<const std::vector<fake>*>(user);
		for (const fake& f : *fakes)
		{
			if (f.id != fn) continue;
			out = nx::value();
			if (f.spec == "fail") return false;
			if (f.spec == "first" && argc > 0) { out = args[0]; return true; }
			if (f.spec == "abs" && argc > 0) { out.kind = nx::type_kind::number; out.n = std::fabs(args[0].n); return true; }
			if (f.spec == "sum") { out.kind = nx::type_kind::number; for (uint8_t i = 0; i < argc; ++i) out.n += args[i].n; return true; }
			if (f.spec.rfind("const:", 0) == 0)
			{
				// No std::string here: MSVC debug builds allocate for any string, and this host runs inside the
				// "evaluation allocates nothing" check.
				const char* v = f.spec.c_str() + 6;
				if (!std::strcmp(v, "true") || !std::strcmp(v, "false")) { out.kind = nx::type_kind::bool_; out.b = !std::strcmp(v, "true"); }
				else if (!std::strcmp(v, "none")) out.kind = nx::type_kind::none;
				else { out.kind = nx::type_kind::number; out.n = std::strtod(v, nullptr); }
				return true;
			}
			return false;
		}
		return false;
	}

	// "Falling=true Speed=3 Intent=Engage Target=#2 Label=#0 Maybe=none" over the environment's slots.
	bool make_slots(const std::string& line, const nx::environment& env, std::vector<nx::value>& slots)
	{
		slots.assign(env.names.size(), nx::value());
		for (const nx::env_name& n : env.names)
		{
			nx::value& v = slots[n.slot];
			v.kind = n.t.optional ? nx::type_kind::none : n.t.kind;
		}
		std::stringstream ss(line); std::string tokn;
		while (ss >> tokn)
		{
			const size_t eq = tokn.find('=');
			if (eq == std::string::npos) return false;
			const std::string k = tokn.substr(0, eq), val = tokn.substr(eq + 1);
			const nx::env_name* nm = nullptr;
			for (const nx::env_name& n : env.names) if (n.name == k) nm = &n;
			if (!nm) return false;
			nx::value v;
			if (val == "none") v.kind = nx::type_kind::none;
			else
			{
				v.kind = nm->t.kind;
				switch (nm->t.kind)
				{
				case nx::type_kind::bool_: v.b = val == "true"; break;
				case nx::type_kind::number: v.n = std::strtod(val.c_str(), nullptr); break;
				case nx::type_kind::enum_:
				{
					bool found = false; const nx::env_enum& e = env.enums[nm->t.enum_id];
					for (size_t i = 0; i < e.values.size(); ++i) if (e.values[i] == val) { v.id = static_cast<uint32_t>(i); found = true; }
					if (!found) return false;
					break;
				}
				default: if (val.empty() || val[0] != '#') return false; v.id = static_cast<uint32_t>(std::strtoul(val.c_str() + 1, nullptr, 10));
				}
			}
			slots[nm->slot] = v;
		}
		return true;
	}

	std::string jesc(const std::string& s)
	{
		std::string o;
		for (const char c : s)
		{
			if (c == '"' || c == '\\') { o += '\\'; o += c; }
			else if (c == '\n') o += "\\n"; else if (c == '\r') o += "\\r"; else if (c == '\t') o += "\\t";
			else o += c;
		}
		return o;
	}

	struct kase
	{
		std::string name, env_file, expr;
		std::vector<std::string> slot_lines;
	};

	bool load_case(const fs::path& file, kase& k)
	{
		k.name = file.stem().string();
		std::string text = read(file);
		size_t pos = 0;
		while (pos < text.size() && text[pos] == '#')
		{
			const size_t nl = text.find('\n', pos);
			const std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
			if (line.rfind("#env ", 0) == 0) k.env_file = line.substr(5);
			else if (line.rfind("#slots", 0) == 0) k.slot_lines.push_back(line.size() > 7 ? line.substr(7) : std::string());
			else return false;
			pos = nl == std::string::npos ? text.size() : nl + 1;
		}
		k.expr = text.substr(pos);
		if (!k.expr.empty() && k.expr.back() == '\n') k.expr.pop_back();
		return !k.env_file.empty();
	}

	// Builds the golden text; `compiled` receives the program when the case is ok.
	std::string make_golden(const kase& k, const test_env& te, bool& ok, nx::program* compiled_out)
	{
		nx::ast a; std::vector<nx::diagnostic> diags; nx::program prog;
		ok = nx::parse_and_check(k.expr, te.env, a, diags) && nx::compile(a, te.env, prog, diags);
		std::string g = "{\n";
		if (!ok)
		{
			g += "  \"ok\": false,\n  \"diagnostics\": [\n";
			for (size_t i = 0; i < diags.size(); ++i)
				g += "    {\"code\": \"" + nx::diagnostic_id(diags[i].code) + "\", \"offset\": " + std::to_string(diags[i].where.offset) + ", \"length\": " + std::to_string(diags[i].where.length)
					+ ", \"message\": \"" + jesc(diags[i].message) + "\"}" + (i + 1 < diags.size() ? "," : "") + "\n";
			return g + "  ]\n}\n";
		}
		g += "  \"ok\": true,\n";
		g += "  \"result_type\": \"" + nx::type_to_string(prog.result, te.env) + "\",\n";
		g += "  \"ast\": \"" + jesc(nx::dump_ast(a, te.env)) + "\",\n";
		g += "  \"formatted\": \"" + jesc(nx::format_expression(k.expr, te.env)) + "\",\n";
		g += "  \"program\": " + nx::dump_json(prog) + ",\n";
		{
			std::string why;
			if (!nx::verify_structure(nx::make_view(prog), why)) { g += "  \"verify\": \"" + jesc(why) + "\",\n"; }
		}
		g += "  \"evals\": [\n";
		std::vector<std::string> lines = k.slot_lines; if (lines.empty()) lines.push_back(std::string());
		for (size_t i = 0; i < lines.size(); ++i)
		{
			std::vector<nx::value> slots; std::vector<nx::value> stack(prog.max_stack);
			g += "    {\"slots\": \"" + jesc(lines[i]) + "\", ";
			if (!make_slots(lines[i], te.env, slots)) g += "\"status\": \"bad_slots\"}";
			else
			{
				nx::eval_context ctx; ctx.slots = slots.data(); ctx.slot_count = slots.size(); ctx.call = call_fake; ctx.user = const_cast<std::vector<fake>*>(&te.fakes);
				ctx.stack = stack.data(); ctx.stack_capacity = stack.size();
				nx::value out; nx::span es;
				const nx::eval_status st = nx::evaluate(prog, ctx, out, es);
				g += std::string("\"status\": \"") + nx::eval_status_name(st) + "\"";
				if (st == nx::eval_status::ok) g += ", \"value\": \"" + vtext(out) + "\"";
				else g += ", \"error_span\": [" + std::to_string(es.offset) + ", " + std::to_string(es.length) + "]";
				g += "}";
			}
			g += i + 1 < lines.size() ? ",\n" : "\n";
		}
		g += "  ]\n}\n";
		if (compiled_out) *compiled_out = prog;
		return g;
	}
}

static int run_nlx(const fs::path& dir, bool update)
{
	using namespace nlxtest;
	if (!fs::exists(dir)) { std::printf("FAIL spec/nlx missing: %s\n", dir.string().c_str()); return 1; }
	std::vector<fs::path> files;
	for (const auto& e : fs::directory_iterator(dir)) if (e.path().extension() == ".nlx") files.push_back(e.path());
	std::sort(files.begin(), files.end());
	std::map<std::string, test_env> envs;
	std::vector<kase> ok_cases;
	std::map<std::string, std::string> ok_env;
	std::set<uint16_t> seen_codes;
	int fails = 0, count = 0;
	for (const fs::path& f : files)
	{
		kase k;
		if (!load_case(f, k)) { std::printf("FAIL unreadable case header: %s\n", f.filename().string().c_str()); ++fails; continue; }
		if (!envs.count(k.env_file)) envs[k.env_file] = load_env(dir / k.env_file);
		const test_env& te = envs[k.env_file];
		if (!te.ok) { std::printf("FAIL bad environment %s for %s\n", k.env_file.c_str(), k.name.c_str()); ++fails; continue; }
		++count;
		bool ok = false;
		const std::string golden = make_golden(k, te, ok, nullptr);
		const bool want_ok = k.name.rfind("ok_", 0) == 0;
		if (ok != want_ok) { std::printf("FAIL wrong outcome: %s\n", k.name.c_str()); ++fails; }
		if (want_ok) ok_cases.push_back(k);
		if (!ok)
		{
			nx::ast a; std::vector<nx::diagnostic> d; nx::program p;
			if (!nx::parse_and_check(k.expr, te.env, a, d)) {} else nx::compile(a, te.env, p, d);
			for (const auto& x : d) { seen_codes.insert(x.code); if (x.where.offset + x.where.length > k.expr.size()) { std::printf("FAIL span outside expression: %s\n", k.name.c_str()); ++fails; } }
		}
		fs::path gp = f; gp.replace_extension(".golden.json");
		if (update || !fs::exists(gp)) { std::ofstream(gp, std::ios::binary) << golden; std::printf("wrote %s\n", gp.filename().string().c_str()); }
		else if (read(gp) != golden) { std::printf("FAIL golden mismatch: %s\n", k.name.c_str()); ++fails; }
	}
	if (count < 60) { std::printf("FAIL fewer than 60 NLX corpus cases (%d)\n", count); ++fails; }

	// every diagnostic code has a corpus case and an entry in docs/NLX.md
	std::string docs;
	{
		std::error_code ec;
		const fs::path d = fs::weakly_canonical(dir / ".." / ".." / "docs" / "NLX.md", ec);
		docs = read(d);
		if (docs.empty()) { std::printf("FAIL docs/NLX.md missing (%s)\n", d.string().c_str()); ++fails; }
	}
	for (uint16_t c = 1; c < 100; ++c)
	{
		const char* tpl = nx::diagnostic_template(c);
		if (!tpl) continue;
		if (!seen_codes.count(c)) { std::printf("FAIL no corpus case produces %s\n", nx::diagnostic_id(c).c_str()); ++fails; }
		if (docs.find(nx::diagnostic_id(c)) == std::string::npos || docs.find(tpl) == std::string::npos) { std::printf("FAIL docs/NLX.md lacks %s or its template\n", nx::diagnostic_id(c).c_str()); ++fails; }
	}

	// formatter: idempotent, and the formatted text type-checks to the same typed AST
	for (const kase& k : ok_cases)
	{
		const test_env& te = envs[k.env_file];
		const std::string once = nx::format_expression(k.expr, te.env), twice = nx::format_expression(once, te.env);
		nx::ast a, b; std::vector<nx::diagnostic> d;
		const bool good = nx::parse_and_check(k.expr, te.env, a, d) && nx::parse_and_check(once, te.env, b, d);
		if (once != twice) { std::printf("FAIL format not idempotent: %s\n", k.name.c_str()); ++fails; }
		else if (!good || nx::dump_ast(a, te.env) != nx::dump_ast(b, te.env)) { std::printf("FAIL format changed meaning: %s\n", k.name.c_str()); ++fails; }
	}

	// evaluation allocates nothing: 10,000 evaluations of every ok case
	for (const kase& k : ok_cases)
	{
		const test_env& te = envs[k.env_file];
		nx::program prog; bool ok = false;
		make_golden(k, te, ok, &prog);
		std::vector<nx::value> slots; make_slots(k.slot_lines.empty() ? std::string() : k.slot_lines[0], te.env, slots);
		std::vector<nx::value> stack(prog.max_stack);
		nx::eval_context ctx; ctx.slots = slots.data(); ctx.slot_count = slots.size(); ctx.call = call_fake; ctx.user = const_cast<std::vector<fake>*>(&te.fakes);
		ctx.stack = stack.data(); ctx.stack_capacity = stack.size();
		const nx::program_view view = nx::make_view(prog);
		nx::value out; nx::span es;
		const size_t before = g_new_calls;
		for (int i = 0; i < 10000; ++i) nx::evaluate(view, ctx, out, es);
		if (g_new_calls != before) { std::printf("FAIL evaluation allocated: %s\n", k.name.c_str()); ++fails; }
	}

	// stable identity: map insertion order does not matter, declaration order and signatures do
	{
		auto build = [](bool reversed, bool change_sig, bool swap_names, bool literal) {
			std::map<std::string, nx::type> decl;
			nx::type num; num.kind = nx::type_kind::number; nx::type bl; bl.kind = nx::type_kind::bool_;
			if (reversed) { decl["b"] = num; decl["a"] = bl; } else { decl["a"] = bl; decl["b"] = num; }
			nx::environment e;
			for (const auto& d : decl) { nx::env_name n; n.name = d.first; n.t = d.second; n.slot = static_cast<uint16_t>(e.names.size()); e.names.push_back(n); }
			if (swap_names) std::swap(e.names[0], e.names[1]);
			nx::env_function f; f.name = "f"; f.id = 1; nx::env_parameter p; p.t = change_sig ? bl : num; p.literal_string = literal; if (literal) { p.t.kind = nx::type_kind::string; p.required_string = "K"; }
			f.params.push_back(p); f.result = num; e.functions.push_back(f);
			return e;
		};
		const nx::environment base = build(false, false, false, false);
		if (nx::environment_canonical(base) != nx::environment_canonical(build(true, false, false, false))) { std::printf("FAIL env canonical depends on insertion order\n"); ++fails; }
		if (nx::environment_hash(base) != nx::environment_hash(build(true, false, false, false))) { std::printf("FAIL env hash depends on insertion order\n"); ++fails; }
		if (nx::environment_hash(base) == nx::environment_hash(build(false, true, false, false))) { std::printf("FAIL signature change kept the hash\n"); ++fails; }
		if (nx::environment_hash(base) == nx::environment_hash(build(false, false, true, false))) { std::printf("FAIL declaration reorder kept the hash\n"); ++fails; }
		if (nx::environment_hash(build(false, false, false, true)) == nx::environment_hash(base)) { std::printf("FAIL literal constraint kept the hash\n"); ++fails; }
		if (nx::environment_canonical(base).rfind("nlx-env 1\n", 0) != 0) { std::printf("FAIL canonical header\n"); ++fails; }
	}

	// fail closed: unknown bytecode version, short stack
	{
		nx::environment e; nx::ast a; std::vector<nx::diagnostic> d; nx::program p;
		nx::parse_and_check("1 + 2", e, a, d); nx::compile(a, e, p, d);
		std::vector<nx::value> stack(p.max_stack); nx::eval_context ctx; ctx.stack = stack.data(); ctx.stack_capacity = stack.size();
		nx::value out; nx::span es;
		if (nx::evaluate(p, ctx, out, es) != nx::eval_status::ok || out.n != 3) { std::printf("FAIL 1 + 2\n"); ++fails; }
		nx::program q = p; q.version = 9;
		if (nx::evaluate(q, ctx, out, es) != nx::eval_status::bad_program) { std::printf("FAIL unknown version must fail closed\n"); ++fails; }
		ctx.stack_capacity = 0;
		if (nx::evaluate(p, ctx, out, es) != nx::eval_status::stack_overflow) { std::printf("FAIL short stack must overflow\n"); ++fails; }
		// A stored environment hash other than the context's fails closed; verify_structure rejects forged programs.
		ctx.stack_capacity = stack.size(); ctx.env_hash = p.env_hash ^ 1u;
		if (nx::evaluate(p, ctx, out, es) != nx::eval_status::bad_program) { std::printf("FAIL foreign env hash must fail closed\n"); ++fails; }
		std::string why;
		if (!nx::verify_structure(nx::make_view(p), why)) { std::printf("FAIL 1 + 2 must verify: %s\n", why.c_str()); ++fails; }
		nx::program r = p; r.ops[0].b = 99;
		if (nx::verify_structure(nx::make_view(r), why)) { std::printf("FAIL constant index out of range must not verify\n"); ++fails; }
		// Hand-made: two pushes of constant 0, then add.
		nx::program h; h.constants.resize(1); h.constants[0].kind = nx::type_kind::number; h.max_stack = 2;
		h.ops.resize(3); h.ops[2].code = static_cast<uint8_t>(nx::opcode::add);
		if (!nx::verify_structure(nx::make_view(h), why)) { std::printf("FAIL push push add must verify: %s\n", why.c_str()); ++fails; }
		nx::program u = h; u.ops.pop_back();
		if (nx::verify_structure(nx::make_view(u), why)) { std::printf("FAIL a program ending with two values must not verify\n"); ++fails; }
		nx::program m = h; m.max_stack = 1;
		if (nx::verify_structure(nx::make_view(m), why)) { std::printf("FAIL deeper than max_stack must not verify\n"); ++fails; }
		nx::program n = h; n.ops.erase(n.ops.begin());
		if (nx::verify_structure(nx::make_view(n), why)) { std::printf("FAIL a stack underflow must not verify\n"); ++fails; }
		// A forged asset at the loader's op cap, half of it jumps to the end: verification stays linear (it hung the load).
		nx::program big = h; big.ops.clear();
		const uint32_t pairs = 1u << 19;
		for (uint32_t k = 0; k < pairs; ++k)
		{
			big.ops.emplace_back();
			big.ops.emplace_back(); big.ops.back().code = static_cast<uint8_t>(nx::opcode::jump_if_true_keep); big.ops.back().b = 2 * pairs + 1;
		}
		big.ops.emplace_back();
		const auto start = std::chrono::steady_clock::now();
		if (!nx::verify_structure(nx::make_view(big), why)) { std::printf("FAIL the long jump program must verify: %s\n", why.c_str()); ++fails; }
		if (std::chrono::steady_clock::now() - start > std::chrono::seconds(5)) { std::printf("FAIL verify_structure is not linear\n"); ++fails; }
		// Two jumps reach the end with different depths.
		nx::program two = h; two.ops.assign(5, nx::op());
		two.ops[1].code = two.ops[4].code = static_cast<uint8_t>(nx::opcode::jump_if_true_keep); two.ops[1].b = two.ops[4].b = 5;
		if (nx::verify_structure(nx::make_view(two), why)) { std::printf("FAIL jumps to one op at two depths must not verify\n"); ++fails; }

		// One case per check. Constants: two numbers, a string, a number.
		using oc = nx::opcode;
		auto make_op = [](oc c, uint16_t x = 0, uint32_t y = 0) { nx::op o; o.code = static_cast<uint8_t>(c); o.a = x; o.b = y; return o; };
		auto check = [&](const char* name, std::vector<nx::op> ops, const char* reason)
		{
			nx::program t; t.max_stack = 8; t.constants.resize(4);
			for (nx::value& c : t.constants) c.kind = nx::type_kind::number;
			t.constants[2].kind = nx::type_kind::string;
			t.ops = std::move(ops);
			const bool ok = nx::verify_structure(nx::make_view(t), why);
			if (ok != !reason || (reason && why.find(reason) == std::string::npos))
			{
				std::printf("FAIL verify %s: %s, expected %s\n", name, ok ? "accepted" : why.c_str(), reason ? reason : "accepted"); ++fails;
			}
		};
		const nx::op push = make_op(oc::push_const), add = make_op(oc::add), eq = make_op(oc::eq);
		auto jump = [&](uint32_t target) { return make_op(oc::jump_if_true_keep, 0, target); };
		check("a and b", { push, make_op(oc::jump_if_false_keep, 0, 3), push }, nullptr);
		check("two jumps to one op", { push, jump(5), push, jump(5), push }, nullptr);
		check("the deeper jump first", { push, push, push, jump(6), add, jump(6) }, "depth");
		check("the deeper jump last", { push, jump(5), push, push, jump(5), eq }, "depth");
		check("a target in the middle at another depth", { push, jump(4), push, push, add, add }, "depth");
		check("a jump over one push", { push, jump(3), push, make_op(oc::not_) }, nullptr);
		check("a jump to the next op", { push, push, jump(3), add }, "depth");
		check("a jump to itself", { push, jump(1), push }, "jump not forward");
		check("a jump back", { push, jump(0), push }, "jump not forward");
		check("a jump past the end", { push, jump(4), push }, "jump not forward");
		check("a jump on an empty stack", { jump(1) }, "underflow");
		check("push of a missing constant", { make_op(oc::push_const, 0, 4) }, "constant index");
		check("a call", { push, push, make_op(oc::call, 0, 2) }, nullptr);
		check("a call with too few values", { push, make_op(oc::call, 0, 2) }, "underflow");
		check("a call with 256 values", { push, make_op(oc::call, 0, 256) }, "argc");
		check("neg on an empty stack", { make_op(oc::neg) }, "underflow");
		check("not on an empty stack", { make_op(oc::not_) }, "underflow");
		check("add on one value", { push, add }, "underflow");
		check("a list", { push, make_op(oc::in_list, 4, 0) }, nullptr);
		check("two lists side by side", { push, make_op(oc::in_list, 2, 0), make_op(oc::in_list, 2, 2) }, nullptr);
		check("a list past the table", { push, make_op(oc::in_list, 2, 3) }, "in_list range");
		check("a list that starts past the table", { push, make_op(oc::in_list, 0, 5) }, "in_list range");
		check("lists that share constants", { push, make_op(oc::in_list, 4, 0), make_op(oc::in_list, 1, 0) }, "overlap");
		check("a list on an empty stack", { make_op(oc::in_list, 1, 0) }, "underflow");
		check("a range", { push, make_op(oc::in_range, 0, 0) }, nullptr);
		check("a range with a string bound", { push, make_op(oc::in_range, 0, 1) }, "in_range");
		check("a range past the table", { push, make_op(oc::in_range, 0, 3) }, "in_range");
		check("a range on an empty stack", { make_op(oc::in_range, 0, 0) }, "underflow");
		check("an unknown opcode", { push, make_op(static_cast<oc>(200)) }, "unknown opcode");
		check("no value at the end", { push, push }, "ends with");
	}

	// smoke fuzz: no crash, spans inside the expression, accepted programs evaluate
	{
		std::mt19937 rng(99);
		const char alphabet[] = "()[]'\\ ._-0aZ<>=!&|+*/%,$\n";
		int runs = 0;
		for (int it = 0; it < 6000 && !ok_cases.empty(); ++it)
		{
			const kase& k = ok_cases[rng() % ok_cases.size()];
			const test_env& te = envs[k.env_file];
			std::string s = k.expr;
			for (int e = 0, n = 1 + static_cast<int>(rng() % 3); e < n && !s.empty(); ++e)
			{
				const size_t pos = rng() % s.size();
				switch (rng() % 3)
				{
				case 0: s[pos] = alphabet[rng() % (sizeof alphabet - 1)]; break;
				case 1: s.erase(pos, 1 + rng() % 4); break;
				default: s.insert(pos, 1, alphabet[rng() % (sizeof alphabet - 1)]);
				}
			}
			nx::ast a; std::vector<nx::diagnostic> d; nx::program p;
			const bool good = nx::parse_and_check(s, te.env, a, d) && nx::compile(a, te.env, p, d);
			for (const auto& x : d) if (x.where.offset + x.where.length > s.size()) { std::printf("FAIL fuzz span outside expression\n"); ++fails; it = 1 << 30; break; }
			if (good)
			{
				std::vector<nx::value> slots; make_slots(std::string(), te.env, slots); std::vector<nx::value> stack(p.max_stack);
				nx::eval_context ctx; ctx.slots = slots.data(); ctx.slot_count = slots.size(); ctx.call = call_fake; ctx.user = const_cast<std::vector<fake>*>(&te.fakes);
				ctx.stack = stack.data(); ctx.stack_capacity = stack.size();
				nx::value out; nx::span es; nx::evaluate(p, ctx, out, es);
				if (nx::format_expression(nx::format_expression(s, te.env), te.env) != nx::format_expression(s, te.env)) { std::printf("FAIL fuzz format not idempotent\n"); ++fails; break; }
			}
			++runs;
		}
		if (!ok_cases.empty() && runs != 6000) { std::printf("FAIL smoke fuzz ran %d of 6000\n", runs); ++fails; }
	}

	// Case-insensitive names (for hosts whose names do not keep their spelling)
	{
		nx::environment e;
		nx::type num; num.kind = nx::type_kind::number;
		nx::type bl; bl.kind = nx::type_kind::bool_;
		e.names.push_back({ "speed", num, 0 });
		e.names.push_back({ "Level", num, 1 });
		e.names.push_back({ "level", bl, 2 });   // a library-only environment may hold both spellings: the exact one wins
		nx::env_function f; f.name = "Dist"; f.id = 0; nx::env_parameter fp; fp.t = num; f.params.push_back(fp); f.result = num; e.functions.push_back(f);
		nx::env_function g = f; g.name = "dist"; g.id = 1; e.functions.push_back(g);
		auto diag_of = [&](const char* src) -> uint16_t {
			nx::ast a; std::vector<nx::diagnostic> d;
			return nx::parse_and_check(src, e, a, d) ? 0 : (d.empty() ? 0xFFFF : d[0].code);
		};
		const uint64_t hash_before = nx::environment_hash(e);
		const std::string canonical_before = nx::environment_canonical(e);
		if (diag_of("Speed > 1") != nx::code::unknown_name) { std::printf("FAIL case-sensitive by default\n"); ++fails; }
		e.case_insensitive_names = true;
		if (nx::environment_hash(e) != hash_before || nx::environment_canonical(e) != canonical_before) { std::printf("FAIL the lookup option changed the identity\n"); ++fails; }
		if (diag_of("Speed > 1") != 0 || diag_of("SPEED > 1 and level") != 0) { std::printf("FAIL folded name not found\n"); ++fails; }
		{
			nx::ast a; std::vector<nx::diagnostic> d;
			const bool ok = nx::parse_and_check("Level > 1 and level", e, a, d);
			if (!ok || a.nodes.empty()) { std::printf("FAIL exact spellings must win\n"); ++fails; }
			else
			{
				int levels = 0;
				for (const auto& n : a.nodes) if (n.kind == nx::node_kind::name && ((n.text == "Level" && n.index == 1) || (n.text == "level" && n.index == 2))) ++levels;
				if (levels != 2) { std::printf("FAIL exact spelling did not pick its own slot\n"); ++fails; }
			}
		}
		if (diag_of("DIST(1) > 0") != nx::code::ambiguous_overload) { std::printf("FAIL spellings of one function are one overload set\n"); ++fails; }
		if (diag_of("TRUE") != nx::code::unknown_name) { std::printf("FAIL keywords stay case-sensitive\n"); ++fails; }
		if (diag_of("Sped > 1") != nx::code::unknown_name) { std::printf("FAIL a misspelling is still unknown\n"); ++fails; }

		// A NUL is an unexpected character (strchr used to match the terminator and report a syntax error)
		{
			nx::ast a; std::vector<nx::diagnostic> d;
			const std::string nul("speed > 1\0", 10);
			if (nx::parse_and_check(nul, e, a, d) || d.empty() || d[0].code != nx::code::unexpected_char || d[0].message.find('\0') != std::string::npos || d[0].where.offset != 9)
			{ std::printf("FAIL NUL in an expression\n"); ++fails; }
		}
		// A non-ASCII character is reported as one whole code point (span and text)
		{
			nx::ast a; std::vector<nx::diagnostic> d;
			const std::string text = "speed > \xD0\xB0";   // U+0430, two bytes
			if (nx::parse_and_check(text, e, a, d) || d.empty() || d[0].code != nx::code::unexpected_char || d[0].where.length != 2
				|| d[0].message.find("'\xD0\xB0'") == std::string::npos)
			{ std::printf("FAIL non-ASCII character span\n"); ++fails; }
		}
		// An unknown word far longer than any candidate gets no suggestion and no quadratic work
		{
			nx::ast a; std::vector<nx::diagnostic> d;
			const std::string longword(100000, 'q');
			if (nx::parse_and_check(longword + " > 1", e, a, d) || d.empty() || d[0].message.find("did you mean") != std::string::npos)
			{ std::printf("FAIL long unknown name\n"); ++fails; }
		}
	}

	// The number fallback (libc++ without floating-point from_chars) must agree with from_chars bit for bit, and the
	// printers with to_chars. Both paths are compiled in every build; NODELANG_FORCE_NUMBER_FALLBACK makes the library use
	// the fallback everywhere (nl_lib_test.ps1 variant msvc-number-fallback).
	{
		namespace num = nodelang::num;
		int checked = 0;
		auto same_bits = [](double a, double b) { return num::bits(a) == num::bits(b) || (a != a && b != b); };
		auto check_parse = [&](const std::string& s) {
			double a = 0, b = 0;
			const bool ra = num::parse_fallback(s, a);
#if defined(__cpp_lib_to_chars)
			const bool rb = num::parse_from_chars(s, b);
			if (ra != rb || (ra && !same_bits(a, b)))
			{
				if (fails < 40) std::printf("FAIL number parse '%s': fallback %d %.17g, from_chars %d %.17g\n", s.c_str(), ra, a, rb, b);
				++fails;
			}
#else
			(void)ra; (void)b; (void)same_bits;
#endif
			++checked;
		};
		// failures return false and 0 (the old stream fallback returned true and 0 for these)
		for (const char* bad : { "", "-", "abc", "+1", "0x10", "1e", "1e+", "1.5x", " 1", "1 ", ".", "-.", "e5", "1..2", "--1", "1,5" })
		{
			double v = 7;
			if (num::parse_fallback(bad, v) || v != 0) { std::printf("FAIL number fallback accepted '%s'\n", bad); ++fails; }
			check_parse(bad);
		}
		{
			double v = 0;
			if (!num::parse_fallback("4.9e-324", v) || num::bits(v) != 1) { std::printf("FAIL number fallback: smallest subnormal\n"); ++fails; }
			if (!num::parse_fallback("1e-310", v) || v == 0 || num::is_zero(v)) { std::printf("FAIL number fallback: subnormal read as 0\n"); ++fails; }
			if (!num::parse_fallback("1e400", v) || num::bits(v) != 0x7FF0000000000000ull) { std::printf("FAIL number fallback: overflow is +inf\n"); ++fails; }   // bits: -ffast-math folds `v != inf`
			if (!num::parse_fallback("-1e-400", v) || num::bits(v) != 0x8000000000000000ull) { std::printf("FAIL number fallback: underflow is -0\n"); ++fails; }
		}
		for (const char* edge : { "0", "-0", "0.0", "00012.5000", ".5", "5.", "1e0", "1E+2", "1e-2", "-2.25", "0.1", "0.30000000000000004", "1e308", "1.7976931348623157e308",
			"1.7976931348623159e308", "2.2250738585072011e-308", "2.2250738585072014e-308", "4.9406564584124654e-324", "2.4703282292062327e-324", "2.4703282292062328e-324",
			"123456789012345678901234567890", "9007199254740993", "0.000000000000000000000000000000000000001e40", "1e-99999999999", "1e99999999999", "inf", "-Infinity", "nan",
			"NaN(123)", "infx", "nan(" })
			check_parse(edge);
		std::mt19937_64 rng(2024);
		char buf[64];
		for (int i = 0; i < 20000; ++i)
		{
			const double v = num::from_bits(rng());
			if (!num::is_finite(v)) continue;
			std::snprintf(buf, sizeof buf, "%.*g", 1 + static_cast<int>(rng() % 17), v);   // C locale: the test never changes LC_NUMERIC here
			check_parse(buf);
			std::snprintf(buf, sizeof buf, "%.17e", v);
			check_parse(buf);
			std::string digits = (rng() & 1) ? "-" : "";
			const int len = 1 + static_cast<int>(rng() % 40), point = static_cast<int>(rng() % (len + 1));
			for (int k = 0; k < len; ++k) { if (k == point) digits += '.'; digits += static_cast<char>('0' + rng() % 10); }
			digits += "e" + std::to_string(static_cast<int>(rng() % 700) - 350);
			check_parse(digits);
#if defined(__cpp_lib_to_chars)
			const int p = 1 + static_cast<int>(rng() % 17);
			char tc[64];
			const auto r = std::to_chars(tc, tc + sizeof tc, v, std::chars_format::general, p);
			if (num::general_fallback(v, p) != std::string(tc, r.ptr)) { if (fails < 40) std::printf("FAIL number general(%.17g, %d): '%s' vs '%s'\n", v, p, num::general_fallback(v, p).c_str(), std::string(tc, r.ptr).c_str()); ++fails; }
			const double whole = std::floor(std::fmod(v, 1e15));
			const auto r0 = std::to_chars(tc, tc + sizeof tc, whole, std::chars_format::fixed, 0);
			if (num::fixed0_fallback(whole) != std::string(tc, r0.ptr)) { if (fails < 40) std::printf("FAIL number fixed0(%.17g)\n", whole); ++fails; }
#endif
		}
		std::printf("numbers: %d number texts checked (%s)\n", checked, NODELANG_NUMBERS_FROM_CHARS ? "library uses from_chars" : "library uses the fallback");
	}

	// Opcode-level fuzz: compiled programs with mutated ops, constants, counts and stack sizes (what a corrupt or hand-made
	// asset deserializes to) must evaluate to a status without crashing or reading outside their arrays.
	{
		std::mt19937 rng(4242);
		int runs = 0, n_bad = 0, n_ok = 0;
		for (const kase& k : ok_cases)
		{
			const test_env& te = envs[k.env_file];
			nx::program base; bool compiled = false;
			make_golden(k, te, compiled, &base);
			if (!compiled) continue;
			std::vector<nx::value> slots; make_slots(k.slot_lines.empty() ? std::string() : k.slot_lines[0], te.env, slots);
			for (int it = 0; it < 300; ++it)
			{
				nx::program p = base;
				for (int e = 0, n = 1 + static_cast<int>(rng() % 3); e < n; ++e)
				{
					switch (rng() % 9)
					{
					case 0: if (!p.ops.empty()) p.ops[rng() % p.ops.size()].code = static_cast<uint8_t>(rng() % 24); break;
					case 1: if (!p.ops.empty()) p.ops[rng() % p.ops.size()].a = static_cast<uint16_t>(rng() % 4 == 0 ? rng() : rng() % 8); break;
					case 2: if (!p.ops.empty()) p.ops[rng() % p.ops.size()].b = rng() % 4 == 0 ? static_cast<uint32_t>(rng()) : static_cast<uint32_t>(rng() % (p.ops.size() + p.constants.size() + 3)); break;
					case 3: if (!p.ops.empty()) p.ops.resize(rng() % p.ops.size()); break;
					case 4: if (!p.ops.empty()) { const nx::op copy = p.ops[rng() % p.ops.size()]; p.ops.insert(p.ops.begin() + static_cast<std::ptrdiff_t>(rng() % p.ops.size()), copy); } break;
					case 5: if (!p.constants.empty()) { nx::value& c = p.constants[rng() % p.constants.size()]; c.kind = static_cast<nx::type_kind>(rng() % 9); c.id = static_cast<uint32_t>(rng() % 5); } break;
					case 6: if (!p.constants.empty()) p.constants.resize(rng() % p.constants.size()); break;
					case 7: p.max_stack = static_cast<uint16_t>(rng() % 6); break;
					default: p.version = static_cast<uint16_t>(rng() % 3); break;
					}
				}
				p.spans.resize(p.ops.size());
				// the host allocates what the program asks for (callers size the stack from max_stack)
				std::vector<nx::value> stack(p.max_stack);
				nx::eval_context ctx; ctx.slots = slots.data(); ctx.slot_count = slots.size(); ctx.call = call_fake; ctx.user = const_cast<std::vector<fake>*>(&te.fakes);
				ctx.stack = stack.data(); ctx.stack_capacity = stack.size();
				nx::value out; nx::span es;
				const nx::eval_status st = nx::evaluate(nx::make_view(p), ctx, out, es);
				if (st == nx::eval_status::ok) ++n_ok; else ++n_bad;
				++runs;
			}
		}
		if (runs < 1000) { std::printf("FAIL opcode fuzz ran %d programs\n", runs); ++fails; }
		std::printf("opcode fuzz: %d mutated programs, %d ok, %d with an error status\n", runs, n_ok, n_bad);
	}
	std::printf("%d NLX corpus cases, %s\n", count, fails ? "FAILED" : "ALL OK");
	return fails;
}


// ---- graph analysis (nodelang::analyze) -----------------------------------------------------------------------------
static bool has_ref(const nodelang::Analysis& a, nodelang::RefKind kind, const std::string& source, const std::string& target, const std::string& key = "*")
{
	for (const auto& r : a.refs)
		if (r.kind == kind && r.source == source && r.target == target && (key == "*" || r.key == key)) return true;
	return false;
}

static void test_analysis(const fs::path& corpus)
{
	using K = nodelang::RefKind;
	{
		const std::string text = read(corpus / "blocks.ng");
		const nodelang::Document doc = nodelang::parse(text);
		const nodelang::Analysis a = nodelang::analyze(doc, text);
		// The block's own scope: inside Main, `Idle` is the state; `Idle = state(Idle)` names the outer clip (no self).
		CHECK(has_ref(a, K::Wire, "graph/Idle", "graph/Main/Idle", ""));
		CHECK(has_ref(a, K::Edge, "graph/Main/Idle", "graph/Main/Move"));
		CHECK(has_ref(a, K::Edge, "graph/Main/*", "graph/Main/Idle"));
		// A block's own args see its children first: `state_machine(entry: Idle)` is the state.
		CHECK(!has_ref(a, K::Wire, "graph/Idle", "graph/Main", "entry"));
		// Anonymous sections export their names: the quoted 0.3 `when: "Speed > 10"` reads the input.
		CHECK(has_ref(a, K::Read, "inputs/Speed", "graph/Main"));
		bool ids_unique = true;
		for (size_t i = 0; i < a.nodes.size(); ++i) for (size_t j = i + 1; j < a.nodes.size(); ++j) ids_unique = ids_unique && a.nodes[i].id != a.nodes[j].id;
		CHECK(ids_unique);
	}
	{
		const std::string text = read(corpus / "decls.ng");
		const nodelang::Document doc = nodelang::parse(text);
		const nodelang::Analysis a = nodelang::analyze(doc, text);
		CHECK(has_ref(a, K::Wire, "input:Surface", "pts"));
		CHECK(has_ref(a, K::Wire, "pts", "keep"));
		CHECK(has_ref(a, K::Wire, "keep", "output:Points"));
	}
	{
		// NLX syntax: `is-falling` in an expression is subtraction of two names (GRAMMAR.md, identifiers row).
		const std::string text = "#! nodelang 0.5 t\nis = A()\nfalling = B()\nc = C(when: is-falling > 0)\nd = D(e: is-falling)\n";
		const nodelang::Document doc = nodelang::parse(text);
		const nodelang::Analysis a = nodelang::analyze(doc, text);
		CHECK(has_ref(a, K::Read, "is", "c"));
		CHECK(has_ref(a, K::Read, "falling", "c"));
		// A read's span is the name as written, in bytes.
		bool span_ok = false;
		for (const auto& r : a.refs)
			if (r.kind == K::Read && r.source == "falling" && r.target == "c")
				span_ok = r.span.line == 4 && text.substr(r.span.start, r.span.end - r.span.start) == "falling";
		CHECK(span_ok);
	}
	{
		// Shadowing: the inner block's name wins inside it; outside, the outer one.
		const std::string text = "#! nodelang 0.5 t\nx = A()\nb = Box() {\n  x = B()\n  y = C(x)\n}\nz = D(x)\n";
		const nodelang::Document doc = nodelang::parse(text);
		const nodelang::Analysis a = nodelang::analyze(doc, text);
		CHECK(has_ref(a, K::Wire, "b/x", "b/y"));
		CHECK(has_ref(a, K::Wire, "x", "z"));
		CHECK(!has_ref(a, K::Wire, "x", "b/y"));
	}
	{
		// Unresolved edge ends and `input.X` with no such input are reported, never guessed.
		const std::string text = "#! nodelang 0.5 t\nm = SM() {\n  a = S()\n  a -> nowhere\n}\nq = Q(input.Missing)\n";
		const nodelang::Document doc = nodelang::parse(text);
		const nodelang::Analysis a = nodelang::analyze(doc, text);
		bool edge_end = false, input = false;
		for (const auto& u : a.unresolved) { edge_end = edge_end || u.name == "nowhere"; input = input || u.name == "input.Missing"; }
		CHECK(edge_end && input);
	}
	{
		// A broken buffer still analyses what parsed; the JSON carries the schema tag and the dump with messages.
		const std::string text = "#! nodelang 0.5 t\na = A()\nb = B(a\nc = C(a)\n";
		const nodelang::Document doc = nodelang::parse(text);
		const nodelang::Analysis a = nodelang::analyze(doc, text);
		CHECK(doc.has_errors());
		const std::string json = nodelang::analysis_json(doc, a);
		CHECK(json.rfind("{\"schema\":\"nodelang.graph/1\",\"dump\":{", 0) == 0);
		CHECK(json.find("\"message\":") != std::string::npos);
	}
	// Every corpus file analyses; every reference points at a known node.
	for (const auto& e : fs::directory_iterator(corpus))
	{
		if (e.path().extension() != ".ng") continue;
		const std::string text = read(e.path());
		const nodelang::Document doc = nodelang::parse(text);
		const nodelang::Analysis a = nodelang::analyze(doc, text);
		for (const auto& r : a.refs)
		{
			bool source = false, target = false;
			for (const auto& n : a.nodes) { source = source || n.id == r.source; target = target || n.id == r.target; }
			if (!source || !target) { std::printf("FAIL analysis ref to unknown node in %s: %s -> %s\n", e.path().filename().string().c_str(), r.source.c_str(), r.target.c_str()); ++g_fail; }
		}
	}
}

int main(int argc, char** argv)
{
	const fs::path corpus = argc > 1 ? fs::path(argv[1]) : fs::path("spec/corpus");
	const bool update = argc > 2 && std::string(argv[2]) == "--update";
	int files = 0;
	std::vector<std::string> inputs;
	for (const auto& e : fs::directory_iterator(corpus))
	{
		if (e.path().extension() != ".ng") continue;
		++files;
		const std::string text = read(e.path());
		inputs.push_back(text);
		const nodelang::Document doc = nodelang::parse(text);
		const std::string json = nodelang::to_json(doc, true);
		fs::path golden = e.path(); golden.replace_extension(".json");
		const std::string stem = e.path().stem().string();
		// outcome rule shared with the engine wrappers' corpus tests: `err_*` and `*_future` must fail, everything else must parse clean
		const bool expect_errors = stem.rfind("err_", 0) == 0 || (stem.size() > 7 && stem.compare(stem.size() - 7, 7, "_future") == 0);
		CHECK(doc.has_errors() == expect_errors);
		if (update || !fs::exists(golden)) { std::ofstream(golden, std::ios::binary) << json << "\n"; std::printf("wrote %s\n", golden.filename().string().c_str()); }
		else if (read(golden) != json + "\n") { std::printf("FAIL golden mismatch: %s\n", e.path().filename().string().c_str()); ++g_fail; }
		CHECK(spans_ok(doc, text.size()));
	}
	CHECK(files > 0);
	test_analysis(corpus);

	using namespace nodelang::write;
	CHECK(trim_float_zeros("(X=2000.000000,Y=0.500000,Z=-1.250)") == "(X=2000,Y=0.5,Z=-1.25)");
	CHECK(trim_float_zeros("\"keep 1.000\" 3.10") == "\"keep 1.000\" 3.1");
	CHECK(trim_float_zeros("Mesh_01.000x") == "Mesh_01.000x");
	// An escaped quote inside a string must not end the protection
	CHECK(trim_float_zeros("(A=\"x\\\" 1.50\",B=2.50)") == "(A=\"x\\\" 1.50\",B=2.5)");
	CHECK(trim_float_zeros("(A=\"a\\\\\",B=1.10)") == "(A=\"a\\\\\",B=1.1)");
	// Numbers are what the lexer reads as one
	CHECK(is_number("-1.5") && is_number(".5") && is_number("5.") && is_number("2e3") && is_number("1E-7"));
	CHECK(!is_number("+5") && !is_number("-") && !is_number(".") && !is_number("") && !is_number("1.2.3") && !is_number("1e"));
	CHECK(sanitize_ident("Points In") == "PointsIn");
	CHECK(sanitize_ident("2nd") == "_2nd");
	CHECK(is_ident("abc_1") && !is_ident("output") && !is_ident("1a") && !is_ident("_"));
	CHECK(quote("a\"b\\c\n") == "\"a\\\"b\\\\c\\n\"");
	// \r is a CR in NodeLang strings (as in NLX) and the writer escapes it, so it round-trips
	CHECK(quote("a\rb") == "\"a\\rb\"");
	{
		const auto d = nodelang::parse("x = T(k: " + quote("a\rb\tc") + ")\n");
		CHECK(!d.has_errors() && d.statements.size() == 1 && d.statements[0].args[0].value.text == "a\rb\tc");
	}
	{
		const auto d = nodelang::parse("x = T(a.Out, k: \"v\")\n");
		CHECK(d.statements.size() == 1 && d.statements[0].args[0].value.ref_node == "a" && d.statements[0].args[0].value.ref_pin == "Out");
		CHECK(d.statements[0].args[1].value.kind == nodelang::ValueKind::String && d.statements[0].args[1].value.text == "v");
	}

	// strict dedent (L1/L2) and body_line (L3)
	{
		const auto ok = nodelang::parse("x = node() \"\"\"\n    a\n      b\n\n    \"\"\"\n");
		CHECK(!ok.has_errors() && ok.statements.size() == 1 && *ok.statements[0].body == "a\n  b\n\n");
		CHECK(ok.statements[0].body_span.line == 2);
		const auto less = nodelang::parse("x = node() \"\"\"\n    a\n  b\n    \"\"\"\n");
		CHECK(less.diags.size() == 1 && less.diags[0].error && less.diags[0].span.line == 3);
		const auto mixed = nodelang::parse("x = node() \"\"\"\n    a\n\t   b\n    \"\"\"\n");
		CHECK(mixed.diags.size() == 1 && mixed.diags[0].span.line == 3);
		const auto tabs = nodelang::parse("x = node() \"\"\"\n\ta\n\t\"\"\"\n");
		CHECK(!tabs.has_errors() && *tabs.statements[0].body == "a\n");
	}

	// version header: first line only
	{
		const auto h = nodelang::parse("#! nodelang 0.4 directorlab.config\nx = node()\n");
		CHECK(h.header.present && h.header.major == 0 && h.header.minor == 4 && h.header.dialect == "directorlab.config" && h.header.line == 1);
		CHECK(!h.has_errors() && h.statements.size() == 1);
		const auto bare = nodelang::parse("#! nodelang 0.3\r\nx = node()\r\n");
		CHECK(bare.header.present && bare.header.dialect.empty() && !bare.has_errors());
		const auto none = nodelang::parse("x = node()\n");
		CHECK(!none.header.present && none.header.line == 0);
		const auto later = nodelang::parse("x = node()\n#! nodelang 9.9\n");
		CHECK(!later.header.present && !later.has_errors() && later.statements.size() == 1);
		const auto future = nodelang::parse("#! nodelang 0.6 d\nx = node()\ny = node()\n");
		CHECK(future.diags.size() == 1 && future.statements.empty() && future.header.major == 0 && future.header.minor == 6);
		const auto major = nodelang::parse("#! nodelang 1.0\nx = node()\n");
		CHECK(major.diags.size() == 1 && major.statements.empty());
		for (const char* bad : { "#! nodelang\n", "#! nodelang x.y\n", "#! nodelang 0.4 a..b\n", "#! nodelang 0.4 d extra\n", "#! other 0.4\n", "#!nodelang0.4\n" })
		{
			const auto m = nodelang::parse(std::string(bad) + "x = node()\n");
			CHECK(m.diags.size() == 1 && m.statements.empty());
		}
	}

	// Regressions once found in a review
	{
		// A UTF-8 lead byte whose code point the end of the input cuts off: the diagnostic stays inside the input (fuzz_document)
		{
			const std::string cut = "a = Box()\n\xF0\x9F";
			const nodelang::Document d = nodelang::parse(cut);
			CHECK(!d.diags.empty() && d.diags.back().span.end == cut.size() && d.diags.back().code == nodelang::DiagCode::unexpected_char);
		}
		// Numbers outside GRAMMAR.md NUMBER are reported; valid forms are not
		for (const char* bad : { "x = T(a: 1.2.3)\n", "x = T(a: 1e)\n", "x = T(a: 1e5e5)\n", "x = T(a: -.)\n" })
			CHECK(nodelang::parse(bad).has_errors());
		for (const char* ok : { "x = T(a: 1.5, b: -2, c: .5, d: 1e-3, e: 2., f: -0.25E+2)\n" })
			CHECK(!nodelang::parse(ok).has_errors());
		// NUL is not punctuation; `\` + line break does not continue a string
		CHECK(nodelang::parse(std::string("x = T()\n", 8) + std::string(1, '\0') + "\n").has_errors());
		const auto cont = nodelang::parse("x = T(a: \"one\\\ntwo\")\n");
		CHECK(cont.has_errors());
		// The body's removed indentation is reported
		const auto ind = nodelang::parse("x = node() \"\"\"\n      a\n    \"\"\"\n");
		CHECK(!ind.has_errors() && ind.statements[0].body_indent == 4 && *ind.statements[0].body == "  a\n");
		// The indent before a closing bracket is the author's; `{` and an edge's argument list take one space.
		CHECK(nodelang::format_document("g{\n  M = sm(entry: A){\n    A->B(when: x,blend: 0.1)\n  }\n  N = s()\n}\n")
			== "g {\n  M = sm(entry: A) {\n    A -> B (when: x, blend: 0.1)\n  }\n  N = s()\n}\n");
		CHECK(nodelang::format_document("  A -> B (when: f(x) > 1) @pos(1, 2)\n") == "  A -> B (when: f(x) > 1) @pos(1, 2)\n");
		CHECK(nodelang::format_document("x = T(a: [(0, 1), (1, 0)], when: (a or b) and not (c))\n") == "x = T(a: [(0, 1), (1, 0)], when: (a or b) and not (c))\n");
		// An escaped quote does not end the string for the formatter
		CHECK(nodelang::format_document("x = N(a: \"p\\\"q  r, s\")\n") == "x = N(a: \"p\\\"q  r, s\")\n");
		// CRLF stays CRLF, body bytes (trailing spaces) stay
		CHECK(nodelang::format_document("x=N()\r\ny = N() \"\"\"\r\n  hard  \r\n  \"\"\"\r\n") == "x = N()\r\ny = N() \"\"\"\r\n  hard  \r\n  \"\"\"\r\n");
		// Long operator chains are limited before any recursive pass
		nodelang::nlx::environment env;
		env.names.push_back({ "a", { nodelang::nlx::type_kind::bool_ }, 0 });
		std::string chain = "a";
		for (int i = 0; i < 2000; ++i) chain += " and a";
		nodelang::nlx::ast tree; std::vector<nodelang::nlx::diagnostic> nd;
		CHECK(!nodelang::nlx::parse_and_check(chain, env, tree, nd) && !nd.empty() && nd[0].code == nodelang::nlx::code::too_deep);
		std::string shortchain = "a";
		for (int i = 0; i < 100; ++i) shortchain += " and a";
		nodelang::nlx::ast tree2; std::vector<nodelang::nlx::diagnostic> nd2;
		CHECK(nodelang::nlx::parse_and_check(shortchain, env, tree2, nd2));
	}

	// Locale, diagnostic codes, BOM, fast-math
	{
		namespace nx = nodelang::nlx;
		nx::environment env;
		env.names.push_back({ "Speed", { nx::type_kind::number }, 0 });
		env.names.push_back({ "Zero", { nx::type_kind::number }, 1 });
		auto run = [&](const char* expr, double speed, double zero, nx::eval_status& status, double& result) {
			nx::ast a; std::vector<nx::diagnostic> d; nx::program p;
			if (!nx::parse_and_check(expr, env, a, d) || !nx::compile(a, env, p, d)) return false;
			nx::value slots[2]; slots[0].kind = slots[1].kind = nx::type_kind::number; slots[0].n = speed; slots[1].n = zero;
			std::vector<nx::value> stack(p.max_stack);
			nx::eval_context ctx; ctx.slots = slots; ctx.slot_count = 2; ctx.stack = stack.data(); ctx.stack_capacity = stack.size();
			nx::value out; nx::span es;
			status = nx::evaluate(p, ctx, out, es); result = out.n;
			return true;
		};

		// Everything that reads or prints a number, as one string; it must not change with LC_NUMERIC.
		auto numbers = [&]() {
			std::string out;
			const auto d = nodelang::parse("x = T(a: 0.5, b: 1e-3, c: -2.25, d: .125) @pos(0.5, -1e-3)\n");
			out += nodelang::to_json(d, true) + "\n";
			for (const auto& arg : d.statements.empty() ? std::vector<nodelang::Arg>() : d.statements[0].args) out += std::to_string(arg.value.number == 0.5) + std::to_string(static_cast<long long>(arg.value.number * 1000)) + ",";
			if (!d.statements.empty() && d.statements[0].pos) out += d.statements[0].pos->first == 0.5 && d.statements[0].pos->second == -1e-3 ? "pos ok\n" : "pos bad\n";
			out += nodelang::format_document("x=T(a:0.5,b:1e-3)  @pos(0.5, 2.75)\n");
			for (const char* expr : { "Speed > 0.5 and Speed < 1e-3 + 2.75", "Speed * 0.1 == 0.30000000000000004", "Speed in 0.5..1.5e2", "Speed % 0.25 == 1/3" })
			{
				out += nx::format_expression(expr, env) + "\n";
				nx::ast a; std::vector<nx::diagnostic> dg; nx::program p;
				if (nx::parse_and_check(expr, env, a, dg) && nx::compile(a, env, p, dg)) out += nx::dump_ast(a, env) + "\n" + nx::dump_json(p) + "\n";
				else out += "did not compile\n";
			}
			nx::eval_status status = nx::eval_status::bad_program; double result = 0;
			if (run("Speed + 0.25 * 2", 0.5, 0, status, result)) out += std::string(nx::eval_status_name(status)) + (result == 1.0 ? " 1.0\n" : " wrong\n");
			return out;
		};
		const std::string in_c = numbers();
		CHECK(in_c.find("0.5") != std::string::npos && in_c.find("0,5") == std::string::npos && in_c.find("pos ok") != std::string::npos);
		CHECK(in_c.find("ok 1.0") != std::string::npos);
		const char* saved = std::setlocale(LC_NUMERIC, nullptr);
		const std::string restore = saved ? saved : "C";
		const char* comma = nullptr;
		for (const char* name : { "de-DE", "ru-RU", "de_DE.UTF-8", "ru_RU.UTF-8", "de_DE", "ru_RU", "German_Germany.1252", "Russian_Russia.1251" })
			if (std::setlocale(LC_NUMERIC, name) && std::localeconv()->decimal_point[0] == ',') { comma = name; break; }
		if (comma)
		{
			CHECK(std::strtod("0.5", nullptr) != 0.5);   // the hazard is real in this locale: the C library reads "0.5" as 0
			const std::string in_comma = numbers();
			CHECK(in_comma == in_c);
			if (in_comma != in_c) std::printf("  LC_NUMERIC=%s changed number text:\n--- C\n%s--- %s\n%s", comma, in_c.c_str(), comma, in_comma.c_str());
		}
		else std::printf("note: no comma-decimal locale installed; the locale check ran in \"C\" only\n");
		std::setlocale(LC_NUMERIC, restore.c_str());
		CHECK(std::strtod("0.5", nullptr) == 0.5);

		// The check --json code comes from where the diagnostic is raised (table: input -> code)
		{
			using nodelang::DiagCode;
			struct row { const char* src; DiagCode code; };
			const row rows[] = {
				{ "#! nodelang 9.9\nx = T()\n", DiagCode::header },        // "unsupported NodeLang version": no "header" in the text
				{ "#! nodelang 0.6 d\n", DiagCode::header },
				{ "#! nodelang\n", DiagCode::header },
				{ "#! nodelang 0.4 d extra\n", DiagCode::header },
				{ "x = T(a: \"open\n", DiagCode::unterminated },
				{ "x = T() \"\"\"\n  body\n", DiagCode::unterminated },
				{ "bad = Type(;)\n", DiagCode::unexpected_char },
				{ "x = T() ?\n", DiagCode::unexpected_char },
				{ "}\n", DiagCode::grammar },                                // "unexpected '}'" is grammar, not a lexical character
				{ "x = T()\nx = T()\n", DiagCode::grammar },
				{ "x = T(a: 1.2.3)\n", DiagCode::grammar },
				{ "x = (\n", DiagCode::grammar },
				{ "x = T(a: )\n", DiagCode::grammar },                       // 0.5: `T(a b)` is an Expr value now
				{ "param P: \"Float\"\nparam P: \"Float\"\n", DiagCode::grammar },
				{ "x = T() \"\"\" text\n\"\"\"\n", DiagCode::grammar },
			};
			for (const row& r : rows)
			{
				const auto d = nodelang::parse(r.src);
				const bool ok = !d.diags.empty() && d.diags[0].code == r.code;
				CHECK(ok);
				if (!ok) std::printf("  code row: %s -> %s\n", r.src, d.diags.empty() ? "no diagnostic" : nodelang::diag_code_id(d.diags[0].code));
			}
			CHECK(std::string(nodelang::diag_code_id(DiagCode::header)) == "NL0001" && std::string(nodelang::diag_code_id(DiagCode::unterminated)) == "NL0002");
			CHECK(std::string(nodelang::diag_code_id(DiagCode::unexpected_char)) == "NL0003" && std::string(nodelang::diag_code_id(DiagCode::grammar)) == "NL0004");
		}

		// A UTF-8 BOM before the header is not text; offsets count it, line 1 columns do not
		{
			const std::string bom = "\xEF\xBB\xBF";
			const auto h = nodelang::parse(bom + "#! nodelang 0.4 d\nx = T()\n");
			CHECK(h.diags.empty() && h.header.present && h.header.dialect == "d" && h.statements.size() == 1);
			CHECK(h.statements.size() == 1 && h.statements[0].span.line == 2 && h.statements[0].span.column == 1 && h.statements[0].span.start == 21);
			const auto plain = nodelang::parse(bom + "x = T() ?\n");
			CHECK(plain.diags.size() == 1 && plain.diags[0].span.line == 1 && plain.diags[0].span.column == 9 && plain.diags[0].span.start == 11);
			CHECK(plain.statements.size() == 1 && plain.statements[0].span.column == 1 && plain.statements[0].span.start == 3);
			const auto future = nodelang::parse(bom + "#! nodelang 9.9\n");
			CHECK(future.diags.size() == 1 && future.diags[0].code == nodelang::DiagCode::header && future.diags[0].span.column == 1 && future.diags[0].span.start == 3);
			CHECK(nodelang::parse(bom).diags.empty());
			CHECK(nodelang::format_document(bom + "#! nodelang 0.4 d\nx=T()\n") == bom + "#! nodelang 0.4 d\nx = T()\n");
			CHECK(nodelang::to_json(nodelang::parse(bom + "#! nodelang 0.4 d\nx = T()\n")) == nodelang::to_json(nodelang::parse("#! nodelang 0.4 d\nx = T()\n")));
		}

		// Zero divisors and non-finite results are found from the bits (same answers in /fp:fast and -ffast-math builds)
		{
			nx::eval_status status = nx::eval_status::ok; double result = 0;
			CHECK(run("Speed / Zero", 1, 0, status, result) && status == nx::eval_status::div_zero);
			CHECK(run("Speed / Zero", 1, -0.0, status, result) && status == nx::eval_status::div_zero);
			CHECK(run("Speed % Zero", 1, -0.0, status, result) && status == nx::eval_status::div_zero);
			CHECK(run("Speed * 1e308", 1e308, 0, status, result) && status == nx::eval_status::not_finite);
			CHECK(run("Speed / Zero", 1, 1e-320, status, result) && status == nx::eval_status::not_finite);   // denormal divisor: not zero
			CHECK(run("Speed / Zero", 3, 2, status, result) && status == nx::eval_status::ok && result == 1.5);
			nx::ast a; std::vector<nx::diagnostic> d;
			CHECK(!nx::parse_and_check("Speed / (1 - 1)", env, a, d) && !d.empty() && d[0].code == nx::code::constant_zero_divisor);
			d.clear();
			CHECK(!nx::parse_and_check("Speed / -0", env, a, d) && !d.empty() && d[0].code == nx::code::constant_zero_divisor);
			d.clear();
			CHECK(!nx::parse_and_check("1e999 > Speed", env, a, d) && !d.empty() && d[0].code == nx::code::number_not_finite);
			d.clear();
			CHECK(nx::parse_and_check("1e-999 < Speed", env, a, d) && d.empty());   // underflow reads as 0, as strtod gives it
		}
	}

	// smoke fuzz: byte flips / truncations / insertions of grammar characters
	std::mt19937 rng(1234);
	const char alphabet[] = "()=,:@#\"\\\n\r ._-0aZ>\xD0\xB4";
	int fuzz = 0;
	for (int it = 0; it < 20000; ++it)
	{
		std::string s = inputs[rng() % inputs.size()];
		const int edits = 1 + rng() % 4;
		for (int k = 0; k < edits && !s.empty(); ++k)
		{
			const size_t pos = rng() % s.size();
			switch (rng() % 3)
			{
			case 0: s[pos] = alphabet[rng() % (sizeof alphabet - 1)]; break;
			case 1: s.erase(pos, 1 + rng() % 8); break;
			default: s.insert(pos, 1, alphabet[rng() % (sizeof alphabet - 1)]);
			}
		}
		const nodelang::Document d = nodelang::parse(s);
		if (!spans_ok(d, s.size())) { ++g_fail; std::printf("FAIL fuzz span out of range (iteration %d)\n", it); break; }
		++fuzz;
	}
	std::printf("%d corpus files, %d fuzz inputs, %s\n", files, fuzz, g_fail ? "FAILED" : "ALL OK");
	g_fail += run_nlx(corpus.parent_path() / "nlx", update);
	return g_fail ? 1 : 0;
}
