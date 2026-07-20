#include "sha256.hxx"

#include <llvm/ADT/ArrayRef.h>

#include <array>
#include <cstdint>

namespace scalps::internal {

void Sha256::update(std::string_view value) {
    hash_.update(llvm::ArrayRef<std::uint8_t>(
        reinterpret_cast<const std::uint8_t *>(value.data()), value.size()));
}

void Sha256::add_part(std::string_view value) {
    update(std::to_string(value.size()));
    constexpr std::array<std::uint8_t, 1> separator{0};
    hash_.update(separator);
    update(value);
}

std::string Sha256::finish() {
    constexpr char digits[] = "0123456789abcdef";
    std::string result = "sha256:";
    for (const auto byte : hash_.final()) {
        result.push_back(digits[byte >> 4]);
        result.push_back(digits[byte & 0x0f]);
    }
    return result;
}

} // namespace scalps::internal
