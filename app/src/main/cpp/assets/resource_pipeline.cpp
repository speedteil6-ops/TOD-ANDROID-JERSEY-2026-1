#include "assets/resource_pipeline.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>

namespace tod::assets {
namespace {
constexpr std::size_t typeIndex(MainAssetType type) noexcept {
    return static_cast<std::size_t>(type);
}
bool validType(MainAssetType type) noexcept {
    return typeIndex(type) < 11;
}
}

bool BinaryReader::readBytes(std::uint64_t offset, void* out, std::size_t count) const noexcept {
    if (offset > source_.size() || count > source_.size() - offset || (count && !out)) return false;
    return count == 0 || source_.readAt(offset, out, count);
}

bool BinaryReader::readU8(std::uint64_t offset, std::uint8_t& value) const noexcept {
    return readBytes(offset, &value, sizeof(value));
}

bool BinaryReader::readU16LE(std::uint64_t offset, std::uint16_t& value) const noexcept {
    std::array<std::uint8_t, 2> b{};
    if (!readBytes(offset, b.data(), b.size())) return false;
    value = static_cast<std::uint16_t>(b[0] | (std::uint16_t{b[1]} << 8));
    return true;
}

bool BinaryReader::readU32LE(std::uint64_t offset, std::uint32_t& value) const noexcept {
    std::array<std::uint8_t, 4> b{};
    if (!readBytes(offset, b.data(), b.size())) return false;
    value = std::uint32_t{b[0]} | (std::uint32_t{b[1]} << 8)
          | (std::uint32_t{b[2]} << 16) | (std::uint32_t{b[3]} << 24);
    return true;
}

bool BinaryReader::readF32LE(std::uint64_t offset, float& value) const noexcept {
    static_assert(sizeof(float) == sizeof(std::uint32_t), "32-bit float required");
    std::uint32_t bits = 0;
    if (!readU32LE(offset, bits)) return false;
    std::memcpy(&value, &bits, sizeof(value));
    return true;
}

bool BinaryReader::readCString(std::uint64_t offset, std::size_t maxBytes, std::string& value) const {
    value.clear();
    if (offset > source_.size() || maxBytes == 0) return false;
    const auto available = std::min<std::uint64_t>(source_.size() - offset, maxBytes);
    std::array<char, 256> chunk{};
    for (std::uint64_t done = 0; done < available;) {
        const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(chunk.size(), available - done));
        if (!readBytes(offset + done, chunk.data(), count)) return false;
        auto* end = chunk.data() + count;
        auto* zero = std::find(chunk.data(), end, '\0');
        value.append(chunk.data(), static_cast<std::size_t>(zero - chunk.data()));
        if (zero != end) return !value.empty();
        done += count;
    }
    value.clear();
    return false;
}

bool ResourceDecoderRegistry::registerDecoder(MainAssetType type, const ResourceDecoder* decoder) noexcept {
    if (!validType(type) || !decoder) return false;
    auto& slot = decoders_[typeIndex(type)];
    if (slot) return false;
    slot = decoder;
    return true;
}

const ResourceDecoder* ResourceDecoderRegistry::find(MainAssetType type) const noexcept {
    return validType(type) ? decoders_[typeIndex(type)] : nullptr;
}

ResourceDecodeResult ResourceDecoderRegistry::decode(MainAssetType type, const ByteSource& payload,
                                                      std::string_view name) const {
    const auto* decoder = find(type);
    if (!decoder) return {ResourceDecodeStatus::unsupported, nullptr, {"No decoder registered for resource type", 0}};
    const ResourceContext context{type, name};
    return decoder->decode(payload, context);
}

} // namespace tod::assets
