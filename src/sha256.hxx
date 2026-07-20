#pragma once

#include <llvm/Support/SHA256.h>

#include <string>
#include <string_view>

namespace scalps::internal {

class Sha256 {
public:
    void update(std::string_view value);
    void add_part(std::string_view value);
    std::string finish();

private:
    llvm::SHA256 hash_;
};

} // namespace scalps::internal
