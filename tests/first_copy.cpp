// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// The user of the first copy in two_copies.cpp's binary: default settings.
#include "nodelang/nodelang.hpp"

namespace nodelang { const char* diag_code_id_of_first_copy(); }
const char* nodelang::diag_code_id_of_first_copy() { return parse("a = ").diags.empty() ? "" : diag_code_id(DiagCode::grammar); }
