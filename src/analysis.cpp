// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// Graph analysis for tools: ids and references under the grammar's scope rules (nodelang.hpp `analyze`).
// Included only by nodelang.cpp, after nlx.cpp (one translation unit; uses its json helpers and the NLX parser).

#include <algorithm>
#include <memory>

namespace NODELANG_NAMESPACE
{
namespace
{
	struct Scope
	{
		const Scope* parent = nullptr;
		std::vector<std::pair<std::string, std::string>> names;  // declaration order; the first declaration wins

		void declare(const std::string& name, const std::string& id)
		{
			if (name.empty()) return;
			for (const auto& entry : names) if (entry.first == name) return;
			names.emplace_back(name, id);
		}
		/** Innermost id for `name`, skipping `except` so a node never refers to itself. */
		const std::string* resolve(std::string_view name, const std::string& except) const
		{
			for (const auto& entry : names) if (entry.first == name && entry.second != except) return &entry.second;
			return parent ? parent->resolve(name, except) : nullptr;
		}
	};

	/** Byte offset -> line/column (1-based), for names found inside expression text. */
	struct LineMap
	{
		std::vector<uint32_t> starts{ 0 };
		explicit LineMap(std::string_view text)
		{
			for (uint32_t i = 0; i < text.size(); ++i) if (text[i] == '\n') starts.push_back(i + 1);
		}
		Span at(uint32_t offset, uint32_t length) const
		{
			const auto it = std::upper_bound(starts.begin(), starts.end(), offset);
			const uint32_t line = static_cast<uint32_t>(it - starts.begin());
			Span s;
			s.start = offset;
			s.end = offset + length;
			s.line = line;
			s.column = offset - starts[line - 1] + 1;
			return s;
		}
		uint32_t line_of(uint32_t offset) const
		{
			return static_cast<uint32_t>(std::upper_bound(starts.begin(), starts.end(), offset) - starts.begin());
		}
	};

	struct Analyzer
	{
		const Document& doc;
		std::string_view text;
		LineMap lines;
		Analysis out;
		std::vector<std::string> seen;
		std::vector<std::pair<std::string, std::string>> inputs;  // input name -> id

		struct Pending
		{
			const Statement* statement;
			std::vector<uint32_t> path;
			std::string id;         // empty for an edge statement
			std::string block;      // the enclosing block's id (empty at file level)
			Scope* scope;           // where the statement is written
			Scope* inner;           // its own block scope, if any
		};
		std::vector<Pending> pending;
		std::vector<std::unique_ptr<Scope>> scopes;

		Analyzer(const Document& d, std::string_view t) : doc(d), text(t), lines(t) {}

		std::string unique(const std::string& base)
		{
			std::string id = base;
			for (int n = 2; std::find(seen.begin(), seen.end(), id) != seen.end(); ++n) id = base + "#" + std::to_string(n);
			seen.push_back(id);
			return id;
		}

		Scope* new_scope(Scope* parent)
		{
			scopes.push_back(std::make_unique<Scope>());
			scopes.back()->parent = parent;
			return scopes.back().get();
		}

		uint32_t end_line(const Statement& s) const { return s.span.end > s.span.start ? lines.line_of(s.span.end - 1) : s.span.line; }

		void place(const std::vector<Statement>& statements, Scope* scope, const std::string& block, std::vector<uint32_t> path)
		{
			for (uint32_t i = 0; i < statements.size(); ++i)
			{
				const Statement& st = statements[i];
				path.push_back(i);
				if (st.kind == StatementKind::Edge)
				{
					pending.push_back({ &st, path, {}, block, scope, nullptr });
					path.pop_back();
					continue;
				}
				const std::string& label = st.name.empty() ? st.type : st.name;
				const std::string id = unique(block.empty() ? label : block + "/" + label);
				const bool is_block = !st.children.empty();
				out.nodes.push_back({ id, is_block ? "block" : "node", path, st.span, st.name.empty() ? st.type_span : st.name_span, end_line(st) });
				scope->declare(st.name, id);
				Scope* inner = is_block ? new_scope(scope) : nullptr;
				pending.push_back({ &st, path, id, block, scope, inner });
				if (inner)
				{
					place(st.children, inner, id, path);
					// An anonymous section (`inputs { }`) groups file-level names: they stay visible beside it.
					if (st.name.empty()) for (const auto& entry : inner->names) scope->declare(entry.first, entry.second);
				}
				path.pop_back();
			}
		}

		std::string any_node(const std::string& block, const Statement& st)
		{
			const std::string id = block + "/*";
			if (std::find(seen.begin(), seen.end(), id) == seen.end())
			{
				seen.push_back(id);
				out.nodes.push_back({ id, "any", {}, st.name_span, st.name_span, st.name_span.line });
			}
			return id;
		}

		const std::string* reference(std::string_view text_value, const Scope& scope, const std::string& except) const
		{
			const size_t dot = text_value.find('.');
			const std::string_view head = text_value.substr(0, dot);
			if (head == "input" && dot != std::string_view::npos)
			{
				const std::string_view pin = text_value.substr(dot + 1);
				for (const auto& entry : inputs) if (entry.first == pin) return &entry.second;
				return nullptr;
			}
			return scope.resolve(head, except);
		}

		/** Every name an expression reads, through the NLX lexer and parser (so `a-b` is two names). */
		void reads(const Value& v, std::string_view source, uint32_t source_offset, const Scope& scope, const std::string& target,
			const std::vector<uint32_t>& statement)
		{
			nlx::environment env;
			env.dollar_names = true;
			env.word_compare_aliases = true;
			nlx::ast tree;
			std::vector<nlx::diagnostic> diags;
			if (!nlx::parse(source, env, tree, diags)) return;
			(void)v;
			for (const nlx::ast_node& n : tree.nodes)
			{
				if (n.kind != nlx::node_kind::name) continue;
				const std::string* id = scope.resolve(n.text, target);
				if (!id) continue;
				out.refs.push_back({ RefKind::Read, *id, target, {}, n.text, statement, lines.at(source_offset + n.where.offset, n.where.length), Span{} });
			}
		}

		/** Where an expression value's text starts in the document (its span, past any leading space or quote). */
		uint32_t text_offset(const Value& v) const
		{
			const std::string_view whole = text.substr(v.span.start, v.span.end - v.span.start);
			const size_t at = whole.find(v.text);
			return v.span.start + static_cast<uint32_t>(at == std::string_view::npos ? 0 : at);
		}

		void wire(const Value& v, const std::string& key, const Scope& scope, const std::string& node, const std::vector<uint32_t>& statement)
		{
			switch (v.kind)
			{
			case ValueKind::Ident:
				if (const std::string* id = reference(v.text, scope, node)) out.refs.push_back({ RefKind::Wire, *id, node, key, v.text, statement, v.span, Span{} });
				else if (v.text.rfind("input.", 0) == 0) out.unresolved.push_back({ v.text, statement, v.span });
				break;
			case ValueKind::Expr:
				reads(v, v.text, text_offset(v), scope, node, statement);
				break;
			case ValueKind::Tuple: case ValueKind::List: case ValueKind::Map:
				for (size_t i = 0; i < v.items.size(); ++i)
					wire(v.items[i], i < v.keys.size() && !v.keys[i].empty() ? (key.empty() ? v.keys[i] : key + "." + v.keys[i]) : key, scope, node, statement);
				break;
			default: break;
			}
		}

		void run()
		{
			Scope* file = new_scope(nullptr);
			for (const ParamDecl& p : doc.params)
			{
				const std::string id = unique("param:" + p.name);
				out.nodes.push_back({ id, "param", {}, p.span, p.span, p.span.line });
				file->declare(p.name, id);
			}
			for (const PinDecl& p : doc.input_pins)
			{
				const std::string id = unique("input:" + p.name);
				out.nodes.push_back({ id, "input", {}, p.span, p.span, p.span.line });
				inputs.emplace_back(p.name, id);
			}
			place(doc.statements, file, {}, {});

			for (const Pending& p : pending)
			{
				const Statement& st = *p.statement;
				// A block's own args name its children first (`state_machine(entry: Idle)`).
				const Scope& scope = p.inner ? *p.inner : *p.scope;
				if (st.kind == StatementKind::Edge)
				{
					const std::string* from = st.name == "*" ? nullptr : scope.resolve(st.name, {});
					std::string any;
					if (st.name == "*") any = any_node(p.block, st);
					const std::string* to = scope.resolve(st.to, {});
					if (!from && st.name != "*") out.unresolved.push_back({ st.name, p.path, st.name_span });
					if (!to) out.unresolved.push_back({ st.to, p.path, st.to_span });
					if ((from || !any.empty()) && to) out.refs.push_back({ RefKind::Edge, from ? *from : any, *to, {}, st.to, p.path, st.to_span, from ? st.name_span : Span{} });
					// The condition reads names; the read lands on the block that owns the transition.
					if (!p.block.empty())
						for (const Arg& a : st.args)
						{
							if (a.value.kind == ValueKind::Expr) reads(a.value, a.value.text, text_offset(a.value), scope, p.block, p.path);
							// 0.3/0.4 files quote the condition: the same expression inside quotes.
							else if (a.value.kind == ValueKind::String && a.key == "when") reads(a.value, a.value.text, a.value.span.start + 1, scope, p.block, p.path);
						}
					continue;
				}
				for (const Arg& a : st.args) wire(a.value, a.key, scope, p.id, p.path);
			}

			for (const Output& o : doc.outputs)
			{
				const std::string id = unique("output:" + (o.pin.empty() ? o.source.text : o.pin));
				out.nodes.push_back({ id, "output", {}, o.span, o.span, o.span.line });
				Scope& file_scope = *scopes.front();
				if (const std::string* src = reference(o.source.text, file_scope, id)) out.refs.push_back({ RefKind::Wire, *src, id, {}, o.source.text, {}, o.source.span, Span{} });
			}
		}
	};

	void json_span(std::string& o, const Span& s)
	{
		o += "{\"line\":" + std::to_string(s.line) + ",\"column\":" + std::to_string(s.column) + ",\"length\":" + std::to_string(s.end >= s.start ? s.end - s.start : 0) + "}";
	}

	void json_path(std::string& o, const std::vector<uint32_t>& path)
	{
		o += '[';
		for (size_t i = 0; i < path.size(); ++i) { if (i) o += ','; o += std::to_string(path[i]); }
		o += ']';
	}
}

Analysis analyze(const Document& doc, std::string_view utf8)
{
	Analyzer a(doc, utf8);
	a.run();
	return std::move(a.out);
}

std::string analysis_json(const Document& doc, const Analysis& analysis)
{
	std::string o = "{\"schema\":\"nodelang.graph/1\",\"dump\":";
	o += to_json(doc, true);
	o += ",\"nodes\":[";
	for (size_t i = 0; i < analysis.nodes.size(); ++i)
	{
		const AnalysisNode& n = analysis.nodes[i];
		if (i) o += ',';
		o += "{\"id\":"; json_str(o, n.id); o += ",\"kind\":"; json_str(o, n.kind); o += ",\"path\":"; json_path(o, n.path);
		o += ",\"span\":"; json_span(o, n.span); o += ",\"name\":"; json_span(o, n.name_span);
		o += ",\"endLine\":" + std::to_string(n.end_line) + '}';
	}
	o += "],\"refs\":[";
	for (size_t i = 0; i < analysis.refs.size(); ++i)
	{
		const Reference& r = analysis.refs[i];
		if (i) o += ',';
		o += "{\"kind\":\""; o += r.kind == RefKind::Wire ? "wire" : r.kind == RefKind::Edge ? "edge" : "read"; o += "\",\"source\":";
		json_str(o, r.source); o += ",\"target\":"; json_str(o, r.target); o += ",\"key\":"; json_str(o, r.key); o += ",\"name\":"; json_str(o, r.name);
		o += ",\"statement\":"; json_path(o, r.statement); o += ",\"span\":"; json_span(o, r.span);
		if (r.kind == RefKind::Edge && r.from_span.end > r.from_span.start) { o += ",\"fromSpan\":"; json_span(o, r.from_span); }
		o += '}';
	}
	o += "],\"unresolved\":[";
	for (size_t i = 0; i < analysis.unresolved.size(); ++i)
	{
		const Unresolved& u = analysis.unresolved[i];
		if (i) o += ',';
		o += "{\"name\":"; json_str(o, u.name); o += ",\"statement\":"; json_path(o, u.statement); o += ",\"span\":"; json_span(o, u.span); o += '}';
	}
	o += "]}";
	return o;
}
}
