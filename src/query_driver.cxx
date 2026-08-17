#include "scalps/query_driver.hxx"

#include "sha256.hxx"

#include <clang/Basic/Diagnostic.h>
#include <clang/Basic/DiagnosticIDs.h>
#include <clang/Basic/DiagnosticOptions.h>
#include <clang/Basic/TargetInfo.h>
#include <clang/Basic/TargetOptions.h>
#include <clang/Driver/Types.h>
#include <llvm/ADT/IntrusiveRefCntPtr.h>
#include <llvm/ADT/StringRef.h>
#include <llvm/Support/Path.h>
#include <llvm/Support/Program.h>
#include <llvm/Support/Regex.h>

#include <algorithm>
#include <chrono>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <optional>
#include <poll.h>
#include <string>
#include <string_view>
#include <system_error>
#include <unistd.h>
#include <utility>
#include <vector>
#include <sys/wait.h>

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
    // Keep filename storage alive: llvm::sys::path::extension returns a
    // StringRef into its argument, so a temporary .string() would dangle.
    const std::string filename = source_file.filename().string();
    llvm::StringRef extension = llvm::sys::path::extension(filename);
    if (extension.starts_with(".")) {
        extension = extension.drop_front();
    }
    const auto type = clang::driver::types::lookupTypeForExtension(extension);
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
        if (argument.rfind("-target=", 0) == 0) {
            key.target =
                std::string(argument.substr(std::string_view("-target=").size()));
            continue;
        }
        if (argument == "-target" || argument == "--target") {
            if (index + 1 < arguments.size()) {
                key.target = arguments[++index];
            }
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

namespace {

bool is_valid_clang_target(std::string_view triple) {
    auto target_options = std::make_shared<clang::TargetOptions>();
    target_options->Triple = std::string(triple);
    clang::DiagnosticsEngine diagnostics(
        llvm::makeIntrusiveRefCnt<clang::DiagnosticIDs>(),
        llvm::makeIntrusiveRefCnt<clang::DiagnosticOptions>(),
        new clang::IgnoringDiagConsumer());
    llvm::IntrusiveRefCntPtr<clang::TargetInfo> target(
        clang::TargetInfo::CreateTargetInfo(diagnostics, target_options));
    return static_cast<bool>(target);
}

bool is_ascii_space(char character) {
    return character == ' ' || character == '\t' || character == '\r' ||
           character == '\n';
}

std::string_view trim_ascii(std::string_view value) {
    while (!value.empty() && is_ascii_space(value.front())) {
        value.remove_prefix(1);
    }
    while (!value.empty() && is_ascii_space(value.back())) {
        value.remove_suffix(1);
    }
    return value;
}

fs::path normalize_include_directory(std::string_view text,
                                     const fs::path &working_directory) {
    if (text.empty()) {
        throw QueryDriverError(
            "compiler query reported an empty system include directory");
    }
    const fs::path path{std::string(text)};
    const auto absolute = path.is_absolute() ? path : working_directory / path;
    std::error_code error;
    const auto normalized = fs::weakly_canonical(absolute, error);
    if (!error) {
        return normalized;
    }
    return absolute.lexically_normal();
}

void close_fd(int &fd) {
    if (fd >= 0) {
        ::close(fd);
        fd = -1;
    }
}

} // namespace

CompilerQueryResult parse_compiler_query_output(
    std::string_view output, const fs::path &working_directory) {
    if (!working_directory.is_absolute()) {
        throw QueryDriverError("working directory must be absolute: " +
                               working_directory.string());
    }

    static constexpr std::string_view include_start =
        "#include <...> search starts here:";
    static constexpr std::string_view include_end = "End of search list.";
    static constexpr std::string_view target_prefix = "Target: ";

    CompilerQueryResult result;
    enum class State { initial, includes, done };
    State state = State::initial;
    bool seen_includes = false;
    bool seen_target = false;

    std::size_t line_begin = 0;
    while (line_begin <= output.size()) {
        const auto line_end = output.find('\n', line_begin);
        const auto slice =
            line_end == std::string_view::npos
                ? output.substr(line_begin)
                : output.substr(line_begin, line_end - line_begin);
        const auto line = trim_ascii(slice);

        switch (state) {
        case State::initial:
            if (!seen_includes && line == include_start) {
                seen_includes = true;
                state = State::includes;
            } else if (!seen_target && line.size() >= target_prefix.size() &&
                       line.substr(0, target_prefix.size()) == target_prefix) {
                seen_target = true;
                const auto triple =
                    trim_ascii(line.substr(target_prefix.size()));
                if (triple.empty()) {
                    throw QueryDriverError(
                        "compiler query reported an empty target triple");
                }
                if (!is_valid_clang_target(triple)) {
                    throw QueryDriverError(
                        "compiler query reported a target Clang does not "
                        "understand: " +
                        std::string(triple));
                }
                result.target = std::string(triple);
            }
            break;
        case State::includes:
            if (line == include_end) {
                state = seen_target ? State::done : State::initial;
            } else if (!line.empty()) {
                // GCC may annotate framework directories; keep the path text.
                std::string_view path_text = line;
                constexpr std::string_view framework = " (framework directory)";
                if (path_text.size() > framework.size() &&
                    path_text.substr(path_text.size() - framework.size()) ==
                        framework) {
                    path_text.remove_suffix(framework.size());
                    path_text = trim_ascii(path_text);
                }
                result.system_includes.push_back(
                    normalize_include_directory(path_text, working_directory));
            }
            break;
        case State::done:
            break;
        }

        if (line_end == std::string_view::npos) {
            break;
        }
        line_begin = line_end + 1;
    }

    if (!seen_includes) {
        throw QueryDriverError(
            "compiler query output is missing the system include start marker");
    }
    if (state == State::includes) {
        throw QueryDriverError(
            "compiler query output is missing the system include end marker");
    }
    if (result.target.empty()) {
        throw QueryDriverError(
            "compiler query output is missing a Target: line");
    }
    return result;
}

fs::path remove_driver_builtin_includes(
    std::vector<fs::path> &system_includes,
    std::string_view print_file_name_include_output,
    const fs::path &working_directory) {
    const auto trimmed = trim_ascii(print_file_name_include_output);
    if (trimmed.empty()) {
        return {};
    }

    // -print-file-name leaves relative names unchanged when the file is absent.
    // Only absolute reported builtins are removed from the include list.
    if (trimmed.front() != '/') {
        return {};
    }

    const auto builtin =
        normalize_include_directory(trimmed, working_directory);
    system_includes.erase(
        std::remove(system_includes.begin(), system_includes.end(), builtin),
        system_includes.end());
    return builtin;
}

ProcessCapture run_compiler_query_process(
    const fs::path &program, const std::vector<std::string> &arguments,
    const fs::path &working_directory, unsigned timeout_seconds,
    std::size_t output_limit_bytes) {
    ProcessCapture capture;
    if (program.empty()) {
        capture.exit_code = -1;
        capture.error_message = "program path is empty";
        return capture;
    }
    if (arguments.empty()) {
        capture.exit_code = -1;
        capture.error_message = "argument vector is empty";
        return capture;
    }
    if (!working_directory.is_absolute()) {
        capture.exit_code = -1;
        capture.error_message =
            "working directory must be absolute: " + working_directory.string();
        return capture;
    }

    std::vector<char *> argv;
    argv.reserve(arguments.size() + 1);
    for (const auto &argument : arguments) {
        argv.push_back(const_cast<char *>(argument.c_str()));
    }
    argv.push_back(nullptr);
    char *const *const argv_data = argv.data();
    const char *const program_path = program.c_str();
    const char *const working_directory_path = working_directory.c_str();

    int pipe_fds[2] = {-1, -1};
    if (pipe(pipe_fds) != 0) {
        capture.exit_code = -1;
        capture.error_message =
            std::string("cannot create pipe: ") + std::strerror(errno);
        return capture;
    }

    const pid_t pid = fork();
    if (pid < 0) {
        capture.error_message =
            std::string("cannot fork compiler query: ") + std::strerror(errno);
        capture.exit_code = -1;
        close_fd(pipe_fds[0]);
        close_fd(pipe_fds[1]);
        return capture;
    }

    if (pid == 0) {
        ::close(pipe_fds[0]);
        const int dev_null = ::open("/dev/null", O_RDONLY);
        if (dev_null < 0) {
            _exit(127);
        }
        if (dup2(dev_null, STDIN_FILENO) < 0) {
            _exit(127);
        }
        if (dup2(pipe_fds[1], STDOUT_FILENO) < 0) {
            _exit(127);
        }
        if (dup2(pipe_fds[1], STDERR_FILENO) < 0) {
            _exit(127);
        }
        if (dev_null > STDERR_FILENO) {
            ::close(dev_null);
        }
        if (pipe_fds[1] > STDERR_FILENO) {
            ::close(pipe_fds[1]);
        }

        if (::chdir(working_directory_path) != 0) {
            _exit(127);
        }

        ::execv(program_path, argv_data);
        _exit(127);
    }

    close_fd(pipe_fds[1]);

    capture.output.reserve(std::min<std::size_t>(output_limit_bytes, 4096));
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(timeout_seconds);
    bool child_reaped = false;
    int status = 0;

    while (true) {
        const auto now = std::chrono::steady_clock::now();
        if (timeout_seconds > 0 && now >= deadline) {
            capture.timed_out = true;
            kill(pid, SIGKILL);
            break;
        }

        pollfd poll_fd{};
        poll_fd.fd = pipe_fds[0];
        poll_fd.events = POLLIN;
        int timeout_ms = -1;
        if (timeout_seconds > 0) {
            const auto remaining =
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline -
                                                                      now);
            timeout_ms = static_cast<int>(
                std::max<std::chrono::milliseconds::rep>(remaining.count(), 0));
        }

        const int poll_result = poll(&poll_fd, 1, timeout_ms);
        if (poll_result < 0) {
            if (errno == EINTR) {
                continue;
            }
            capture.error_message =
                std::string("cannot poll compiler query: ") +
                std::strerror(errno);
            kill(pid, SIGKILL);
            break;
        }
        if (poll_result == 0) {
            capture.timed_out = true;
            kill(pid, SIGKILL);
            break;
        }

        if (poll_fd.revents & (POLLIN | POLLHUP | POLLERR)) {
            char buffer[4096];
            const ssize_t n = ::read(pipe_fds[0], buffer, sizeof(buffer));
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                capture.error_message =
                    std::string("cannot read compiler query output: ") +
                    std::strerror(errno);
                kill(pid, SIGKILL);
                break;
            }
            if (n == 0) {
                close_fd(pipe_fds[0]);
                if (timeout_seconds == 0) {
                    break;
                }
                while (true) {
                    const pid_t wait_result = waitpid(pid, &status, WNOHANG);
                    if (wait_result == pid) {
                        child_reaped = true;
                        break;
                    }
                    if (wait_result < 0) {
                        if (errno == EINTR) {
                            continue;
                        }
                        capture.error_message =
                            std::string("cannot wait for compiler query: ") +
                            std::strerror(errno);
                        break;
                    }

                    const auto wait_now = std::chrono::steady_clock::now();
                    if (wait_now >= deadline) {
                        capture.timed_out = true;
                        kill(pid, SIGKILL);
                        break;
                    }
                    const auto remaining =
                        std::chrono::duration_cast<std::chrono::milliseconds>(
                            deadline - wait_now);
                    const int wait_ms = static_cast<int>(
                        std::min<std::chrono::milliseconds::rep>(
                            remaining.count(), 10));
                    poll(nullptr, 0, std::max(wait_ms, 1));
                }
                break;
            }
            const auto available =
                output_limit_bytes > capture.output.size()
                    ? output_limit_bytes - capture.output.size()
                    : 0;
            if (static_cast<std::size_t>(n) > available) {
                capture.output.append(buffer, available);
                capture.output_truncated = true;
                kill(pid, SIGKILL);
                break;
            }
            capture.output.append(buffer, static_cast<std::size_t>(n));
        }
    }

    close_fd(pipe_fds[0]);

    if (!child_reaped) {
        while (waitpid(pid, &status, 0) < 0) {
            if (errno != EINTR) {
                capture.error_message =
                    std::string("cannot wait for compiler query: ") +
                    std::strerror(errno);
                capture.exit_code = -1;
                return capture;
            }
        }
    }

    if (capture.timed_out) {
        capture.exit_code = -1;
        capture.error_message = "compiler query timed out after " +
                                std::to_string(timeout_seconds) + "s";
        return capture;
    }
    if (capture.output_truncated) {
        capture.exit_code = -1;
        capture.error_message =
            "compiler query output exceeded " +
            std::to_string(output_limit_bytes) + " bytes";
        return capture;
    }
    if (WIFEXITED(status)) {
        capture.exit_code = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        capture.exit_code = -1;
        capture.error_message =
            "compiler query terminated by signal " +
            std::to_string(WTERMSIG(status));
    } else {
        capture.exit_code = -1;
        capture.error_message = "compiler query ended in an unknown state";
    }
    return capture;
}

CompilerQueryService::CompilerQueryService(
    std::vector<QueryDriverPattern> patterns)
    : patterns_(std::move(patterns)) {}

CompilerQueryResult
CompilerQueryService::run_query(const CompilerQueryKey &key) {
    if (key.resolved_driver.empty()) {
        throw QueryDriverError("compiler query key has no resolved driver");
    }
    if (key.language.empty()) {
        throw QueryDriverError("compiler query key has no language");
    }
    if (!key.working_directory.is_absolute()) {
        throw QueryDriverError("working directory must be absolute: " +
                               key.working_directory.string());
    }

    std::error_code path_error;
    const bool driver_exists = fs::exists(key.resolved_driver, path_error);
    if (path_error) {
        throw QueryDriverError(
            "cannot inspect compiler query driver '" +
            key.resolved_driver.string() + "': " + path_error.message());
    }
    if (!driver_exists) {
        throw QueryDriverError("compiler query driver does not exist: " +
                               key.resolved_driver.string() +
                               "; regenerate the compilation database in its "
                               "build environment");
    }

    std::vector<std::string> probe_arguments;
    probe_arguments.push_back(key.resolved_driver.string());
    probe_arguments.emplace_back("-E");
    probe_arguments.emplace_back("-v");
    for (const auto &argument : discovery_arguments_for_query(key)) {
        probe_arguments.push_back(argument);
    }
    probe_arguments.emplace_back("-");

    execution_count_.fetch_add(1, std::memory_order_relaxed);
    const auto probe = run_compiler_query_process(
        key.resolved_driver, probe_arguments, key.working_directory);
    if (probe.timed_out) {
        throw QueryDriverError(probe.error_message + ": " +
                               key.resolved_driver.string());
    }
    if (probe.output_truncated) {
        throw QueryDriverError(probe.error_message + ": " +
                               key.resolved_driver.string());
    }
    if (probe.exit_code != 0) {
        throw QueryDriverError(
            "compiler query failed with exit code " +
            std::to_string(probe.exit_code) + ": " +
            key.resolved_driver.string() +
            (probe.error_message.empty() ? "" : " (" + probe.error_message + ")"));
    }

    auto result =
        parse_compiler_query_output(probe.output, key.working_directory);

    std::vector<std::string> builtin_arguments = {
        key.resolved_driver.string(),
        "-print-file-name=include",
    };
    execution_count_.fetch_add(1, std::memory_order_relaxed);
    const auto builtin_probe = run_compiler_query_process(
        key.resolved_driver, builtin_arguments, key.working_directory);
    if (builtin_probe.timed_out || builtin_probe.output_truncated) {
        throw QueryDriverError(builtin_probe.error_message + ": " +
                               key.resolved_driver.string());
    }
    if (builtin_probe.exit_code != 0) {
        throw QueryDriverError(
            "compiler builtin-include query failed with exit code " +
            std::to_string(builtin_probe.exit_code) + ": " +
            key.resolved_driver.string());
    }
    result.builtin_include_directory = remove_driver_builtin_includes(
        result.system_includes, builtin_probe.output, key.working_directory);
    return result;
}

std::optional<CompilerQueryResult>
CompilerQueryService::query(const CompilerQueryKey &key) {
    if (key.resolved_driver.empty()) {
        throw QueryDriverError("compiler query key has no resolved driver");
    }
    if (!matches_query_driver_allowlist(key.resolved_driver, patterns_)) {
        return std::nullopt;
    }

    std::promise<CompilerQueryResult> promise;
    std::shared_future<CompilerQueryResult> future;
    bool launch_query = false;
    {
        const auto cache_key = key.fingerprint();
        std::lock_guard<std::mutex> lock(cache_mutex_);
        if (const auto found = cache_.find(cache_key);
            found != cache_.end()) {
            future = found->second;
        } else {
            future = promise.get_future().share();
            cache_.emplace(cache_key, future);
            launch_query = true;
        }
    }

    if (launch_query) {
        try {
            promise.set_value(run_query(key));
        } catch (...) {
            promise.set_exception(std::current_exception());
        }
    }

    return future.get();
}

std::size_t CompilerQueryService::execution_count() const {
    return execution_count_.load(std::memory_order_relaxed);
}

} // namespace scalps
