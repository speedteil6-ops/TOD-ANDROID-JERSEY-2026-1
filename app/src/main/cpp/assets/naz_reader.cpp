#include "assets/archive_io.hpp"
#include "assets/archive_readers.hpp"

#include <algorithm>
#include <array>

namespace tod::assets {
namespace {

using detail::contains;
using detail::invalid;
using detail::little16;
using detail::little32;

constexpr std::uint32_t kEndSignature = 0x16ED5B50;
constexpr std::uint32_t kEntrySignature = 0x0406F370;
constexpr std::uint64_t kEndSize = 22;
constexpr std::uint64_t kCentralHeaderSize = 46;
constexpr std::uint64_t kLocalHeaderSize = 30;
constexpr std::uint64_t kDataDescriptorSize = 12;
constexpr std::uint64_t kMaxCommentSize = 0xFFFF;
constexpr std::uint64_t kMaxNameBytes = 32 * 1024 * 1024;
constexpr std::uint16_t kSupportedFlags = 0x0808;

constexpr auto crcTable() {
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t value = 0; value < table.size(); ++value) {
        auto crc = value;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ ((crc & 1U) ? 0xEDB88320U : 0U);
        }
        table[value] = crc;
    }
    return table;
}

bool verifyCrc(const ByteSource& source, const NazEntry& entry, ArchiveIssue& issue) noexcept {
    constexpr auto table = crcTable();
    std::array<std::uint8_t, 32 * 1024> buffer{};
    std::uint32_t crc = 0xFFFFFFFFU;
    for (std::uint64_t read = 0; read < entry.data.size;) {
        const auto count = static_cast<std::size_t>(
            std::min<std::uint64_t>(entry.data.size - read, buffer.size()));
        if (!source.readAt(entry.data.offset + read, buffer.data(), count)) {
            issue = {"Could not read NAZ entry for CRC32", entry.data.offset + read};
            return false;
        }
        for (std::size_t index = 0; index < count; ++index) {
            crc = (crc >> 8) ^ table[(crc ^ buffer[index]) & 0xFFU];
        }
        read += count;
    }
    if ((crc ^ 0xFFFFFFFFU) != *entry.crc32) {
        issue = {"NAZ entry CRC32 mismatch", entry.data.offset};
        return false;
    }
    return true;
}

std::string normalizedPath(std::string path) {
    std::replace(path.begin(), path.end(), '\\', '/');
    if (path.empty() || path.find('\0') != std::string::npos || path.find(':') != std::string::npos) {
        return {};
    }
    std::string_view remaining(path);
    while (!remaining.empty()) {
        const auto separator = remaining.find('/');
        const auto part = remaining.substr(0, separator);
        if (part.empty() || part == "." || part == "..") {
            return {};
        }
        if (separator == std::string_view::npos) {
            break;
        }
        remaining.remove_prefix(separator + 1);
    }
    return path;
}

struct Directory {
    std::uint64_t start;
    std::uint64_t end;
    std::uint16_t count;
};

std::optional<Directory> findDirectory(const ByteSource& source, ArchiveIssue& issue) {
    const auto fileSize = source.size();
    if (fileSize < kEndSize) {
        issue = {"Truncated NAZ end record", 0};
        return {};
    }
    const auto tailSize = static_cast<std::size_t>(std::min(fileSize, kEndSize + kMaxCommentSize));
    const auto tailStart = fileSize - tailSize;
    std::vector<std::uint8_t> tail(tailSize);
    if (!source.readAt(tailStart, tail.data(), tailSize)) {
        issue = {"Could not read NAZ end record", tailStart};
        return {};
    }

    issue = {"NAZ end signature was not found", fileSize - kEndSize};
    for (auto index = tailSize - kEndSize + 1; index != 0;) {
        --index;
        const auto* record = tail.data() + index;
        if (little32(record) != kEndSignature
            || little16(record + 20) != tailSize - index - kEndSize) {
            continue;
        }
        const auto end = tailStart + index;
        const auto count = little16(record + 10);
        const auto size = little32(record + 12);
        const auto start = little32(record + 16);
        if (little16(record + 4) || little16(record + 6) || little16(record + 8) != count
            || count == 0xFFFF || start == 0xFFFFFFFFU || size == 0xFFFFFFFFU) {
            issue = {"Split or ZIP64 NAZ archive is unsupported", end};
            continue;
        }
        if (!contains(end, start, size) || std::uint64_t{start} + size != end
            || std::uint64_t{count} * kCentralHeaderSize > size) {
            issue = {"Invalid NAZ central directory range", end};
            continue;
        }
        issue = {};
        return Directory{start, end, count};
    }
    return {};
}

class TodNazArchive final : public NazArchive {
public:
    TodNazArchive(std::unique_ptr<ByteSource> source, std::vector<NazEntry> entries)
        : source_(std::move(source)), entries_(std::move(entries)) {}

    const std::vector<NazEntry>& entries() const noexcept override { return entries_; }

    std::unique_ptr<ByteSource> openEntry(std::string_view path) const override {
        ArchiveIssue issue;
        return openEntry(path, issue);
    }

    std::unique_ptr<ByteSource> openEntry(std::string_view path, ArchiveIssue& issue) const override {
        issue = {};
        const auto name = normalizedPath(std::string(path));
        const auto entry = std::lower_bound(entries_.begin(), entries_.end(), name,
            [](const NazEntry& candidate, const std::string& key) { return candidate.path < key; });
        if (entry == entries_.end() || entry->path != name || entry->path.back() == '/') {
            return nullptr;
        }
        if (entry->crc32 && !verifyCrc(*source_, *entry, issue)) {
            return nullptr;
        }
        return std::make_unique<detail::SourceSlice>(source_, entry->data);
    }

private:
    std::shared_ptr<const ByteSource> source_;
    std::vector<NazEntry> entries_;
};

} // namespace

std::unique_ptr<NazArchive> TodNazDecoder::decode(std::unique_ptr<ByteSource> source) const {
    ArchiveIssue issue;
    return decode(std::move(source), issue);
}

std::unique_ptr<NazArchive> TodNazDecoder::decode(std::unique_ptr<ByteSource> source,
                                                 ArchiveIssue& issue) const {
    if (!source) {
        return invalid(issue, "Missing NAZ source", 0);
    }
    const auto directory = findDirectory(*source, issue);
    if (!directory) {
        return nullptr;
    }

    std::vector<NazEntry> entries;
    std::vector<ByteRange> records;
    entries.reserve(directory->count);
    records.reserve(directory->count);
    auto cursor = directory->start;
    std::uint64_t totalNameBytes = 0;
    for (std::uint16_t index = 0; index < directory->count; ++index) {
        std::array<std::uint8_t, kCentralHeaderSize> header{};
        if (!contains(directory->end, cursor, header.size())
            || !source->readAt(cursor, header.data(), header.size())) {
            return invalid(issue, "Truncated NAZ central record", cursor);
        }
        if (little32(header.data()) != kEntrySignature) {
            return invalid(issue, "Invalid NAZ central record signature", cursor);
        }
        const auto crc = little32(header.data() + 0x08);
        const auto storedSize = little32(header.data() + 0x0C);
        const auto size = little32(header.data() + 0x10);
        const auto nameSize = little16(header.data() + 0x14);
        const auto extraSize = little16(header.data() + 0x16);
        const auto commentSize = little16(header.data() + 0x18);
        const auto disk = little16(header.data() + 0x1A);
        const auto localOffset = little32(header.data() + 0x22);
        const auto flags = little16(header.data() + 0x2A);
        const auto method = little16(header.data() + 0x2C);
        if (disk || method || (flags & ~kSupportedFlags) || storedSize != size
            || size == 0xFFFFFFFFU || localOffset == 0xFFFFFFFFU) {
            return invalid(issue, "Unsupported NAZ entry flags, method or sizes", cursor);
        }
        const auto nameOffset = cursor + header.size();
        const auto metadataSize = std::uint64_t{nameSize} + extraSize + commentSize;
        totalNameBytes += nameSize;
        if (!nameSize || totalNameBytes > kMaxNameBytes
            || !contains(directory->end, nameOffset, metadataSize)) {
            return invalid(issue, "Invalid NAZ filename or extra field length", nameOffset);
        }

        // This NAZ profile keeps the local prefix opaque and takes its variable
        // lengths from the central directory. Bit 3 adds a 12-byte descriptor
        // immediately after the stored payload (without a signature).
        const auto prefixSize = kLocalHeaderSize + nameSize + extraSize;
        const auto descriptorSize = (flags & 0x0008U) ? kDataDescriptorSize : 0U;
        const auto recordSize = prefixSize + size + descriptorSize;
        const auto dataOffset = std::uint64_t{localOffset} + prefixSize;
        if (!contains(directory->start, localOffset, recordSize)) {
            return invalid(issue, "NAZ local record exceeds archive data region", localOffset);
        }
        std::string name(nameSize, '\0');
        if (!source->readAt(nameOffset, name.data(), nameSize)) {
            return invalid(issue, "Could not read NAZ filename", nameOffset);
        }
        for (auto& character : name) {
            const auto byte = static_cast<std::uint8_t>(character);
            character = static_cast<char>(static_cast<std::uint8_t>((byte << 2) | (byte >> 6)));
        }
        name = normalizedPath(std::move(name));
        if (name.empty() || (name.back() == '/' && size != 0)) {
            return invalid(issue, "Invalid NAZ entry name", nameOffset);
        }
        NazEntry entry{std::move(name), {dataOffset, size}, {}};
        if (crc != 0 || size == 0) {
            entry.crc32 = crc;
        }
        entries.push_back(std::move(entry));
        records.push_back({localOffset, recordSize});
        cursor = nameOffset + metadataSize;
    }
    if (cursor != directory->end) {
        return invalid(issue, "NAZ directory size differs from its record count", cursor);
    }
    std::sort(records.begin(), records.end(),
              [](const ByteRange& left, const ByteRange& right) { return left.offset < right.offset; });
    std::uint64_t previousEnd = 0;
    for (const auto& record : records) {
        if (record.offset < previousEnd) {
            return invalid(issue, "Overlapping NAZ local records", record.offset);
        }
        previousEnd = record.offset + record.size;
    }
    std::sort(entries.begin(), entries.end(),
              [](const NazEntry& left, const NazEntry& right) { return left.path < right.path; });
    const auto duplicate = std::adjacent_find(entries.begin(), entries.end(),
        [](const NazEntry& left, const NazEntry& right) { return left.path == right.path; });
    if (duplicate != entries.end()) {
        return invalid(issue, "Duplicate NAZ entry name", duplicate->data.offset);
    }
    return std::make_unique<TodNazArchive>(std::move(source), std::move(entries));
}

} // namespace tod::assets
