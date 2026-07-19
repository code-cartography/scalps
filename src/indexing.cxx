#include "scalps/indexing.hxx"

#include "scalps/text_analysis.hxx"

#include <llvm/ADT/ArrayRef.h>
#include <llvm/Support/SHA256.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace scalps {
namespace {

namespace fs = std::filesystem;

std::optional<std::string> read_text_file(const fs::path &path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return std::nullopt;
    }
    std::string text{std::istreambuf_iterator<char>(input),
                     std::istreambuf_iterator<char>()};
    if (input.bad()) {
        return std::nullopt;
    }
    while (!text.empty() &&
           std::isspace(static_cast<unsigned char>(text.back()))) {
        text.pop_back();
    }
    return text;
}

bool is_object_id(std::string_view value) {
    if (value.size() != 40 && value.size() != 64) {
        return false;
    }
    return std::all_of(value.begin(), value.end(), [](unsigned char byte) {
        return std::isxdigit(byte) != 0;
    });
}

std::optional<fs::path> git_directory(const fs::path &project_root) {
    std::error_code error;
    auto directory = project_root;
    while (!directory.empty()) {
        const auto marker = directory / ".git";
        if (fs::is_directory(marker, error)) {
            return marker;
        }
        error.clear();
        if (fs::is_regular_file(marker, error)) {
            const auto contents = read_text_file(marker);
            constexpr std::string_view prefix = "gitdir:";
            if (!contents || contents->rfind(prefix, 0) != 0) {
                return std::nullopt;
            }
            auto value = contents->substr(prefix.size());
            const auto first = value.find_first_not_of(" \t");
            if (first == std::string::npos) {
                return std::nullopt;
            }
            fs::path result = value.substr(first);
            if (result.is_relative()) {
                result = directory / result;
            }
            return result.lexically_normal();
        }
        error.clear();
        const auto parent = directory.parent_path();
        if (parent == directory) {
            break;
        }
        directory = parent;
    }
    return std::nullopt;
}

fs::path common_git_directory(const fs::path &git_dir) {
    const auto common = read_text_file(git_dir / "commondir");
    if (!common || common->empty()) {
        return git_dir;
    }
    fs::path result{*common};
    if (result.is_relative()) {
        result = git_dir / result;
    }
    return result.lexically_normal();
}

std::optional<std::string> packed_reference(const fs::path &common_dir,
                                            std::string_view reference) {
    const auto contents = read_text_file(common_dir / "packed-refs");
    if (!contents) {
        return std::nullopt;
    }
    std::string_view remaining{*contents};
    while (!remaining.empty()) {
        const auto newline = remaining.find('\n');
        auto line = remaining.substr(0, newline);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        const auto separator = line.find(' ');
        if (!line.empty() && line.front() != '#' && line.front() != '^' &&
            separator != std::string_view::npos &&
            line.substr(separator + 1) == reference &&
            is_object_id(line.substr(0, separator))) {
            return std::string(line.substr(0, separator));
        }
        if (newline == std::string_view::npos) {
            break;
        }
        remaining.remove_prefix(newline + 1);
    }
    return std::nullopt;
}

std::optional<std::string> source_revision(const fs::path &project_root) {
    const auto git_dir = git_directory(project_root);
    if (!git_dir) {
        return std::nullopt;
    }
    const auto head = read_text_file(*git_dir / "HEAD");
    if (!head) {
        return std::nullopt;
    }
    if (is_object_id(*head)) {
        return *head;
    }

    constexpr std::string_view prefix = "ref:";
    if (head->rfind(prefix, 0) != 0) {
        return std::nullopt;
    }
    auto reference = head->substr(prefix.size());
    const auto first = reference.find_first_not_of(" \t");
    if (first == std::string::npos) {
        return std::nullopt;
    }
    reference.erase(0, first);
    const fs::path reference_path{reference};
    if (reference_path.is_absolute() ||
        std::find(reference_path.begin(), reference_path.end(), "..") !=
            reference_path.end()) {
        return std::nullopt;
    }

    if (const auto loose = read_text_file(*git_dir / reference_path);
        loose && is_object_id(*loose)) {
        return loose;
    }
    const auto common_dir = common_git_directory(*git_dir);
    if (const auto loose = read_text_file(common_dir / reference_path);
        loose && is_object_id(*loose)) {
        return loose;
    }
    return packed_reference(common_dir, reference);
}

std::string database_hash(const fs::path &path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw std::runtime_error("cannot read compilation database '" +
                                 path.string() + "'");
    }

    llvm::SHA256 hash;
    std::array<char, 64 * 1024> buffer{};
    while (input) {
        input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto count = input.gcount();
        if (count > 0) {
            hash.update(llvm::ArrayRef<uint8_t>(
                reinterpret_cast<const uint8_t *>(buffer.data()),
                static_cast<std::size_t>(count)));
        }
    }
    if (input.bad()) {
        throw std::runtime_error("cannot read compilation database '" +
                                 path.string() + "'");
    }

    constexpr char digits[] = "0123456789abcdef";
    std::string result = "sha256:";
    for (const auto byte : hash.final()) {
        result.push_back(digits[byte >> 4]);
        result.push_back(digits[byte & 0x0f]);
    }
    return result;
}

} // namespace

bool indexing_is_complete(const LoadedCompilationDatabase &database,
                          const ExtractionResult &extraction,
                          const MergeResult &merge) noexcept {
    return database.invalid_command_count == 0 &&
           database.missing_source_count == 0 &&
           extraction.failed_translation_units == 0 &&
           extraction.skipped_definitions == 0 &&
           merge.conflicting_definitions == 0;
}

void populate_identifier_tokens(
    std::vector<DefinitionRecord> &definitions) {
    for (auto &definition : definitions) {
        definition.identifier_tokens =
            analyze_identifier(definition.qualified_name);
    }
}

IndexIdentity make_index_identity(const fs::path &database_file,
                                  const fs::path &project_root) {
    IndexIdentity identity;
    identity.compilation_database_hash = database_hash(database_file);
    identity.source_revision = source_revision(project_root);
    return identity;
}

} // namespace scalps
