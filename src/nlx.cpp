// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// NLX compiler: lexer, parser, type checker, emitter, formatter, dumps. Included only by nodelang.cpp; it must not be
// listed as a separate source file. The runtime half (environment identity, VM) is nlx_runtime.cpp.
#include "nodelang/nlx.hpp"
#include "nlx_common.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_set>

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
	// ---- diagnostics ---------------------------------------------------------------------------------------------

	struct code_template { uint16_t code; const char* text; };
	const code_template k_templates[] = {
		{ code::unexpected_char, "unexpected character '%1'%2" },
		{ code::unterminated_string, "unterminated string" },
		{ code::invalid_escape, "invalid escape '\\%1' (allowed: \\\\ \\' \\n \\r \\t)" },
		{ code::word_operator, "'%1' is not an NLX operator; write '%2'" },
		{ code::syntax, "unexpected %1; expected %2" },
		{ code::invalid_number, "invalid number '%1'" },
		{ code::dollar_disabled, "'$' names are not enabled in this environment" },
		{ code::unknown_name, "unknown name '%1'%2" },
		{ code::unknown_function, "unknown function '%1'%2" },
		{ code::no_overload, "no overload of '%1' accepts (%2)" },
		{ code::literal_required, "parameter %1 of '%2' requires a string literal, not a dynamic expression" },
		{ code::literal_no_match, "no overload of '%1' accepts the literal %2" },
		{ code::ambiguous_overload, "call to '%1' is ambiguous between function ids %2" },
		{ code::unknown_enum_value, "unknown value '%1' for enum '%2'%3" },
		{ code::binary_type_mismatch, "cannot apply '%1' to %2 and %3" },
		{ code::not_bool, "expected bool but found %1" },
		{ code::optional_misuse, "'%1' may be none; only '== none' and '!= none' accept an optional value" },
		{ code::constant_zero_divisor, "'%1' by a constant zero" },
		{ code::alias_disabled, "'%1' is a migration alias that is not enabled here; write '%2'" },
		{ code::bad_in_operand, "'in' expects a list or a range of constants" },
		{ code::number_not_finite, "number '%1' is not finite" },
		{ code::empty_expression, "empty expression" },
		{ code::too_deep, "expression is nested too deeply" },
		{ code::list_misplaced, "a list is allowed only after 'in' or as the whole expression" },
		{ code::list_result, "a list result cannot be compiled to a single value" },
		{ code::not_constant, "list and range members must be constants" },
		{ code::unary_type_mismatch, "cannot apply '%1' to %2" },
		{ code::none_not_optional, "'none' can only be compared with a value declared optional" },
	};

	std::string fmt(const char* tpl, const std::string& a = std::string(), const std::string& b = std::string(), const std::string& c = std::string())
	{
		std::string out;
		for (const char* p = tpl; *p; ++p)
		{
			if (*p == '%' && p[1] >= '1' && p[1] <= '3') { out += p[1] == '1' ? a : p[1] == '2' ? b : c; ++p; }
			else out += *p;
		}
		return out;
	}

	void report(std::vector<diagnostic>& diags, uint16_t c, span where, const std::string& a = std::string(), const std::string& b = std::string(), const std::string& cc = std::string())
	{
		const char* tpl = diagnostic_template(c);
		diags.push_back({ c, where, fmt(tpl ? tpl : "", a, b, cc) });
	}

	/** ASCII case-insensitive equality (identifiers are ASCII; other bytes compare exactly). */
	bool equals_folded(const std::string& a, const std::string& b)
	{
		if (a.size() != b.size()) return false;
		for (size_t i = 0; i < a.size(); ++i)
		{
			char x = a[i], y = b[i];
			if (x >= 'A' && x <= 'Z') x = static_cast<char>(x - 'A' + 'a');
			if (y >= 'A' && y <= 'Z') y = static_cast<char>(y - 'A' + 'a');
			if (x != y) return false;
		}
		return true;
	}

	/** Index of the declaration spelled `id` (an exact spelling first, then a case-folded one when the environment
	 *  asks for it), or -1. `spelling(k)` is the k-th declared spelling. */
	template <typename F>
	int find_spelling(const environment& env, size_t count, const std::string& id, F spelling)
	{
		for (size_t k = 0; k < count; ++k) if (spelling(k) == id) return static_cast<int>(k);
		if (env.case_insensitive_names)
			for (size_t k = 0; k < count; ++k) if (equals_folded(spelling(k), id)) return static_cast<int>(k);
		return -1;
	}

	bool is_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
	bool is_digit(char c) { return c >= '0' && c <= '9'; }
	bool id_start(char c) { return is_alpha(c) || c == '_'; }
	bool id_char(char c) { return id_start(c) || is_digit(c); }

	size_t edit_distance(const std::string& a, const std::string& b)
	{
		std::vector<size_t> prev(b.size() + 1), cur(b.size() + 1);
		for (size_t j = 0; j <= b.size(); ++j) prev[j] = j;
		for (size_t i = 1; i <= a.size(); ++i)
		{
			cur[0] = i;
			for (size_t j = 1; j <= b.size(); ++j)
			{
				const size_t sub = prev[j - 1] + (a[i - 1] == b[j - 1] ? 0 : 1);
				cur[j] = std::min(std::min(prev[j] + 1, cur[j - 1] + 1), sub);
			}
			prev.swap(cur);
		}
		return prev[b.size()];
	}

	// " (did you mean 'x'?)" for the nearest candidate within distance 2, else empty. First declared wins a tie.
	std::string did_you_mean(const std::string& word, const std::vector<std::string>& candidates)
	{
		// Bounded work for untrusted text. The length difference is a lower bound of the distance, so candidates
		// more than 2 longer or shorter can never be suggested; a word longer than any sensible name gets no suggestion.
		if (word.size() > 64) return std::string();
		size_t best = 3; const std::string* pick = nullptr;
		for (const std::string& c : candidates)
		{
			if (c.size() > word.size() + 2 || word.size() > c.size() + 2) continue;
			const size_t d = edit_distance(word, c);
			if (d < best) { best = d; pick = &c; }
		}
		return pick ? " (did you mean '" + *pick + "'?)" : std::string();
	}

	using detail::kind_name;
	using detail::quote_str;
	using detail::canon_type;

	// The shortest "%.*g" spelling that reads back exactly, in the "C" locale whatever LC_NUMERIC says.
	std::string number_text(double v)
	{
		if (v == std::floor(v) && std::fabs(v) < 1e15) { std::string s = num::fixed0(v); if (s == "-0") return "0"; return s; }
		std::string s;
		for (int p = 1; p <= 17; ++p)
		{
			s = num::general(v, p);
			double back = 0;
			if (num::parse(s, back) && back == v) break;
		}
		return s;
	}

	// ---- lexer ---------------------------------------------------------------------------------------------------

	enum class tok : uint8_t { end, number, string, ident, punct };
	struct token { tok kind = tok::end; std::string text; uint32_t start = 0, end = 0; double number = 0; };

	bool lex(std::string_view src, const environment& env, std::vector<token>& out, std::vector<diagnostic>& diags)
	{
		size_t i = 0;
		const size_t n = src.size();
		auto fail = [&](uint16_t c, size_t s, size_t len, const std::string& a = std::string(), const std::string& b = std::string()) {
			report(diags, c, { static_cast<uint32_t>(s), static_cast<uint32_t>(len) }, a, b);
			return false;
		};
		while (i < n)
		{
			const char c = src[i];
			if (c == ' ' || c == '\t' || c == '\n' || c == '\r') { ++i; continue; }
			token t; t.start = static_cast<uint32_t>(i);
			if (is_digit(c))
			{
				size_t j = i;
				while (j < n && is_digit(src[j])) ++j;
				if (j + 1 < n && src[j] == '.' && is_digit(src[j + 1])) { ++j; while (j < n && is_digit(src[j])) ++j; }
				if (j < n && (src[j] == 'e' || src[j] == 'E'))
				{
					size_t k = j + 1;
					if (k < n && (src[k] == '+' || src[k] == '-')) ++k;
					if (k < n && is_digit(src[k])) { while (k < n && is_digit(src[k])) ++k; j = k; }
				}
				if (j < n && id_char(src[j])) { size_t k = j; while (k < n && id_char(src[k])) ++k; return fail(code::invalid_number, i, k - i, std::string(src.substr(i, k - i))); }
				t.kind = tok::number; t.text = std::string(src.substr(i, j - i));
				// The lexer only passes number grammar, so a failure here is a number-library bug, not a silent 0
				if (!num::parse(t.text, t.number)) return fail(code::invalid_number, i, j - i, t.text);
				if (!num::is_finite(t.number)) return fail(code::number_not_finite, i, j - i, t.text);
				i = j;
			}
			else if (id_start(c) || c == '$')
			{
				size_t j = i;
				if (c == '$')
				{
					if (!env.dollar_names) return fail(code::dollar_disabled, i, 1);
					++j;
					if (j >= n || !id_start(src[j])) return fail(code::unexpected_char, i, 1, "$");
				}
				while (j < n && id_char(src[j])) ++j;
				while (j + 1 < n && src[j] == '.' && id_start(src[j + 1])) { ++j; while (j < n && id_char(src[j])) ++j; }
				t.kind = tok::ident; t.text = std::string(src.substr(i, j - i)); i = j;
			}
			else if (c == '\'')
			{
				size_t j = i + 1; std::string s; bool closed = false;
				while (j < n)
				{
					const char d = src[j];
					if (d == '\'') { closed = true; ++j; break; }
					if (d == '\\')
					{
						if (j + 1 >= n) break;
						const char e = src[j + 1];
						switch (e)
						{
						case '\\': s += '\\'; break;
						case '\'': s += '\''; break;
						case 'n': s += '\n'; break;
						case 'r': s += '\r'; break;
						case 't': s += '\t'; break;
						default: return fail(code::invalid_escape, j, 2, std::string(1, e));
						}
						j += 2; continue;
					}
					s += d; ++j;
				}
				if (!closed) return fail(code::unterminated_string, i, n - i);
				t.kind = tok::string; t.text = s; i = j;
			}
			else
			{
				const char d = i + 1 < n ? src[i + 1] : '\0';
				if (c == '&' && d == '&') return fail(code::word_operator, i, 2, "&&", "and");
				if (c == '|' && d == '|') return fail(code::word_operator, i, 2, "||", "or");
				if (c == '!' && d != '=') return fail(code::word_operator, i, 1, "!", "not");
				size_t len = 1;
				if ((c == '=' && d == '=') || (c == '!' && d == '=') || (c == '<' && d == '=') || (c == '>' && d == '=') || (c == '.' && d == '.')) len = 2;
				else if (c == '\0' || !std::strchr("<>+-*/%()[],", c))
				{
					// strchr finds the terminator for c == '\0'; a NUL is an unexpected character, shown as \0
					if (c == '\0') return fail(code::unexpected_char, i, 1, "\\0");
					const unsigned char u = static_cast<unsigned char>(c);
					if (u < 0x80) return fail(code::unexpected_char, i, 1, std::string(1, c));
					// The whole code point (span and text), not its lead byte, as the NodeLang lexer does
					size_t cl = u >= 0xF0 ? 4 : u >= 0xE0 ? 3 : u >= 0xC0 ? 2 : 1;
					cl = std::min(cl, n - i);
					for (size_t k = 1; k < cl; ++k) if ((static_cast<unsigned char>(src[i + k]) & 0xC0) != 0x80) { cl = k; break; }
					return fail(code::unexpected_char, i, cl, std::string(src.substr(i, cl)), " (NLX names and operators are ASCII; other text goes in quotes)");
				}
				t.kind = tok::punct; t.text = std::string(src.substr(i, len)); i += len;
			}
			t.end = static_cast<uint32_t>(i);
			out.push_back(std::move(t));
		}
		token e; e.kind = tok::end; e.start = e.end = static_cast<uint32_t>(n);
		out.push_back(e);
		return true;
	}

	// ---- parser --------------------------------------------------------------------------------------------------

	constexpr int k_max_depth = 128;
	constexpr uint32_t k_max_tree_height = 512;   // operator chains included

	bool is_keyword(const std::string& s) { return s == "and" || s == "or" || s == "not" || s == "in" || s == "true" || s == "false" || s == "none"; }

	struct alias_info { const char* word; node_kind kind; const char* symbol; };
	const alias_info k_aliases[] = {
		{ "lt", node_kind::lt, "<" }, { "le", node_kind::le, "<=" }, { "gt", node_kind::gt, ">" },
		{ "ge", node_kind::ge, ">=" }, { "eq", node_kind::eq, "==" }, { "ne", node_kind::ne, "!=" },
	};

	struct parser
	{
		std::vector<token> toks;
		const environment& env;
		ast& a;
		std::vector<diagnostic>& diags;
		size_t p = 0;
		int depth = 0;
		bool failed = false;

		parser(const environment& e, ast& out, std::vector<diagnostic>& d) : env(e), a(out), diags(d) {}

		const token& cur() const { return toks[p]; }
		bool is_punct(const char* s) const { return cur().kind == tok::punct && cur().text == s; }
		bool is_word(const char* s) const { return cur().kind == tok::ident && cur().text == s; }
		span span_of(const token& t) const { return { t.start, t.end - t.start }; }
		span join(int32_t l, int32_t r) const
		{
			const span& x = a.nodes[static_cast<size_t>(l)].where; const span& y = a.nodes[static_cast<size_t>(r)].where;
			return { x.offset, y.offset + y.length - x.offset };
		}

		int32_t make(node_kind k, span w)
		{
			ast_node nd; nd.kind = k; nd.where = w;
			a.nodes.push_back(std::move(nd));
			return static_cast<int32_t>(a.nodes.size() - 1);
		}
		int32_t error(uint16_t c, span w, const std::string& x = std::string(), const std::string& y = std::string())
		{
			if (!failed) report(diags, c, w, x, y);
			failed = true;
			return -1;
		}
		std::string describe(const token& t) const
		{
			if (t.kind == tok::end) return "end of expression";
			if (t.kind == tok::string) return "string";
			return "'" + t.text + "'";
		}
		int32_t expected(const char* what) { return error(code::syntax, span_of(cur()), describe(cur()), what); }

		bool enter() { if (++depth > k_max_depth) { error(code::too_deep, span_of(cur())); return false; } return true; }

		int32_t parse_root()
		{
			if (cur().kind == tok::end) return error(code::empty_expression, { 0, 0 });
			const int32_t r = parse_or();
			if (r < 0) return -1;
			if (cur().kind != tok::end) return expected("end of expression");
			// Chains such as `a + a + ...` and `x and x and ...` parse iteratively but every later pass (checker, folder,
			// emitter, printer) recurses on the tree height. Kids are always created before their parent, so one forward
			// pass computes every height without recursion.
			std::vector<uint32_t> height(a.nodes.size(), 1);
			for (size_t i = 0; i < a.nodes.size(); ++i)
			{
				for (const int32_t k : a.nodes[i].kids) height[i] = std::max(height[i], height[static_cast<size_t>(k)] + 1);
				if (height[i] > k_max_tree_height) return error(code::too_deep, a.nodes[i].where);
			}
			return r;
		}

		int32_t binary(node_kind k, int32_t l, int32_t r)
		{
			const int32_t n = make(k, join(l, r));
			a.nodes[static_cast<size_t>(n)].kids = { l, r };
			return n;
		}

		int32_t parse_or()
		{
			int32_t l = parse_and();
			while (l >= 0 && is_word("or")) { ++p; const int32_t r = parse_and(); if (r < 0) return -1; l = binary(node_kind::or_, l, r); }
			return l;
		}
		int32_t parse_and()
		{
			int32_t l = parse_not();
			while (l >= 0 && is_word("and")) { ++p; const int32_t r = parse_not(); if (r < 0) return -1; l = binary(node_kind::and_, l, r); }
			return l;
		}
		int32_t parse_not()
		{
			if (is_word("not"))
			{
				const token t = cur(); ++p;
				if (!enter()) return -1;
				const int32_t k = parse_not();
				--depth;
				if (k < 0) return -1;
				const span& ks = a.nodes[static_cast<size_t>(k)].where;
				const int32_t n = make(node_kind::not_, { t.start, ks.offset + ks.length - t.start });
				a.nodes[static_cast<size_t>(n)].kids = { k };
				return n;
			}
			return parse_cmp();
		}
		int32_t parse_cmp()
		{
			const int32_t l = parse_sum();
			if (l < 0) return -1;
			node_kind k = node_kind::eq; bool op = false;
			if (cur().kind == tok::punct)
			{
				const std::string& s = cur().text;
				if (s == "==") { k = node_kind::eq; op = true; }
				else if (s == "!=") { k = node_kind::ne; op = true; }
				else if (s == "<") { k = node_kind::lt; op = true; }
				else if (s == "<=") { k = node_kind::le; op = true; }
				else if (s == ">") { k = node_kind::gt; op = true; }
				else if (s == ">=") { k = node_kind::ge; op = true; }
			}
			else if (cur().kind == tok::ident)
			{
				for (const alias_info& al : k_aliases)
				{
					if (cur().text != al.word) continue;
					if (!env.word_compare_aliases) return error(code::alias_disabled, span_of(cur()), al.word, al.symbol);
					k = al.kind; op = true; break;
				}
			}
			if (op) { ++p; const int32_t r = parse_sum(); if (r < 0) return -1; return binary(k, l, r); }
			if (is_word("in"))
			{
				++p;
				const span ls = a.nodes[static_cast<size_t>(l)].where;
				if (is_punct("["))
				{
					const int32_t list = parse_list();
					if (list < 0) return -1;
					const int32_t n = make(node_kind::in_list, join(l, list));
					a.nodes[static_cast<size_t>(n)].kids = { l, list };
					return n;
				}
				const int32_t lo = parse_sum();
				if (lo < 0) return -1;
				if (!is_punct("..")) return error(code::bad_in_operand, { ls.offset, a.nodes[static_cast<size_t>(lo)].where.offset + a.nodes[static_cast<size_t>(lo)].where.length - ls.offset });
				++p;
				const int32_t hi = parse_sum();
				if (hi < 0) return -1;
				const int32_t n = make(node_kind::in_range, join(l, hi));
				a.nodes[static_cast<size_t>(n)].kids = { l, lo, hi };
				return n;
			}
			return l;
		}
		int32_t parse_sum()
		{
			int32_t l = parse_prod();
			while (l >= 0 && (is_punct("+") || is_punct("-")))
			{
				const node_kind k = cur().text == "+" ? node_kind::add : node_kind::sub; ++p;
				const int32_t r = parse_prod(); if (r < 0) return -1; l = binary(k, l, r);
			}
			return l;
		}
		int32_t parse_prod()
		{
			int32_t l = parse_unary();
			while (l >= 0 && (is_punct("*") || is_punct("/") || is_punct("%")))
			{
				const node_kind k = cur().text == "*" ? node_kind::mul : cur().text == "/" ? node_kind::div : node_kind::mod; ++p;
				const int32_t r = parse_unary(); if (r < 0) return -1; l = binary(k, l, r);
			}
			return l;
		}
		int32_t parse_unary()
		{
			if (is_punct("-"))
			{
				const token t = cur(); ++p;
				if (!enter()) return -1;
				const int32_t k = parse_unary();
				--depth;
				if (k < 0) return -1;
				const span& ks = a.nodes[static_cast<size_t>(k)].where;
				const int32_t n = make(node_kind::neg, { t.start, ks.offset + ks.length - t.start });
				a.nodes[static_cast<size_t>(n)].kids = { k };
				return n;
			}
			return parse_atom();
		}
		int32_t parse_list()
		{
			const token open = cur();
			// '[' nests through parse_or like '(' does: count it against k_max_depth.
			if (!enter()) return -1;
			++p;
			std::vector<int32_t> items;
			if (!is_punct("]"))
			{
				for (;;)
				{
					const int32_t e = parse_or();
					if (e < 0) return -1;
					items.push_back(e);
					if (is_punct(",")) { ++p; continue; }
					break;
				}
			}
			--depth;
			if (!is_punct("]")) return expected("']'");
			const token close = cur(); ++p;
			const int32_t n = make(node_kind::list, { open.start, close.end - open.start });
			a.nodes[static_cast<size_t>(n)].kids = std::move(items);
			return n;
		}
		int32_t parse_atom()
		{
			const token t = cur();
			switch (t.kind)
			{
			case tok::number:
			{
				++p; const int32_t n = make(node_kind::number, span_of(t));
				a.nodes[static_cast<size_t>(n)].text = t.text; a.nodes[static_cast<size_t>(n)].number = t.number;
				return n;
			}
			case tok::string:
			{
				++p; const int32_t n = make(node_kind::string, span_of(t));
				a.nodes[static_cast<size_t>(n)].text = t.text;
				return n;
			}
			case tok::ident:
			{
				if (t.text == "true" || t.text == "false") { ++p; const int32_t n = make(node_kind::boolean, span_of(t)); a.nodes[static_cast<size_t>(n)].boolean = t.text == "true"; return n; }
				if (t.text == "none") { ++p; return make(node_kind::none, span_of(t)); }
				if (is_keyword(t.text)) return expected("an expression");
				++p;
				if (is_punct("("))
				{
					if (t.text[0] == '$') return error(code::syntax, span_of(t), "'(' after a $ name", "a function name");
					++p;
					std::vector<int32_t> args;
					if (!is_punct(")"))
					{
						if (!enter()) return -1;
						for (;;)
						{
							const int32_t e = parse_or();
							if (e < 0) return -1;
							args.push_back(e);
							if (is_punct(",")) { ++p; continue; }
							break;
						}
						--depth;
					}
					if (!is_punct(")")) return expected("')'");
					const token close = cur(); ++p;
					const int32_t n = make(node_kind::call, { t.start, close.end - t.start });
					a.nodes[static_cast<size_t>(n)].text = t.text; a.nodes[static_cast<size_t>(n)].kids = std::move(args);
					return n;
				}
				const int32_t n = make(node_kind::name, span_of(t));
				a.nodes[static_cast<size_t>(n)].text = t.text;
				return n;
			}
			case tok::punct:
				if (t.text == "(")
				{
					++p;
					if (!enter()) return -1;
					const int32_t e = parse_or();
					--depth;
					if (e < 0) return -1;
					if (!is_punct(")")) return expected("')'");
					++p;
					return e;
				}
				if (t.text == "[") return parse_list();
				return expected("an expression");
			case tok::end:
				return expected("an expression");
			}
			return expected("an expression");
		}
	};

	// ---- symbols -------------------------------------------------------------------------------------------------

	const char* sym(node_kind k)
	{
		switch (k)
		{
		case node_kind::add: return "+"; case node_kind::sub: return "-"; case node_kind::mul: return "*"; case node_kind::div: return "/";
		case node_kind::mod: return "%"; case node_kind::eq: return "=="; case node_kind::ne: return "!="; case node_kind::lt: return "<";
		case node_kind::le: return "<="; case node_kind::gt: return ">"; case node_kind::ge: return ">="; case node_kind::and_: return "and";
		case node_kind::or_: return "or"; case node_kind::not_: return "not"; case node_kind::neg: return "neg";
		case node_kind::in_list: case node_kind::in_range: return "in"; case node_kind::list: return "list"; case node_kind::call: return "call";
		default: return "?";
		}
	}

	// ---- checker -------------------------------------------------------------------------------------------------

	struct checker
	{
		const environment& env;
		ast& a;
		std::string_view src;
		std::vector<diagnostic>& diags;

		ast_node& node(int32_t i) { return a.nodes[static_cast<size_t>(i)]; }
		std::string text_of(int32_t i) { const span s = node(i).where; return std::string(src.substr(s.offset, s.length)); }
		std::string tname(const type& t) { return type_to_string(t, env); }
		void err(uint16_t c, int32_t i, const std::string& x = std::string(), const std::string& y = std::string(), const std::string& z = std::string())
		{
			report(diags, c, node(i).where, x, y, z);
		}

		// Folds a number-only constant subtree. false when it is not one (or a division by zero is inside).
		bool fold(int32_t i, double& out)
		{
			const ast_node& n = node(i);
			switch (n.kind)
			{
			case node_kind::number: out = n.number; return true;
			case node_kind::neg: { double v; if (!fold(n.kids[0], v)) return false; out = -v; return true; }
			case node_kind::add: case node_kind::sub: case node_kind::mul: case node_kind::div: case node_kind::mod:
			{
				double l, r;
				if (!fold(n.kids[0], l) || !fold(n.kids[1], r)) return false;
				if (n.kind == node_kind::add) out = l + r;
				else if (n.kind == node_kind::sub) out = l - r;
				else if (n.kind == node_kind::mul) out = l * r;
				else { if (num::is_zero(r)) return false; out = n.kind == node_kind::div ? l / r : std::fmod(l, r); }
				return num::is_finite(out);
			}
			default: return false;
			}
		}

		bool plain(int32_t i)
		{
			if (node(i).t.optional) { err(code::optional_misuse, i, text_of(i)); return false; }
			return true;
		}
		bool want_bool(int32_t i)
		{
			if (!plain(i)) return false;
			if (node(i).t.kind != type_kind::bool_) { err(code::not_bool, i, tname(node(i).t)); return false; }
			return true;
		}
		bool comparable(const type& l, const type& r)
		{
			if (l.kind == r.kind) return l.kind != type_kind::enum_ || l.enum_id == r.enum_id;
			const bool ls = l.kind == type_kind::string || l.kind == type_kind::name, rs = r.kind == type_kind::string || r.kind == type_kind::name;
			return ls && rs;
		}
		void coerce(int32_t lit, const type& other)
		{
			if (node(lit).kind == node_kind::string && other.kind == type_kind::name) node(lit).t.kind = type_kind::name;
		}

		std::vector<std::string> name_candidates()
		{
			std::vector<std::string> v;
			for (const env_name& n : env.names) v.push_back(n.name);
			return v;
		}

		bool check_name(int32_t i, int hint)
		{
			const std::string id = node(i).text;
			const bool plain_ident = id[0] != '$' && id.find('.') == std::string::npos;
			if (hint >= 0 && plain_ident)
			{
				const env_enum& e = env.enums[static_cast<size_t>(hint)];
				const int v = find_spelling(env, e.values.size(), id, [&](size_t k) -> const std::string& { return e.values[k]; });
				if (v >= 0)
				{
					ast_node& n = node(i);
					n.kind = node_kind::enum_value; n.index = static_cast<int32_t>(v);
					n.t = {}; n.t.kind = type_kind::enum_; n.t.enum_id = static_cast<uint16_t>(hint);
					return true;
				}
			}
			const int found = find_spelling(env, env.names.size(), id, [&](size_t k) -> const std::string& { return env.names[k].name; });
			if (found >= 0)
			{
				const env_name& n = env.names[static_cast<size_t>(found)];
				node(i).t = n.t; node(i).index = n.slot;
				return true;
			}
			if (hint >= 0 && plain_ident)
			{
				const env_enum& e = env.enums[static_cast<size_t>(hint)];
				err(code::unknown_enum_value, i, id, e.name, did_you_mean(id, e.values));
			}
			else err(code::unknown_name, i, id, did_you_mean(id, name_candidates()));
			return false;
		}

		enum class fit { ok, type, dynamic, literal, optional };
		fit param_fit(const env_parameter& p, int32_t argi)
		{
			const ast_node& n = node(argi);
			if (p.literal_string)
			{
				if (n.kind != node_kind::string) return (n.t.kind == type_kind::string || n.t.kind == type_kind::name) ? fit::dynamic : fit::type;
				if (!p.required_string.empty() && n.text != p.required_string) return fit::literal;
				return fit::ok;
			}
			if (n.kind == node_kind::none) return p.t.optional ? fit::ok : fit::type;
			const bool kind_ok = n.t.kind == p.t.kind || (n.kind == node_kind::string && p.t.kind == type_kind::name);
			if (!kind_ok) return fit::type;
			if (p.t.kind == type_kind::enum_ && n.t.enum_id != p.t.enum_id) return fit::type;
			if (n.t.optional && !p.t.optional) return fit::optional;
			return fit::ok;
		}

		bool check_call(int32_t i)
		{
			bool ok = true;
			const std::vector<int32_t>& kids = node(i).kids;   // The checker never adds nodes, a reference stays valid
			for (const int32_t k : kids) ok = check_node(k, -1, false) && ok;
			if (!ok) return false;
			const std::string fname = node(i).text;
			std::vector<const env_function*> cands;
			for (const env_function& f : env.functions)
			{
				// Ignoring case, every spelling of the name is one overload set (as a host with case-insensitive names sees it)
				if (env.case_insensitive_names ? equals_folded(f.name, fname) : f.name == fname) cands.push_back(&f);
			}
			if (cands.empty())
			{
				// The distinct names (declaration order) only on the error path, deduplicated in O(F) not O(F^2)
				std::vector<std::string> fnames;
				std::unordered_set<std::string> seen;
				for (const env_function& f : env.functions) if (seen.insert(f.name).second) fnames.push_back(f.name);
				err(code::unknown_function, i, fname, did_you_mean(fname, fnames));
				return false;
			}

			std::vector<const env_function*> viable; std::vector<int> scores;
			bool any_dynamic = false, any_literal = false, any_optional = false;
			for (const env_function* f : cands)
			{
				if (f->params.size() != kids.size()) continue;
				int bad_type = 0, dyn = 0, lit = 0, opt = 0, exact = 0;
				for (size_t k = 0; k < kids.size(); ++k)
				{
					const fit r = param_fit(f->params[k], kids[k]);
					if (r == fit::type) ++bad_type; else if (r == fit::dynamic) ++dyn; else if (r == fit::literal) ++lit; else if (r == fit::optional) ++opt;
					else if (f->params[k].literal_string && !f->params[k].required_string.empty()) ++exact;
				}
				if (bad_type == 0 && dyn == 0 && lit == 0 && opt == 0) { viable.push_back(f); scores.push_back(exact); continue; }
				if (bad_type == 0 && dyn > 0) any_dynamic = true;
				else if (bad_type == 0 && dyn == 0 && lit > 0) any_literal = true;
				else if (bad_type == 0 && dyn == 0 && lit == 0 && opt > 0) any_optional = true;
			}
			if (viable.empty())
			{
				if (any_dynamic)
				{
					size_t pos = 0;
					for (const env_function* f : cands)
						for (size_t k = 0; k < kids.size() && f->params.size() == kids.size(); ++k)
							if (f->params[k].literal_string && param_fit(f->params[k], kids[k]) == fit::dynamic) { pos = k + 1; goto found; }
				found:
					err(code::literal_required, i, std::to_string(pos), fname);
				}
				else if (any_literal)
				{
					std::string lits;
					for (const int32_t k : kids) if (node(k).kind == node_kind::string) { if (!lits.empty()) lits += ", "; lits += quote_str(node(k).text); }
					err(code::literal_no_match, i, fname, lits);
				}
				else if (any_optional)
				{
					for (const int32_t k : kids) if (node(k).t.optional) { err(code::optional_misuse, k, text_of(k)); break; }
				}
				else
				{
					std::string args;
					for (size_t k = 0; k < kids.size(); ++k) { if (k) args += ", "; args += tname(node(kids[k]).t); }
					err(code::no_overload, i, fname, args);
				}
				return false;
			}
			int best = -1;
			for (const int s : scores) best = std::max(best, s);
			std::vector<const env_function*> top;
			for (size_t k = 0; k < viable.size(); ++k) if (scores[k] == best) top.push_back(viable[k]);
			if (top.size() > 1)
			{
				std::string ids;
				for (size_t k = 0; k < top.size(); ++k) { if (k) ids += ", "; ids += std::to_string(top[k]->id); }
				err(code::ambiguous_overload, i, fname, ids);
				return false;
			}
			const env_function& f = *top[0];
			for (size_t k = 0; k < kids.size(); ++k)
				if (f.params[k].t.kind == type_kind::name) coerce(kids[k], f.params[k].t);
			node(i).t = f.result; node(i).index = f.id;
			return true;
		}

		bool member_is_constant(int32_t e)
		{
			double v;
			switch (node(e).kind)
			{
			case node_kind::number: case node_kind::boolean: case node_kind::string: case node_kind::enum_value: return true;
			default: return fold(e, v);
			}
		}

		bool check_node(int32_t i, int hint, bool allow_list)
		{
			const node_kind k = node(i).kind;
			switch (k)
			{
			case node_kind::number: node(i).t = {}; node(i).t.kind = type_kind::number; return true;
			case node_kind::boolean: node(i).t = {}; node(i).t.kind = type_kind::bool_; return true;
			case node_kind::string: node(i).t = {}; node(i).t.kind = type_kind::string; return true;
			case node_kind::none: node(i).t = {}; node(i).t.kind = type_kind::none; return true;
			case node_kind::enum_value: return true;
			case node_kind::name: return check_name(i, hint);
			case node_kind::call: return check_call(i);
			case node_kind::neg:
			{
				const int32_t c = node(i).kids[0];
				if (!check_node(c, -1, false) || !plain(c)) return false;
				if (node(c).t.kind != type_kind::number) { err(code::unary_type_mismatch, i, "-", tname(node(c).t)); return false; }
				node(i).t = {}; node(i).t.kind = type_kind::number; return true;
			}
			case node_kind::not_:
			{
				const int32_t c = node(i).kids[0];
				if (!check_node(c, -1, false) || !want_bool(c)) return false;
				node(i).t = {}; node(i).t.kind = type_kind::bool_; return true;
			}
			case node_kind::and_: case node_kind::or_:
			{
				const int32_t l = node(i).kids[0], r = node(i).kids[1];
				bool ok = check_node(l, -1, false) && want_bool(l);
				ok = (check_node(r, -1, false) && want_bool(r)) && ok;
				if (!ok) return false;
				node(i).t = {}; node(i).t.kind = type_kind::bool_; return true;
			}
			case node_kind::add: case node_kind::sub: case node_kind::mul: case node_kind::div: case node_kind::mod:
			{
				const int32_t l = node(i).kids[0], r = node(i).kids[1];
				bool ok = check_node(l, -1, false) && plain(l);
				ok = (check_node(r, -1, false) && plain(r)) && ok;
				if (!ok) return false;
				if (node(l).t.kind != type_kind::number || node(r).t.kind != type_kind::number)
				{ err(code::binary_type_mismatch, i, sym(k), tname(node(l).t), tname(node(r).t)); return false; }
				double d;
				if ((k == node_kind::div || k == node_kind::mod) && fold(r, d) && num::is_zero(d))
				{ err(code::constant_zero_divisor, i, k == node_kind::div ? "/" : "%"); return false; }
				node(i).t = {}; node(i).t.kind = type_kind::number; return true;
			}
			case node_kind::eq: case node_kind::ne:
			{
				const int32_t l = node(i).kids[0], r = node(i).kids[1];
				bool ok = check_node(l, -1, false);
				if (!ok) { check_node(r, -1, false); return false; }
				const int h = node(l).t.kind == type_kind::enum_ ? node(l).t.enum_id : -1;
				if (!check_node(r, h, false)) return false;
				const bool ln = node(l).kind == node_kind::none, rn = node(r).kind == node_kind::none;
				if (ln || rn)
				{
					const int32_t other = ln ? r : l;
					if ((ln && rn) || !node(other).t.optional) { err(code::none_not_optional, i); return false; }
				}
				else
				{
					if (!comparable(node(l).t, node(r).t)) { err(code::binary_type_mismatch, i, sym(k), tname(node(l).t), tname(node(r).t)); return false; }
					coerce(l, node(r).t); coerce(r, node(l).t);
				}
				node(i).t = {}; node(i).t.kind = type_kind::bool_; return true;
			}
			case node_kind::lt: case node_kind::le: case node_kind::gt: case node_kind::ge:
			{
				const int32_t l = node(i).kids[0], r = node(i).kids[1];
				bool ok = check_node(l, -1, false) && plain(l);
				ok = (check_node(r, -1, false) && plain(r)) && ok;
				if (!ok) return false;
				if (node(l).t.kind != type_kind::number || node(r).t.kind != type_kind::number)
				{ err(code::binary_type_mismatch, i, sym(k), tname(node(l).t), tname(node(r).t)); return false; }
				node(i).t = {}; node(i).t.kind = type_kind::bool_; return true;
			}
			case node_kind::in_list:
			{
				const int32_t l = node(i).kids[0], list = node(i).kids[1];
				if (!check_node(l, -1, false) || !plain(l)) return false;
				const type lt = node(l).t;
				if (lt.kind != type_kind::number && lt.kind != type_kind::string && lt.kind != type_kind::name && lt.kind != type_kind::enum_)
				{ err(code::binary_type_mismatch, i, "in", tname(lt), "list"); return false; }
				const int h = lt.kind == type_kind::enum_ ? lt.enum_id : -1;
				bool ok = true;
				const std::vector<int32_t>& items = node(list).kids;
				for (const int32_t e : items)
				{
					if (!check_node(e, h, false) || !plain(e)) { ok = false; continue; }
					if (!member_is_constant(e)) { err(code::not_constant, e); ok = false; continue; }
					if (!comparable(lt, node(e).t)) { err(code::binary_type_mismatch, e, "in", tname(lt), tname(node(e).t)); ok = false; continue; }
					coerce(e, lt);
				}
				if (!ok) return false;
				node(list).t = {}; node(list).t.kind = type_kind::list; node(list).t.elem = lt.kind; node(list).t.enum_id = lt.enum_id;
				node(i).t = {}; node(i).t.kind = type_kind::bool_; return true;
			}
			case node_kind::in_range:
			{
				const int32_t l = node(i).kids[0], lo = node(i).kids[1], hi = node(i).kids[2];
				bool ok = check_node(l, -1, false) && plain(l);
				ok = (check_node(lo, -1, false) && plain(lo)) && ok;
				ok = (check_node(hi, -1, false) && plain(hi)) && ok;
				if (!ok) return false;
				if (node(l).t.kind != type_kind::number) { err(code::binary_type_mismatch, i, "in", tname(node(l).t), "range"); return false; }
				for (const int32_t b : { lo, hi })
				{
					double d;
					if (node(b).t.kind != type_kind::number) { err(code::binary_type_mismatch, b, "..", tname(node(b).t), "number"); ok = false; }
					else if (!fold(b, d)) { err(code::not_constant, b); ok = false; }
				}
				if (!ok) return false;
				node(i).t = {}; node(i).t.kind = type_kind::bool_; return true;
			}
			case node_kind::list:
			{
				if (!allow_list) { err(code::list_misplaced, i); return false; }
				const std::vector<int32_t>& items = node(i).kids;
				bool ok = true;
				for (const int32_t e : items) ok = (check_node(e, -1, false) && plain(e)) && ok;
				if (!ok) return false;
				type et;
				for (size_t n = 0; n < items.size(); ++n)
				{
					const type& t = node(items[n]).t;
					if (n == 0) et = t;
					else if (!(t.kind == et.kind && t.enum_id == et.enum_id)) { err(code::binary_type_mismatch, items[n], "list", tname(et), tname(t)); return false; }
				}
				node(i).t = {}; node(i).t.kind = type_kind::list; node(i).t.elem = items.empty() ? type_kind::none : et.kind; node(i).t.enum_id = et.enum_id;
				return true;
			}
			}
			return false;
		}
	};

	// ---- dump ----------------------------------------------------------------------------------------------------

	void dump_node(const ast& a, const environment& env, int32_t i, std::string& out)
	{
		const ast_node& n = a.nodes[static_cast<size_t>(i)];
		const std::string ty = type_to_string(n.t, env);
		switch (n.kind)
		{
		case node_kind::number: out += number_text(n.number) + ":" + ty; return;
		case node_kind::boolean: out += std::string(n.boolean ? "true" : "false") + ":" + ty; return;
		case node_kind::string: out += quote_str(n.text) + ":" + ty; return;
		case node_kind::none: out += "none:" + ty; return;
		case node_kind::name: case node_kind::enum_value: out += n.text + ":" + ty; return;
		case node_kind::call: out += "(call " + n.text + ":" + ty; break;
		case node_kind::in_range: out += "(in:" + ty + " "; dump_node(a, env, n.kids[0], out); out += " (range "; dump_node(a, env, n.kids[1], out); out += " "; dump_node(a, env, n.kids[2], out); out += "))"; return;
		default: out += std::string("(") + sym(n.kind) + ":" + ty; break;
		}
		for (const int32_t k : n.kids) { out += " "; dump_node(a, env, k, out); }
		out += ")";
	}

	// ---- formatter -----------------------------------------------------------------------------------------------

	int level_of(node_kind k)
	{
		switch (k)
		{
		case node_kind::or_: return 1; case node_kind::and_: return 2; case node_kind::not_: return 3;
		case node_kind::eq: case node_kind::ne: case node_kind::lt: case node_kind::le: case node_kind::gt: case node_kind::ge:
		case node_kind::in_list: case node_kind::in_range: return 4;
		case node_kind::add: case node_kind::sub: return 5;
		case node_kind::mul: case node_kind::div: case node_kind::mod: return 6;
		case node_kind::neg: return 7;
		default: return 8;
		}
	}

	std::string print_node(const ast& a, int32_t i, int min_level)
	{
		const ast_node& n = a.nodes[static_cast<size_t>(i)];
		std::string s;
		auto sub = [&](size_t k, int lvl) { return print_node(a, n.kids[k], lvl); };
		switch (n.kind)
		{
		case node_kind::number: s = number_text(n.number); break;
		case node_kind::boolean: s = n.boolean ? "true" : "false"; break;
		case node_kind::string: s = quote_str(n.text); break;
		case node_kind::none: s = "none"; break;
		case node_kind::name: case node_kind::enum_value: s = n.text; break;
		case node_kind::call:
			s = n.text + "(";
			for (size_t k = 0; k < n.kids.size(); ++k) { if (k) s += ", "; s += sub(k, 1); }
			s += ")"; break;
		case node_kind::list:
			s = "[";
			for (size_t k = 0; k < n.kids.size(); ++k) { if (k) s += ", "; s += sub(k, 1); }
			s += "]"; break;
		case node_kind::neg: s = "-" + sub(0, 7); break;
		case node_kind::not_: s = "not " + sub(0, 3); break;
		case node_kind::or_: s = sub(0, 1) + " or " + sub(1, 2); break;
		case node_kind::and_: s = sub(0, 2) + " and " + sub(1, 3); break;
		case node_kind::add: case node_kind::sub: s = sub(0, 5) + " " + sym(n.kind) + " " + sub(1, 6); break;
		case node_kind::mul: case node_kind::div: case node_kind::mod: s = sub(0, 6) + " " + sym(n.kind) + " " + sub(1, 7); break;
		case node_kind::eq: case node_kind::ne: case node_kind::lt: case node_kind::le: case node_kind::gt: case node_kind::ge:
			s = sub(0, 5) + " " + sym(n.kind) + " " + sub(1, 5); break;
		case node_kind::in_list: s = sub(0, 5) + " in " + sub(1, 1); break;
		case node_kind::in_range: s = sub(0, 5) + " in " + sub(1, 5) + ".." + sub(2, 5); break;
		}
		return level_of(n.kind) < min_level ? "(" + s + ")" : s;
	}

	// ---- compiler ------------------------------------------------------------------------------------------------

	struct emitter
	{
		const ast& a;
		const environment& env;
		program& p;
		std::vector<diagnostic>& diags;
		int depth = 0, max_depth = 0;
		bool failed = false;

		const ast_node& node(int32_t i) const { return a.nodes[static_cast<size_t>(i)]; }
		void adjust(int d) { depth += d; if (depth > max_depth) max_depth = depth; }
		size_t add_op(opcode c, uint16_t x, uint32_t y, span w)
		{
			p.ops.push_back({ static_cast<uint8_t>(c), x, y, w });
			p.spans.push_back(w);
			return p.ops.size() - 1;
		}
		uint32_t intern(const std::string& s)
		{
			for (size_t i = 0; i < p.strings.size(); ++i) if (p.strings[i] == s) return static_cast<uint32_t>(i);
			p.strings.push_back(s);
			return static_cast<uint32_t>(p.strings.size() - 1);
		}
		bool fold(int32_t i, double& out) const
		{
			const ast_node& n = node(i);
			switch (n.kind)
			{
			case node_kind::number: out = n.number; return true;
			case node_kind::neg: { double v; if (!fold(n.kids[0], v)) return false; out = -v; return true; }
			case node_kind::add: case node_kind::sub: case node_kind::mul: case node_kind::div: case node_kind::mod:
			{
				double l, r;
				if (!fold(n.kids[0], l) || !fold(n.kids[1], r)) return false;
				if (n.kind == node_kind::add) out = l + r;
				else if (n.kind == node_kind::sub) out = l - r;
				else if (n.kind == node_kind::mul) out = l * r;
				else { if (num::is_zero(r)) return false; out = n.kind == node_kind::div ? l / r : std::fmod(l, r); }
				return num::is_finite(out);
			}
			default: return false;
			}
		}
		// Appends the constant for a literal node; false when the node is not a constant.
		bool constant_of(int32_t i, value& v)
		{
			const ast_node& n = node(i);
			double d;
			if (fold(i, d)) { v.kind = type_kind::number; v.n = d; return true; }
			switch (n.kind)
			{
			case node_kind::boolean: v.kind = type_kind::bool_; v.b = n.boolean; return true;
			case node_kind::none: v.kind = type_kind::none; return true;
			case node_kind::string: v.kind = n.t.kind == type_kind::name ? type_kind::name : type_kind::string; v.id = intern(n.text); return true;
			case node_kind::enum_value: v.kind = type_kind::enum_; v.id = static_cast<uint32_t>(n.index); return true;
			default: return false;
			}
		}
		void push_constant(const value& v, span w)
		{
			p.constants.push_back(v);
			add_op(opcode::push_const, 0, static_cast<uint32_t>(p.constants.size() - 1), w);
			adjust(1);
		}

		void emit(int32_t i)
		{
			const ast_node& n = node(i);
			value cv;
			if (constant_of(i, cv)) { push_constant(cv, n.where); return; }
			switch (n.kind)
			{
			case node_kind::name: add_op(opcode::load_slot, static_cast<uint16_t>(n.index), 0, n.where); adjust(1); return;
			case node_kind::call:
				for (const int32_t k : n.kids) emit(k);
				add_op(opcode::call, static_cast<uint16_t>(n.index), static_cast<uint32_t>(n.kids.size()), n.where);
				adjust(1 - static_cast<int>(n.kids.size()));
				return;
			case node_kind::neg: emit(n.kids[0]); add_op(opcode::neg, 0, 0, n.where); return;
			case node_kind::not_: emit(n.kids[0]); add_op(opcode::not_, 0, 0, n.where); return;
			case node_kind::and_: case node_kind::or_:
			{
				emit(n.kids[0]);
				const size_t j = add_op(n.kind == node_kind::and_ ? opcode::jump_if_false_keep : opcode::jump_if_true_keep, 0, 0, n.where);
				adjust(-1);
				emit(n.kids[1]);
				p.ops[j].b = static_cast<uint32_t>(p.ops.size());
				return;
			}
			case node_kind::in_list:
			{
				emit(n.kids[0]);
				const ast_node& list = node(n.kids[1]);
				const uint32_t first = static_cast<uint32_t>(p.constants.size());
				for (const int32_t e : list.kids)
				{
					value v;
					if (!constant_of(e, v)) { failed = true; report(diags, code::not_constant, node(e).where); return; }
					p.constants.push_back(v);
				}
				if (list.kids.size() > 0xFFFF) { failed = true; report(diags, code::not_constant, list.where); return; }
				add_op(opcode::in_list, static_cast<uint16_t>(list.kids.size()), first, n.where);
				return;
			}
			case node_kind::in_range:
			{
				emit(n.kids[0]);
				const uint32_t first = static_cast<uint32_t>(p.constants.size());
				for (const int32_t b : { n.kids[1], n.kids[2] })
				{
					value v;
					if (!constant_of(b, v)) { failed = true; report(diags, code::not_constant, node(b).where); return; }
					p.constants.push_back(v);
				}
				add_op(opcode::in_range, 2, first, n.where);
				return;
			}
			case node_kind::list: failed = true; report(diags, code::list_result, n.where); return;
			default: break;
			}
			// binary operators
			emit(n.kids[0]); emit(n.kids[1]);
			opcode oc = opcode::add;
			switch (n.kind)
			{
			case node_kind::add: oc = opcode::add; break; case node_kind::sub: oc = opcode::sub; break; case node_kind::mul: oc = opcode::mul; break;
			case node_kind::div: oc = opcode::div; break; case node_kind::mod: oc = opcode::mod; break; case node_kind::eq: oc = opcode::eq; break;
			case node_kind::ne: oc = opcode::ne; break; case node_kind::lt: oc = opcode::lt; break; case node_kind::le: oc = opcode::le; break;
			case node_kind::gt: oc = opcode::gt; break; case node_kind::ge: oc = opcode::ge; break; default: break;
			}
			add_op(oc, 0, 0, n.where);
			adjust(-1);
		}
	};

}

// ---- public: diagnostics / environment -----------------------------------------------------------------------------

const char* diagnostic_template(uint16_t c)
{
	for (const code_template& t : k_templates) if (t.code == c) return t.text;
	return nullptr;
}

std::string diagnostic_id(uint16_t c)
{
	char buf[16];
	std::snprintf(buf, sizeof buf, "NLX%04u", static_cast<unsigned>(c));
	return buf;
}

std::string type_to_string(const type& t, const environment& env)
{
	std::string s;
	if (t.kind == type_kind::enum_) s = "enum<" + (t.enum_id < env.enums.size() ? env.enums[t.enum_id].name : std::string("?")) + ">";
	else if (t.kind == type_kind::list)
		s = std::string("list<") + (t.elem == type_kind::enum_ ? "enum<" + (t.enum_id < env.enums.size() ? env.enums[t.enum_id].name : std::string("?")) + ">" : std::string(kind_name(t.elem))) + ">";
	else s = kind_name(t.kind);
	if (t.optional) s += "?";
	return s;
}

// ---- public: parse / check -----------------------------------------------------------------------------------------

bool parse(std::string_view src, const environment& env, ast& out, std::vector<diagnostic>& diags)
{
	out = ast();
	const size_t before = diags.size();
	std::vector<token> toks;
	toks.reserve(src.size() / 3 + 4);   // One allocation for typical expressions instead of log2(n) regrowths
	if (!lex(src, env, toks, diags)) return false;
	parser ps(env, out, diags);
	out.nodes.reserve(toks.size() + 1);   // at most about one node per token
	ps.toks = std::move(toks);
	out.root = ps.parse_root();
	return out.root >= 0 && !ps.failed && diags.size() == before;
}

bool parse_and_check(std::string_view src, const environment& env, ast& out, std::vector<diagnostic>& diags)
{
	const size_t before = diags.size();
	if (!parse(src, env, out, diags)) return false;
	checker ck{ env, out, src, diags };
	ck.check_node(out.root, -1, true);
	return diags.size() == before;
}

std::string dump_ast(const ast& a, const environment& env)
{
	std::string out;
	if (a.root >= 0) dump_node(a, env, a.root, out);
	return out;
}

std::string format_expression(std::string_view src, const environment& env)
{
	ast a; std::vector<diagnostic> diags;
	if (!parse(src, env, a, diags)) return std::string(src);
	return print_node(a, a.root, 0);
}

// ---- public: compile / dump ----------------------------------------------------------------------------------------

const char* opcode_name(uint8_t c)
{
	static const char* const names[] = { "push_const", "load_slot", "call", "neg", "not", "add", "sub", "mul", "div", "mod", "eq", "ne", "lt", "le", "gt", "ge",
		"in_list", "in_range", "jump_if_false_keep", "jump_if_true_keep" };
	return c < sizeof names / sizeof names[0] ? names[c] : "?";
}

bool compile(const ast& a, const environment& env, program& out, std::vector<diagnostic>& diags)
{
	return compile(a, env, environment_hash(env), out, diags);
}

bool compile(const ast& a, const environment& env, const uint64_t env_hash, program& out, std::vector<diagnostic>& diags)
{
	out = program();
	if (a.root < 0) return false;
	out.env_hash = env_hash;
	out.result = a.nodes[static_cast<size_t>(a.root)].t;
	emitter em{ a, env, out, diags };
	em.emit(a.root);
	if (em.failed) return false;
	out.max_stack = static_cast<uint16_t>(em.max_depth < 1 ? 1 : em.max_depth);
	return true;
}

namespace
{
	std::string json_string(std::string_view s)
	{
		std::string out = "\"";
		for (const char c : s)
		{
			if (c == '"' || c == '\\') { out += '\\'; out += c; }
			else if (c == '\n') out += "\\n"; else if (c == '\r') out += "\\r"; else if (c == '\t') out += "\\t";
			else if (static_cast<unsigned char>(c) < 0x20) { char buf[8]; std::snprintf(buf, sizeof buf, "\\u%04x", static_cast<unsigned char>(c)); out += buf; }
			else out += c;
		}
		return out + "\"";
	}

	std::string value_text(const value& v)
	{
		switch (v.kind)
		{
		case type_kind::bool_: return v.b ? "true" : "false";
		case type_kind::number: return number_text(v.n);
		case type_kind::string: return "str#" + std::to_string(v.id);
		case type_kind::name: return "name#" + std::to_string(v.id);
		case type_kind::enum_: return "enum#" + std::to_string(v.id);
		case type_kind::ref: return "ref#" + std::to_string(v.id);
		default: return "none";
		}
	}
}

std::string dump_json(const program& p)
{
	char hash[24];
	std::snprintf(hash, sizeof hash, "%016llx", static_cast<unsigned long long>(p.env_hash));
	std::string s = "{\n";
	s += "  \"version\": " + std::to_string(p.version) + ",\n";
	s += std::string("  \"env_hash\": \"") + hash + "\",\n";
	s += "  \"result\": \"" + std::string(kind_name(p.result.kind)) + (p.result.optional ? "?" : "") + "\",\n";
	s += "  \"max_stack\": " + std::to_string(p.max_stack) + ",\n";
	s += "  \"ops\": [\n";
	for (size_t i = 0; i < p.ops.size(); ++i)
	{
		const op& o = p.ops[i];
		s += std::string("    {\"op\": \"") + opcode_name(o.code) + "\", \"a\": " + std::to_string(o.a) + ", \"b\": " + std::to_string(o.b)
			+ ", \"span\": [" + std::to_string(o.where.offset) + ", " + std::to_string(o.where.length) + "]}" + (i + 1 < p.ops.size() ? "," : "") + "\n";
	}
	s += "  ],\n  \"constants\": [";
	for (size_t i = 0; i < p.constants.size(); ++i) s += (i ? ", " : "") + json_string(value_text(p.constants[i]));
	s += "],\n  \"strings\": [";
	for (size_t i = 0; i < p.strings.size(); ++i) s += (i ? ", " : "") + json_string(p.strings[i]);
	s += "]\n}";
	return s;
}

}
}

#if defined(_MSC_VER) || defined(__clang__)
#pragma float_control(pop)
#endif
