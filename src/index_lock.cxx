#include "scalps/index_lock.hxx"

#include <cerrno>
#include <fcntl.h>
#include <string>
#include <string_view>
#include <sys/file.h>
#include <system_error>
#include <unistd.h>
#include <utility>

namespace scalps {
namespace {

namespace fs = std::filesystem;

void throw_system_lock_error(const fs::path &path, std::string_view action) {
    const int code = errno;
    throw IndexLockError("cannot " + std::string(action) + " index lock '" +
                         path.string() + "': " +
                         std::system_category().message(code));
}

void create_lock_parent(const fs::path &lock_path) {
    const auto parent = lock_path.parent_path();
    if (parent.empty()) {
        return;
    }
    std::error_code error;
    fs::create_directories(parent, error);
    if (error) {
        throw IndexLockError("cannot create index lock directory '" +
                             parent.string() + "': " + error.message());
    }
}

int open_lock_file(const fs::path &lock_path, int flags) {
    const int fd =
        ::open(lock_path.c_str(), flags | O_CLOEXEC, static_cast<mode_t>(0644));
    if (fd < 0) {
        throw_system_lock_error(lock_path, "open");
    }
    return fd;
}

} // namespace

IndexLockError::IndexLockError(const std::string &message)
    : std::runtime_error(message) {}

IndexLockBusyError::IndexLockBusyError(const fs::path &lock_path)
    : IndexLockError("indexing already in progress (lock held on '" +
                     lock_path.string() + "')") {}

fs::path index_lock_path(const fs::path &index_path) {
    if (index_path.empty() || index_path.filename().empty()) {
        throw IndexLockError("index path does not name a file: " +
                             index_path.string());
    }
    auto path = index_path;
    path += ".lock";
    return path;
}

IndexLockProbe probe_index_refresh_lock(const fs::path &index_path) {
    const auto lock_path = index_lock_path(index_path);
    std::error_code error;
    const auto status = fs::status(lock_path, error);
    if (error == std::errc::no_such_file_or_directory ||
        error == std::errc::not_a_directory ||
        (!error && !fs::exists(status))) {
        return IndexLockProbe::free;
    }
    if (error) {
        throw IndexLockError("cannot inspect index lock '" +
                             lock_path.string() + "': " + error.message());
    }
    if (!fs::is_regular_file(status)) {
        throw IndexLockError("index lock path is not a regular file: " +
                             lock_path.string());
    }

    const int fd = ::open(lock_path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        if (errno == ENOENT) {
            return IndexLockProbe::free;
        }
        throw_system_lock_error(lock_path, "open");
    }

    // A separate whole-file lock lets the owning process probe safely:
    // closing this descriptor cannot release a lock held through another one.
    if (::flock(fd, LOCK_EX | LOCK_NB) == 0) {
        ::flock(fd, LOCK_UN);
        ::close(fd);
        return IndexLockProbe::free;
    }
    const int code = errno;
    ::close(fd);
    if (code == EWOULDBLOCK || code == EAGAIN) {
        return IndexLockProbe::held;
    }
    throw IndexLockError("cannot probe index lock '" + lock_path.string() +
                         "': " + std::system_category().message(code));
}

IndexRefreshLock::IndexRefreshLock(const fs::path &index_path)
    : lock_path_(index_lock_path(index_path)) {
    create_lock_parent(lock_path_);
    fd_ = open_lock_file(lock_path_, O_RDWR | O_CREAT);

    if (::flock(fd_, LOCK_EX | LOCK_NB) != 0) {
        const int code = errno;
        ::close(fd_);
        fd_ = -1;
        if (code == EACCES || code == EAGAIN) {
            throw IndexLockBusyError(lock_path_);
        }
        throw IndexLockError("cannot lock index lock '" + lock_path_.string() +
                             "': " + std::system_category().message(code));
    }
}

IndexRefreshLock::~IndexRefreshLock() { release(); }

IndexRefreshLock::IndexRefreshLock(IndexRefreshLock &&other) noexcept
    : fd_(other.fd_), lock_path_(std::move(other.lock_path_)) {
    other.fd_ = -1;
}

IndexRefreshLock &IndexRefreshLock::operator=(
    IndexRefreshLock &&other) noexcept {
    if (this != &other) {
        release();
        fd_ = other.fd_;
        lock_path_ = std::move(other.lock_path_);
        other.fd_ = -1;
    }
    return *this;
}

const fs::path &IndexRefreshLock::lock_path() const { return lock_path_; }

bool IndexRefreshLock::owns_lock() const { return fd_ >= 0; }

void IndexRefreshLock::release() {
    if (fd_ < 0) {
        return;
    }
    ::flock(fd_, LOCK_UN);
    ::close(fd_);
    fd_ = -1;
}

} // namespace scalps
