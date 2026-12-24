#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace tod::assets {

class ByteSource {
public:
    virtual ~ByteSource() = default;
    virtual std::uint64_t size() const noexcept = 0;

    // Reads exactly count bytes or returns false. On failure, discard the buffer.
    virtual bool readAt(std::uint64_t offset, void* destination,
                        std::size_t count) const noexcept = 0;
};

class Vfs {
public:
    explicit Vfs(std::string root);

    // Only relative paths to regular files inside the root are accepted.
    std::unique_ptr<ByteSource> open(std::string_view path) const;

private:
    std::string root_;
};

} // namespace tod::assets
