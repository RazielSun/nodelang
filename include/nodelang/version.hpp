// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// The library's version (semantic versioning; before 1.0 a minor version may break sources). CMakeLists.txt reads it from
// here. The grammar (`supported_major`.`supported_minor`) and the bytecode (`nlx::bytecode_version`) count on their own.
#pragma once

#define NODELANG_VERSION_MAJOR 0
#define NODELANG_VERSION_MINOR 6
#define NODELANG_VERSION_PATCH 0
#define NODELANG_VERSION_STRING "0.6.0"
/** For #if: MAJOR * 10000 + MINOR * 100 + PATCH. */
#define NODELANG_VERSION_NUM (NODELANG_VERSION_MAJOR * 10000 + NODELANG_VERSION_MINOR * 100 + NODELANG_VERSION_PATCH)
