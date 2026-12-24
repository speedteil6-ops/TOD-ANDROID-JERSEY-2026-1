#include "assets/archive_readers.hpp"
#include "assets/resource_pipeline.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace {

using namespace tod::assets;
using Bytes = std::vector<std::uint8_t>;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void requireIssue(const ArchiveIssue& issue, std::string_view expected) {
    require(issue.message && std::string_view(issue.message).find(expected) != std::string_view::npos,
            issue.message ? issue.message : "Expected an archive diagnostic");
}

class MemorySource final : public ByteSource {
public:
    explicit MemorySource(Bytes bytes, std::uint64_t base = 0)
        : bytes_(std::move(bytes)), base_(base) {}

    std::uint64_t size() const noexcept override { return base_ + bytes_.size(); }

    bool readAt(std::uint64_t offset, void* destination, std::size_t count) const noexcept override {
        if (offset > size() || count > size() - offset || (count && !destination)) {
            return false;
        }
        if (count == 0) {
            return true;
        }
        auto* buffer = static_cast<std::uint8_t*>(destination);
        const auto zeroCount = offset < base_
            ? static_cast<std::size_t>(std::min<std::uint64_t>(count, base_ - offset))
            : 0;
        std::memset(buffer, 0, zeroCount);
        if (zeroCount < count) {
            std::memcpy(buffer + zeroCount, bytes_.data() + (offset + zeroCount - base_),
                        count - zeroCount);
        }
        return true;
    }

private:
    Bytes bytes_;
    std::uint64_t base_;
};

void field(Bytes& bytes, std::size_t offset, std::uint32_t value, std::size_t size = 4) {
    for (std::size_t i = 0; i < size; ++i) {
        bytes.at(offset + i) = static_cast<std::uint8_t>(value >> (8 * i));
    }
}

struct NazFixture {
    Bytes bytes;
    std::size_t directory;
    std::size_t payload;
    std::size_t end;
};

NazFixture makeNaz(std::string_view name, const Bytes& data, std::uint32_t crc = 0,
                   std::uint32_t base = 0) {
    const auto payload = 30 + name.size() + 1;
    const auto directory = payload + data.size() + 12;
    const auto end = directory + 46 + name.size() + 1 + 2;
    NazFixture fixture{Bytes(end + 22 + 3, 0), directory, payload, end};
    auto& bytes = fixture.bytes;
    std::copy(data.begin(), data.end(), bytes.begin() + payload);
    field(bytes, directory, 0x0406F370);
    field(bytes, directory + 8, crc);
    field(bytes, directory + 12, static_cast<std::uint32_t>(data.size()));
    field(bytes, directory + 16, static_cast<std::uint32_t>(data.size()));
    field(bytes, directory + 20, static_cast<std::uint32_t>(name.size()), 2);
    field(bytes, directory + 22, 1, 2);
    field(bytes, directory + 24, 2, 2);
    field(bytes, directory + 34, base);
    field(bytes, directory + 42, 8, 2);
    for (std::size_t index = 0; index < name.size(); ++index) {
        const auto byte = static_cast<std::uint8_t>(name[index]);
        bytes[directory + 46 + index] = static_cast<std::uint8_t>((byte >> 2) | (byte << 6));
    }
    bytes[directory + 46 + name.size()] = 0xAC;
    field(bytes, end, 0x16ED5B50);
    field(bytes, end + 8, 1, 2);
    field(bytes, end + 10, 1, 2);
    field(bytes, end + 12, static_cast<std::uint32_t>(end - directory));
    field(bytes, end + 16, base + static_cast<std::uint32_t>(directory));
    field(bytes, end + 20, 3, 2);
    return fixture;
}

Bytes makeMain() {
    Bytes bytes(63, 0);
    field(bytes, 12, 1);
    field(bytes, 16, 32);
    field(bytes, 20, 3);
    field(bytes, 24, 3);
    field(bytes, 28, 12);
    field(bytes, 36, 0xBAADF00D);
    constexpr std::string_view name = "/data/sample";
    std::copy(name.begin(), name.end(), bytes.begin() + 40);
    field(bytes, 56, 3);
    bytes[60] = 19;
    return bytes;
}

template<typename Decoder>
void requireRejected(const Decoder& decoder, Bytes bytes, std::string_view diagnostic,
                     std::uint64_t offset, const char* scenario) {
    ArchiveIssue issue;
    require(!decoder.decode(std::make_unique<MemorySource>(std::move(bytes)), issue), scenario);
    requireIssue(issue, diagnostic);
    require(issue.offset == offset, "Unexpected archive diagnostic offset");
}

void testNaz() {
    constexpr std::string_view name = "data_pc\\caf\xE9.main";
    const Bytes digits{'1','2','3','4','5','6','7','8','9'};
    const auto fixture = makeNaz(name, digits, 0xCBF43926);
    const TodNazDecoder decoder;
    ArchiveIssue issue;
    auto archive = decoder.decode(std::make_unique<MemorySource>(fixture.bytes), issue);
    require(archive && archive->entries().size() == 1, "Expected a single NAZ entry");
    require(archive->entries()[0].path == "data_pc/caf\xE9.main", "ROL2 name or extra field");
    auto entry = archive->openEntry(name, issue);
    auto invalidEntry = archive->openEntry("../outside", issue);
    require(entry && !issue.message && !invalidEntry, "Opening a safe NAZ path");
    archive.reset();
    std::array<char, 9> content{};
    require(entry->readAt(0, content.data(), content.size()), "Reading retained NAZ entry");
    require(std::string_view(content.data(), content.size()) == "123456789", "NAZ payload content");
    require(!entry->readAt(8, content.data(), 2), "NAZ slice crossed its payload boundary");
    require(entry->readAt(entry->size(), nullptr, 0), "Zero-byte read at end of NAZ slice");

    auto damaged = fixture.bytes;
    damaged[fixture.payload] = '0';
    archive = decoder.decode(std::make_unique<MemorySource>(std::move(damaged)));
    require(archive && !archive->openEntry(name, issue), "Invalid NAZ CRC accepted");
    requireIssue(issue, "CRC32 mismatch");

    // A second local record beginning at the first entry's data descriptor
    // must be rejected as overlapping. Extra padding keeps the second record
    // in bounds so the overlap check itself is exercised.
    damaged = fixture.bytes;
    const auto centralRecordSize = 46 + name.size() + 1 + 2;
    Bytes secondRecord(damaged.begin() + fixture.directory,
                       damaged.begin() + fixture.directory + centralRecordSize);
    field(secondRecord, 34, static_cast<std::uint32_t>(fixture.payload + digits.size()));
    damaged.insert(damaged.begin() + fixture.directory, 64, 0);
    const auto shiftedDirectory = fixture.directory + 64;
    const auto shiftedEnd = fixture.end + 64;
    damaged.insert(damaged.begin() + shiftedEnd, secondRecord.begin(), secondRecord.end());
    const auto finalEnd = shiftedEnd + centralRecordSize;
    field(damaged, finalEnd + 8, 2, 2);
    field(damaged, finalEnd + 10, 2, 2);
    field(damaged, finalEnd + 12, static_cast<std::uint32_t>(centralRecordSize * 2));
    field(damaged, finalEnd + 16, static_cast<std::uint32_t>(shiftedDirectory));
    require(!decoder.decode(std::make_unique<MemorySource>(std::move(damaged)), issue),
            "NAZ data descriptor overlap was accepted");
    requireIssue(issue, "Overlapping NAZ local records");

    damaged = fixture.bytes;
    damaged[fixture.directory] = 0;
    require(!decoder.decode(std::make_unique<MemorySource>(std::move(damaged)), issue),
            "Damaged NAZ central signature accepted");
    requireIssue(issue, "central record signature");

    damaged = fixture.bytes;
    field(damaged, fixture.directory + 34, static_cast<std::uint32_t>(fixture.directory));
    require(!decoder.decode(std::make_unique<MemorySource>(std::move(damaged)), issue),
            "NAZ local header after central directory accepted");
    requireIssue(issue, "local record exceeds");

    damaged = fixture.bytes;
    field(damaged, fixture.directory + 22, 0xFFFF, 2);
    require(!decoder.decode(std::make_unique<MemorySource>(std::move(damaged)), issue),
            "NAZ oversized extra field accepted");
    requireIssue(issue, "extra field length");

    damaged = fixture.bytes;
    damaged[fixture.end] = 0;
    require(!decoder.decode(std::make_unique<MemorySource>(std::move(damaged)), issue),
            "Damaged NAZ end signature accepted");
    requireIssue(issue, "end signature");

    auto escaped = makeNaz("../data", digits);
    require(!decoder.decode(std::make_unique<MemorySource>(std::move(escaped.bytes)), issue),
            "NAZ traversal path accepted");

    Bytes empty(22, 0);
    field(empty, 0, 0x16ED5B50);
    archive = decoder.decode(std::make_unique<MemorySource>(std::move(empty)), issue);
    require(archive && archive->entries().empty(), "Valid empty NAZ archive rejected");
    require(!decoder.decode(std::make_unique<MemorySource>(Bytes{}), issue),
            "Zero-byte NAZ file accepted");

    constexpr auto highOffset = 0xF0000000U;
    auto large = makeNaz("large/main", digits, 0xCBF43926, highOffset);
    archive = decoder.decode(std::make_unique<MemorySource>(std::move(large.bytes), highOffset), issue);
    require(archive && archive->entries()[0].data.offset > highOffset
                && archive->openEntry("large/main", issue), "NAZ lost a large file offset");
}

void testNazMalformedRanges() {
    const TodNazDecoder decoder;
    const Bytes data{1, 2, 3};
    const auto fixture = makeNaz("shared.main", data);
    const auto centralSize = fixture.end - fixture.directory;
    requireRejected(decoder, Bytes(21), "Truncated NAZ end record", 0,
                    "Truncated NAZ end record accepted");

    auto damaged = fixture.bytes;
    field(damaged, fixture.end + 12, static_cast<std::uint32_t>(centralSize - 1));
    requireRejected(decoder, std::move(damaged), "central directory range", fixture.end,
                    "Inconsistent NAZ directory size accepted");

    damaged = fixture.bytes;
    field(damaged, fixture.end + 16, 0xFFFFFFFEU);
    requireRejected(decoder, std::move(damaged), "central directory range", fixture.end,
                    "NAZ directory offset beyond end of file accepted");

    damaged = fixture.bytes;
    constexpr std::size_t shortCentralHeader = 45;
    damaged.insert(damaged.begin() + fixture.end, shortCentralHeader, 0);
    const auto shiftedEnd = fixture.end + shortCentralHeader;
    field(damaged, shiftedEnd + 8, 2, 2);
    field(damaged, shiftedEnd + 10, 2, 2);
    field(damaged, shiftedEnd + 12, static_cast<std::uint32_t>(centralSize + shortCentralHeader));
    requireRejected(decoder, std::move(damaged), "Truncated NAZ central record", fixture.end,
                    "Truncated second NAZ central header accepted");

    damaged = fixture.bytes;
    field(damaged, fixture.directory + 12, 2);
    requireRejected(decoder, std::move(damaged), "entry flags, method or sizes", fixture.directory,
                    "Conflicting stored and uncompressed NAZ sizes accepted");

    damaged = fixture.bytes;
    field(damaged, fixture.directory + 12, 0xFFFFFFFEU);
    field(damaged, fixture.directory + 16, 0xFFFFFFFEU);
    requireRejected(decoder, std::move(damaged), "local record exceeds", 0,
                    "NAZ payload size beyond end of file accepted");

    damaged = fixture.bytes;
    field(damaged, fixture.directory + 34, 0xFFFFFFFEU);
    requireRejected(decoder, std::move(damaged), "local record exceeds", 0xFFFFFFFEU,
                    "NAZ local offset beyond end of file accepted");

    damaged = fixture.bytes;
    const auto shortLocalOffset = fixture.directory - 29;
    field(damaged, fixture.directory + 34, static_cast<std::uint32_t>(shortLocalOffset));
    requireRejected(decoder, std::move(damaged), "local record exceeds", shortLocalOffset,
                    "Truncated NAZ local prefix accepted");

    // Keep the end record and catalog consistent while shortening the bit-3 descriptor.
    damaged = fixture.bytes;
    damaged.erase(damaged.begin() + fixture.directory - 1);
    field(damaged, fixture.end - 1 + 16, static_cast<std::uint32_t>(fixture.directory - 1));
    requireRejected(decoder, std::move(damaged), "local record exceeds", 0,
                    "NAZ descriptor extending into the central directory accepted");

    auto withoutDescriptor = fixture.bytes;
    const auto descriptorStart = fixture.payload + data.size();
    withoutDescriptor.erase(withoutDescriptor.begin() + descriptorStart,
                            withoutDescriptor.begin() + fixture.directory);
    field(withoutDescriptor, descriptorStart + 42, 0, 2);
    field(withoutDescriptor, descriptorStart + centralSize + 16,
          static_cast<std::uint32_t>(descriptorStart));
    const auto archive = decoder.decode(std::make_unique<MemorySource>(std::move(withoutDescriptor)));
    require(archive && archive->openEntry("shared.main"), "NAZ without bit 3 required a descriptor");
}

void testMain() {
    const TodMainDecoder decoder;
    ArchiveIssue issue;
    const auto good = makeMain();
    const GameData data(".");
    auto result = data.loadMain(std::make_unique<MemorySource>(good));
    require(result.status == LoadStatus::ok && result.value->dataStart() == 60,
            "MAIN start offset");
    auto header = result.value->header();
    require(header && header->fileCount == 1 && header->infoSize == 32, "MAIN header fields");
    auto index = result.value->indexPcDescriptors(issue);
    require(index && index->size() == 1 && index->front().type == MainAssetType::model
                && index->front().name == "/data/sample", "MAIN type and name");
    auto payload = result.value->openPayload(0);
    require(payload && payload->size() == 3 && !result.value->openPayload(1),
            "MAIN size table indexing");
    result.value.reset();
    std::uint8_t byte = 0;
    require(payload->readAt(0, &byte, 1) && byte == 19, "Reading retained MAIN payload");

    auto bad = good;
    field(bad, 12, 0xFFFFFFFFU);
    require(!decoder.decode(std::make_unique<MemorySource>(std::move(bad)), issue),
            "Negative MAIN count accepted");
    requireIssue(issue, "resource count");

    bad = good;
    field(bad, 16, 63);
    require(!decoder.decode(std::make_unique<MemorySource>(std::move(bad)), issue),
            "Oversized MAIN info region accepted");
    requireIssue(issue, "info region size");

    bad = good;
    bad.resize(58);
    require(!decoder.decode(std::make_unique<MemorySource>(std::move(bad)), issue),
            "Truncated MAIN sizes table accepted");
    requireIssue(issue, "size table");

    bad = good;
    field(bad, 56, 4);
    require(!decoder.decode(std::make_unique<MemorySource>(std::move(bad)), issue),
            "MAIN payload outside file accepted");
    requireIssue(issue, "exceeds file bounds");

    bad = good;
    field(bad, 28, 0x7FFFFFFCU);
    auto block = decoder.decode(std::make_unique<MemorySource>(std::move(bad)), issue);
    require(block && !block->indexPcDescriptors(issue), "Invalid MAIN descriptor offset accepted");
    requireIssue(issue, "descriptor layout");

    auto empty = decoder.decode(std::make_unique<MemorySource>(Bytes(24)), issue);
    require(empty && empty->header()->fileCount == 0, "Empty MAIN container was rejected");
    require(!decoder.decode(std::make_unique<MemorySource>(Bytes(23)), issue),
            "Short MAIN header accepted");

    auto fixture = makeNaz("data/game.main", good);
    const TodNazDecoder naz;
    const auto archive = naz.decode(std::make_unique<MemorySource>(std::move(fixture.bytes)));
    require(archive != nullptr, "Synthetic nested MAIN archive");
    require(data.loadMain(*archive, "data/game.main").status == LoadStatus::ok, "Loading MAIN from NAZ");
    require(data.loadMain(*archive, "missing").status == LoadStatus::missingEntry,
            "Missing NAZ entry status");
}

void testMainMalformedRanges() {
    const TodMainDecoder decoder;
    const auto fixture = makeMain();
    for (std::size_t size = 0; size < 24; ++size) {
        requireRejected(decoder, Bytes(fixture.begin(), fixture.begin() + size),
                        "Truncated MAIN header", 0, "Truncated MAIN header accepted");
    }

    auto damaged = fixture;
    field(damaged, 16, 0xFFFFFFFFU);
    requireRejected(decoder, std::move(damaged), "info region size", 16,
                    "MAIN INFO length outside file accepted");

    damaged = fixture;
    field(damaged, 56, 0x80000000U);
    requireRejected(decoder, std::move(damaged), "payload exceeds file bounds", 56,
                    "Negative MAIN payload size accepted");

    damaged = fixture;
    field(damaged, 56, 2);
    requireRejected(decoder, std::move(damaged), "does not account for the file", 62,
                    "MAIN with trailing payload bytes accepted");

    const auto main = decoder.decode(std::make_unique<MemorySource>(fixture));
    require(main && !main->readAssetInfo(25), "Truncated MAIN descriptor read beyond INFO");
    damaged = fixture;
    field(damaged, 28, 0xFFFFFFF8U);
    const auto negative = decoder.decode(std::make_unique<MemorySource>(std::move(damaged)));
    require(negative && !negative->readAssetInfo(0), "MAIN descriptor name before INFO accepted");

    damaged = fixture;
    field(damaged, 28, 28); // Relative to the offset field, this points into the size table.
    const auto pastInfo = decoder.decode(std::make_unique<MemorySource>(std::move(damaged)));
    require(pastInfo && !pastInfo->readAssetInfo(0), "MAIN descriptor name in size table accepted");

    damaged = fixture;
    field(damaged, 28, 24);
    std::fill(damaged.begin() + 52, damaged.begin() + 56, 'x');
    const auto unterminated = decoder.decode(std::make_unique<MemorySource>(std::move(damaged)));
    require(unterminated && !unterminated->readAssetInfo(0), "Unterminated MAIN name accepted");

    // The size table implies consecutive ranges. Overstating the first range
    // consumes a byte from the next one, then pushes the second range past EOF.
    Bytes adjacent(54, 0);
    field(adjacent, 12, 2);
    field(adjacent, 16, 16);
    field(adjacent, 20, 3);
    field(adjacent, 40, 3);
    field(adjacent, 44, 3);
    const auto contiguous = decoder.decode(std::make_unique<MemorySource>(adjacent));
    require(contiguous != nullptr, "Adjacent MAIN payloads rejected");
    const auto first = contiguous->payload(0);
    const auto second = contiguous->payload(1);
    require(first && second && first->offset == 48 && first->size == 3
                && first->offset + first->size == second->offset && second->size == 3,
            "Adjacent MAIN payload ranges");
    field(adjacent, 40, 4);
    requireRejected(decoder, std::move(adjacent), "payload exceeds file bounds", 44,
                    "Inconsistent sizes for adjacent MAIN payloads accepted");
}

void sameBytes(const ByteSource& first, const ByteSource& second) {
    require(first.size() == second.size(), "Demo control file size differs");
    std::array<std::uint8_t, 32 * 1024> left{}, right{};
    for (std::uint64_t offset = 0; offset < first.size();) {
        const auto count = static_cast<std::size_t>(
            std::min<std::uint64_t>(first.size() - offset, left.size()));
        require(first.readAt(offset, left.data(), count) && second.readAt(offset, right.data(), count),
                "Short read while comparing original demo bytes");
        require(std::equal(left.begin(), left.begin() + count, right.begin()),
                "Demo entry differs from the control file");
        offset += count;
    }
}

struct DemoControl {
    std::string_view archivePath;
    std::string_view control;
    std::uint32_t count;
    std::uint32_t infoSize;
    std::uint64_t dataOffset;
    std::uint64_t fileSize;
    std::uint64_t lastPayloadSize;
    MainAssetType firstType;
    std::string_view firstName;
    std::array<std::size_t, 11> typeCounts;
};

void testDemo(const std::string& fixtures, std::string_view selected = {}) {
    const GameData data(fixtures);
    const auto archive = data.loadNaz("blocks.naz");
    require(archive.status == LoadStatus::ok, archive.issue.message ? archive.issue.message : "Demo NAZ");
    require(archive.value->entries().size() == 171, "Unexpected demo NAZ entry count");
    require(!data.files().open("../blocks.naz"), "VFS allowed traversal");
    constexpr auto localizedType = MainAssetType::streamedSoundInfo;
    constexpr std::string_view localizedName =
        "/data/Cutsequences/cutsequence_final/attractmode/attractmode.stream";
    constexpr std::array<std::size_t, 11> localizedCounts{0, 4, 14, 0, 0, 0, 0, 188, 279, 0, 0};
    constexpr DemoControl controls[] = {
        {"data_pc/overdose_the_game/overdosestandalonedemo/shared/overdosestandalonedemo.main",
         "shared.main", 1206, 3055136, 65998210, 13867552, 184, MainAssetType::model,
         "/data/animals/chicken/chicken.model", {495, 0, 0, 187, 77, 0, 0, 0, 0, 447, 0}},
        {"data_pc/overdose_the_game/overdosestandalonedemo/de/overdosestandalonedemo_de.main",
         "de.main", 485, 13611840, 28199, 15776492, 0, localizedType, localizedName, localizedCounts},
        {"data_pc/overdose_the_game/overdosestandalonedemo/es/overdosestandalonedemo_es.main",
         "es.main", 485, 13616160, 15836467, 15780812, 0, localizedType, localizedName, localizedCounts},
        {"data_pc/overdose_the_game/overdosestandalonedemo/fr/overdosestandalonedemo_fr.main",
         "fr.main", 485, 13618912, 31649055, 15783564, 0, localizedType, localizedName, localizedCounts},
        {"data_pc/overdose_the_game/overdosestandalonedemo/it/overdosestandalonedemo_it.main",
         "it.main", 485, 13607024, 47464395, 15771676, 0, localizedType, localizedName, localizedCounts},
        {"data_pc/overdose_the_game/overdosestandalonedemo/uk/overdosestandalonedemo_uk.main",
         "uk.main", 485, 13622128, 97917946, 15786780, 0, localizedType, localizedName, localizedCounts},
    };
    bool matched = false;
    for (const auto& control : controls) {
        if (!selected.empty() && selected != control.control) {
            continue;
        }
        matched = true;
        std::cout << "Checking " << control.control << '\n';
        const auto& entries = archive.value->entries();
        const auto record = std::find_if(entries.begin(), entries.end(),
            [&control](const NazEntry& entry) { return entry.path == control.archivePath; });
        require(record != entries.end(), "Missing expected MAIN name in demo NAZ");
        require(record->data.offset == control.dataOffset && record->data.size == control.fileSize
                    && !record->crc32, "Unexpected demo NAZ entry metadata");
        const auto entry = archive.value->openEntry(control.archivePath);
        const auto extracted = data.files().open(control.control);
        require(entry && extracted, "Missing demo archive entry or independent control file");
        sameBytes(*entry, *extracted);

        const auto nested = data.loadMain(*archive.value, control.archivePath);
        const auto standalone = data.loadMain(control.control);
        require(nested.status == LoadStatus::ok && standalone.status == LoadStatus::ok,
                "Could not open archived and standalone demo MAIN");
        require(nested.value->header()->fileCount == control.count
                    && nested.value->header()->infoSize == control.infoSize
                    && nested.value->header()->timestamp == 0x0B0C580AU
                    && nested.value->dataStart() == 24ULL + control.infoSize + 4ULL * control.count,
                "Unexpected demo MAIN header values");
        require(standalone.value->dataStart() == nested.value->dataStart()
                    && standalone.value->header()->fileCount == control.count,
                "Standalone and nested MAIN metadata differ");
        auto nextOffset = nested.value->dataStart();
        for (std::size_t i = 0; i < control.count; ++i) {
            const auto inside = nested.value->payload(i);
            const auto outside = standalone.value->payload(i);
            require(inside && outside && inside->offset == nextOffset
                        && outside->offset == inside->offset && outside->size == inside->size
                        && nextOffset <= control.fileSize && inside->size <= control.fileSize - nextOffset,
                    "Inconsistent demo MAIN payload range");
            nextOffset += inside->size;
        }
        require(nextOffset == control.fileSize && !nested.value->payload(control.count),
                "Demo MAIN payload ranges do not end at EOF");
        ArchiveIssue issue;
        const auto descriptors = nested.value->indexPcDescriptors(issue);
        require(descriptors && descriptors->size() == control.count,
                issue.message ? issue.message : "Incorrect demo descriptor count");
        require(descriptors->front().type == control.firstType
                    && descriptors->front().name == control.firstName, "Unexpected demo MAIN type or name");
        std::array<std::size_t, 11> typeCounts{};
        for (const auto& descriptor : *descriptors) {
            ++typeCounts.at(static_cast<std::size_t>(descriptor.type));
        }
        require(typeCounts == control.typeCounts, "Unexpected demo MAIN resource type counts");
        const auto lastNested = nested.value->openPayload(control.count - 1);
        const auto lastStandalone = standalone.value->openPayload(control.count - 1);
        require(lastNested && lastStandalone && lastNested->size() == control.lastPayloadSize,
                "Invalid demo MAIN payload size");
        sameBytes(*lastNested, *lastStandalone);
        std::cout << control.control << " passed\n";
    }
    require(matched, "Unknown demo MAIN control name");
}


void testResourcePipelinePrimitives() {
    MemorySource source(Bytes{0x34, 0x12, 0x78, 0x56, 0x34, 0x12, 'T', 'O', 'D', 0});
    BinaryReader reader(source);
    std::uint16_t u16 = 0;
    std::uint32_t u32 = 0;
    std::string text;
    require(reader.readU16LE(0, u16) && u16 == 0x1234, "BinaryReader U16LE failed");
    require(reader.readU32LE(2, u32) && u32 == 0x12345678, "BinaryReader U32LE failed");
    require(reader.readCString(6, 8, text) && text == "TOD", "BinaryReader C string failed");
    require(!reader.readU32LE(source.size() - 2, u32), "BinaryReader accepted out-of-range read");
    require(!reader.readCString(6, 2, text), "BinaryReader accepted unterminated string");

    ResourceDecoderRegistry registry;
    require(registry.find(MainAssetType::texture) == nullptr, "Registry unexpectedly has a texture decoder");
    const auto unsupported = registry.decode(MainAssetType::texture, source, "fixture.kpwtex");
    require(unsupported.status == ResourceDecodeStatus::unsupported && !unsupported.resource,
            "Registry did not report unsupported format explicitly");
}

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 2 || argc == 3) {
            testDemo(argv[1], argc == 3 ? std::string_view(argv[2]) : std::string_view{});
        } else {
            require(argc == 1, "Usage: tod_archive_tests [fixture-directory [control.main]]");
            testNaz();
            testNazMalformedRanges();
            std::cout << "NAZ regressions passed\n";
            testMain();
            testMainMalformedRanges();
            std::cout << "MAIN regressions passed\n";
            testResourcePipelinePrimitives();
            std::cout << "Resource pipeline primitives passed\n";
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
