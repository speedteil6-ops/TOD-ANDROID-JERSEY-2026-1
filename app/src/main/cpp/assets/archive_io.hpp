#pragma once

#include "assets/game_data.hpp"

#include <utility>

namespace tod::assets::detail {

inline bool contains(std::uint64_t size, std::uint64_t offset, std::uint64_t count) noexcept {
    return offset <= size && count <= size - offset;
}

inline std::uint16_t little16(const std::uint8_t* bytes) noexcept {
    return static_cast<std::uint16_t>(bytes[0] | (bytes[1] << 8));
}

inline std::uint32_t little32(const std::uint8_t* bytes) noexcept {
    return std::uint32_t{bytes[0]} | (std::uint32_t{bytes[1]} << 8)
         | (std::uint32_t{bytes[2]} << 16) | (std::uint32_t{bytes[3]} << 24);
}

inline std::nullptr_t invalid(ArchiveIssue& issue, const char* message,
                              std::uint64_t offset) noexcept {
    issue = {message, offset};
    return nullptr;
}

class SourceSlice final : public ByteSource {
public:
    SourceSlice(std::shared_ptr<const ByteSource> source, ByteRange range)
        : source_(std::move(source)), range_(range) {}

    std::uint64_t size() const noexcept override { return range_.size; }

    bool readAt(std::uint64_t offset, void* destination, std::size_t count) const noexcept override {
        if (!contains(range_.size, offset, count) || (count != 0 && !destination)) {
            return false;
        }
        return count == 0 || source_->readAt(range_.offset + offset, destination, count);
    }

private:
    std::shared_ptr<const ByteSource> source_;
    ByteRange range_;
};

} // namespace tod::assets::detail
