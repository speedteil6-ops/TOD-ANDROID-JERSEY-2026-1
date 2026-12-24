#include "assets/vfs.hpp"

#include <cerrno>
#include <fcntl.h>
#include <limits>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace tod::assets {
namespace {

class FileDescriptor {
public:
    explicit FileDescriptor(int fd) noexcept : fd_(fd) {}
    ~FileDescriptor() { if (fd_ != -1) close(fd_); }

    FileDescriptor(FileDescriptor&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
    FileDescriptor& operator=(FileDescriptor&& other) noexcept {
        std::swap(fd_, other.fd_);
        return *this;
    }

    FileDescriptor(const FileDescriptor&) = delete;
    FileDescriptor& operator=(const FileDescriptor&) = delete;

    int get() const noexcept { return fd_; }

private:
    int fd_;
};

class FileSource final : public ByteSource {
public:
    FileSource(FileDescriptor fd, std::uint64_t size)
        : fd_(std::move(fd)), size_(size) {}

    std::uint64_t size() const noexcept override { return size_; }

    bool readAt(std::uint64_t offset, void* destination,
                std::size_t count) const noexcept override {
        if (offset > size_ || count > size_ - offset
            || count > static_cast<std::size_t>(std::numeric_limits<ssize_t>::max())
            || (count != 0 && destination == nullptr)) {
            return false;
        }

        auto* cursor = static_cast<unsigned char*>(destination);
        while (count != 0) {
            ssize_t n = pread(fd_.get(), cursor, count, static_cast<off_t>(offset));
            if (n < 0 && errno == EINTR) {
                continue;
            }
            if (n <= 0) {
                return false;
            }
            cursor += n;
            offset += static_cast<std::uint64_t>(n);
            count -= static_cast<std::size_t>(n);
        }
        return true;
    }

private:
    FileDescriptor fd_;
    std::uint64_t size_;
};

constexpr int kDirectoryFlags = O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW;
constexpr int kFileFlags = O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK;

} // namespace

Vfs::Vfs(std::string root) : root_(std::move(root)) {}

std::unique_ptr<ByteSource> Vfs::open(std::string_view path) const {
    if (path.empty() || path.find('\0') != std::string_view::npos
        || path.find('\\') != std::string_view::npos) {
        return nullptr;
    }

    FileDescriptor directory(::open(root_.c_str(), kDirectoryFlags));
    while (directory.get() != -1) {
        const auto slash = path.find('/');
        const std::string component(path.substr(0, slash));
        if (component.empty() || component == "." || component == "..") {
            return nullptr;
        }
        if (slash == std::string_view::npos) {
            FileDescriptor file(openat(directory.get(), component.c_str(), kFileFlags));
            struct stat info {};
            if (file.get() == -1 || fstat(file.get(), &info) != 0
                || !S_ISREG(info.st_mode) || info.st_size < 0) {
                return nullptr;
            }
            return std::make_unique<FileSource>(std::move(file),
                                                static_cast<std::uint64_t>(info.st_size));
        }

        directory = FileDescriptor(openat(directory.get(), component.c_str(), kDirectoryFlags));
        path.remove_prefix(slash + 1);
    }
    return nullptr;
}

} // namespace tod::assets
