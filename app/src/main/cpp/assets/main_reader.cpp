#include "assets/archive_io.hpp"
#include "assets/archive_readers.hpp"

#include <algorithm>
#include <array>
#include <limits>

namespace tod::assets {
namespace {

using detail::contains;
using detail::invalid;
using detail::little32;

constexpr std::uint64_t kHeaderSize = 24;
constexpr std::uint64_t kSizeField = 4;
constexpr std::uint32_t kMaxEntries = 1'000'000;
constexpr std::size_t kMaxNameSize = 4096;
constexpr std::uint64_t kMaxNameBytes = 32 * 1024 * 1024;
constexpr std::uint32_t kPcDescriptorMarker = 0xBAADF00D;
constexpr std::size_t kDescriptorAlignment = 16;

class TodMainResources final : public MainResources {
public:
    TodMainResources(std::unique_ptr<ByteSource> source, MainHeader header,
                     std::uint64_t dataStart, std::vector<ByteRange> payloads)
        : source_(std::move(source)), header_(header), dataStart_(dataStart),
          payloads_(std::move(payloads)) {}

    const MainHeader* header() const noexcept override { return &header_; }
    std::uint64_t dataStart() const noexcept override { return dataStart_; }

    std::optional<ByteRange> payload(std::size_t index) const noexcept override {
        if (index >= payloads_.size()) {
            return {};
        }
        return payloads_[index];
    }

    std::unique_ptr<ByteSource> openPayload(std::size_t index) const override {
        const auto range = payload(index);
        return range ? std::make_unique<detail::SourceSlice>(source_, *range) : nullptr;
    }

    std::unique_ptr<ByteSource> openInfo() const override {
        return std::make_unique<detail::SourceSlice>(source_, ByteRange{kHeaderSize, header_.infoSize});
    }

private:
    std::shared_ptr<const ByteSource> source_;
    MainHeader header_;
    std::uint64_t dataStart_;
    std::vector<ByteRange> payloads_;
};

std::optional<MainAssetInfo> readDescriptor(const ByteSource& info, std::uint64_t infoOffset) {
    std::array<std::uint8_t, 8> descriptor{};
    if (infoOffset > std::numeric_limits<std::uint32_t>::max()
        || !info.readAt(infoOffset, descriptor.data(), descriptor.size())) {
        return {};
    }

    const auto type = little32(descriptor.data());
    const auto relativeName = little32(descriptor.data() + 4);
    if (type > static_cast<std::uint32_t>(MainAssetType::meshColor)
        || relativeName == 0 || relativeName == 0x80000000U) {
        return {};
    }
    const auto nameDelta = relativeName & 0xFFFFFFFCU;
    const auto signedDelta = std::int64_t{nameDelta}
        - ((nameDelta & 0x80000000U) ? 0x100000000LL : 0);
    const auto nameOffset = static_cast<std::int64_t>(infoOffset + 4) + signedDelta;
    if (nameOffset < 0 || static_cast<std::uint64_t>(nameOffset) >= info.size()) {
        return {};
    }

    MainAssetInfo asset{static_cast<MainAssetType>(type), {}, infoOffset};
    std::array<char, 256> buffer{};
    const auto nameStart = static_cast<std::uint64_t>(nameOffset);
    const auto available = std::min<std::uint64_t>(info.size() - nameStart, kMaxNameSize);
    for (std::uint64_t read = 0; read < available;) {
        const auto count =
            static_cast<std::size_t>(std::min<std::uint64_t>(available - read, buffer.size()));
        if (!info.readAt(nameStart + read, buffer.data(), count)) {
            return {};
        }
        const auto end = buffer.data() + count;
        const auto terminator = std::find(buffer.data(), end, '\0');
        asset.name.append(buffer.data(), static_cast<std::size_t>(terminator - buffer.data()));
        if (terminator != end) {
            if (asset.name.empty()) {
                return {};
            }
            return asset;
        }
        read += count;
    }
    return {};
}

} // namespace

std::optional<MainAssetInfo> MainResources::readAssetInfo(std::uint64_t infoOffset) const {
    const auto info = openInfo();
    return info ? readDescriptor(*info, infoOffset) : std::nullopt;
}

std::optional<std::vector<MainAssetInfo>> MainResources::indexPcDescriptors(ArchiveIssue& issue) const {
    issue = {};
    const auto info = openInfo();
    const auto* metadata = header();
    if (!info || !metadata || metadata->fileCount > kMaxEntries) {
        issue = {"Missing or unsupported MAIN descriptor source", kHeaderSize};
        return {};
    }
    std::vector<MainAssetInfo> assets;
    if (metadata->fileCount == 0) {
        return assets;
    }
    assets.reserve(metadata->fileCount);
    std::array<std::uint8_t, 16 * 1024> buffer{};
    std::uint64_t nameBytes = 0;
    for (std::uint64_t offset = 0; offset < info->size();) {
        const auto count =
            static_cast<std::size_t>(std::min<std::uint64_t>(info->size() - offset, buffer.size()));
        if (!info->readAt(offset, buffer.data(), count)) {
            issue = {"Could not read MAIN info region", kHeaderSize + offset};
            return {};
        }
        for (std::size_t position = 0; position + kDescriptorAlignment <= count;
             position += kDescriptorAlignment) {
            const auto* candidate = buffer.data() + position;
            if (little32(candidate) > static_cast<std::uint32_t>(MainAssetType::meshColor)
                || little32(candidate + 8) != 0 || little32(candidate + 12) != kPcDescriptorMarker) {
                continue;
            }
            auto asset = readDescriptor(*info, offset + position);
            if (!asset || asset->name.compare(0, 6, "/data/") != 0) {
                continue;
            }
            nameBytes += asset->name.size();
            if ((assets.empty() && asset->infoOffset != 0)
                || assets.size() == metadata->fileCount || nameBytes > kMaxNameBytes) {
                issue = {"Ambiguous or oversized MAIN descriptor index", kHeaderSize + offset + position};
                return {};
            }
            assets.push_back(std::move(*asset));
        }
        offset += count;
    }
    if (assets.size() != metadata->fileCount) {
        issue = {"Unsupported MAIN descriptor layout or damaged info region", kHeaderSize};
        return {};
    }
    return assets;
}

std::unique_ptr<MainResources> TodMainDecoder::decode(std::unique_ptr<ByteSource> source) const {
    ArchiveIssue issue;
    return decode(std::move(source), issue);
}

std::unique_ptr<MainResources> TodMainDecoder::decode(std::unique_ptr<ByteSource> source,
                                                     ArchiveIssue& issue) const {
    issue = {};
    std::array<std::uint8_t, kHeaderSize> bytes{};
    if (!source || !source->readAt(0, bytes.data(), bytes.size())) {
        return invalid(issue, "Truncated MAIN header", 0);
    }

    const MainHeader header{little32(bytes.data()), little32(bytes.data() + 4),
                            little32(bytes.data() + 8), little32(bytes.data() + 12),
                            little32(bytes.data() + 16), little32(bytes.data() + 20)};
    if (header.fileCount > kMaxEntries) {
        return invalid(issue, "Invalid or unsupported MAIN resource count", 12);
    }
    const auto fileSize = source->size();
    if (!contains(fileSize, kHeaderSize, header.infoSize)
        || header.infoSize < std::uint64_t{header.fileCount} * 8) {
        return invalid(issue, "Invalid MAIN info region size", 16);
    }
    const auto tableOffset = kHeaderSize + header.infoSize;
    const auto tableSize = std::uint64_t{header.fileCount} * kSizeField;
    if (!contains(fileSize, tableOffset, tableSize)) {
        return invalid(issue, "Truncated MAIN resource size table", tableOffset);
    }
    const auto dataStart = tableOffset + tableSize;
    auto nextPayload = dataStart;
    std::array<std::uint8_t, 16 * 1024> sizes{};
    std::vector<ByteRange> payloads;
    payloads.reserve(header.fileCount);
    for (std::uint64_t tableRead = 0; tableRead < tableSize;) {
        const auto chunkSize =
            static_cast<std::size_t>(std::min<std::uint64_t>(tableSize - tableRead, sizes.size()));
        const auto chunkOffset = tableOffset + tableRead;
        if (!source->readAt(chunkOffset, sizes.data(), chunkSize)) {
            return invalid(issue, "Could not read MAIN resource size table", chunkOffset);
        }
        for (std::size_t field = 0; field < chunkSize; field += kSizeField) {
            const auto bytesInPayload = little32(sizes.data() + field);
            if (bytesInPayload > std::numeric_limits<std::int32_t>::max()
                || !contains(fileSize, nextPayload, bytesInPayload)) {
                return invalid(issue, "MAIN resource payload exceeds file bounds", chunkOffset + field);
            }
            payloads.push_back({nextPayload, bytesInPayload});
            nextPayload += bytesInPayload;
        }
        tableRead += chunkSize;
    }
    if (nextPayload != fileSize) {
        return invalid(issue, "MAIN resource size table does not account for the file", nextPayload);
    }
    return std::make_unique<TodMainResources>(std::move(source), header, dataStart, std::move(payloads));
}

} // namespace tod::assets
