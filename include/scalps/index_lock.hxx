#pragma once

#include <filesystem>
#include <stdexcept>
#include <string>

namespace scalps {

// Errors while creating, opening, or locking the index refresh sidecar.
class IndexLockError : public std::runtime_error {
public:
    explicit IndexLockError(const std::string &message);
};

// Another process already holds the exclusive refresh lock for this index.
class IndexLockBusyError : public IndexLockError {
public:
    explicit IndexLockBusyError(const std::filesystem::path &lock_path);
};

// Result of probing whether a refresh lock is currently held.
enum class IndexLockProbe {
    free,
    held,
};

// Sidecar path for the resolved index file (index.sqlite -> index.sqlite.lock).
std::filesystem::path index_lock_path(const std::filesystem::path &index_path);

// Non-blocking probe: held when the exclusive lock is currently owned,
// including by the calling process.
// A missing or unlocked sidecar is free. Path and permission failures throw
// IndexLockError; they are not reported as free.
IndexLockProbe probe_index_refresh_lock(
    const std::filesystem::path &index_path);

// Exclusive, non-blocking advisory lock for one resolved index path.
// Creates the parent directory and persistent sidecar file, then holds the
// lock until destruction or release(). The OS drops the lock when the process
// exits; the sidecar file remains and is harmless when unlocked.
class IndexRefreshLock {
public:
    explicit IndexRefreshLock(const std::filesystem::path &index_path);
    ~IndexRefreshLock();

    IndexRefreshLock(const IndexRefreshLock &) = delete;
    IndexRefreshLock &operator=(const IndexRefreshLock &) = delete;
    IndexRefreshLock(IndexRefreshLock &&other) noexcept;
    IndexRefreshLock &operator=(IndexRefreshLock &&other) noexcept;

    const std::filesystem::path &lock_path() const;
    bool owns_lock() const;
    void release();

private:
    int fd_ = -1;
    std::filesystem::path lock_path_;
};

} // namespace scalps
