#include "scalps/query_driver.hxx"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <new>
#include <pthread.h>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

std::atomic<bool> allocation_gate_enabled = false;
pthread_mutex_t allocation_gate = PTHREAD_MUTEX_INITIALIZER;

void lock_allocation_gate_before_fork() {
    if (allocation_gate_enabled.load(std::memory_order_relaxed) &&
        pthread_mutex_lock(&allocation_gate) != 0) {
        std::abort();
    }
}

void unlock_allocation_gate_in_parent() {
    if (allocation_gate_enabled.load(std::memory_order_relaxed) &&
        pthread_mutex_unlock(&allocation_gate) != 0) {
        std::abort();
    }
}

void *allocate_with_test_gate(std::size_t size) {
    const bool gate_enabled =
        allocation_gate_enabled.load(std::memory_order_relaxed);
    if (gate_enabled && pthread_mutex_lock(&allocation_gate) != 0) {
        std::abort();
    }
    void *const memory = std::malloc(size == 0 ? 1 : size);
    if (gate_enabled && pthread_mutex_unlock(&allocation_gate) != 0) {
        std::abort();
    }
    if (memory == nullptr) {
        throw std::bad_alloc();
    }
    return memory;
}

} // namespace

void *operator new(std::size_t size) {
    return allocate_with_test_gate(size);
}

void *operator new[](std::size_t size) {
    return allocate_with_test_gate(size);
}

void operator delete(void *memory) noexcept {
    std::free(memory);
}

void operator delete[](void *memory) noexcept {
    std::free(memory);
}

void operator delete(void *memory, std::size_t) noexcept {
    std::free(memory);
}

void operator delete[](void *memory, std::size_t) noexcept {
    std::free(memory);
}

namespace {

namespace fs = std::filesystem;

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "query driver test failed: " << message << '\n';
        std::exit(1);
    }
}

void write_executable(const fs::path &path, std::string_view contents) {
    fs::create_directories(path.parent_path());
    {
        std::ofstream stream(path);
        stream << contents;
        expect(stream.good(), "test executable is written");
    }
    expect(chmod(path.c_str(), 0755) == 0, "test executable is chmod +x");
}

void test_pattern_validation() {
    expect(scalps::parse_query_driver_pattern(
               "/nix/store/**-gcc-wrapper-*/bin/g++")
                   .pattern == "/nix/store/**-gcc-wrapper-*/bin/g++",
           "absolute globs with ** and * are accepted");
    expect(scalps::parse_query_driver_pattern("/usr/bin/g++").pattern ==
               "/usr/bin/g++",
           "absolute literal paths are accepted");

    auto rejects = [](std::string_view pattern, std::string_view text) {
        try {
            (void)scalps::parse_query_driver_pattern(pattern);
            return false;
        } catch (const scalps::QueryDriverError &error) {
            return std::string_view(error.what()).find(text) !=
                   std::string_view::npos;
        }
    };

    expect(rejects("g++", "absolute"), "relative patterns are rejected");
    expect(rejects("bin/g++", "absolute"),
           "relative multi-component patterns are rejected");
    expect(rejects("", "empty"), "empty patterns are rejected");
    expect(rejects("/usr/bin/g++?", "wildcards"),
           "unsupported glob metacharacters are rejected");
    expect(rejects("/usr/bin/[a-z]++", "wildcards"),
           "character classes are rejected");
}

void test_allowlist_matching(const fs::path &root) {
    const auto nested =
        root / "store" / "deep" / "abc-gcc-wrapper-1" / "bin" / "g++";
    fs::create_directories(nested.parent_path());
    std::ofstream(nested) << "driver\n";

    const auto double_star = std::vector<scalps::QueryDriverPattern>{
        scalps::parse_query_driver_pattern(
            (root / "store" / "**-gcc-wrapper-*" / "bin" / "g++")
                .generic_string()),
    };
    expect(scalps::matches_query_driver_allowlist(nested, double_star),
           "resolved driver matches absolute ** allowlist across directories");

    const auto dotted =
        root / "store" / "deep" / "abc-gcc-wrapper-1" / "bin" / "." / "g++";
    expect(scalps::matches_query_driver_allowlist(dotted, double_star),
           "remove-dots form still matches the allowlist");

    const auto other = root / "store" / "evil" / "bin" / "g++";
    expect(!scalps::matches_query_driver_allowlist(other, double_star),
           "non-matching drivers are rejected");

    const auto single_star = std::vector<scalps::QueryDriverPattern>{
        scalps::parse_query_driver_pattern(
            (root / "store" / "*-gcc-wrapper-*" / "bin" / "g++")
                .generic_string()),
    };
    expect(!scalps::matches_query_driver_allowlist(nested, single_star),
           "single * does not cross path separators");

    const auto shallow =
        root / "store" / "abc-gcc-wrapper-1" / "bin" / "g++";
    fs::create_directories(shallow.parent_path());
    std::ofstream(shallow) << "driver\n";
    expect(scalps::matches_query_driver_allowlist(shallow, single_star),
           "single * matches within one path component");
}

void test_compiler_resolution(const fs::path &root) {
    const auto bin = root / "path-bin";
    const auto driver = bin / "fake-cc";
    write_executable(driver, "#!/bin/sh\nexit 0\n");

    const auto previous_path = getenv("PATH");
    const std::string path_value =
        bin.string() +
        (previous_path == nullptr ? "" : std::string(":") + previous_path);
    expect(setenv("PATH", path_value.c_str(), 1) == 0, "PATH is updated");

    const auto resolved =
        scalps::resolve_compiler_path("fake-cc", root);
    expect(resolved == fs::weakly_canonical(driver),
           "bare compiler names resolve through PATH");

    const auto relative =
        scalps::resolve_compiler_path("./path-bin/fake-cc", root);
    expect(relative == fs::weakly_canonical(driver),
           "relative compiler paths resolve against the working directory");

    try {
        (void)scalps::resolve_compiler_path("missing-compiler-xyz", root);
        expect(false, "missing bare compilers should throw");
    } catch (const scalps::QueryDriverError &error) {
        expect(std::string_view(error.what()).find("PATH") !=
                   std::string_view::npos,
               "missing bare compilers report PATH failure");
    }

    if (previous_path == nullptr) {
        unsetenv("PATH");
    } else {
        setenv("PATH", previous_path, 1);
    }
}

void test_authorization(const fs::path &root) {
    const auto allowed = root / "allowed" / "bin" / "cc";
    write_executable(allowed, "#!/bin/sh\nexit 0\n");
    const auto denied = root / "denied" / "bin" / "cc";
    write_executable(denied, "#!/bin/sh\nexit 0\n");

    const auto patterns = std::vector<scalps::QueryDriverPattern>{
        scalps::parse_query_driver_pattern(
            (root / "allowed" / "**").generic_string()),
    };

    const auto authorized = scalps::authorize_compiler_driver(
        allowed.string(), root, patterns);
    expect(authorized.status == scalps::DriverAuthorization::authorized,
           "allowlisted absolute drivers are authorized");
    expect(authorized.resolved_driver == fs::weakly_canonical(allowed),
           "authorization returns the resolved driver path");

    const auto unauthorized = scalps::authorize_compiler_driver(
        denied.string(), root, patterns);
    expect(unauthorized.status == scalps::DriverAuthorization::unauthorized,
           "non-allowlisted drivers are not authorized");
    expect(!unauthorized.resolved_driver.empty(),
           "unauthorized resolution still reports the resolved path");

    const auto disabled =
        scalps::authorize_compiler_driver(allowed.string(), root, {});
    expect(disabled.status == scalps::DriverAuthorization::unauthorized,
           "an empty allowlist disables querying");

    const auto unresolved = scalps::authorize_compiler_driver(
        "no-such-scalps-driver", root, patterns);
    expect(unresolved.status == scalps::DriverAuthorization::unresolved,
           "unresolvable drivers are reported distinctly");
}

void test_parse_and_builtin_removal(const fs::path &root) {
    const auto work = root / "parse-work";
    fs::create_directories(work / "relative-include");

    const std::string output = R"(Using built-in specs.
Target: x86_64-unknown-linux-gnu
Configured with: unused
#include "..." search starts here:
 /quote/include
#include <...> search starts here:
 /sys/include
 /builtin/include
 relative-include
 /usr/include
End of search list.
)";

    const auto parsed =
        scalps::parse_compiler_query_output(output, work);
    expect(parsed.target == "x86_64-unknown-linux-gnu",
           "Target: line is extracted");
    expect(parsed.system_includes.size() == 4,
           "only the <...> include block is captured");
    expect(parsed.system_includes[0] == fs::path("/sys/include"),
           "absolute includes are preserved");
    expect(parsed.system_includes[2] ==
               fs::weakly_canonical(work / "relative-include"),
           "relative includes are normalized against the working directory");

    auto includes = parsed.system_includes;
    const auto builtin = scalps::remove_driver_builtin_includes(
        includes, "/builtin/include\n", work);
    expect(builtin == fs::path("/builtin/include"),
           "builtin include directory is recognized");
    expect(std::find(includes.begin(), includes.end(),
                     fs::path("/builtin/include")) == includes.end(),
           "builtin include directory is removed from the system list");
    expect(includes.size() == 3, "other includes remain after builtin removal");

    try {
        (void)scalps::parse_compiler_query_output(
            "Target: not-a-real-target-triple-zzz\n"
            "#include <...> search starts here:\n"
            " /usr/include\n"
            "End of search list.\n",
            work);
        expect(false, "invalid targets must be rejected");
    } catch (const scalps::QueryDriverError &error) {
        expect(std::string_view(error.what()).find("target") !=
                   std::string_view::npos,
               "invalid targets produce a target diagnostic");
    }

    try {
        (void)scalps::parse_compiler_query_output(
            "Target: x86_64-unknown-linux-gnu\nno include markers\n", work);
        expect(false, "missing include markers must be rejected");
    } catch (const scalps::QueryDriverError &error) {
        expect(std::string_view(error.what()).find("include") !=
                   std::string_view::npos,
               "missing include markers produce a parse diagnostic");
    }
}

void test_process_bounds(const fs::path &root) {
    const auto work = root / "process-work";
    fs::create_directories(work);

    const auto ok = work / "ok.sh";
    write_executable(ok, "#!/bin/sh\n"
                         "pwd > \"$1\"\n"
                         "echo stdout-message\n"
                         "echo stderr-message >&2\n"
                         "exit 0\n");
    const auto pwd_file = work / "pwd.txt";
    auto capture = scalps::run_compiler_query_process(
        ok, {ok.string(), pwd_file.string()}, work, 5, 1 << 20);
    expect(capture.exit_code == 0, "successful process exit is reported");
    expect(capture.output.find("stdout-message") != std::string::npos &&
               capture.output.find("stderr-message") != std::string::npos,
           "stdout and stderr are captured together");
    {
        std::ifstream stream(pwd_file);
        std::string cwd;
        std::getline(stream, cwd);
        expect(fs::weakly_canonical(fs::path(cwd)) ==
                   fs::weakly_canonical(work),
               "the process runs in the compilation working directory");
    }

    const auto sleeper = work / "sleep.sh";
    write_executable(sleeper, "#!/bin/sh\nsleep 30\n");
    capture = scalps::run_compiler_query_process(
        sleeper, {sleeper.string()}, work, 1, 1 << 20);
    expect(capture.timed_out, "long-running drivers time out");
    expect(capture.exit_code != 0, "timeouts are failures");

    const auto silent_sleeper = work / "silent-sleep.sh";
    write_executable(silent_sleeper,
                     "#!/bin/sh\n"
                     "exec </dev/null >/dev/null 2>/dev/null\n"
                     "exec sleep 30\n");
    capture = scalps::run_compiler_query_process(
        silent_sleeper, {silent_sleeper.string()}, work, 1, 1 << 20);
    expect(capture.timed_out,
           "drivers that close their output still time out");
    expect(capture.exit_code != 0,
           "timeouts after output EOF are failures");

    const auto noisy = work / "noisy.sh";
    write_executable(noisy,
                     "#!/bin/sh\n"
                     "dd if=/dev/zero bs=1024 count=64 2>/dev/null\n");
    capture = scalps::run_compiler_query_process(
        noisy, {noisy.string()}, work, 5, 1024);
    expect(capture.output_truncated,
           "oversized output is truncated and rejected");
    expect(capture.output.size() <= 1024, "captured output respects the limit");

    const auto failing = work / "fail.sh";
    write_executable(failing, "#!/bin/sh\necho boom >&2\nexit 7\n");
    capture = scalps::run_compiler_query_process(
        failing, {failing.string()}, work, 5, 1 << 20);
    expect(capture.exit_code == 7, "nonzero exit codes are preserved");
}

void test_process_launch_with_live_threads(const fs::path &root) {
    const auto work = root / "threaded-process-work";
    fs::create_directories(work);
    const auto executable = work / "ok.sh";
    write_executable(executable, "#!/bin/sh\nprintf 'threaded-launch\\n'\n");

    // Keep the allocation gate locked in the child. Any C++ allocation there
    // will block until the process timeout, while exec replaces the gate.
    expect(pthread_atfork(lock_allocation_gate_before_fork,
                          unlock_allocation_gate_in_parent, nullptr) == 0,
           "the child-allocation test gate is installed");
    allocation_gate_enabled.store(true, std::memory_order_relaxed);

    std::atomic<bool> stop = false;
    std::atomic<std::size_t> ready = 0;
    std::atomic<std::size_t> allocation_operations = 0;
    std::vector<std::thread> unrelated_threads;
    for (std::size_t index = 0; index < 4; ++index) {
        unrelated_threads.emplace_back([&, index] {
            bool announced = false;
            do {
                std::vector<unsigned char> allocation(
                    16 * 1024, static_cast<unsigned char>(index));
                allocation_operations.fetch_add(
                    allocation.front() + 1, std::memory_order_relaxed);
                if (!announced) {
                    ready.fetch_add(1, std::memory_order_release);
                    announced = true;
                }
            } while (!stop.load(std::memory_order_acquire));
        });
    }
    while (ready.load(std::memory_order_acquire) != unrelated_threads.size()) {
        std::this_thread::yield();
    }

    const auto capture = scalps::run_compiler_query_process(
        executable, {executable.string()}, work, 5, 1 << 20);
    stop.store(true, std::memory_order_release);
    for (auto &thread : unrelated_threads) {
        thread.join();
    }
    allocation_gate_enabled.store(false, std::memory_order_relaxed);

    expect(capture.exit_code == 0,
           "process launch succeeds while unrelated threads are alive");
    expect(capture.output == "threaded-launch\n",
           "multithreaded process launch captures output");
    expect(allocation_operations.load(std::memory_order_relaxed) > 0,
           "unrelated threads allocate throughout process launch");
}

std::string fake_driver_script(const fs::path &log_file,
                               const fs::path &marker_file) {
    return "#!/bin/sh\n"
           "printf '%s\\n' \"$0 $*\" >> '" +
           log_file.string() +
           "'\n"
           "pwd > '" +
           marker_file.string() +
           "'\n"
           "for arg in \"$@\"; do\n"
           "  if [ \"$arg\" = '-print-file-name=include' ]; then\n"
           "    printf '%s\\n' '/builtin/include'\n"
           "    exit 0\n"
           "  fi\n"
           "done\n"
           "cat <<'EOF'\n"
           "Target: x86_64-unknown-linux-gnu\n"
           "#include <...> search starts here:\n"
           " /sys/include\n"
           " /builtin/include\n"
           " /usr/include\n"
           "End of search list.\n"
           "EOF\n"
           "exit 0\n";
}

void test_query_service_security_and_cache(const fs::path &root) {
    const auto work = root / "service-work";
    fs::create_directories(work);

    const auto allowed_log = work / "allowed.log";
    const auto denied_log = work / "denied.log";
    const auto allowed_marker = work / "allowed.cwd";
    const auto denied_marker = work / "denied.cwd";
    const auto allowed = work / "allowed" / "bin" / "driver";
    const auto denied = work / "denied" / "bin" / "driver";
    write_executable(allowed,
                     fake_driver_script(allowed_log, allowed_marker));
    write_executable(denied, fake_driver_script(denied_log, denied_marker));

    const auto patterns = std::vector<scalps::QueryDriverPattern>{
        scalps::parse_query_driver_pattern(
            (work / "allowed" / "**").generic_string()),
    };
    scalps::CompilerQueryService service(patterns);

    auto allowed_key = *scalps::make_compiler_query_key(
        {allowed.string(), "-c", "main.cxx"}, work, work / "main.cxx");
    allowed_key.resolved_driver = fs::weakly_canonical(allowed);

    const auto first = service.query(allowed_key);
    expect(first.has_value(), "authorized drivers produce a query result");
    expect(first->target == "x86_64-unknown-linux-gnu",
           "query result carries the driver target");
    expect(first->system_includes ==
               std::vector<fs::path>({"/sys/include", "/usr/include"}),
           "builtin include directory is removed from the result");
    expect(first->builtin_include_directory == fs::path("/builtin/include"),
           "removed builtin directory is reported");
    expect(service.execution_count() == 2,
           "one key runs the -E -v and -print-file-name probes");
    expect(fs::exists(allowed_log), "authorized drivers are executed");
    {
        std::ifstream stream(allowed_marker);
        std::string cwd;
        std::getline(stream, cwd);
        expect(fs::weakly_canonical(fs::path(cwd)) ==
                   fs::weakly_canonical(work),
               "queries run in the compilation working directory");
    }

    const auto second = service.query(allowed_key);
    expect(second.has_value(), "cached queries still return a result");
    expect(service.execution_count() == 2,
           "identical keys are served from the per-run cache");

    auto denied_key = *scalps::make_compiler_query_key(
        {denied.string(), "-c", "main.cxx"}, work, work / "main.cxx");
    denied_key.resolved_driver = fs::weakly_canonical(denied);
    const auto denied_result = service.query(denied_key);
    expect(!denied_result.has_value(),
           "unauthorized drivers produce no configuration");
    expect(!fs::exists(denied_log),
           "unauthorized drivers are never executed");
    expect(service.execution_count() == 2,
           "unauthorized drivers do not increment the execution counter");

    auto missing_key = allowed_key;
    missing_key.resolved_driver = work / "allowed" / "bin" / "missing";
    try {
        (void)service.query(missing_key);
        expect(false, "missing authorized drivers must fail before execution");
    } catch (const scalps::QueryDriverError &error) {
        expect(std::string_view(error.what()).find(
                   "compiler query driver does not exist") !=
                   std::string_view::npos &&
                   std::string_view(error.what()).find(
                       missing_key.resolved_driver.string()) !=
                       std::string_view::npos &&
                   std::string_view(error.what()).find(
                       "regenerate the compilation database") !=
                       std::string_view::npos,
               "missing drivers identify the stale path and recovery");
    }
    expect(service.execution_count() == 2,
           "missing drivers do not start a query process");

    const auto bad_driver = work / "allowed" / "bin" / "bad-driver";
    write_executable(bad_driver, "#!/bin/sh\necho 'not a gcc listing'\nexit 0\n");
    auto bad_key = allowed_key;
    bad_key.resolved_driver = fs::weakly_canonical(bad_driver);
    try {
        (void)service.query(bad_key);
        expect(false, "malformed driver output must fail the query");
    } catch (const scalps::QueryDriverError &error) {
        expect(std::string_view(error.what()).find("include") !=
                   std::string_view::npos,
               "malformed output has a distinct parse diagnostic");
    }
    const auto executions_after_failure = service.execution_count();
    try {
        (void)service.query(bad_key);
        expect(false, "failed queries remain failed on cache replay");
    } catch (const scalps::QueryDriverError &) {
    }
    expect(service.execution_count() == executions_after_failure,
           "failed query results are cached for the rest of the run");

    const auto exit_driver = work / "allowed" / "bin" / "exit-driver";
    write_executable(exit_driver, "#!/bin/sh\nexit 3\n");
    auto exit_key = allowed_key;
    exit_key.resolved_driver = fs::weakly_canonical(exit_driver);
    exit_key.language = "c";
    try {
        (void)service.query(exit_key);
        expect(false, "nonzero driver exit must fail the query");
    } catch (const scalps::QueryDriverError &error) {
        expect(std::string_view(error.what()).find("exit code 3") !=
                   std::string_view::npos,
               "process failures report the exit code");
    }
}

void test_concurrent_query_cache(const fs::path &root) {
    const auto work = root / "concurrent-cache-work";
    fs::create_directories(work);
    const auto log = work / "driver.log";
    const auto marker = work / "driver.cwd";
    const auto driver = work / "allowed" / "bin" / "driver";
    const auto c_started = work / "c.started";
    const auto cxx_started = work / "cxx.started";
    const auto release = work / "release";
    write_executable(
        driver,
        "#!/bin/sh\n"
        "printf '%s\\n' \"$0 $*\" >> '" +
            log.string() +
            "'\n"
            "pwd > '" +
            marker.string() +
            "'\n"
            "previous=\n"
            "language=\n"
            "for arg in \"$@\"; do\n"
            "  if [ \"$arg\" = '-print-file-name=include' ]; then\n"
            "    printf '%s\\n' '/builtin/include'\n"
            "    exit 0\n"
            "  fi\n"
            "  if [ \"$previous\" = '-x' ]; then language=$arg; fi\n"
            "  previous=$arg\n"
            "done\n"
            "if [ \"$language\" = 'c' ]; then\n"
            "  : > '" +
            c_started.string() +
            "'\n"
            "else\n"
            "  : > '" +
            cxx_started.string() +
            "'\n"
            "fi\n"
            "while [ ! -e '" +
            release.string() +
            "' ]; do sleep 0.01; done\n"
            "cat <<'EOF'\n"
            "Target: x86_64-unknown-linux-gnu\n"
            "#include <...> search starts here:\n"
            " /sys/include\n"
            " /builtin/include\n"
            " /usr/include\n"
            "End of search list.\n"
            "EOF\n");
    const auto patterns = std::vector<scalps::QueryDriverPattern>{
        scalps::parse_query_driver_pattern(
            (work / "allowed" / "**").generic_string()),
    };
    scalps::CompilerQueryService service(patterns);

    auto cxx_key = *scalps::make_compiler_query_key(
        {driver.string(), "-c", "main.cxx"}, work, work / "main.cxx");
    cxx_key.resolved_driver = fs::weakly_canonical(driver);
    auto c_key = cxx_key;
    c_key.language = "c";

    constexpr std::size_t thread_count = 16;
    std::atomic<std::size_t> ready = 0;
    std::atomic<bool> start = false;
    std::vector<std::optional<scalps::CompilerQueryResult>> results(
        thread_count);
    std::vector<std::string> errors(thread_count);
    std::vector<std::thread> threads;
    for (std::size_t index = 0; index < thread_count; ++index) {
        threads.emplace_back([&, index] {
            ready.fetch_add(1, std::memory_order_release);
            while (!start.load(std::memory_order_acquire)) {
                std::this_thread::yield();
            }
            try {
                results[index] = service.query(index % 2 == 0 ? cxx_key : c_key);
            } catch (const std::exception &error) {
                errors[index] = error.what();
            }
        });
    }
    while (ready.load(std::memory_order_acquire) != thread_count) {
        std::this_thread::yield();
    }
    start.store(true, std::memory_order_release);

    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while ((!fs::exists(c_started) || !fs::exists(cxx_started)) &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const bool distinct_keys_started_together =
        fs::exists(c_started) && fs::exists(cxx_started);
    std::ofstream(release) << "continue\n";

    for (auto &thread : threads) {
        thread.join();
    }

    for (std::size_t index = 0; index < thread_count; ++index) {
        expect(errors[index].empty(),
               "concurrent successful queries do not throw");
        expect(results[index].has_value() &&
                   results[index]->target == "x86_64-unknown-linux-gnu" &&
                   results[index]->system_includes ==
                       std::vector<fs::path>({"/sys/include", "/usr/include"}) &&
                   results[index]->builtin_include_directory ==
                       fs::path("/builtin/include"),
               "concurrent successful query results are stable");
    }
    expect(service.execution_count() == 4,
           "each distinct successful key starts one process pair");
    expect(distinct_keys_started_together,
           "distinct query keys run concurrently");
}

void test_concurrent_failed_and_unauthorized_queries(const fs::path &root) {
    const auto work = root / "concurrent-failure-work";
    fs::create_directories(work);
    const auto failed_log = work / "failed.log";
    const auto failed = work / "allowed" / "bin" / "failed";
    write_executable(failed, "#!/bin/sh\necho called >> '" +
                                 failed_log.string() + "'\nexit 3\n");
    const auto denied_log = work / "denied.log";
    const auto denied = work / "denied" / "bin" / "driver";
    write_executable(denied, "#!/bin/sh\necho called >> '" +
                                 denied_log.string() + "'\nexit 0\n");
    const auto patterns = std::vector<scalps::QueryDriverPattern>{
        scalps::parse_query_driver_pattern(
            (work / "allowed" / "**").generic_string()),
    };
    scalps::CompilerQueryService service(patterns);
    auto failed_key = *scalps::make_compiler_query_key(
        {failed.string(), "-c", "main.cxx"}, work, work / "main.cxx");
    failed_key.resolved_driver = fs::weakly_canonical(failed);

    constexpr std::size_t thread_count = 12;
    std::vector<std::string> errors(thread_count);
    std::vector<std::thread> threads;
    for (std::size_t index = 0; index < thread_count; ++index) {
        threads.emplace_back([&, index] {
            try {
                (void)service.query(failed_key);
            } catch (const scalps::QueryDriverError &error) {
                errors[index] = error.what();
            }
        });
    }
    for (auto &thread : threads) {
        thread.join();
    }
    for (const auto &error : errors) {
        expect(error == errors.front() && error.find("exit code 3") !=
                                             std::string::npos,
               "concurrent failed queries replay one stable failure");
    }
    expect(service.execution_count() == 1,
           "one failed key starts only one early probe");

    auto denied_key = failed_key;
    denied_key.resolved_driver = fs::weakly_canonical(denied);
    std::vector<unsigned char> denied_results(thread_count, 0);
    threads.clear();
    for (std::size_t index = 0; index < thread_count; ++index) {
        threads.emplace_back([&, index] {
            denied_results[index] =
                service.query(denied_key).has_value() ? 1 : 0;
        });
    }
    for (auto &thread : threads) {
        thread.join();
    }
    expect(std::none_of(denied_results.begin(), denied_results.end(),
                        [](unsigned char value) { return value != 0; }),
           "concurrent unauthorized queries return no configuration");
    expect(!fs::exists(denied_log),
           "concurrent unauthorized queries never execute the driver");
    expect(service.execution_count() == 1,
           "unauthorized queries do not start processes");
}

void test_query_key_construction() {
    const fs::path directory = "/work/project";
    const fs::path source = "/work/project/src/main.cxx";

    const auto key = scalps::make_compiler_query_key(
        {"g++", "-c", "-m64", "-mabi=ms", "-nostdinc++", "--sysroot",
         "/sysroot", "-isysroot", "/isys", "--target=aarch64-linux",
         "--stdlib=libc++", "-plugin", "evil.so", "-specs=hack.specs",
         "-B", "/evil", "src/main.cxx"},
        directory, source);
    expect(key.has_value(), "a usable C++ command produces a query key");
    expect(key->language == "c++",
           "language is inferred from the source extension");
    // Underscore-heavy basenames previously exposed a dangling StringRef in
    // extension inference (temporary path.string() destroyed before use).
    for (const auto *name :
         {"output_format.cxx", "query_driver.cxx", "text_analysis.cxx",
          "definition_test.cxx", "cli_json_check.cxx"}) {
        const auto inferred = scalps::make_compiler_query_key(
            {"g++", "-c", name}, directory, directory / "src" / name);
        expect(inferred.has_value() && inferred->language == "c++",
               "language inference is stable for multi-token basenames");
    }
    expect(key->standard_includes, "standard includes remain enabled");
    expect(!key->standard_cxx_includes, "-nostdinc++ is recorded");
    expect(key->sysroot == "/sysroot", "--sysroot is recorded");
    expect(key->isysroot == "/isys", "-isysroot is recorded");
    expect(key->target == "aarch64-linux", "--target is recorded");
    expect(key->stdlib == "libc++", "--stdlib is recorded");
    expect(key->multilib_options ==
               std::vector<std::string>({"-m64", "-mabi=ms"}),
           "reviewed multilib options are recorded in order");
    expect(key->resolved_driver.empty(),
           "query-key construction does not resolve the driver");

    const auto explicit_language = scalps::make_compiler_query_key(
        {"clang", "-x", "c", "-c", "file.c"}, directory,
        "/work/project/file.c");
    expect(explicit_language.has_value() &&
               explicit_language->language == "c",
           "explicit -x overrides extension inference");

    const auto joined_language = scalps::make_compiler_query_key(
        {"clang", "-xc++-header", "-c", "file.h"}, directory,
        "/work/project/file.h");
    expect(joined_language.has_value() &&
               joined_language->language == "c++-header",
           "joined -x forms are accepted");

    for (const auto &arguments :
         std::vector<std::vector<std::string>>{
             {"clang", "-target=powerpc64le-linux", "-c", "file.cxx"},
             {"clang", "--target", "powerpc64le-linux", "-c", "file.cxx"},
         }) {
        const auto target_key = scalps::make_compiler_query_key(
            arguments, directory, source);
        expect(target_key.has_value() &&
                   target_key->target == "powerpc64le-linux",
               "joined and separate target forms are recorded consistently");
    }

    const auto discovery = scalps::discovery_arguments_for_query(*key);
    expect(discovery.size() >= 2 && discovery[0] == "-x" &&
               discovery[1] == "c++",
           "discovery args begin with -x language");
    auto contains = [&](std::string_view item) {
        return std::find(discovery.begin(), discovery.end(), item) !=
               discovery.end();
    };
    expect(contains("-nostdinc++"),
           "discovery args forward standard-include suppression");
    expect(contains("--sysroot") && contains("/sysroot"),
           "discovery args forward sysroot");
    expect(contains("-m64") && contains("-mabi=ms"),
           "discovery args forward multilib options");
    expect(!contains("-plugin") && !contains("evil.so"),
           "discovery args never forward plugins");
    expect(!contains("-specs=hack.specs"),
           "discovery args never forward specs files");
    expect(!contains("-B") && !contains("/evil"),
           "discovery args never forward -B program paths");

    const auto empty = scalps::make_compiler_query_key(
        {}, directory, source);
    expect(!empty.has_value(), "empty commands produce no query key");

    const auto fingerprint_a = key->fingerprint();
    auto key_b = *key;
    key_b.multilib_options.push_back("-m32");
    expect(fingerprint_a != key_b.fingerprint(),
           "multilib changes alter the query-key fingerprint");
    expect(fingerprint_a == key->fingerprint(),
           "query-key fingerprints are stable");
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 2) {
        std::cerr << "usage: " << argv[0] << " <test-directory>\n";
        return 2;
    }

    const fs::path root = fs::absolute(argv[1]);
    fs::remove_all(root);
    fs::create_directories(root);

    test_pattern_validation();
    test_allowlist_matching(root / "match");
    test_compiler_resolution(root / "resolve");
    test_authorization(root / "auth");
    test_query_key_construction();
    test_parse_and_builtin_removal(root / "parse");
    test_process_bounds(root / "process");
    test_process_launch_with_live_threads(root / "threaded-process");
    test_query_service_security_and_cache(root / "service");
    test_concurrent_query_cache(root / "concurrent-cache");
    test_concurrent_failed_and_unauthorized_queries(
        root / "concurrent-failure");

    std::cout << "query driver tests passed\n";
    return 0;
}
