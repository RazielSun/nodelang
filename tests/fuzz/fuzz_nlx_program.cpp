// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// libFuzzer target for stored NLX programs (CMake: -DNODELANG_FUZZ=ON, Clang): the bytes become a program the way a
// damaged or hand-made asset would deserialize. verify_structure decides, and evaluate returns a status for every
// program, verified or not, without reading outside its arrays.
#include "../../src/nodelang.cpp"   // the whole library in this translation unit, so all of it is instrumented

#include <cstdint>
#include <cstring>
#include <vector>

namespace nx = nodelang::nlx;

namespace
{
	struct reader
	{
		const uint8_t* data;
		size_t size;
		template <typename T> T next()
		{
			T value{};
			const size_t n = size < sizeof(T) ? size : sizeof(T);
			std::memcpy(&value, data, n);
			data += n;
			size -= n;
			return value;
		}
	};

	bool call(void*, uint16_t fn, const nx::value* args, uint8_t argc, nx::value& out)
	{
		out.kind = fn % 2 ? nx::type_kind::bool_ : nx::type_kind::number;
		out.b = argc > 0 && args[0].b;
		out.n = argc > 0 ? args[0].n : 0;
		return fn % 3 != 0;
	}
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
	reader in{ data, size };
	nx::program program;
	program.version = in.next<uint8_t>() % 3;
	program.max_stack = in.next<uint8_t>();
	program.result.kind = static_cast<nx::type_kind>(in.next<uint8_t>() % 9);
	const size_t op_count = in.next<uint8_t>(), constant_count = in.next<uint8_t>() % 32;
	for (size_t i = 0; i < constant_count && in.size > 0; ++i)
	{
		nx::value constant;
		constant.kind = static_cast<nx::type_kind>(in.next<uint8_t>() % 9);
		constant.b = in.next<uint8_t>() & 1;
		constant.n = in.next<int16_t>() / 4.0;
		constant.id = in.next<uint8_t>();
		program.constants.push_back(constant);
	}
	for (size_t i = 0; i < op_count && in.size > 0; ++i)
	{
		nx::op op;
		op.code = in.next<uint8_t>() % 24;
		op.a = in.next<uint8_t>();
		op.b = in.next<uint8_t>();
		program.ops.push_back(op);
	}
	program.spans.resize(program.ops.size());

	std::string why;
	(void)nx::verify_structure(nx::make_view(program), why);
	nx::value slots[4];
	slots[0].kind = nx::type_kind::bool_;
	slots[1].kind = nx::type_kind::number;
	std::vector<nx::value> stack(program.max_stack);
	nx::eval_context context;
	context.slots = slots;
	context.slot_count = 4;
	context.call = call;
	context.stack = stack.data();
	context.stack_capacity = stack.size();
	nx::value out;
	nx::span where;
	(void)nx::evaluate(nx::make_view(program), context, out, where);
	return 0;
}
