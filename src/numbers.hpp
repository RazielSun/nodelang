// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// Number text and float classification shared by the NodeLang parser (nodelang.cpp), the NLX compiler (nlx.cpp) and the
// NLX runtime (nlx_runtime.cpp). Private to the library sources; `inline` keeps one definition per program.
//
// Parsing and printing never depend on the C locale (LC_NUMERIC): std::from_chars / std::to_chars where the standard
// library has them for double (MSVC, libstdc++ 11+), a locale-free fallback elsewhere (libc++ without floating-point
// from_chars: Android, Apple, older Linux toolchains).
// The fallback is compiled into every build (parse_fallback / general_fallback / fixed0_fallback) so the tests can
// compare it with from_chars, and NODELANG_FORCE_NUMBER_FALLBACK makes it the path parse() / general() / fixed0() take on
// compilers that do have from_chars (Tools/nl_lib_test.ps1 variant msvc-number-fallback).
// Finiteness and zero tests read the bits, so /fp:fast and -ffast-math (which may fold std::isfinite to true and
// relax comparisons) give the same answers as precise builds.
#pragma once

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ios>
#include <locale>
#include <sstream>
#include <string>
#include <string_view>

#if defined(__has_include)
#if __has_include(<charconv>)
#include <charconv>
#endif
#endif

#include "nodelang/config.hpp"

// 1 when parse() / general() / fixed0() use std::from_chars / std::to_chars, 0 when they use the fallback.
#if defined(__cpp_lib_to_chars) && !defined(NODELANG_FORCE_NUMBER_FALLBACK)
#define NODELANG_NUMBERS_FROM_CHARS 1
#else
#define NODELANG_NUMBERS_FROM_CHARS 0
#endif

namespace NODELANG_NAMESPACE
{
namespace num
{
	inline uint64_t bits(double v)
	{
#if defined(__FINITE_MATH_ONLY__) && __FINITE_MATH_ONLY__
		// clang / GCC -ffast-math (-ffinite-math-only) assume no result is inf or NaN and fold bit tests of such values;
		// `float_control(precise)` does not lift that assumption. A volatile round trip makes the bits opaque again.
		volatile double opaque = v;
		v = opaque;
#endif
		uint64_t b = 0;
		std::memcpy(&b, &v, sizeof b);
		return b;
	}

	inline double from_bits(uint64_t b)
	{
		double v = 0;
		std::memcpy(&v, &b, sizeof v);
		return v;
	}

	/** Not an infinity and not a NaN: the exponent field is not all ones. */
	inline bool is_finite(double v) { return (bits(v) & 0x7FF0000000000000ull) != 0x7FF0000000000000ull; }

	/** +0 or -0. */
	inline bool is_zero(double v) { return (bits(v) & 0x7FFFFFFFFFFFFFFFull) == 0; }

	/** +infinity, built from its bits (no constant overflow warning, no fast-math "infinity is undefined" warning). */
	inline double infinity() { return from_bits(0x7FF0000000000000ull); }

	/** For text the double range cannot hold: true when its magnitude is huge (overflow), false when tiny (underflow).
	 *  Decimal exponent of the leading significant digit, from `[-+]? digits [. digits] [(e|E) [-+]? digits]`. */
	inline bool magnitude_overflows(std::string_view s)
	{
		size_t i = 0;
		if (i < s.size() && (s[i] == '-' || s[i] == '+')) ++i;
		long long lead = 0;       // power of ten of the first significant digit, before the exponent
		bool found = false;
		long long int_digits = 0, frac_zeros = 0;
		for (; i < s.size() && s[i] >= '0' && s[i] <= '9'; ++i)
		{
			if (found || s[i] != '0') { found = true; ++int_digits; }
		}
		if (i < s.size() && s[i] == '.')
		{
			for (++i; i < s.size() && s[i] >= '0' && s[i] <= '9'; ++i)
			{
				if (!found) { if (s[i] == '0') ++frac_zeros; else found = true; }
			}
		}
		if (!found) return false;   // zero: never out of range
		lead = int_digits > 0 ? int_digits - 1 : -(frac_zeros + 1);
		long long e = 0;
		bool negative = false;
		if (i < s.size() && (s[i] == 'e' || s[i] == 'E'))
		{
			++i;
			if (i < s.size() && (s[i] == '-' || s[i] == '+')) { negative = s[i] == '-'; ++i; }
			for (; i < s.size() && s[i] >= '0' && s[i] <= '9'; ++i) { e = e * 10 + (s[i] - '0'); if (e > 100000000) e = 100000000; }
		}
		return lead + (negative ? -e : e) > 0;
	}

#if defined(__cpp_lib_to_chars)
	/** std::from_chars(general) over the whole text; see parse(). */
	inline bool parse_from_chars(std::string_view s, double& out)
	{
		out = 0;
		if (s.empty()) return false;
		const bool negative = s[0] == '-';
		double v = 0;
		const std::from_chars_result r = std::from_chars(s.data(), s.data() + s.size(), v, std::chars_format::general);
		if (r.ptr != s.data() + s.size()) return false;
		if (r.ec == std::errc::result_out_of_range)
		{
			// built from bits, not `cond ? inf : 0.0`: -ffinite-math-only treats an infinite double as impossible and may
			// fold the selection to 0
			v = from_bits((magnitude_overflows(s) ? 0x7FF0000000000000ull : 0) | (negative ? 0x8000000000000000ull : 0));
		}
		else if (r.ec != std::errc()) return false;
		out = v;
		return true;
	}
#endif

	/**
	 * The same contract as parse_from_chars without <charconv> and without the C locale. The text is checked against
	 * the from_chars(general) grammar here (`-`? then digits with an optional `.` and an optional exponent, or inf /
	 * infinity / nan / nan(chars), case-insensitive; no `+`, no spaces, no hex), then rewritten as an integer mantissa and
	 * a decimal exponent (`-12345e-7`) - text with no decimal point, which strtod reads the same in every locale and rounds
	 * correctly (glibc, bionic, Apple libc, UCRT). Out of range: +-infinity on overflow, +-0 on underflow; subnormals are
	 * kept. False (out = 0) when the text is not a number from its first byte or has trailing bytes.
	 */
	inline bool parse_fallback(std::string_view s, double& out)
	{
		out = 0;
		const size_t n = s.size();
		size_t i = 0;
		const bool negative = n > 0 && s[0] == '-';
		if (negative) i = 1;
		if (i >= n) return false;
		const uint64_t sign = negative ? 0x8000000000000000ull : 0;
		auto word = [&](size_t at, const char* w) {
			for (size_t k = 0; w[k]; ++k)
			{
				if (at + k >= n) return false;
				char c = s[at + k];
				if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
				if (c != w[k]) return false;
			}
			return true;
		};
		if (word(i, "inf"))
		{
			if ((word(i, "infinity") ? i + 8 : i + 3) != n) return false;
			out = from_bits(sign | 0x7FF0000000000000ull);
			return true;
		}
		if (word(i, "nan"))
		{
			size_t end = i + 3;
			if (end < n && s[end] == '(')
			{
				size_t k = end + 1;
				while (k < n && ((s[k] >= '0' && s[k] <= '9') || (s[k] >= 'a' && s[k] <= 'z') || (s[k] >= 'A' && s[k] <= 'Z') || s[k] == '_')) ++k;
				if (k < n && s[k] == ')') end = k + 1;
			}
			if (end != n) return false;
			out = from_bits(sign | 0x7FF8000000000000ull);
			return true;
		}
		std::string digits;
		long long frac_digits = 0;
		size_t count = 0;
		for (; i < n && s[i] >= '0' && s[i] <= '9'; ++i, ++count) digits += s[i];
		if (i < n && s[i] == '.')
		{
			for (++i; i < n && s[i] >= '0' && s[i] <= '9'; ++i, ++count) { digits += s[i]; ++frac_digits; }
		}
		if (count == 0) return false;
		long long exponent = 0;
		if (i < n && (s[i] == 'e' || s[i] == 'E'))
		{
			size_t k = i + 1;
			bool exponent_negative = false;
			if (k < n && (s[k] == '+' || s[k] == '-')) { exponent_negative = s[k] == '-'; ++k; }
			if (k < n && s[k] >= '0' && s[k] <= '9')
			{
				for (; k < n && s[k] >= '0' && s[k] <= '9'; ++k) { exponent = exponent * 10 + (s[k] - '0'); if (exponent > 100000000) exponent = 100000000; }
				if (exponent_negative) exponent = -exponent;
				i = k;
			}
			// else: from_chars stops before the 'e', which leaves trailing bytes
		}
		if (i != n) return false;

		size_t first = 0;
		while (first < digits.size() && digits[first] == '0') ++first;
		if (first == digits.size()) { out = from_bits(sign); return true; }   // +-0
		size_t last = digits.size();
		while (last > first && digits[last - 1] == '0') --last;
		const long long scale = exponent - frac_digits + static_cast<long long>(digits.size() - last);
		std::string text = negative ? "-" : "";
		text.append(digits, first, last - first);
		text += 'e';
		text += std::to_string(scale);
		char* end = nullptr;
		const double v = std::strtod(text.c_str(), &end);   // errno (ERANGE for overflow, underflow, subnormals) is not read
		if (end != text.c_str() + text.size()) return false;
		out = v;
		return true;
	}

	/**
	 * The value of decimal number text as strtod gives it in the "C" locale: an out-of-range magnitude becomes +-infinity,
	 * an underflow +-0, a subnormal stays subnormal. Returns false (out = 0) when the text is not a number from its first
	 * byte or has trailing bytes. Callers must check the result: out = 0 on failure is not a parsed zero.
	 */
	inline bool parse(std::string_view s, double& out)
	{
#if NODELANG_NUMBERS_FROM_CHARS
		return parse_from_chars(s, out);
#else
		return parse_fallback(s, out);
#endif
	}

	/** printf("%.*g", precision, v) in the "C" locale, through a stream imbued with the classic locale. */
	inline std::string general_fallback(double v, int precision)
	{
		std::ostringstream out;
		out.imbue(std::locale::classic());
		out.precision(precision);
		out << v;
		return out.str();
	}

	/** printf("%.0f", v) in the "C" locale, through a stream imbued with the classic locale. */
	inline std::string fixed0_fallback(double v)
	{
		std::ostringstream out;
		out.imbue(std::locale::classic());
		out.setf(std::ios::fixed, std::ios::floatfield);
		out.precision(0);
		out << v;
		return out.str();
	}

	/** printf("%.*g", precision, v) in the "C" locale. */
	inline std::string general(double v, int precision)
	{
#if NODELANG_NUMBERS_FROM_CHARS
		char buf[64];
		const std::to_chars_result r = std::to_chars(buf, buf + sizeof buf, v, std::chars_format::general, precision);
		return std::string(buf, r.ec == std::errc() ? r.ptr : buf);
#else
		return general_fallback(v, precision);
#endif
	}

	/** printf("%.0f", v) in the "C" locale. */
	inline std::string fixed0(double v)
	{
#if NODELANG_NUMBERS_FROM_CHARS
		char buf[400];
		const std::to_chars_result r = std::to_chars(buf, buf + sizeof buf, v, std::chars_format::fixed, 0);
		return std::string(buf, r.ec == std::errc() ? r.ptr : buf);
#else
		return fixed0_fallback(v);
#endif
	}
}
}
