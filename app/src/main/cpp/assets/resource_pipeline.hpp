#pragma once

#include "assets/game_data.hpp"

#include <array>
#include <memory>
#include <string>
#include <vector>

namespace tod::assets {

// A small, bounds-checked reader shared by future format-specific decoders.
// It never owns the source and must not outlive it.
class BinaryReader final {
public:
    explicit BinaryReader(const ByteSource& source) noexcept : source_(source) {}
    std::uint64_t size() const noexcept { return source_.size(); }
    bool readBytes(std::uint64_t offset, void* out, std::size_t count) const noexcept;
    bool readU8(std::uint64_t offset, std::uint8_t& value) const noexcept;
    bool readU16LE(std::uint64_t offset, std::uint16_t& value) const noexcept;
    bool readU32LE(std::uint64_t offset, std::uint32_t& value) const noexcept;
    bool readF32LE(std::uint64_t offset, float& value) const noexcept;
    bool readCString(std::uint64_t offset, std::size_t maxBytes, std::string& value) const;
private:
    const ByteSource& source_;
};

struct ResourceContext {
    MainAssetType type;
    std::string_view name;
};

struct DecodedResource {
    MainAssetType type;
    std::string name;
    // Decoder-owned, validated CPU representation. GPU objects are forbidden here.
    std::vector<std::uint8_t> data;
};

enum class ResourceDecodeStatus { decoded, unsupported, invalidData };
struct ResourceDecodeResult {
    ResourceDecodeStatus status = ResourceDecodeStatus::unsupported;
    std::unique_ptr<DecodedResource> resource;
    ArchiveIssue issue{};
};

class ResourceDecoder {
public:
    virtual ~ResourceDecoder() = default;
    virtual ResourceDecodeResult decode(const ByteSource& payload,
                                        const ResourceContext& context) const = 0;
};

// Explicit registry: missing decoders are reported as unsupported, never guessed.
class ResourceDecoderRegistry final {
public:
    bool registerDecoder(MainAssetType type, const ResourceDecoder* decoder) noexcept;
    const ResourceDecoder* find(MainAssetType type) const noexcept;
    ResourceDecodeResult decode(MainAssetType type, const ByteSource& payload,
                                std::string_view name) const;
private:
    static constexpr std::size_t kTypeCount = 11;
    std::array<const ResourceDecoder*, kTypeCount> decoders_{};
};

} // namespace tod::assets
