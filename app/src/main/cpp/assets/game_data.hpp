#pragma once

#include "assets/vfs.hpp"

#include <optional>
#include <vector>

namespace tod::assets {

struct ByteRange {
    std::uint64_t offset = 0;
    std::uint64_t size = 0;
};

struct ArchiveIssue {
    const char* message = nullptr;
    std::uint64_t offset = 0;
};

struct NazEntry {
    std::string path;
    ByteRange data;
    std::optional<std::uint32_t> crc32;
};

struct MainHeader {
    std::uint32_t timestamp;
    std::uint32_t propertyChecksum;
    std::uint32_t commandChecksum;
    std::uint32_t fileCount;
    std::uint32_t infoSize;
    std::uint32_t maxBufferSize;
};

enum class MainAssetType : std::uint32_t {
    texture, font, text, model, fragment, movie, cutscene, sound, streamedSoundInfo,
    animation, meshColor
};

struct MainAssetInfo {
    MainAssetType type;
    std::string name;
    std::uint64_t infoOffset;
};

class NazArchive {
public:
    virtual ~NazArchive() = default;
    virtual std::unique_ptr<ByteSource> openEntry(std::string_view relativePath) const = 0;
    virtual std::unique_ptr<ByteSource> openEntry(std::string_view path,
                                                  ArchiveIssue& issue) const;
    virtual const std::vector<NazEntry>& entries() const noexcept;
};

class MainResources {
public:
    virtual ~MainResources() = default;
    virtual const MainHeader* header() const noexcept { return nullptr; }
    virtual std::uint64_t dataStart() const noexcept { return 0; }
    virtual std::optional<ByteRange> payload(std::size_t) const noexcept { return {}; }
    virtual std::unique_ptr<ByteSource> openPayload(std::size_t) const { return {}; }
    virtual std::unique_ptr<ByteSource> openInfo() const { return {}; }
    // The caller supplies a known descriptor boundary within the info region.
    std::optional<MainAssetInfo> readAssetInfo(std::uint64_t infoOffset) const;
    // PC descriptor layout observed in the demo. Returns no index if the layout is ambiguous.
    std::optional<std::vector<MainAssetInfo>> indexPcDescriptors(ArchiveIssue& issue) const;
};

class NazDecoder {
public:
    virtual ~NazDecoder() = default;
    virtual std::unique_ptr<NazArchive> decode(std::unique_ptr<ByteSource> source) const = 0;
    virtual std::unique_ptr<NazArchive> decode(std::unique_ptr<ByteSource> source,
                                               ArchiveIssue& issue) const;
};

class MainDecoder {
public:
    virtual ~MainDecoder() = default;
    virtual std::unique_ptr<MainResources> decode(std::unique_ptr<ByteSource> source) const = 0;
    virtual std::unique_ptr<MainResources> decode(std::unique_ptr<ByteSource> source,
                                                  ArchiveIssue& issue) const;
};

enum class LoadStatus { ok, missingSource, decoderUnavailable, invalidData, missingEntry };

template<typename T>
struct LoadResult {
    LoadStatus status;
    std::unique_ptr<T> value;
    ArchiveIssue issue = {};
};

class GameData {
public:
    explicit GameData(std::string directory);

    const Vfs& files() const noexcept { return vfs_; }
    LoadResult<NazArchive> loadNaz(std::string_view path) const;
    LoadResult<NazArchive> loadNaz(std::string_view path, const NazDecoder* decoder) const;
    LoadResult<MainResources> loadMain(std::string_view path) const;
    LoadResult<MainResources> loadMain(std::unique_ptr<ByteSource> source) const;
    LoadResult<MainResources> loadMain(const NazArchive& archive, std::string_view entry) const;
    LoadResult<MainResources> loadMain(std::unique_ptr<ByteSource> source,
                                       const MainDecoder* decoder) const;

private:
    Vfs vfs_;
};

} // namespace tod::assets
