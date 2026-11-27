#pragma once

#include <cstddef>
#include <span>
#include <string>

namespace bestie::plugin::detail {
// Read-only validation: never open an entry as a filesystem path.
std::string validate_archive(std::span<const std::byte> bytes);
}
