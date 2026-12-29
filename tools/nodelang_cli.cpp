// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// nodelang <file.ng> [--no-messages] | nodelang graph --json <file.ng|-> | nodelang fmt [--check] <file>... | nodelang fmt -
// | nodelang check --json <file>...
//
// Contract: stdout carries only the result (JSON or formatted text), stderr only human messages. Exit 0 ok, 1 the
// input has errors (the result is still printed), 2 usage or I/O failure. `-` reads the text from stdin. Diagnostic
// messages are in the dump by default; --messages is accepted and changes nothing, --no-messages leaves them out (the
// corpus goldens' old form).
//
// Paths reach the file system as UTF-16 on Windows (wmain), so non-ASCII folders open whatever the ANSI code page;
// file names are printed as UTF-8. A leading UTF-8 BOM is not text: the dump and check modes skip it, fmt keeps it.
// Check --json codes come from the parser (nodelang::Diag::code), not from the message text.
#include "nodelang/nodelang.hpp"

#include <cstdio>
#include <iostream>
#include <iterator>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace
{
	namespace fs = std::filesystem;

	struct Arg
	{
		std::string text;   // UTF-8
		fs::path path;      // native (UTF-16 on Windows)
	};

	bool read(const fs::path& path, std::string& out)
	{
		std::ifstream f(path, std::ios::binary);
		if (!f) return false;
		std::stringstream ss; ss << f.rdbuf(); out = ss.str();
		return true;
	}
	/** `-` is stdin (read whole, binary). */
	bool read_input(const Arg& arg, std::string& out)
	{
		if (arg.text != "-") return read(arg.path, out);
		std::ios::sync_with_stdio(false);
		out.assign(std::istreambuf_iterator<char>(std::cin), std::istreambuf_iterator<char>());
		return !std::cin.bad();
	}

	std::string_view without_bom(std::string_view s) { return s.substr(0, 3) == "\xEF\xBB\xBF" ? s.substr(3) : s; }
	std::string esc(std::string_view text)
	{
		std::string out;
		for (const char c : text) { if (c == '"' || c == '\\') out.push_back('\\'); if (c == '\n') out += "\\n"; else if (c == '\r') out += "\\r"; else if (c == '\t') out += "\\t"; else out.push_back(c); }
		return out;
	}

	int run(const std::vector<Arg>& args)
	{
		const size_t argc = args.size();
		auto is = [&](size_t i, const char* word) { return i < argc && args[i].text == word; };
		if (argc < 2) { std::fprintf(stderr, "usage: nodelang <file.ng|-> [--no-messages] | nodelang graph --json <file.ng|-> | nodelang fmt [--check] <file>... | nodelang fmt - | nodelang check --json <file>... | nodelang --version\n"); return 2; }
		if (is(1, "--version")) { std::printf("nodelang %s (grammar %d.%d)\n", NODELANG_VERSION_STRING, nodelang::supported_major, nodelang::supported_minor); return 0; }
		if (is(1, "graph"))
		{
			if (!is(2, "--json") || argc != 4) { std::fprintf(stderr, "usage: nodelang graph --json <file.ng|->\n"); return 2; }
			std::string source;
			if (!read_input(args[3], source)) { std::fprintf(stderr, "cannot read %s\n", args[3].text.c_str()); return 2; }
			const std::string_view text = without_bom(source);
			const nodelang::Document doc = nodelang::parse(text);
			const std::string json = nodelang::analysis_json(doc, nodelang::analyze(doc, text));
			std::fwrite(json.data(), 1, json.size(), stdout);
			std::fputc('\n', stdout);
			return doc.has_errors() ? 1 : 0;
		}
		if (is(1, "fmt") && is(2, "-"))
		{
			// stdin -> stdout; the BOM and line endings are the formatter's own (it keeps them, as for files).
			std::string before;
			if (!read_input(args[2], before)) { std::fprintf(stderr, "cannot read stdin\n"); return 2; }
			const std::string after = nodelang::format_document(before);
			std::fwrite(after.data(), 1, after.size(), stdout);
			return 0;
		}
		if (is(1, "fmt"))
		{
			const bool check = is(2, "--check"); const size_t first = check ? 3 : 2;
			if (argc <= first) return 2;
			bool changed = false;
			for (size_t i = first; i < argc; ++i)
			{
				std::string before;
				if (!read(args[i].path, before)) { std::fprintf(stderr, "cannot read %s\n", args[i].text.c_str()); return 2; }
				const std::string after = nodelang::format_document(before);
				changed = changed || before != after;
				if (!check && before != after) { std::ofstream f(args[i].path, std::ios::binary | std::ios::trunc); f.write(after.data(), static_cast<std::streamsize>(after.size())); }
			}
			return check && changed ? 1 : 0;
		}
		if (is(1, "check"))
		{
			if (argc < 4 || !is(2, "--json")) return 2;
			bool errors = false;
			for (size_t i = 3; i < argc; ++i)
			{
				std::string source;
				if (!read(args[i].path, source)) { std::fprintf(stderr, "cannot read %s\n", args[i].text.c_str()); return 2; }
				const nodelang::Document doc = nodelang::parse(without_bom(source));
				for (const nodelang::Diag& diag : doc.diags)
				{
					errors = errors || diag.error;
					std::printf("{\"code\":\"%s\",\"severity\":\"%s\",\"file\":\"%s\",\"line\":%u,\"col\":%u,\"length\":%u,\"message\":\"%s\"}\n",
						nodelang::diag_code_id(diag.code), diag.error ? "error" : "warning", esc(args[i].text).c_str(), diag.span.line,
						diag.span.column, diag.span.end - diag.span.start, esc(diag.message).c_str());
				}
			}
			return errors ? 1 : 0;
		}
		std::string source;
		if (!read_input(args[1], source)) { std::fprintf(stderr, "cannot read %s\n", args[1].text.c_str()); return 2; }
		const nodelang::Document doc = nodelang::parse(without_bom(source));
		const std::string json = nodelang::to_json(doc, !is(2, "--no-messages"));
		std::fwrite(json.data(), 1, json.size(), stdout);
		std::fputc('\n', stdout);
		return doc.has_errors() ? 1 : 0;
	}
}

#if defined(_WIN32) && defined(_MSC_VER)
int wmain(int argc, wchar_t** argv)
{
	std::vector<Arg> args;
	for (int i = 0; i < argc; ++i)
	{
		Arg a; a.path = fs::path(argv[i]);
		const auto u8 = a.path.u8string();   // std::string in C++17, std::u8string in C++20
		a.text.assign(u8.begin(), u8.end());
		args.push_back(std::move(a));
	}
	return run(args);
}
#else
int main(int argc, char** argv)
{
	std::vector<Arg> args;
	for (int i = 0; i < argc; ++i) { Arg a; a.text = argv[i]; a.path = fs::path(a.text); args.push_back(std::move(a)); }
	return run(args);
}
#endif
