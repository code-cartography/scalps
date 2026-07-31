#include <chrono>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <spawn.h>
#include <string>
#include <string_view>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

extern char **environ;

namespace {

namespace fs = std::filesystem;

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "process coordination test failed: " << message << '\n';
        std::exit(1);
    }
}

struct CommandResult {
    int exit_code = -1;
    std::string output;
    std::string error;
};

std::string read_file(const fs::path &path) {
    std::ifstream stream(path);
    return std::string(std::istreambuf_iterator<char>(stream),
                       std::istreambuf_iterator<char>());
}

void write_text(const fs::path &path, std::string_view text) {
    fs::create_directories(path.parent_path());
    std::ofstream stream(path);
    stream << text;
    expect(stream.good(), "test can write " + path.string());
}

std::string make_compile_commands(const fs::path &project,
                                  const std::string &compiler) {
    const auto source = project / "source.cxx";
    return "[{"
           "\"directory\":\"" +
           project.string() +
           "\","
           "\"file\":\"source.cxx\","
           "\"arguments\":[\"" +
           compiler + "\",\"-std=c++17\",\"-c\",\"source.cxx\"]"
                      "}]";
}

void setup_project(const fs::path &project, const std::string &compiler) {
    fs::remove_all(project);
    fs::create_directories(project / "build");
    fs::create_directories(project / ".scalps");
    write_text(project / ".scalps" / "query-driver", "none\n");
    write_text(project / "source.cxx",
               "namespace fixture { int coordinationTarget() { return 1; } }\n");
    write_text(project / "build" / "compile_commands.json",
               make_compile_commands(project, compiler));
    write_text(project / ".git" / "HEAD", "ref: refs/heads/main\n");
    write_text(project / ".git" / "refs" / "heads" / "main",
               "0123456789abcdef0123456789abcdef01234567\n");
}

CommandResult run_scalps(const fs::path &scalps, const fs::path &project,
                         const std::vector<std::string> &args,
                         const std::vector<std::string> &extra_env = {}) {
    const auto stdout_path = project / ".scalps" / "test-stdout";
    const auto stderr_path = project / ".scalps" / "test-stderr";
    fs::remove(stdout_path);
    fs::remove(stderr_path);

    std::vector<std::string> storage;
    storage.reserve(args.size() + 1);
    storage.push_back(scalps.string());
    for (const auto &arg : args) {
        storage.push_back(arg);
    }
    std::vector<char *> argv;
    argv.reserve(storage.size() + 1);
    for (auto &entry : storage) {
        argv.push_back(entry.data());
    }
    argv.push_back(nullptr);

    std::vector<std::string> env_storage;
    for (char **entry = environ; entry != nullptr && *entry != nullptr;
         ++entry) {
        env_storage.emplace_back(*entry);
    }
    for (const auto &entry : extra_env) {
        const auto eq = entry.find('=');
        expect(eq != std::string::npos, "extra env entries must be KEY=value");
        const auto key = entry.substr(0, eq + 1);
        bool replaced = false;
        for (auto &existing : env_storage) {
            if (existing.rfind(key, 0) == 0) {
                existing = entry;
                replaced = true;
                break;
            }
        }
        if (!replaced) {
            env_storage.push_back(entry);
        }
    }
    std::vector<char *> envp;
    envp.reserve(env_storage.size() + 1);
    for (auto &entry : env_storage) {
        envp.push_back(entry.data());
    }
    envp.push_back(nullptr);

    posix_spawn_file_actions_t actions;
    expect(posix_spawn_file_actions_init(&actions) == 0,
           "spawn file actions init");
    expect(posix_spawn_file_actions_addopen(
               &actions, STDOUT_FILENO, stdout_path.c_str(),
               O_WRONLY | O_CREAT | O_TRUNC, 0644) == 0,
           "redirect stdout");
    expect(posix_spawn_file_actions_addopen(
               &actions, STDERR_FILENO, stderr_path.c_str(),
               O_WRONLY | O_CREAT | O_TRUNC, 0644) == 0,
           "redirect stderr");

    // posix_spawn inherits cwd; temporarily enter the project so default
    // compile_commands and .scalps/query-driver paths resolve correctly.
    const auto previous = fs::current_path();
    fs::current_path(project);
    pid_t child = 0;
    const int spawn_status =
        posix_spawn(&child, scalps.c_str(), &actions, nullptr, argv.data(),
                    envp.data());
    fs::current_path(previous);
    posix_spawn_file_actions_destroy(&actions);
    expect(spawn_status == 0, "posix_spawn of scalps succeeds");

    int status = 0;
    expect(::waitpid(child, &status, 0) == child, "wait for scalps child");
    CommandResult result;
    if (WIFEXITED(status)) {
        result.exit_code = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        result.exit_code = 128 + WTERMSIG(status);
    }
    result.output = read_file(stdout_path);
    result.error = read_file(stderr_path);
    return result;
}

struct HeldIndex {
    pid_t pid = -1;
    fs::path hold_path;
    fs::path ready_path;
};

HeldIndex start_held_index(const fs::path &scalps, const fs::path &project,
                           const std::vector<std::string> &index_args) {
    HeldIndex held;
    held.hold_path = project / ".scalps" / "test-hold";
    held.ready_path = project / ".scalps" / "test-ready";
    fs::remove(held.hold_path);
    fs::remove(held.ready_path);
    write_text(held.hold_path, "hold\n");

    const auto stdout_path = project / ".scalps" / "held-stdout";
    const auto stderr_path = project / ".scalps" / "held-stderr";
    fs::remove(stdout_path);
    fs::remove(stderr_path);

    std::vector<std::string> storage;
    storage.push_back(scalps.string());
    storage.insert(storage.end(), index_args.begin(), index_args.end());
    std::vector<char *> argv;
    for (auto &entry : storage) {
        argv.push_back(entry.data());
    }
    argv.push_back(nullptr);

    std::vector<std::string> env_storage;
    for (char **entry = environ; entry != nullptr && *entry != nullptr;
         ++entry) {
        env_storage.emplace_back(*entry);
    }
    env_storage.push_back("SCALPS_TEST_INDEX_HOLD=" + held.hold_path.string());
    env_storage.push_back("SCALPS_TEST_INDEX_READY=" +
                          held.ready_path.string());
    std::vector<char *> envp;
    for (auto &entry : env_storage) {
        envp.push_back(entry.data());
    }
    envp.push_back(nullptr);

    posix_spawn_file_actions_t actions;
    expect(posix_spawn_file_actions_init(&actions) == 0, "held actions init");
    expect(posix_spawn_file_actions_addopen(
               &actions, STDOUT_FILENO, stdout_path.c_str(),
               O_WRONLY | O_CREAT | O_TRUNC, 0644) == 0,
           "held stdout redirect");
    expect(posix_spawn_file_actions_addopen(
               &actions, STDERR_FILENO, stderr_path.c_str(),
               O_WRONLY | O_CREAT | O_TRUNC, 0644) == 0,
           "held stderr redirect");

    const auto previous = fs::current_path();
    fs::current_path(project);
    expect(posix_spawn(&held.pid, scalps.c_str(), &actions, nullptr,
                       argv.data(), envp.data()) == 0,
           "spawn held index");
    fs::current_path(previous);
    posix_spawn_file_actions_destroy(&actions);

    for (int attempt = 0; attempt < 500; ++attempt) {
        if (fs::exists(held.ready_path)) {
            return held;
        }
        int status = 0;
        const pid_t waited = ::waitpid(held.pid, &status, WNOHANG);
        if (waited == held.pid) {
            std::cerr << "held index exited early:\n"
                      << read_file(stdout_path) << read_file(stderr_path)
                      << '\n';
            expect(false, "held index stays alive until released");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    expect(false, "held index becomes ready after lock acquisition");
    return held;
}

void release_held_index(HeldIndex &held) {
    fs::remove(held.hold_path);
    int status = 0;
    expect(::waitpid(held.pid, &status, 0) == held.pid, "wait for held index");
    expect(WIFEXITED(status), "held index exits normally after release");
    held.pid = -1;
}

void kill_held_index(HeldIndex &held) {
    expect(::kill(held.pid, SIGKILL) == 0, "kill held index");
    int status = 0;
    expect(::waitpid(held.pid, &status, 0) == held.pid, "reap killed index");
    fs::remove(held.hold_path);
    held.pid = -1;
}

std::uintmax_t file_size_or_zero(const fs::path &path) {
    std::error_code error;
    const auto size = fs::file_size(path, error);
    return error ? 0 : size;
}

void test_concurrent_commands(const fs::path &scalps, const fs::path &root,
                              const std::string &compiler) {
    const auto project = root / "commands";
    setup_project(project, compiler);
    const auto index = project / ".scalps" / "index.sqlite";

    auto baseline =
        run_scalps(scalps, project, {"index", "--project-root", "."});
    expect(baseline.exit_code == 0, "baseline index succeeds");
    expect(baseline.output.find("Index written:") != std::string::npos,
           "baseline writes an index");
    const auto prior_size = file_size_or_zero(index);
    expect(prior_size > 0, "baseline index exists");

    // Touch the source so a second index would do real work if allowed.
    write_text(project / "source.cxx",
               "namespace fixture { int coordinationTarget() { return 2; } }\n");

    auto held = start_held_index(scalps, project,
                                 {"index", "--project-root", ".", "--full"});

    auto second_index =
        run_scalps(scalps, project, {"index", "--project-root", "."});
    expect(second_index.exit_code == 2, "second index exits with status 2");
    expect(second_index.output.empty(), "second index leaves stdout empty");
    expect(second_index.error.find("indexing already in progress") !=
               std::string::npos,
           "second index reports active indexing");

    auto status =
        run_scalps(scalps, project, {"status", "--project-root", "."});
    expect(status.exit_code == 1, "status exits with status 1 while indexing");
    expect(status.output == "Indexing is in progress.\n",
           "status prints the active-refresh message");
    expect(status.error.empty(), "status stderr stays empty while indexing");

    auto search =
        run_scalps(scalps, project, {"search", "coordination target"});
    expect(search.exit_code == 2, "search exits with status 2 while indexing");
    expect(search.output.empty(), "search leaves stdout empty while indexing");
    expect(search.error.find("indexing is in progress") != std::string::npos,
           "search reports active refresh on stderr");

    auto json_search = run_scalps(
        scalps, project, {"search", "--format", "json", "coordination target"});
    expect(json_search.exit_code == 2,
           "JSON search exits with status 2 while indexing");
    expect(json_search.output.empty(),
           "JSON search leaves stdout empty while indexing");
    expect(json_search.error.find("indexing is in progress") !=
               std::string::npos,
           "JSON search reports active refresh on stderr");

    auto context =
        run_scalps(scalps, project, {"context", "fixture::coordinationTarget"});
    expect(context.exit_code == 2,
           "context exits with status 2 while indexing");
    expect(context.error.find("indexing is in progress") != std::string::npos,
           "context reports active refresh on stderr");

    // Prior complete generation must remain unchanged while the held indexer
    // has not yet published.
    expect(file_size_or_zero(index) == prior_size,
           "held incomplete refresh does not replace the prior index");

    release_held_index(held);

    auto after_status =
        run_scalps(scalps, project, {"status", "--project-root", "."});
    expect(after_status.exit_code == 0, "status is usable after release");
    expect(after_status.output.find("Index is fresh.") != std::string::npos,
           "status reports fresh after held refresh completes");

    auto after_search =
        run_scalps(scalps, project, {"search", "coordination target"});
    expect(after_search.exit_code == 0, "search works after release");
    expect(after_search.output.find("fixture::coordinationTarget") !=
               std::string::npos,
           "search finds the refreshed definition");
}

void test_explicit_index_path_and_independence(const fs::path &scalps,
                                               const fs::path &root,
                                               const std::string &compiler) {
    const auto project_a = root / "path-a";
    const auto project_b = root / "path-b";
    setup_project(project_a, compiler);
    setup_project(project_b, compiler);

    const auto index_a = project_a / "custom" / "a.sqlite";
    const auto index_b = project_b / "custom" / "b.sqlite";
    fs::create_directories(index_a.parent_path());
    fs::create_directories(index_b.parent_path());

    auto base_a = run_scalps(scalps, project_a,
                             {"index", "--project-root", ".", "--index",
                              index_a.string()});
    expect(base_a.exit_code == 0, "explicit path A indexes");
    auto base_b = run_scalps(scalps, project_b,
                             {"index", "--project-root", ".", "--index",
                              index_b.string()});
    expect(base_b.exit_code == 0, "explicit path B indexes");

    write_text(project_a / "source.cxx",
               "namespace fixture { int coordinationTarget() { return 3; } }\n");

    auto held =
        start_held_index(scalps, project_a,
                         {"index", "--project-root", ".", "--index",
                          index_a.string(), "--full"});

    auto conflict =
        run_scalps(scalps, project_a,
                   {"index", "--project-root", ".", "--index",
                    index_a.string()});
    expect(conflict.exit_code == 2, "explicit path contention fails");
    expect(conflict.error.find("indexing already in progress") !=
               std::string::npos,
           "explicit path contention message");

    auto other =
        run_scalps(scalps, project_b,
                   {"index", "--project-root", ".", "--index",
                    index_b.string()});
    expect(other.exit_code == 0,
           "a different index path is not blocked by an active refresh");

    auto search_b = run_scalps(
        scalps, project_b,
        {"search", "--index", index_b.string(), "coordination target"});
    expect(search_b.exit_code == 0, "search on free path works during hold");

    auto status_a =
        run_scalps(scalps, project_a,
                   {"status", "--project-root", ".", "--index",
                    index_a.string()});
    expect(status_a.exit_code == 1, "status on held explicit path");
    expect(status_a.output == "Indexing is in progress.\n",
           "status message for explicit held path");

    release_held_index(held);
}

void test_kill_releases_lock(const fs::path &scalps, const fs::path &root,
                             const std::string &compiler) {
    const auto project = root / "kill";
    setup_project(project, compiler);
    auto baseline =
        run_scalps(scalps, project, {"index", "--project-root", "."});
    expect(baseline.exit_code == 0, "kill-test baseline indexes");

    write_text(project / "source.cxx",
               "namespace fixture { int coordinationTarget() { return 4; } }\n");
    auto held = start_held_index(scalps, project,
                                 {"index", "--project-root", ".", "--full"});
    kill_held_index(held);

    bool recovered = false;
    for (int attempt = 0; attempt < 200; ++attempt) {
        auto retry =
            run_scalps(scalps, project, {"index", "--project-root", "."});
        if (retry.exit_code == 0) {
            recovered = true;
            break;
        }
        if (retry.error.find("indexing already in progress") ==
            std::string::npos) {
            std::cerr << retry.output << retry.error;
            expect(false, "unexpected index failure after kill");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    expect(recovered, "index recovers after the holder is killed");

    auto status =
        run_scalps(scalps, project, {"status", "--project-root", "."});
    expect(status.exit_code == 0, "status works after killed holder");
}

void test_initial_build_reports_indexing(const fs::path &scalps,
                                         const fs::path &root,
                                         const std::string &compiler) {
    const auto project = root / "initial";
    setup_project(project, compiler);
    // No prior index: a held first build must still report active indexing.
    auto held = start_held_index(scalps, project,
                                 {"index", "--project-root", "."});

    auto status =
        run_scalps(scalps, project, {"status", "--project-root", "."});
    expect(status.exit_code == 1,
           "status during initial build reports in progress");
    expect(status.output == "Indexing is in progress.\n",
           "status message during initial build");
    expect(status.error.find("does not exist") == std::string::npos,
           "status prefers active indexing over missing index");

    auto search =
        run_scalps(scalps, project, {"search", "coordination target"});
    expect(search.exit_code == 2, "search during initial build fails");
    expect(search.output.empty(), "search stdout empty during initial build");
    expect(search.error.find("indexing is in progress") != std::string::npos,
           "search reports indexing rather than missing index");

    release_held_index(held);
    auto after =
        run_scalps(scalps, project, {"search", "coordination target"});
    expect(after.exit_code == 0, "search works after initial build");
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 4) {
        std::cerr << "usage: scalps_process_coordination_test "
                     "<scalps> <compiler> <work-directory>\n";
        return 2;
    }

    const fs::path scalps = argv[1];
    const std::string compiler = argv[2];
    const fs::path root = argv[3];
    fs::remove_all(root);
    fs::create_directories(root);

    test_concurrent_commands(scalps, root, compiler);
    test_explicit_index_path_and_independence(scalps, root, compiler);
    test_kill_releases_lock(scalps, root, compiler);
    test_initial_build_reports_indexing(scalps, root, compiler);
    return 0;
}
