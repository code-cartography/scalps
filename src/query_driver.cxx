#include "scalps/query_driver.hxx"

#include "sha256.hxx"

#include <clang/Driver/Types.h>
#include <llvm/ADT/StringRef.h>
#include <llvm/Support/Path.h>
#include <llvm/Support/Program.h>
#include <llvm/Support/Regex.h>

#include <algorithm>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace scalps {
namespace {

namespace fs = std::filesystem;

bool has_directory_separator(std::string_view value) {
    return value.find('/') != std::string_view::npos;
}

fs::path absolute_normalized(const fs::path &path, const fs::path &base) {
    const auto absolute = path.is_absolute() ? path : base / path;
    std::error_code error;
    const auto normalized = fs::weakly_canonical(absolute, error);
    if (!error) {
        return normalized;
    }
    return absolute.lexically_normal();
}

fs::path remove_dots_path(const fs::path &path) {
    llvm::SmallString<256> buffer(path.string());
    llvm::sys::path::remove_dots(buffer, /*remove_dot_dot=*/true);
    return fs::path(buffer.str().str());
}

std::string glob_to_regex(std::string_view glob) {
    std::string regex = "^";
    for (std::size_t index = 0; index < glob.size(); ++index) {
        const char character = glob[index];
        if (character == '*') {
            if (index + 1 < glob.size() && glob[index + 1] == '*') {
                regex += ".*";
                ++index;
            } else {
                regex += "[^/]*";
            }
            continue;
        }
        switch (character) {
        case '.':
        case '^':
        case '$':
        case '+':
        case '?':
        case '(':
        case ')':
        case '[':
        case ']':
        case '{':
        case '}':
        case '|':
        case '\\':
            regex.push_back('\\');
            regex.push_back(character);
            break;
        default:
            regex.push_back(character);
            break;
        }
    }
    regex.push_back('$');
    return regex;
}

bool pattern_matches_path(const QueryDriverPattern &pattern,
                          const fs::path &path) {
    const std::string regex_text = glob_to_regex(pattern.pattern);
    llvm::Regex regex(regex_text);
    std::string error;
    if (!regex.isValid(error)) {
        throw QueryDriverError("internal invalid query-driver regex for '" +
                               pattern.pattern + "': " + error);
    }
    const std::string text = path.generic_string();
    if (regex.match(text)) {
        return true;
    }
    const std::string no_dots = remove_dots_path(path).generic_string();
    return no_dots != text && regex.match(no_dots);
}

bool consume_joined_or_separate(const std::vector<std::string> &arguments,
                                std::size_t &index, std::string_view flag,
                                std::string &value) {
    const std::string_view argument = arguments[index];
    if (argument == flag) {
        if (index + 1 >= arguments.size()) {
            return false;
        }
        value = arguments[++index];
        return true;
    }
    if (argument.size() > flag.size() &&
        argument.substr(0, flag.size()) == flag) {
        value = std::string(argument.substr(flag.size()));
        return true;
    }
    return false;
}

bool is_exact_multilib_option(std::string_view argument) {
    static constexpr std::string_view exact[] = {
        "-m16", "-m32", "-m64", "-mx32", "-miamcu", "-EL", "-EB",
    };
    return std::find(std::begin(exact), std::end(exact), argument) !=
           std::end(exact);
}

bool is_prefix_multilib_option(std::string_view argument) {
    static constexpr std::string_view prefixes[] = {
        "-mabi=",
        "-march=",
        "-mcpu=",
        "-mfpu=",
        "-mfloat-abi=",
    };
    for (const auto prefix : prefixes) {
        if (argument.size() > prefix.size() &&
            argument.substr(0, prefix.size()) == prefix) {
            return true;
        }
    }
    return false;
}

std::string infer_language(const fs::path &source_file) {
    const auto extension =
        llvm::sys::path::extension(source_file.filename().string());
    llvm::StringRef ext = extension;
    if (ext.starts_with(".")) {
        ext = ext.drop_front();
    }
    const auto type = clang::driver::types::lookupTypeForExtension(ext);
    if (type == clang::driver::types::TY_INVALID) {
        return {};
    }
    return std::string(clang::driver::types::getTypeName(type));
}

std::string normalize_language(std::string language) {
    if (language == "objective-c++-header") {
        return "c++-header";
    }
    return language;
}

} // namespace

QueryDriverError::QueryDriverError(const std::string &message)
    : std::runtime_error(message) {}

QueryDriverPattern parse_query_driver_pattern(std::string_view pattern) {
    if (pattern.empty()) {
        throw QueryDriverError("query-driver pattern must not be empty");
    }
    if (pattern.find('\0') != std::string_view::npos) {
        throw QueryDriverError("query-driver pattern must not contain NUL");
    }
    if (!has_directory_separator(pattern) || pattern.front() != '/') {
        throw QueryDriverError(
            "query-driver pattern must be an absolute path glob: " +
            std::string(pattern));
    }
    for (const char character : pattern) {
        if (character == '?' || character == '[' || character == ']' ||
            character == '{' || character == '}' || character == '\\') {
            throw QueryDriverError(
                "query-driver pattern may only use '*' and '**' wildcards: " +
                std::string(pattern));
        }
    }
    const std::string regex_text = glob_to_regex(pattern);
    llvm::Regex regex(regex_text);
    std::string error;
    if (!regex.isValid(error)) {
        throw QueryDriverError("query-driver pattern is not a valid glob: " +
                               std::string(pattern) + " (" + error + ")");
    }
    return QueryDriverPattern{std::string(pattern)};
}

fs::path resolve_compiler_path(const std::string &compiler,
                               const fs::path &working_directory) {
    if (compiler.empty()) {
        throw QueryDriverError("compiler path is empty");
    }
    if (!working_directory.is_absolute()) {
        throw QueryDriverError("working directory must be absolute: " +
                               working_directory.string());
    }

    if (has_directory_separator(compiler)) {
        return absolute_normalized(fs::path(compiler), working_directory);
    }

    if (auto found = llvm::sys::findProgramByName(compiler)) {
        return absolute_normalized(fs::path(*found), working_directory);
    }
    throw QueryDriverError("compiler not found in PATH: " + compiler);
}

bool matches_query_driver_allowlist(
    const fs::path &resolved_driver,
    const std::vector<QueryDriverPattern> &patterns) {
    if (patterns.empty() || resolved_driver.empty()) {
        return false;
    }
    for (const auto &pattern : patterns) {
        if (pattern_matches_path(pattern, resolved_driver)) {
            return true;
        }
    }
    return false;
}

bool CompilerQueryKey::operator==(const CompilerQueryKey &other) const {
    return resolved_driver == other.resolved_driver &&
           working_directory == other.working_directory &&
           language == other.language &&
           standard_includes == other.standard_includes &&
           standard_cxx_includes == other.standard_cxx_includes &&
           target == other.target && sysroot == other.sysroot &&
           isysroot == other.isysroot && stdlib == other.stdlib &&
           multilib_options == other.multilib_options;
}

std::string CompilerQueryKey::fingerprint() const {
    internal::Sha256 hash;
    hash.add_part(std::to_string(compiler_query_protocol_version));
    hash.add_part(resolved_driver.generic_string());
    hash.add_part(working_directory.generic_string());
    hash.add_part(language);
    hash.add_part(standard_includes ? "1" : "0");
    hash.add_part(standard_cxx_includes ? "1" : "0");
    hash.add_part(target);
    hash.add_part(sysroot);
    hash.add_part(isysroot);
    hash.add_part(stdlib);
    hash.add_part(std::to_string(multilib_options.size()));
    for (const auto &option : multilib_options) {
        hash.add_part(option);
    }
    return hash.finish();
}

std::optional<CompilerQueryKey> make_compiler_query_key(
    const std::vector<std::string> &arguments,
    const fs::path &working_directory,
    const fs::path &source_file) {
    if (arguments.empty() || arguments.front().empty()) {
        return std::nullopt;
    }
    if (!working_directory.is_absolute()) {
        throw QueryDriverError("working directory must be absolute: " +
                               working_directory.string());
    }

    CompilerQueryKey key;
    key.working_directory = absolute_normalized(working_directory,
                                                working_directory);

    for (std::size_t index = 1; index < arguments.size(); ++index) {
        const std::string_view argument = arguments[index];
        if (argument.empty()) {
            continue;
        }

        std::string value;
        if (consume_joined_or_separate(arguments, index, "-x", value)) {
            key.language = normalize_language(std::move(value));
            continue;
        }
        if (argument == "-nostdinc" || argument == "--no-standard-includes") {
            key.standard_includes = false;
            continue;
        }
        if (argument == "-nostdinc++") {
            key.standard_cxx_includes = false;
            continue;
        }
        if (consume_joined_or_separate(arguments, index, "--sysroot=", value) ||
            consume_joined_or_separate(arguments, index, "--sysroot", value)) {
            key.sysroot = std::move(value);
            continue;
        }
        if (consume_joined_or_separate(arguments, index, "-isysroot", value)) {
            key.isysroot = std::move(value);
            continue;
        }
        if (argument.rfind("--target=", 0) == 0) {
            key.target = std::string(argument.substr(std::string_view("--target=").size()));
            continue;
        }
        if (consume_joined_or_separate(arguments, index, "-target", value)) {
            key.target = std::move(value);
            continue;
        }
        if (consume_joined_or_separate(arguments, index, "--stdlib=", value) ||
            consume_joined_or_separate(arguments, index, "--stdlib", value) ||
            consume_joined_or_separate(arguments, index, "-stdlib=", value)) {
            key.stdlib = std::move(value);
            continue;
        }
        if (is_exact_multilib_option(argument) ||
            is_prefix_multilib_option(argument)) {
            key.multilib_options.emplace_back(argument);
            continue;
        }
    }

    if (key.language.empty()) {
        key.language = infer_language(source_file);
    }
    if (key.language.empty()) {
        return std::nullopt;
    }
    return key;
}

std::vector<std::string>
discovery_arguments_for_query(const CompilerQueryKey &key) {
    std::vector<std::string> arguments;
    arguments.push_back("-x");
    arguments.push_back(key.language);
    if (!key.standard_includes) {
        arguments.emplace_back("-nostdinc");
    }
    if (!key.standard_cxx_includes) {
        arguments.emplace_back("-nostdinc++");
    }
    if (!key.sysroot.empty()) {
        arguments.emplace_back("--sysroot");
        arguments.push_back(key.sysroot);
    }
    if (!key.isysroot.empty()) {
        arguments.emplace_back("-isysroot");
        arguments.push_back(key.isysroot);
    }
    if (!key.target.empty()) {
        arguments.emplace_back("-target");
        arguments.push_back(key.target);
    }
    if (!key.stdlib.empty()) {
        arguments.emplace_back("--stdlib");
        arguments.push_back(key.stdlib);
    }
    for (const auto &option : key.multilib_options) {
        arguments.push_back(option);
    }
    return arguments;
}

DriverAuthorizationResult authorize_compiler_driver(
    const std::string &compiler, const fs::path &working_directory,
    const std::vector<QueryDriverPattern> &patterns) {
    DriverAuthorizationResult result;
    if (patterns.empty()) {
        result.status = DriverAuthorization::unauthorized;
        result.message = "compiler querying is disabled";
        return result;
    }
    if (compiler.empty()) {
        result.status = DriverAuthorization::unresolved;
        result.message = "compiler path is empty";
        return result;
    }

    try {
        result.resolved_driver =
            resolve_compiler_path(compiler, working_directory);
    } catch (const QueryDriverError &error) {
        result.status = DriverAuthorization::unresolved;
        result.message = error.what();
        return result;
    }

    if (matches_query_driver_allowlist(result.resolved_driver, patterns)) {
        result.status = DriverAuthorization::authorized;
        result.message = "driver matches query-driver allowlist";
        return result;
    }

    result.status = DriverAuthorization::unauthorized;
    result.message =
        "driver is not authorized by --query-driver: " +
        result.resolved_driver.string();
    return result;
}

} // namespace scalps
