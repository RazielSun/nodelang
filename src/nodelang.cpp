// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "nodelang/nodelang.hpp"
#include "numbers.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>

namespace NODELANG_NAMESPACE
{
namespace
{
	// 0.5: Path (`/Game/A/B`) and Op (expression operator characters, only meaningful inside an Expr value)
	enum class Tok : uint8_t { Id, Num, Str, Punct, Newline, Eof, Block, Path, Op };
	struct Token { Tok kind = Tok::Eof; std::string text; uint32_t start = 0, end = 0, body = 0, indent = 0; };

	bool is_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
	bool is_digit(char c) { return c >= '0' && c <= '9'; }
	bool id_start(char c) { return is_alpha(c) || c == '_'; }
	bool id_char(char c) { return id_start(c) || is_digit(c); }

	/** GRAMMAR.md NUMBER:  -? ( digits ( '.' digits? )? | '.' digits ) ( [eE] [+-]? digits )? */
	bool is_number(std::string_view s)
	{
		size_t i = 0;
		auto digits = [&] { const size_t b = i; while (i < s.size() && is_digit(s[i])) ++i; return i > b; };
		if (i < s.size() && s[i] == '-') ++i;
		if (digits()) { if (i < s.size() && s[i] == '.') { ++i; digits(); } }
		else if (i < s.size() && s[i] == '.') { ++i; if (!digits()) return false; }
		else return false;
		if (i < s.size() && (s[i] == 'e' || s[i] == 'E'))
		{
			++i;
			if (i < s.size() && (s[i] == '+' || s[i] == '-')) ++i;
			if (!digits()) return false;
		}
		return i == s.size();
	}

	struct Parser
	{
		std::string_view src;
		Document& doc;
		std::vector<uint32_t> line_starts{ 0 };
		std::vector<Token> toks;
		size_t p = 0;
		int depth = 0;
		static constexpr int k_max_block_depth = 256;
		/** Lists and maps inside a value: classify recurses once per level, so the nesting is bounded too. */
		static constexpr int k_max_value_depth = 64;
		int block_depth = 0;

		uint32_t lex_start = 0;   // bytes of a leading UTF-8 BOM: lexing starts after it, and so does line 1
		std::map<uint32_t, std::string> doc_lines;   // 0.5: line -> text of a `##` line that starts its line

		Parser(std::string_view s, Document& d, uint32_t skip) : src(s), doc(d), line_starts{ skip }, lex_start(skip)
		{
			for (uint32_t i = skip; i < src.size(); ++i) if (src[i] == '\n') line_starts.push_back(i + 1);
		}

		Span span(uint32_t s, uint32_t e) const
		{
			Span r; r.start = s; r.end = e;
			const auto it = std::upper_bound(line_starts.begin(), line_starts.end(), s);
			const size_t l = size_t(it - line_starts.begin()) - 1;
			r.line = uint32_t(l + 1); r.column = s - line_starts[l] + 1;
			return r;
		}
		void error(std::string msg, uint32_t s, uint32_t e, DiagCode code = DiagCode::grammar) { doc.diags.push_back({ true, std::move(msg), span(s, std::max(e, s + 1)), code }); }

		void lex()
		{
			const uint32_t n = uint32_t(src.size());
			uint32_t i = lex_start;
			while (i < n)
			{
				const char c = src[i];
				if (c == '#')
				{
					const uint32_t hash = i;
					while (i < n && src[i] != '\n') ++i;
					// `##` as the first non-blank text of a line is a doc line for the statement below it
					uint32_t ls = hash; while (ls > lex_start && (src[ls - 1] == ' ' || src[ls - 1] == '\t')) --ls;
					if (hash + 1 < n && src[hash + 1] == '#' && (ls == lex_start || src[ls - 1] == '\n'))
					{
						uint32_t ts = hash + 2; if (ts < i && src[ts] == ' ') ++ts;
						uint32_t te = i; while (te > ts && (src[te - 1] == '\r' || src[te - 1] == ' ' || src[te - 1] == '\t')) --te;
						doc_lines[span(hash, hash).line] = std::string(src.substr(ts, te - ts));
					}
					continue;
				}
				if (c == '\n') { toks.push_back({ Tok::Newline, "\n", i, i + 1 }); ++i; continue; }
				if (c == ' ' || c == '\t' || c == '\r') { ++i; continue; }
				const uint32_t s = i;
				if (id_start(c) || (c == '$' && i + 1 < n && id_start(src[i + 1])))   // `$gold`: an NLX dollar name inside an Expr
				{
					if (c == '$') ++i;
					// dotted (node.Pin) and kebab (in-point) identifiers; "-" never before ">" so a->b stays an edge
					while (i < n && (id_char(src[i]) || (src[i] == '.' && i + 1 < n && id_start(src[i + 1])) || (src[i] == '-' && i + 1 < n && id_char(src[i + 1])))) ++i;
					toks.push_back({ Tok::Id, std::string(src.substr(s, i - s)), s, i }); continue;
				}
				if (c == '-' && i + 1 < n && src[i + 1] == '>') { toks.push_back({ Tok::Punct, "->", s, i + 2 }); i += 2; continue; }
				if (is_digit(c) || (c == '-' && i + 1 < n && (is_digit(src[i + 1]) || src[i + 1] == '.'))
					|| (c == '.' && i + 1 < n && is_digit(src[i + 1])))
				{
					++i;
					while (i < n && (is_digit(src[i]) || (src[i] == '.' && !(i + 1 < n && src[i + 1] == '.')) || src[i] == 'e' || src[i] == 'E'
						|| ((src[i] == '-' || src[i] == '+') && (src[i - 1] == 'e' || src[i - 1] == 'E')))) ++i;
					const std::string_view text = src.substr(s, i - s);
					// 1.2.3, 1e, 1e5e5, -. ; and text the number library cannot read (make_value / @pos then
					// never see a failed parse that would read as 0)
					double value = 0;
					if (!is_number(text) || !num::parse(text, value)) error("invalid number '" + std::string(text) + "'", s, i);
					toks.push_back({ Tok::Num, std::string(text), s, i }); continue;
				}
				if (c == '"' && i + 2 < n && src[i + 1] == '"' && src[i + 2] == '"')
				{
					// verbatim block: rest of the opening line must be blank; ends at a line that is only """ (indented)
					uint32_t j = i + 3;
					while (j < n && (src[j] == ' ' || src[j] == '\t' || src[j] == '\r')) ++j;
					if (j < n && src[j] != '\n') { error("text after \"\"\" must start on the next line", s, j + 1); i = j; continue; }
					const uint32_t body_start = j < n ? j + 1 : n;
					std::vector<std::pair<uint32_t, uint32_t>> lines;   // [start, end) without '\r\n'
					uint32_t k = body_start, close_indent = 0, end = n; bool closed = false;
					while (k < n)
					{
						uint32_t e = k; while (e < n && src[e] != '\n') ++e;
						uint32_t le = e; if (le > k && src[le - 1] == '\r') --le;
						uint32_t f = k; while (f < le && (src[f] == ' ' || src[f] == '\t')) ++f;
						if (le - f == 3 && src.substr(f, 3) == "\"\"\"") { closed = true; close_indent = f - k; end = le; break; }
						lines.emplace_back(k, le);
						k = e < n ? e + 1 : n;
					}
					if (!closed) error("unterminated \"\"\" block", s, s + 3, DiagCode::unterminated);
					std::string body;
					// strict dedent (Swift rule): every non-blank line must start with exactly the closing fence's whitespace
					const std::string_view fence_ws = closed ? src.substr(end - 3 - close_indent, close_indent) : std::string_view();
					for (const auto& [a, b] : lines)
					{
						uint32_t ws = a; while (ws < b && (src[ws] == ' ' || src[ws] == '\t')) ++ws;
						if (ws == b) { body.push_back('\n'); continue; }   // blank or whitespace-only line
						if (b - a < close_indent || src.substr(a, close_indent) != fence_ws)
						{
							error(ws - a < close_indent ? "line is indented less than the closing \"\"\""
								: "indentation does not match the closing \"\"\" (mixed tabs and spaces?)", a, ws);
							body.append(src.substr(ws, b - ws)); body.push_back('\n'); continue;
						}
						body.append(src.substr(a + close_indent, b - a - close_indent)); body.push_back('\n');
					}
					toks.push_back({ Tok::Block, std::move(body), s, end, body_start, close_indent });
					i = end; continue;
				}
				if (c == '"')
				{
					std::string v; ++i; bool closed = false;
					while (i < n && src[i] != '\n')
					{
						if (src[i] == '"') { closed = true; ++i; break; }
						// A string is one line; `\` before a line break does not continue it (unterminated string instead)
						if (src[i] == '\\' && i + 1 < n && src[i + 1] != '\n' && src[i + 1] != '\r')
						{
							const char e = src[i + 1];
							v.push_back(e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r' : e);   // \r as in NLX
							i += 2; continue;
						}
						v.push_back(src[i++]);
					}
					if (!closed) error("unterminated string", s, i, DiagCode::unterminated);
					toks.push_back({ Tok::Str, std::move(v), s, i }); continue;
				}
				// An unquoted asset path, `/Game/Characters/MM_Idle` (a '/' before a word; `a / b` stays an operator)
				if (c == '/' && i + 1 < n && id_char(src[i + 1]))
				{
					++i;
					while (i < n && (id_char(src[i]) || src[i] == '/' || src[i] == '.' || src[i] == '-')) ++i;
					toks.push_back({ Tok::Path, std::string(src.substr(s, i - s)), s, i }); continue;
				}
				if (c != '\0' && std::strchr("()=,:@{}*[]", c)) { toks.push_back({ Tok::Punct, std::string(1, c), s, i + 1 }); ++i; continue; }
				// An NLX single-quoted string inside an unquoted expression (`$s != 'a, b'`) is one token, so its commas
				// and brackets do not end the value; NodeLang itself has no single-quoted strings.
				if (c == '\'')
				{
					++i;
					while (i < n && src[i] != '\n' && src[i] != '\'') i += (src[i] == '\\' && i + 1 < n && src[i + 1] != '\n') ? 2 : 1;
					if (i < n && src[i] == '\'') ++i;
					else error("unterminated ' string", s, i, DiagCode::unterminated);
					toks.push_back({ Tok::Op, std::string(src.substr(s, i - s)), s, i }); continue;
				}
				// Expression operators; the parser keeps them only as part of an Expr value's source text
				if (c != '\0' && std::strchr("<>!+%/-.", c)) { toks.push_back({ Tok::Op, std::string(1, c), s, i + 1 }); ++i; continue; }
				// skip one whole UTF-8 code point
				uint32_t len = 1;
				const unsigned char u = static_cast<unsigned char>(c);
				if (u >= 0xF0) len = 4; else if (u >= 0xE0) len = 3; else if (u >= 0xC0) len = 2;
				len = std::min(len, n - s);   // a code point cut off by the end of the input: the span stays inside it
				error(std::string("unexpected character '") + std::string(src.substr(s, len)) + "'", s, s + len, DiagCode::unexpected_char);
				i += len;
			}
			toks.push_back({ Tok::Eof, "", n, n });
		}

		const Token& peek(size_t ahead = 0) const { return toks[std::min(p + ahead, toks.size() - 1)]; }
		static bool is_p(const Token& t, char c) { return t.kind == Tok::Punct && t.text.size() == 1 && t.text[0] == c; }
		void skip_nl() { while (depth > 0 && peek().kind == Tok::Newline) ++p; }
		bool expect(char c) { skip_nl(); if (is_p(peek(), c)) { ++p; return true; } return false; }
		void fail(std::string msg, const Token& t)
		{
			error(std::move(msg), t.start, t.end);
			while (peek().kind != Tok::Newline && peek().kind != Tok::Eof) ++p;
			depth = 0;
		}
		bool end_of_line() const { return peek().kind == Tok::Newline || peek().kind == Tok::Eof; }

		Value make_value(const Token& t) const
		{
			Value v; v.span = span(t.start, t.end); v.text = t.text;
			switch (t.kind)
			{
			case Tok::Num: v.kind = ValueKind::Number; num::parse(t.text, v.number); break;
			case Tok::Str: v.kind = ValueKind::String; break;
			case Tok::Path: v.kind = ValueKind::Path; break;
			default:
				if (t.text == "true" || t.text == "false") { v.kind = ValueKind::Bool; break; }
				v.kind = ValueKind::Ident;
				if (const size_t dot = t.text.find('.'); dot != std::string::npos) { v.ref_node = t.text.substr(0, dot); v.ref_pin = t.text.substr(dot + 1); }
				else v.ref_node = t.text;
			}
			return v;
		}

		void run()
		{
			lex();
			parse_scope(doc.statements, true);
		}

		/** statements until EOF (top) or a '}' (block; left for the caller) */
		void parse_scope(std::vector<Statement>& out, bool top)
		{
			for (;;)
			{
				const Token t = peek();
				if (t.kind == Tok::Eof) return;
				if (t.kind == Tok::Newline) { ++p; continue; }
				if (is_p(t, '}'))
				{
					if (!top) return;
					fail("unexpected '}'", t); continue;
				}

				// declarations (top level): param / input / output  Name: Type [= value]
				if (top && t.kind == Tok::Id && (t.text == "param" || t.text == "input" || t.text == "output") && peek(1).kind == Tok::Id && is_p(peek(2), ':'))
				{
					const Token n = peek(1); p += 3;
					const Token ty = peek();
					if (ty.kind != Tok::Id && ty.kind != Tok::Str) { fail("expected a type", ty); continue; }
					++p;
					std::optional<Value> val; uint32_t end = ty.end;
					if (is_p(peek(), '='))
					{
						++p; const Token v = peek();
						if (v.kind != Tok::Id && v.kind != Tok::Num && v.kind != Tok::Str) { fail("expected a value", v); continue; }
						++p; val = make_value(v); end = v.end;
					}
					if (t.text == "param")
					{
						const bool dup = std::any_of(doc.params.begin(), doc.params.end(), [&](const ParamDecl& d) { return d.name == n.text; });
						if (dup) error("duplicate parameter '" + n.text + "'", n.start, n.end);
						doc.params.push_back({ n.text, make_value(ty), val, span(t.start, end) });
					}
					else
					{
						PinDecl d{ n.text, make_value(ty), val ? val->text : n.text, span(t.start, end) };
						(t.text == "input" ? doc.input_pins : doc.output_pins).push_back(std::move(d));
					}
					if (!end_of_line()) fail("expected end of line", peek());
					continue;
				}
				if (top && t.kind == Tok::Id && t.text == "output" && peek(1).kind == Tok::Id)
				{
					++p; const Token r = peek(); ++p;
					Output o; o.source = make_value(r); o.span = span(t.start, r.end);
					if (peek().kind == Tok::Punct && peek().text == "->")
					{
						++p; const Token pin = peek();
						if (pin.kind != Tok::Id) { fail("expected an output pin name after '->'", pin); continue; }
						++p; o.pin = pin.text; o.span = span(t.start, pin.end);
					}
					doc.outputs.push_back(std::move(o));
					if (!end_of_line()) fail("expected end of line", peek());
					continue;
				}
				// edge; "*" = any source (e.g. an any-state transition)
				if ((t.kind == Tok::Id || is_p(t, '*')) && peek(1).kind == Tok::Punct && peek(1).text == "->") { parse_edge(out); continue; }
				if (t.kind == Tok::Id && t.text.find('.') == std::string::npos && is_p(peek(1), '=')) { parse_node(out, true); continue; }
				if (t.kind == Tok::Id && t.text.find('.') == std::string::npos && (is_p(peek(1), '(') || is_p(peek(1), '{'))) { parse_node(out, false); continue; }
				fail("expected 'name = Type(...)'", t);
			}
		}

		static bool is_open(const Token& t) { return is_p(t, '(') || is_p(t, '[') || is_p(t, '{'); }
		static bool is_close(const Token& t) { return is_p(t, ')') || is_p(t, ']') || is_p(t, '}'); }

		/** A line break at bracket depth > 0 still ends a value when the next line starts a statement, so an unclosed
		 *  `(` or `[` inside an expression cannot swallow the rest of the file. */
		bool statement_after(size_t j) const
		{
			size_t k = j; while (toks[k].kind == Tok::Newline) ++k;
			const Token& a = toks[k]; const Token& b = toks[std::min(k + 1, toks.size() - 1)];
			if (is_p(a, '}')) return true;
			if (a.kind != Tok::Id) return false;
			if (b.kind == Tok::Punct && b.text == "->") return true;
			return is_p(b, '=') && !is_p(toks[std::min(k + 2, toks.size() - 1)], '=');
		}

		/** End (exclusive) of the value starting at token i: the next ',' / ')' / ']' / '}' at bracket depth 0, a line
		 *  break at depth 0, or a `{` that does not open the value (only a Map starts with one). */
		size_t value_end(size_t i) const
		{
			int d = 0;
			for (size_t j = i;; ++j)
			{
				const Token& t = toks[j];
				if (t.kind == Tok::Eof) return j;
				if (t.kind == Tok::Newline) { if (d == 0 || statement_after(j)) return j; continue; }
				if (is_p(t, '{') && j != i && d == 0) return j;
				if (is_open(t)) { ++d; continue; }
				if (is_close(t)) { if (d == 0) return j; --d; continue; }
				if (is_p(t, ',') && d == 0) return j;
			}
		}

		/** The token range [a, b) without line breaks at either end. */
		void trim_range(size_t& a, size_t& b) const
		{
			while (a < b && toks[a].kind == Tok::Newline) ++a;
			while (b > a && toks[b - 1].kind == Tok::Newline) --b;
		}

		/** true when the bracket at token a closes exactly at b - 1 */
		bool encloses(size_t a, size_t b) const
		{
			if (b - a < 2 || !is_open(toks[a]) || !is_close(toks[b - 1])) return false;
			int d = 0;
			for (size_t j = a; j < b; ++j)
			{
				if (is_open(toks[j])) ++d;
				else if (is_close(toks[j]) && --d == 0) return j == b - 1;
			}
			return false;
		}

		/** Comma-separated item ranges of [a, b) at depth 0; a trailing comma is allowed. */
		std::vector<std::pair<size_t, size_t>> split_items(size_t a, size_t b)
		{
			std::vector<std::pair<size_t, size_t>> out;
			int d = 0; size_t s = a;
			for (size_t j = a; j <= b; ++j)
			{
				if (j < b && is_open(toks[j])) { ++d; continue; }
				if (j < b && is_close(toks[j])) { --d; continue; }
				if (j == b || (d == 0 && is_p(toks[j], ',')))
				{
					size_t x = s, y = j; trim_range(x, y);
					if (x < y) out.emplace_back(x, y);
					else if (j < b) error("expected a value", toks[j].start, toks[j].end);
					s = j + 1;
				}
			}
			return out;
		}

		/** One value from the token range [a, b) — a single token, a Tuple / List / Map literal, or an Expr. */
		Value classify(size_t a, size_t b, int nest = 0)
		{
			trim_range(a, b);
			const uint32_t vs = toks[a].start, ve = toks[b - 1].end;
			if (b == a + 1 && (toks[a].kind == Tok::Id || toks[a].kind == Tok::Num || toks[a].kind == Tok::Str || toks[a].kind == Tok::Path))
				return make_value(toks[a]);
			Value v; v.span = span(vs, ve); v.text = std::string(src.substr(vs, ve - vs));
			if (encloses(a, b) && !is_p(toks[a], '(') && nest >= k_max_value_depth)
			{
				error("lists and maps nest too deep", vs, ve);
				v.kind = ValueKind::Expr;
				return v;
			}
			if (encloses(a, b) && !is_p(toks[a], '('))
			{
				const bool map = is_p(toks[a], '{');
				if (map != is_p(toks[b - 1], '}')) { v.kind = ValueKind::Expr; return v; }
				v.kind = map ? ValueKind::Map : ValueKind::List;
				for (const auto& [x, y] : split_items(a + 1, b - 1))
				{
					if (!map) { v.items.push_back(classify(x, y, nest + 1)); continue; }
					const Token& k = toks[x];
					if (y - x < 3 || (k.kind != Tok::Id && k.kind != Tok::Str) || !is_p(toks[x + 1], ':'))
					{
						error("expected 'key: value' in a map", k.start, toks[y - 1].end);
						continue;
					}
					v.keys.push_back(k.text);
					v.items.push_back(classify(x + 2, y, nest + 1));
				}
				return v;
			}
			if (encloses(a, b))
			{
				// a Tuple when every item is a single number; otherwise the parentheses group an expression
				std::vector<Value> items;
				bool numbers = true;
				for (const auto& [x, y] : split_items(a + 1, b - 1))
				{
					if (y != x + 1 || toks[x].kind != Tok::Num) { numbers = false; break; }
					items.push_back(make_value(toks[x]));
				}
				if (numbers && !items.empty()) { v.kind = ValueKind::Tuple; v.items = std::move(items); return v; }
			}
			v.kind = ValueKind::Expr;
			return v;
		}

		/** '(' args ')' ; returns false when the statement must be dropped. `end` = end of the last consumed token. */
		bool parse_args(std::vector<Arg>& args, uint32_t& end)
		{
			const uint32_t lparen_at = peek().start;
			if (!expect('(')) { fail("expected '('", peek()); return false; }
			++depth;
			bool missing_close = false;
			uint32_t last_end = lparen_at + 1;
			for (;;)
			{
				const size_t before = p; skip_nl();
				const Token a = peek();
				if (is_p(a, ')')) break;
				// recovery: a new statement / block edge on a fresh line inside unclosed parens => the ')' is missing
				if (p > before && ((a.kind == Tok::Id && (is_p(peek(1), '=') || (peek(1).kind == Tok::Punct && peek(1).text == "->"))) || is_p(a, '}') || is_p(a, '{')))
				{
					error("missing ')'", toks[before - 1].start, toks[before - 1].end);
					p = before; missing_close = true; break;
				}
				Arg arg;
				const uint32_t arg_start = a.start;
				if (a.kind == Tok::Id && is_p(peek(1), ':')) { arg.key = a.text; arg.key_span = span(a.start, a.end); p += 2; skip_nl(); }
				const Token v = peek();
				// a value never starts with ',' ')' ':' '=' '@' '*' '}' ']' — only a single token, an opening bracket or
				// the first token of an expression
				if (v.kind == Tok::Newline || v.kind == Tok::Eof || v.kind == Tok::Block || (v.kind == Tok::Punct && !is_open(v)))
				{
					fail("expected a value", v); return false;
				}
				const size_t ve = value_end(p);
				if (ve == p) { fail("expected a value", v); return false; }
				const Token& last = toks[ve - 1];
				arg.value = classify(p, ve);
				p = ve;
				arg.span = span(arg_start, last.end);
				last_end = last.end;
				args.push_back(std::move(arg));
				const size_t b2 = p; skip_nl();
				if (expect(',')) continue;
				if (is_p(peek(), ')')) break;
				if (p > b2) { error("missing ')'", last.start, last.end); p = b2; missing_close = true; break; }
				fail("expected ',' or ')'", peek()); return false;
			}
			--depth;
			end = last_end;
			if (!missing_close) { end = peek().end; ++p; }
			return true;
		}

		bool parse_pos(Statement& st, uint32_t& end)
		{
			while (is_p(peek(), '@'))
			{
				const Token at = peek(); ++p;
				const Token name = peek(); ++p;
				if (name.text != "pos" || !expect('(')) { fail("expected @pos(x, y)", name); return false; }
				const Token x = peek(); ++p; expect(','); const Token y = peek(); ++p;
				const Token close = peek();
				if (!expect(')') || x.kind != Tok::Num || y.kind != Tok::Num) { fail("expected @pos(x, y)", at); return false; }
				double px = 0, py = 0;
				num::parse(x.text, px); num::parse(y.text, py);
				st.pos = std::make_pair(px, py);
				end = close.end;
			}
			return true;
		}

		/** optional verbatim body (0.4) */
		void parse_body(Statement& st, uint32_t& end)
		{
			if (peek().kind != Tok::Block) return;
			const Token& b = peek();
			st.body = b.text; st.body_span = span(b.body, b.body); st.body_indent = b.indent; end = b.end; ++p;
			// The closing """ stands alone on its line, so a block after a body opens on the next line:
			//   x = T() """ ... """   then   { children }
			if (peek().kind == Tok::Newline && is_p(peek(1), '{')) ++p;
		}

		/** optional '{' statements '}' */
		void parse_block(Statement& st, uint32_t& end)
		{
			if (!is_p(peek(), '{')) return;
			const Token open = peek(); ++p;
			// Every level recurses parse_scope -> parse_node -> parse_block (and later the converters and destructors):
			// two bytes of input per level must not overflow the stack.
			if (block_depth >= k_max_block_depth)
			{
				error("blocks nested too deeply (limit " + std::to_string(k_max_block_depth) + ")", open.start, open.end);
				int nest = 1;
				while (peek().kind != Tok::Eof)
				{
					if (is_p(peek(), '{')) ++nest;
					else if (is_p(peek(), '}') && --nest == 0) { end = peek().end; ++p; return; }
					++p;
				}
				return;
			}
			++block_depth;
			parse_scope(st.children, false);
			--block_depth;
			if (is_p(peek(), '}')) { end = peek().end; ++p; }
			else error("missing '}' (block opened here)", open.start, open.end);
		}

		void finish(std::vector<Statement>& out, Statement&& st, const Token& first, uint32_t end)
		{
			st.span = span(first.start, end);
			// The `##` lines directly above, top to bottom; a blank line in between detaches them
			std::vector<const std::string*> above;
			for (uint32_t l = st.span.line; l > 1;)
			{
				const auto it = doc_lines.find(--l);
				if (it == doc_lines.end()) break;
				above.push_back(&it->second);
			}
			for (size_t k = above.size(); k-- > 0;) { st.doc += *above[k]; if (k) st.doc += '\n'; }
			if (st.kind == StatementKind::Node)
				for (const Statement& o : out)
					if (o.kind == StatementKind::Node && o.name == st.name) { error("duplicate node name '" + st.name + "'", first.start, first.end); break; }
			out.push_back(std::move(st));
			if (!end_of_line() && !is_p(peek(), '}')) fail("expected end of line", peek());
		}

		void parse_node(std::vector<Statement>& out, bool named)
		{
			const Token t = peek();
			Statement st;
			Token type_tok = t;
			if (named)
			{
				++p; ++p;   // name '='
				type_tok = peek();
				if (type_tok.kind != Tok::Id) { fail("expected a node type", type_tok); return; }
				st.name = t.text; st.name_span = span(t.start, t.end);
			}
			else st.kind = StatementKind::Anonymous;
			++p;
			st.type = type_tok.text; st.type_span = span(type_tok.start, type_tok.end);
			uint32_t end = type_tok.end;
			// A named node may omit `()` when a body or a block follows: `Locals = section { ... }`
			if (is_p(peek(), '(')) { if (!parse_args(st.args, end)) return; }
			else if (named && peek().kind != Tok::Block && !is_p(peek(), '{')) { fail("expected '('", peek()); return; }
			if (parse_pos(st, end)) { parse_body(st, end); parse_block(st, end); }   // a bad @pos keeps the node (the rest of the line is skipped)
			finish(out, std::move(st), t, end);
		}

		/** from -> to [ (args) ] [ { block } ] */
		void parse_edge(std::vector<Statement>& out)
		{
			const Token from = peek(); p += 2;
			const Token to = peek();
			if (to.kind != Tok::Id) { fail("expected a target after '->'", to); return; }
			++p;
			Statement st;
			st.kind = StatementKind::Edge;
			st.name = from.text; st.name_span = span(from.start, from.end);
			st.to = to.text; st.to_span = span(to.start, to.end);
			uint32_t end = to.end;
			if (is_p(peek(), '(')) { if (!parse_args(st.args, end)) return; }
			parse_body(st, end);
			parse_block(st, end);
			finish(out, std::move(st), from, end);
		}
	};

	void json_str(std::string& out, std::string_view s)
	{
		out += '"';
		for (const char c : s)
		{
			switch (c)
			{
			case '"': out += "\\\""; break;
			case '\\': out += "\\\\"; break;
			case '\n': out += "\\n"; break;
			case '\t': out += "\\t"; break;
			case '\r': out += "\\r"; break;
			default:
				if (static_cast<unsigned char>(c) < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); out += b; }
				else out += c;
			}
		}
		out += '"';
	}
	const char* kind_name(ValueKind k)
	{
		switch (k)
		{
		case ValueKind::Number: return "number"; case ValueKind::String: return "string"; case ValueKind::Bool: return "bool";
		case ValueKind::Expr: return "expr"; case ValueKind::Tuple: return "tuple"; case ValueKind::List: return "list";
		case ValueKind::Map: return "map"; case ValueKind::Path: return "path"; default: return "ident";
		}
	}
	/** 0.4 kinds dump as before (`kind`, `text`); composites add `items`, a Map also `keys` (0.5). */
	void json_value(std::string& out, const Value& v)
	{
		out += "{\"kind\":\""; out += kind_name(v.kind); out += "\",\"text\":"; json_str(out, v.text);
		if (v.is_composite())
		{
			out += ",\"items\":[";
			for (size_t i = 0; i < v.items.size(); ++i) { if (i) out += ','; json_value(out, v.items[i]); }
			out += ']';
			if (v.kind == ValueKind::Map)
			{
				out += ",\"keys\":[";
				for (size_t i = 0; i < v.keys.size(); ++i) { if (i) out += ','; json_str(out, v.keys[i]); }
				out += ']';
			}
		}
		out += '}';
	}
}

bool Document::has_errors() const { return std::any_of(diags.begin(), diags.end(), [](const Diag& d) { return d.error; }); }

const Statement* Document::find(std::string_view name) const
{
	for (const Statement& s : statements) if (s.name == name) return &s;
	return nullptr;
}

namespace
{
	/** Parses a first line `#! nodelang M.m [dialect]`. Returns false (with `why`) when malformed. */
	bool parse_header_line(std::string_view line, version_header& h, std::string& why)
	{
		size_t i = 2;
		auto skip_ws = [&] { while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i; };
		auto number = [&](int& out) -> bool
		{
			const size_t s = i; long v = 0;
			while (i < line.size() && is_digit(line[i])) { v = v * 10 + (line[i] - '0'); if (v > 100000) v = 100000; ++i; }
			out = int(v);
			return i > s;
		};
		skip_ws();
		if (line.substr(i, 8) != "nodelang" || (i + 8 < line.size() && line[i + 8] != ' ' && line[i + 8] != '\t')) { why = "malformed header: expected '#! nodelang <major>.<minor> [dialect]'"; return false; }
		i += 8; skip_ws();
		if (!number(h.major) || i >= line.size() || line[i] != '.') { why = "malformed header: expected a version like 0.4"; return false; }
		++i;
		if (!number(h.minor) || (i < line.size() && line[i] != ' ' && line[i] != '\t')) { why = "malformed header: expected a version like 0.4"; return false; }
		skip_ws();
		const size_t ds = i;
		while (i < line.size() && line[i] != ' ' && line[i] != '\t') ++i;
		h.dialect = std::string(line.substr(ds, i - ds));
		bool ok = true, seg_start = true;
		for (const char c : h.dialect)
		{
			if (c == '.') { if (seg_start) ok = false; seg_start = true; continue; }
			if (seg_start ? !id_start(c) : !id_char(c)) ok = false;
			seg_start = false;
		}
		if (!h.dialect.empty() && (seg_start || !ok)) { why = "malformed header: the dialect must be an identifier with optional dots"; return false; }
		skip_ws();
		// API 2.3: an optional dialect version after the dialect, `#! nodelang 0.4 animantis 2`. The grammar version
		// (M.m) says how to read the text, the dialect version what the dialect means by it.
		if (!h.dialect.empty() && i < line.size() && is_digit(line[i]))
		{
			if (!number(h.dialect_version) || h.dialect_version < 1 || (i < line.size() && line[i] != ' ' && line[i] != '\t'))
			{
				why = "malformed header: the dialect version must be a whole number from 1, e.g. '#! nodelang 0.4 " + h.dialect + " 1'";
				return false;
			}
			skip_ws();
		}
		if (i < line.size()) { why = h.dialect_version ? "malformed header: unexpected text after the dialect version" : "malformed header: unexpected text after the dialect"; return false; }
		h.present = true; h.line = 1;
		return true;
	}
}

const char* diag_code_id(DiagCode code)
{
	switch (code)
	{
	case DiagCode::header: return "NL0001";
	case DiagCode::unterminated: return "NL0002";
	case DiagCode::unexpected_char: return "NL0003";
	case DiagCode::grammar: return "NL0004";
	}
	return "NL0004";
}

Document parse(std::string_view utf8)
{
	Document doc;
	// A UTF-8 BOM (Windows editors) is not text; the header may follow it.
	const size_t bom = utf8.substr(0, 3) == "\xEF\xBB\xBF" ? 3 : 0;
	if (utf8.substr(bom, 2) == "#!")
	{
		size_t e = utf8.find('\n'); if (e == std::string_view::npos) e = utf8.size();
		const size_t le = (e > bom && utf8[e - 1] == '\r') ? e - 1 : e;
		version_header h; std::string why;
		std::string msg;
		if (!parse_header_line(utf8.substr(bom, le - bom), h, why)) msg = why;
		else if (h.major > supported_major || (h.major == supported_major && h.minor > supported_minor))
			msg = "unsupported NodeLang version " + std::to_string(h.major) + "." + std::to_string(h.minor) + " (this parser supports up to " + std::to_string(supported_major) + "." + std::to_string(supported_minor) + ")";
		if (!msg.empty())
		{
			Span sp; sp.start = uint32_t(bom); sp.end = uint32_t(std::max<size_t>(le, bom + 1)); sp.line = 1; sp.column = 1;
			doc.diags.push_back({ true, std::move(msg), sp, DiagCode::header });
			if (h.present) doc.header = std::move(h);
		return doc;
	}

		doc.header = std::move(h);
	}
	Parser(utf8, doc, uint32_t(bom)).run();
	return doc;
}

namespace
{
	/** 0.5 formatter: an opening bracket keeps one space after `key:`, `,` and the NLX word operators, so
	 *  `when: (a or b) and not (c)` and `[(0, 1), (1, 0)]` stay readable. `Type(` and `@pos(` take none; `{` and an
	 *  edge's `(` are handled by the caller. */
	bool keeps_space_before_opener(const std::string& out)
	{
		size_t e = out.size(); while (e > 0 && out[e - 1] == ' ') --e;
		if (e == 0) return false;
		const char last = out[e - 1];
		if (last == ':' || last == ',') return true;
		if (std::strchr("<>!+-*/%", last)) return true;   // an expression operator; '=' (assignment) keeps the 0.4 rule
		size_t b = e; while (b > 0 && id_char(out[b - 1])) --b;
		const std::string_view word(out.data() + b, e - b);
		return (b == 0 || !id_char(out[b - 1])) && (word == "and" || word == "or" || word == "not" || word == "in");
	}
}

std::string format_document(std::string_view utf8)
{
	// A leading BOM is kept as is and the text after it is formatted (the header line must not see it).
	if (utf8.substr(0, 3) == "\xEF\xBB\xBF") return std::string(utf8.substr(0, 3)) + format_document(utf8.substr(3));
	auto trim_right = [](std::string_view line) { while (!line.empty() && (line.back() == ' ' || line.back() == '\t' || line.back() == '\r')) line.remove_suffix(1); return line; };
	// One header line in canonical spacing. The indent is kept as written (structure is the author's), and the rules
	// match how every project file is written: `name = Type(a: 1, b: 2)`, one space before `{` (`inputs {`,
	// `graph(output: Pose) {`), and one space before an edge's argument list (`A -> B (when: x)`).
	auto header = [](std::string_view line)
	{
		const size_t first = line.find_first_not_of(" \t"); if (first == std::string_view::npos || line[first] == '#') return std::string(line);
		// quote: the open string's delimiter, '"' for NodeLang or '\'' for an NLX string token (one token in GRAMMAR.md, kept verbatim).
		std::string out(line.substr(0, first)); char quote = 0; bool space_pending = false, edge = false; int depth = 0;
		auto space = [&out, first]() { if (out.size() > first && out.back() != ' ') out.push_back(' '); };
		auto trim = [&out, first]() { while (out.size() > first && out.back() == ' ') out.pop_back(); };
		for (size_t i = first; i < line.size(); ++i)
		{
			const char c = line[i];
			if (quote) { out += c; if (c == '\\' && i + 1 < line.size()) out += line[++i]; else if (c == quote) quote = 0; continue; }
			if (c == '"' || c == '\'') { if (space_pending) space(); space_pending = false; quote = c; out += c; continue; }
			if (c == '#') { space(); out.append(line.substr(i)); break; }
			if (c == ' ' || c == '\t') { space_pending = true; continue; }
			const bool arrow = c == '-' && i + 1 < line.size() && line[i + 1] == '>';
			const bool comparison = c == '=' && ((i + 1 < line.size() && line[i + 1] == '=') || (!out.empty() && std::strchr("=!<>", out.back())));
			if (arrow || (c == '=' && !comparison))
			{
				space(); out.append(arrow ? "->" : "="); out += ' '; space_pending = false;
				if (arrow) { ++i; if (depth == 0) edge = true; }
				continue;
			}
			if (c == ',' || c == ':') { trim(); out += c; out += ' '; space_pending = false; continue; }
			if (c == ')' || c == '}' || c == ']') { trim(); out += c; space_pending = false; if (depth > 0) --depth; continue; }
			if (c == '(' || c == '{' || c == '[')
			{
				const bool spaced = c == '{' || (c == '(' && depth == 0 && edge) || keeps_space_before_opener(out);
				if (c == '(' && depth == 0) edge = false;   // only the edge's own list: a later `@pos(` keeps the 0.4 rule
				trim(); if (spaced) space();
				out += c; space_pending = false; ++depth; continue;
			}
			if (space_pending && out.size() > first && out.back() != ' ' && out.back() != '(' && out.back() != '{' && out.back() != '[') space();
			space_pending = false; out += c;
		}
		while (out.size() > first && out.back() == ' ') out.pop_back();
		return out;
	};
	// A body opens at `"""` outside a string and before any comment (`# bodies use """` is a comment).
	auto opens_body = [](std::string_view line)
	{
		char quote = 0;
		for (size_t i = 0; i < line.size(); ++i)
		{
			const char c = line[i];
			if (quote) { if (c == '\\') ++i; else if (c == quote) quote = 0; continue; }
			if (c == '#') return false;
			if (c == '"') { if (line.substr(i, 3) == "\"\"\"") return true; quote = c; }
			else if (c == '\'') quote = c;
		}
		return false;
	};
	// Keep the file's line ending (the first line decides) and copy body lines byte for byte.
	const size_t first_nl = utf8.find('\n');
	const char* eol = first_nl != std::string_view::npos && first_nl > 0 && utf8[first_nl - 1] == '\r' ? "\r\n" : "\n";
	std::string out; bool in_body = false;
	for (size_t pos = 0; pos < utf8.size();)
	{
		const size_t end = utf8.find('\n', pos); const bool nl = end != std::string_view::npos;
		std::string_view raw = utf8.substr(pos, (nl ? end : utf8.size()) - pos);
		if (!raw.empty() && raw.back() == '\r') raw.remove_suffix(1);
		const std::string_view line = trim_right(raw);
		const size_t first = line.find_first_not_of(" \t"); const std::string_view stripped = line.substr(first == std::string_view::npos ? line.size() : first);
		if (in_body) { const bool fence = stripped == "\"\"\""; out.append(fence ? line : raw); if (fence) in_body = false; }
		else { out += header(line); if (opens_body(line)) in_body = true; }
		if (!nl) break;
		out += eol;
		pos = end + 1;
	}
	return out;
}

static void json_statements(std::string& o, const std::vector<Statement>& sts)
{
	o += '[';
	for (size_t i = 0; i < sts.size(); ++i)
	{
		const Statement& s = sts[i];
		if (i) o += ',';
		o += "{\"kind\":\""; o += s.kind == StatementKind::Edge ? "edge" : s.kind == StatementKind::Anonymous ? "anon" : "node"; o += "\"";
		o += ",\"name\":"; json_str(o, s.name); o += ",\"type\":"; json_str(o, s.type); o += ",\"to\":"; json_str(o, s.to);
		o += ",\"line\":" + std::to_string(s.span.line) + ",\"args\":[";
		for (size_t j = 0; j < s.args.size(); ++j)
		{
			if (j) o += ',';
			o += "{\"key\":"; json_str(o, s.args[j].key); o += ",\"value\":"; json_value(o, s.args[j].value); o += '}';
		}
		o += "],\"pos\":";
		if (s.pos) o += "[" + num::general(s.pos->first, 6) + "," + num::general(s.pos->second, 6) + "]"; else o += "null";
		o += ",\"body\":";
		if (s.body) { json_str(o, *s.body); o += ",\"body_line\":" + std::to_string(s.body_span.line); } else o += "null";
		if (!s.doc.empty()) { o += ",\"doc\":"; json_str(o, s.doc); }   // 0.5: only when present, so 0.4 goldens stay
		o += ",\"children\":";
		json_statements(o, s.children);
		o += '}';
	}
	o += ']';
}

std::string to_json(const Document& doc, bool with_messages)
{
	std::string o = "{";
	if (doc.header.present)
	{
		o += "\"header\":{\"major\":" + std::to_string(doc.header.major) + ",\"minor\":" + std::to_string(doc.header.minor) + ",\"dialect\":";
		json_str(o, doc.header.dialect);
		if (doc.header.dialect_version) o += ",\"dialect_version\":" + std::to_string(doc.header.dialect_version);
		o += "},";
	}
	o += "\"statements\":";
	json_statements(o, doc.statements);
	o += ",\"outputs\":[";
	for (size_t i = 0; i < doc.outputs.size(); ++i)
	{
		if (i) o += ',';
		o += "{\"source\":"; json_str(o, doc.outputs[i].source.text); o += ",\"pin\":"; json_str(o, doc.outputs[i].pin); o += '}';
	}
	o += "],\"params\":[";
	for (size_t i = 0; i < doc.params.size(); ++i)
	{
		const ParamDecl& d = doc.params[i];
		if (i) o += ',';
		o += "{\"name\":"; json_str(o, d.name); o += ",\"type\":"; json_value(o, d.type); o += ",\"value\":";
		if (d.value) json_value(o, *d.value); else o += "null";
		o += '}';
	}
	auto pins = [&](const char* key, const std::vector<PinDecl>& v)
	{
		o += "],\""; o += key; o += "\":[";
		for (size_t i = 0; i < v.size(); ++i)
		{
			if (i) o += ',';
			o += "{\"name\":"; json_str(o, v[i].name); o += ",\"type\":"; json_value(o, v[i].type); o += ",\"label\":"; json_str(o, v[i].label); o += '}';
		}
	};
	pins("inputs", doc.input_pins);
	pins("outputPins", doc.output_pins);
	o += "],\"diags\":[";
	for (size_t i = 0; i < doc.diags.size(); ++i)
	{
		if (i) o += ',';
		o += "{\"line\":" + std::to_string(doc.diags[i].span.line) + ",\"error\":" + (doc.diags[i].error ? "true" : "false");
		if (with_messages) { o += ",\"message\":"; json_str(o, doc.diags[i].message); }
		o += '}';
	}
	o += "]}";
	return o;
}

namespace write
{
	bool is_number(std::string_view s) { return NODELANG_NAMESPACE::is_number(s); }

	bool is_ident(std::string_view s)
	{
		if (s.empty() || !id_start(s[0]) || s.back() == '-') return false;
		for (const char c : s) if (!id_char(c) && c != '-') return false;
		return s != "true" && s != "false" && s != "output" && s != "input" && s != "param" && s != "_";
	}

	std::string sanitize_ident(std::string_view label)
	{
		std::string r;
		for (const char c : label) if (id_char(c)) r += c;
		if (r.empty() || !id_start(r[0])) r = "_" + r;
		return r;
	}

	std::string quote(std::string_view s)
	{
		std::string r = "\"";
		for (const char c : s)
		{
			if (c == '"' || c == '\\') { r += '\\'; r += c; }
			else if (c == '\n') r += "\\n";
			else if (c == '\t') r += "\\t";
			else if (c == '\r') r += "\\r";   // A CR survives the round trip (it used to be written raw)
			else r += c;
		}
		return r + "\"";
	}

	std::string trim_float_zeros(std::string_view in)
	{
		std::string out; out.reserve(in.size());
		bool quoted = false;
		for (size_t i = 0; i < in.size();)
		{
			const char c = in[i];
			// An escaped character inside quotes (\" \\) never toggles the quote state
			if (quoted && c == '\\' && i + 1 < in.size()) { out += c; out += in[i + 1]; i += 2; continue; }
			if (c == '"') quoted = !quoted;
			const bool num_start = !quoted && is_digit(c) && (i == 0 || !id_char(in[i - 1]));
			if (!num_start) { out += c; ++i; continue; }
			size_t j = i; while (j < in.size() && is_digit(in[j])) ++j;
			if (j < in.size() && in[j] == '.' && j + 1 < in.size() && is_digit(in[j + 1]))
			{
				size_t k = j + 1; while (k < in.size() && is_digit(in[k])) ++k;
				if (k < in.size() && id_char(in[k])) { out.append(in.substr(i, k - i)); i = k; continue; }
				size_t e = k; while (e > j + 1 && in[e - 1] == '0') --e;
				out.append(in.substr(i, j - i));
				if (e > j + 1) out.append(in.substr(j, e - j));
				i = k; continue;
			}
			out.append(in.substr(i, j - i)); i = j;
		}
		return out;
	}
}
}

// NLX (nlx.hpp): the compiler is compiled in this translation unit. The runtime half (environment identity and VM) joins
// it unless the host builds nlx_runtime.cpp into another binary (a separate runtime module sets
// NODELANG_SPLIT_RUNTIME in the binary that holds the compiler).
#include "nlx.cpp"
#ifndef NODELANG_SPLIT_RUNTIME
#include "nlx_runtime.cpp"
#endif

// Graph analysis (nodelang.hpp `analyze`); uses the NLX parser above.
#include "analysis.cpp"
