// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// Helpers shared by the NLX compiler (nlx.cpp) and the NLX runtime (nlx_runtime.cpp). Private to the library sources.
// `inline` keeps one definition per program when both halves are compiled into the same binary.
#pragma once

#include "nodelang/nlx.hpp"
#include "numbers.hpp"

#include <cstdio>
#include <string>
#include <string_view>

namespace NODELANG_NAMESPACE
{
namespace nlx
{
namespace detail
{
	inline const char* kind_name(type_kind k)
	{
		switch (k)
		{
		case type_kind::bool_: return "bool";
		case type_kind::number: return "number";
		case type_kind::string: return "string";
		case type_kind::name: return "name";
		case type_kind::enum_: return "enum";
		case type_kind::ref: return "ref";
		case type_kind::none: return "none";
		case type_kind::list: return "list";
		}
		return "?";
	}

	inline std::string quote_str(std::string_view s)
	{
		std::string out = "'";
		for (const char c : s)
		{
			switch (c)
			{
			case '\\': out += "\\\\"; break;
			case '\'': out += "\\'"; break;
			case '\n': out += "\\n"; break;
			case '\r': out += "\\r"; break;
			case '\t': out += "\\t"; break;
			default:
				if (static_cast<unsigned char>(c) < 0x20) { char buf[8]; std::snprintf(buf, sizeof buf, "\\x%02x", static_cast<unsigned char>(c)); out += buf; }
				else out += c;
			}
		}
		return out + "'";
	}

	/** The type spelling of the canonical environment text (and of diagnostics that quote enum names). */
	inline std::string canon_type(const type& t, const environment& env)
	{
		std::string s;
		if (t.kind == type_kind::enum_) s = "enum<" + quote_str(t.enum_id < env.enums.size() ? env.enums[t.enum_id].name : std::string("?")) + ">";
		else if (t.kind == type_kind::list)
		{
			s = "list<";
			if (t.elem == type_kind::enum_) s += "enum<" + quote_str(t.enum_id < env.enums.size() ? env.enums[t.enum_id].name : std::string("?")) + ">";
			else s += kind_name(t.elem);
			s += ">";
		}
		else s = kind_name(t.kind);
		if (t.optional) s += "?";
		return s;
	}
}
}
}
