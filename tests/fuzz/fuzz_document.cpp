// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// libFuzzer target for the document parser, the formatter and the graph analysis (CMake: -DNODELANG_FUZZ=ON, Clang).
// Any input: no crash, every span inside the input (or one byte past its end: a diagnostic at the end of the input,
// the rule tests/run_tests.cpp checks too). An input without errors: its formatted text parses without errors
// and formats to itself.
#include "../../src/nodelang.cpp"   // the whole library in this translation unit, so all of it is instrumented

#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

namespace
{
	void require(bool condition) { if (!condition) std::abort(); }

	void require_inside(const nodelang::Span& span, size_t size) { require(span.start <= span.end && span.end <= size + 1); }

	void require_inside(const nodelang::Statement& statement, size_t size)
	{
		require_inside(statement.span, size);
		require_inside(statement.name_span, size);
		for (const nodelang::Arg& arg : statement.args) require_inside(arg.span, size);
		for (const nodelang::Statement& child : statement.children) require_inside(child, size);
	}
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
	const std::string_view text(reinterpret_cast<const char*>(data), size);
	const nodelang::Document doc = nodelang::parse(text);
	for (const nodelang::Diag& diag : doc.diags) require_inside(diag.span, size);
	for (const nodelang::Statement& statement : doc.statements) require_inside(statement, size);

	const nodelang::Analysis analysis = nodelang::analyze(doc, text);
	for (const nodelang::Reference& ref : analysis.refs) require_inside(ref.span, size);
	(void)nodelang::analysis_json(doc, analysis);
	(void)nodelang::to_json(doc, true);

	const std::string formatted = nodelang::format_document(text);
	if (!doc.has_errors())
	{
		require(!nodelang::parse(formatted).has_errors());
		require(nodelang::format_document(formatted) == formatted);
	}
	return 0;
}
