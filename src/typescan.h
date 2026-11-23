#pragma once

#include <ostream>
#include <string>

namespace dfplex {

// Walks the named top-level df:: struct type (e.g. "main_interface") and writes one
// line per notable member (POINTER, VECTOR_PTR, OPAQUE, CONTAINER, UNION, ...) to
// `file`. `summary` receives per-category counts.
bool scan_type_to_file(const std::string &type_name, const std::string &file, std::string &summary);

// Compares two instances of the named top-level struct type field by field (numbers, enums,
// strings, container sizes, pointer null-ness; recursing into substructs). Writes one
// tab-separated line per difference: path, kind, a, b. Returns the number of differences,
// or -1 for an unknown type.
int diff_instances(const std::string &type_name, const void *a, const void *b, std::ostream &os);

} // namespace dfplex
