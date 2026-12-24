#include "assets/archive_readers.hpp"

#include <utility>

namespace tod::assets {

std::unique_ptr<ByteSource> NazArchive::openEntry(std::string_view path, ArchiveIssue& issue) const {
    issue = {};
    return openEntry(path);
}

const std::vector<NazEntry>& NazArchive::entries() const noexcept {
    static const std::vector<NazEntry> empty;
    return empty;
}

std::unique_ptr<NazArchive> NazDecoder::decode(std::unique_ptr<ByteSource> source,
                                             ArchiveIssue& issue) const {
    auto archive = decode(std::move(source));
    issue = archive ? ArchiveIssue{} : ArchiveIssue{"Invalid NAZ data", 0};
    return archive;
}

std::unique_ptr<MainResources> MainDecoder::decode(std::unique_ptr<ByteSource> source,
                                                 ArchiveIssue& issue) const {
    auto resources = decode(std::move(source));
    issue = resources ? ArchiveIssue{} : ArchiveIssue{"Invalid MAIN data", 0};
    return resources;
}

GameData::GameData(std::string directory) : vfs_(std::move(directory)) {}

LoadResult<NazArchive> GameData::loadNaz(std::string_view path) const {
    const TodNazDecoder decoder;
    return loadNaz(path, &decoder);
}

LoadResult<NazArchive> GameData::loadNaz(std::string_view path,
                                       const NazDecoder* decoder) const {
    auto source = vfs_.open(path);
    if (!source) {
        return {LoadStatus::missingSource, nullptr, {"Could not open NAZ file", 0}};
    }
    if (!decoder) {
        return {LoadStatus::decoderUnavailable, nullptr};
    }

    ArchiveIssue issue;
    auto archive = decoder->decode(std::move(source), issue);
    return {archive ? LoadStatus::ok : LoadStatus::invalidData, std::move(archive), issue};
}

LoadResult<MainResources> GameData::loadMain(std::string_view path) const {
    return loadMain(vfs_.open(path));
}

LoadResult<MainResources> GameData::loadMain(std::unique_ptr<ByteSource> source) const {
    const TodMainDecoder decoder;
    return loadMain(std::move(source), &decoder);
}

LoadResult<MainResources> GameData::loadMain(const NazArchive& archive,
                                           std::string_view entry) const {
    ArchiveIssue issue;
    auto source = archive.openEntry(entry, issue);
    if (!source) {
        return issue.message ? LoadResult<MainResources>{LoadStatus::invalidData, nullptr, issue}
                             : LoadResult<MainResources>{LoadStatus::missingEntry, nullptr,
                                                         {"NAZ entry was not found", 0}};
    }
    return loadMain(std::move(source));
}

LoadResult<MainResources> GameData::loadMain(std::unique_ptr<ByteSource> source,
                                           const MainDecoder* decoder) const {
    if (!source) {
        return {LoadStatus::missingSource, nullptr, {"Could not open MAIN source", 0}};
    }
    if (!decoder) {
        return {LoadStatus::decoderUnavailable, nullptr};
    }

    ArchiveIssue issue;
    auto resources = decoder->decode(std::move(source), issue);
    return {resources ? LoadStatus::ok : LoadStatus::invalidData, std::move(resources), issue};
}

} // namespace tod::assets
