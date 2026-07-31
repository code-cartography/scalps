#include "scalps/index_lock.hxx"

#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace {

namespace fs = std::filesystem;

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "index lock test failed: " << message << '\n';
        std::exit(1);
    }
}

void remove_tree(const fs::path &path) {
    std::error_code error;
    fs::remove_all(path, error);
}

// Child holds the exclusive lock until parent writes a single byte to the pipe
// or the child is terminated.
void child_hold_lock(const fs::path &index_path, int wait_read_fd) {
    try {
        scalps::IndexRefreshLock lock(index_path);
        char byte = 0;
        const auto read_result = ::read(wait_read_fd, &byte, 1);
        if (read_result < 0) {
            std::_Exit(2);
        }
        std::_Exit(0);
    } catch (...) {
        std::_Exit(3);
    }
}

pid_t spawn_holder(const fs::path &index_path, int *wait_write_fd) {
    int pipe_fds[2];
    expect(::pipe(pipe_fds) == 0, "test can create a hold pipe");
    const pid_t child = ::fork();
    expect(child >= 0, "test can fork a lock holder");
    if (child == 0) {
        ::close(pipe_fds[1]);
        child_hold_lock(index_path, pipe_fds[0]);
    }
    ::close(pipe_fds[0]);
    *wait_write_fd = pipe_fds[1];

    // Wait until the child owns the lock (or fails).
    for (int attempt = 0; attempt < 200; ++attempt) {
        if (scalps::probe_index_refresh_lock(index_path) ==
            scalps::IndexLockProbe::held) {
            return child;
        }
        int status = 0;
        const pid_t waited = ::waitpid(child, &status, WNOHANG);
        if (waited == child) {
            std::cerr << "holder exited early with status " << status << '\n';
            expect(false, "lock holder stays alive until released");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    expect(false, "holder acquires the lock promptly");
    return child;
}

void release_holder(pid_t child, int wait_write_fd) {
    const char byte = 'x';
    expect(::write(wait_write_fd, &byte, 1) == 1,
           "test can release the lock holder");
    ::close(wait_write_fd);
    int status = 0;
    expect(::waitpid(child, &status, 0) == child, "holder wait succeeds");
    expect(WIFEXITED(status) && WEXITSTATUS(status) == 0,
           "holder exits cleanly after release");
}

void kill_holder(pid_t child, int wait_write_fd) {
    ::close(wait_write_fd);
    expect(::kill(child, SIGKILL) == 0, "test can kill the lock holder");
    int status = 0;
    expect(::waitpid(child, &status, 0) == child, "killed holder is reaped");
    expect(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL,
           "holder died from SIGKILL");
}

void test_lock_path_derivation(const fs::path &root) {
    const auto index = root / "project" / ".scalps" / "index.sqlite";
    expect(scalps::index_lock_path(index) ==
               root / "project" / ".scalps" / "index.sqlite.lock",
           "lock path appends .lock to the index file name");
    try {
        (void)scalps::index_lock_path(root / "project" / "");
        expect(false, "empty filename is rejected");
    } catch (const scalps::IndexLockError &error) {
        expect(std::string_view(error.what()).find("does not name a file") !=
                   std::string_view::npos,
               "empty filename diagnostic is clear");
    }
}

void test_acquire_release_and_persistent_sidecar(const fs::path &root) {
    const auto index = root / "acquire" / "index.sqlite";
    const auto lock_path = scalps::index_lock_path(index);

    expect(scalps::probe_index_refresh_lock(index) ==
               scalps::IndexLockProbe::free,
           "missing sidecar probes free");

    {
        scalps::IndexRefreshLock lock(index);
        expect(lock.owns_lock(), "constructor owns the lock");
        expect(lock.lock_path() == lock_path, "lock reports sidecar path");
        expect(fs::is_regular_file(lock_path), "sidecar file is created");
        // F_GETLK ignores locks owned by the calling process, so same-process
        // probe stays free while owns_lock() remains true.
        expect(scalps::probe_index_refresh_lock(index) ==
                   scalps::IndexLockProbe::free,
               "same-process probe does not see its own lock");
    }

    expect(fs::is_regular_file(lock_path),
           "sidecar remains after normal release");
    expect(scalps::probe_index_refresh_lock(index) ==
               scalps::IndexLockProbe::free,
           "unlocked leftover sidecar probes free");

    {
        scalps::IndexRefreshLock again(index);
        expect(again.owns_lock(), "leftover sidecar can be locked again");
    }
}

void test_contention_across_processes(const fs::path &root) {
    const auto index = root / "contend" / "index.sqlite";
    int wait_write_fd = -1;
    const pid_t holder = spawn_holder(index, &wait_write_fd);

    bool busy = false;
    try {
        scalps::IndexRefreshLock second(index);
        (void)second;
    } catch (const scalps::IndexLockBusyError &error) {
        busy = true;
        expect(std::string_view(error.what()).find(
                   "indexing already in progress") != std::string_view::npos,
               "contention diagnostic names the busy state");
    }
    expect(busy, "second process sees IndexLockBusyError");
    expect(scalps::probe_index_refresh_lock(index) ==
               scalps::IndexLockProbe::held,
           "probe reports held while contending");

    release_holder(holder, wait_write_fd);
    expect(scalps::probe_index_refresh_lock(index) ==
               scalps::IndexLockProbe::free,
           "probe is free after normal holder release");

    scalps::IndexRefreshLock after(index);
    expect(after.owns_lock(), "lock is reusable after contention ends");
}

void test_independent_index_paths(const fs::path &root) {
    const auto first = root / "independent" / "a" / "index.sqlite";
    const auto second = root / "independent" / "b" / "index.sqlite";
    int wait_write_fd = -1;
    const pid_t holder = spawn_holder(first, &wait_write_fd);

    scalps::IndexRefreshLock lock_b(second);
    expect(lock_b.owns_lock(),
           "a second index path can be locked while another is held");
    expect(scalps::probe_index_refresh_lock(first) ==
               scalps::IndexLockProbe::held,
           "first path remains held by its owner process");
    // Same-process probe of second stays free; prove independence by
    // acquiring second without IndexLockBusyError while first is held.
    expect(scalps::probe_index_refresh_lock(second) ==
               scalps::IndexLockProbe::free,
           "second path is free to the locking process itself");

    bool first_busy = false;
    try {
        scalps::IndexRefreshLock conflict(first);
        (void)conflict;
    } catch (const scalps::IndexLockBusyError &) {
        first_busy = true;
    }
    expect(first_busy, "first path still contends while second is held");

    release_holder(holder, wait_write_fd);
}

void test_process_exit_releases_lock(const fs::path &root) {
    const auto index = root / "crash" / "index.sqlite";
    int wait_write_fd = -1;
    const pid_t holder = spawn_holder(index, &wait_write_fd);
    expect(scalps::probe_index_refresh_lock(index) ==
               scalps::IndexLockProbe::held,
           "holder owns the lock before kill");

    kill_holder(holder, wait_write_fd);

    bool acquired = false;
    for (int attempt = 0; attempt < 200; ++attempt) {
        if (scalps::probe_index_refresh_lock(index) ==
            scalps::IndexLockProbe::free) {
            try {
                scalps::IndexRefreshLock lock(index);
                acquired = lock.owns_lock();
                break;
            } catch (const scalps::IndexLockBusyError &) {
                // Kernel may need a moment after reaping.
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    expect(acquired, "killed holder releases the advisory lock");
    expect(fs::is_regular_file(scalps::index_lock_path(index)),
           "sidecar survives process death");
}

void test_invalid_lock_paths(const fs::path &root) {
    const auto file_parent = root / "invalid" / "not-a-dir";
    fs::create_directories(file_parent.parent_path());
    {
        std::ofstream stream(file_parent);
        stream << "blocking parent\n";
        expect(stream.good(), "test can create a blocking parent file");
    }
    const auto index = file_parent / "index.sqlite";
    bool failed = false;
    try {
        scalps::IndexRefreshLock lock(index);
        (void)lock;
    } catch (const scalps::IndexLockError &error) {
        failed = true;
        expect(std::string_view(error.what()).find("cannot create") !=
                       std::string_view::npos ||
                   std::string_view(error.what()).find("cannot open") !=
                       std::string_view::npos,
               "invalid parent produces a path/system diagnostic");
        expect(dynamic_cast<const scalps::IndexLockBusyError *>(&error) ==
                   nullptr,
               "invalid parent is not reported as contention");
    }
    expect(failed, "lock acquisition fails for an unusable parent path");

    const auto directory_as_index = root / "invalid" / "dir-index";
    fs::create_directories(directory_as_index);
    // index_lock_path("dir-index") -> "dir-index.lock" beside it, which is fine;
    // instead make the lock path itself a directory.
    const auto lock_as_dir = root / "invalid" / "index.sqlite.lock";
    fs::create_directories(lock_as_dir);
    const auto blocked_index = root / "invalid" / "index.sqlite";
    failed = false;
    try {
        scalps::IndexRefreshLock lock(blocked_index);
        (void)lock;
    } catch (const scalps::IndexLockError &error) {
        failed = true;
        expect(dynamic_cast<const scalps::IndexLockBusyError *>(&error) ==
                   nullptr,
               "directory lock path is not contention");
    }
    expect(failed, "directory lock path is rejected");

    failed = false;
    try {
        (void)scalps::probe_index_refresh_lock(blocked_index);
    } catch (const scalps::IndexLockError &error) {
        failed = true;
        expect(std::string_view(error.what()).find("not a regular file") !=
                   std::string_view::npos,
               "probe rejects a non-file sidecar");
    }
    expect(failed, "probe fails for a directory sidecar");
}

void test_move_and_early_release(const fs::path &root) {
    const auto index = root / "move" / "index.sqlite";
    scalps::IndexRefreshLock original(index);
    expect(original.owns_lock(), "original owns the lock");

    scalps::IndexRefreshLock moved(std::move(original));
    expect(moved.owns_lock(), "moved lock retains ownership");
    expect(!original.owns_lock(), "source no longer owns after move");

    moved.release();
    expect(!moved.owns_lock(), "explicit release drops ownership");
    expect(scalps::probe_index_refresh_lock(index) ==
               scalps::IndexLockProbe::free,
           "probe is free after early release");

    scalps::IndexRefreshLock again(index);
    again.release();
    expect(scalps::probe_index_refresh_lock(index) ==
               scalps::IndexLockProbe::free,
           "second early release leaves lock free");
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 2) {
        std::cerr << "usage: scalps_index_lock_test <work-directory>\n";
        return 2;
    }

    const fs::path root = argv[1];
    remove_tree(root);
    fs::create_directories(root);

    test_lock_path_derivation(root);
    test_acquire_release_and_persistent_sidecar(root);
    test_contention_across_processes(root);
    test_independent_index_paths(root);
    test_process_exit_releases_lock(root);
    test_invalid_lock_paths(root);
    test_move_and_early_release(root);

    return 0;
}
