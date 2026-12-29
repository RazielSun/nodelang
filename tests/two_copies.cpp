// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// Embeds a second copy of the library, configured by NODELANG_USER_CONFIG, in a binary that already links the first one.
#include "../src/nodelang.cpp"

namespace nodelang { const char* diag_code_id_of_first_copy(); }

int main()
{
	const nodelang_second_copy::Document doc = nodelang_second_copy::parse("a = Node()\n");
	const bool parsed = !doc.has_errors() && doc.statements.size() == 1;
	return parsed && nodelang::diag_code_id_of_first_copy()[0] == 'N' ? 0 : 1;
}
