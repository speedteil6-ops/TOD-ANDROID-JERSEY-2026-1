#include "platform/render_thread.hpp"
#include "assets/game_data.hpp"
#include "assets/archive_readers.hpp"
#include "assets/texture_asset_decoder.hpp"
#include "assets/model_reader.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <exception>
#include <fstream>
#include <limits>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <android/log.h>
#include <android/native_window_jni.h>
#include <jni.h>

namespace {

constexpr char kTag[] = "TodJni";
std::mutex registryMutex;
std::unordered_map<jlong, std::shared_ptr<tod::RenderThread>> renderers;
jlong nextHandle = 1;

std::shared_ptr<tod::RenderThread> findRenderer(jlong handle) {
    std::lock_guard<std::mutex> lock(registryMutex);
    const auto found = renderers.find(handle);
    return found == renderers.end() ? nullptr : found->second;
}

bool endsWithMain(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value.size() >= 5 && value.compare(value.size() - 5, 5, ".main") == 0;
}

bool endsWithInsensitive(const std::string& value, std::string_view suffix) {
    if (value.size() < suffix.size()) return false;
    const auto start = value.size() - suffix.size();
    for (std::size_t i = 0; i < suffix.size(); ++i) {
        const auto ch = static_cast<unsigned char>(value[start + i]);
        if (static_cast<char>(std::tolower(ch)) != suffix[i]) return false;
    }
    return true;
}

void appendHexBytes(std::ostringstream& out, const tod::assets::ByteSource* source,
                    std::uint64_t offset, std::size_t limit) {
    if (!source || offset > source->size()) { out << "<unavailable>"; return; }
    std::array<std::uint8_t, 64> bytes{};
    const auto count = static_cast<std::size_t>(
        std::min<std::uint64_t>(std::min<std::size_t>(limit, bytes.size()),
                                source->size() - offset));
    if (count && !source->readAt(offset, bytes.data(), count)) { out << "<read-error>"; return; }
    constexpr char digits[] = "0123456789ABCDEF";
    for (std::size_t i = 0; i < count; ++i) {
        if (i) out << ' ';
        out << digits[bytes[i] >> 4] << digits[bytes[i] & 0x0F];
    }
    if (!count) out << "<empty>";
}

std::string getJavaString(JNIEnv* env, jstring value) {
    if (!value) return {};
    const char* chars = env->GetStringUTFChars(value, nullptr);
    if (!chars) return {};
    std::string result(chars);
    env->ReleaseStringUTFChars(value, chars);
    return result;
}

} // namespace

extern "C" JNIEXPORT jstring JNICALL
Java_dev_todjersey_android_MainActivity_nativeValidateNaz(
    JNIEnv* env, jclass, jstring directory) {
    if (!directory) return env->NewStringUTF("Missing game-data directory");
    const std::string root = getJavaString(env, directory);
    if (root.empty()) return env->NewStringUTF("Cannot read directory path");

    try {
        tod::assets::GameData data(root);
        auto loaded = data.loadNaz("blocks.naz");
        if (!loaded.value) {
            return env->NewStringUTF(loaded.issue.message ? loaded.issue.message : "NAZ decoder rejected archive");
        }

        std::size_t mainCount = 0, parsedMain = 0, failedMain = 0;
        std::uint64_t descriptors = 0;
        std::array<std::uint64_t, 11> typeCounts{};
        std::ostringstream catalog;
        std::ostringstream fragmentInspector;
        std::ostringstream targetedFragmentInspection;
        std::size_t targetedFragmentCount = 0;
        std::ostringstream cutsceneCandidates;
        std::size_t cutsceneCandidateCount = 0;
        std::ostringstream cutsceneDependencyIndex;
        std::size_t cutsceneDependencyCount = 0;
        std::ostringstream videoPayloadScan;
        std::size_t videoPayloadsScanned = 0;
        std::size_t videoSignaturesFound = 0;
        std::ostringstream levelFiles;
        std::size_t catalogLines = 0;
        std::size_t fragmentDumpCount = 0;
        std::size_t levelFileCount = 0;
        constexpr std::size_t kMaxCatalogLines = 340;
        constexpr std::size_t kMaxCatalogChars = 36000;
        const char* typeNames[] = {
            "texture", "font", "text", "model", "fragment", "movie",
            "cutscene", "sound", "streamedSoundInfo", "animation", "meshColor"
        };
        tod::assets::TodMainDecoder decoder;

        constexpr std::size_t kMaxLevelFiles = 80;
        // Index standalone movie/cutscene containers without assuming they are playable.
        for (const auto& entry : loaded.value->entries()) {
            if (endsWithInsensitive(entry.path, ".cutscene")
                || endsWithInsensitive(entry.path, ".bik")
                || endsWithInsensitive(entry.path, ".wmv")) {
                ++cutsceneCandidateCount;
                if (cutsceneCandidateCount <= 80) {
                    cutsceneCandidates << "NAZ FILE | " << entry.path
                        << " | size=" << entry.data.size << "\n";
                }
            }
        }

        // Inventory archive paths referenced by the decoded cutscene fragments.
        // A path match is evidence of presence only, not proof of playback support.
        std::ostringstream nazCutscenePathMatches;
        std::size_t nazCutscenePathMatchCount = 0;
        for (const auto& entry : loaded.value->entries()) {
            std::string lowerPath = entry.path;
            std::transform(lowerPath.begin(), lowerPath.end(), lowerPath.begin(),
                [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            const bool cutscenePath =
                lowerPath.find("cutsequence_final") != std::string::npos
                || lowerPath.find("/cutsequences/") != std::string::npos
                || lowerPath.find("intro_vignette") != std::string::npos
                || lowerPath.find("eidos_vignette") != std::string::npos
                || lowerPath.find("deadline_vignette") != std::string::npos
                || lowerPath.find("attractmode") != std::string::npos
                || lowerPath.find("mm030_010") != std::string::npos
                || lowerPath.find("uk_mm030_ing_020") != std::string::npos
                || lowerPath.find("uk_mm030_ing_030") != std::string::npos;
            const bool videoOrAudio =
                endsWithInsensitive(entry.path, ".bik")
                || endsWithInsensitive(entry.path, ".wmv")
                || endsWithInsensitive(entry.path, ".wav");
            if (cutscenePath || videoOrAudio) {
                ++nazCutscenePathMatchCount;
                if (nazCutscenePathMatchCount <= 240) {
                    nazCutscenePathMatches << "NAZ PATH | " << entry.path
                        << " | size=" << entry.data.size << "\n";
                }
            }
        }
        for (const auto& entry : loaded.value->entries()) {
            const bool levelFile = endsWithInsensitive(entry.path, ".map")
                || endsWithInsensitive(entry.path, ".submap")
                || endsWithInsensitive(entry.path, ".mission")
                || endsWithInsensitive(entry.path, ".playerdata");
            if (levelFile && levelFileCount < kMaxLevelFiles) {
                if (levelFileCount) levelFiles << "\n";
                levelFiles << entry.path << " | size=" << entry.data.size << " | header=";
                tod::assets::ArchiveIssue levelIssue{};
                auto levelSource = loaded.value->openEntry(entry.path, levelIssue);
                appendHexBytes(levelFiles, levelSource.get(), 0, 32);
                ++levelFileCount;
            }
        }

        for (const auto& entry : loaded.value->entries()) {
            if (!endsWithMain(entry.path)) continue;
            ++mainCount;
            tod::assets::ArchiveIssue issue{};
            auto source = loaded.value->openEntry(entry.path, issue);
            if (!source) { ++failedMain; continue; }
            auto main = decoder.decode(std::move(source), issue);
            if (!main || !main->header()) { ++failedMain; continue; }
            auto assets = main->indexPcDescriptors(issue);
            if (!assets) { ++failedMain; continue; }
            ++parsedMain;
            descriptors += assets->size();
            std::string lowerMainPath = entry.path;
            std::transform(lowerMainPath.begin(), lowerMainPath.end(), lowerMainPath.begin(),
                [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            const bool isSharedMain = lowerMainPath.find("/shared/") != std::string::npos;
            auto infoSource = main->openInfo();
            for (std::size_t assetIndex = 0; assetIndex < assets->size(); ++assetIndex) {
                const auto& asset = (*assets)[assetIndex];
                const auto type = static_cast<std::size_t>(asset.type);
                if (type < typeCounts.size()) ++typeCounts[type];
                std::string lowerName = asset.name;
                std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(),
                    [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
                const bool worldOrSceneName =
                    lowerName.find("world") != std::string::npos
                    || lowerName.find("map") != std::string::npos
                    || lowerName.find("level") != std::string::npos
                    || lowerName.find("scene") != std::string::npos
                    || lowerName.find("mission") != std::string::npos
                    || lowerName.find("cutsequence") != std::string::npos
                    || lowerName.find("intro") != std::string::npos
                    || lowerName.find("attractmode") != std::string::npos;
                const bool usefulType =
                    asset.type == tod::assets::MainAssetType::model
                    || asset.type == tod::assets::MainAssetType::fragment
                    || (asset.type == tod::assets::MainAssetType::streamedSoundInfo
                        && worldOrSceneName);

                // Scan movie/cutscene payload bytes for Bink signatures without assuming
                // that a referenced .bik path is stored as a standalone NAZ entry.
                if (asset.type == tod::assets::MainAssetType::movie
                    || asset.type == tod::assets::MainAssetType::cutscene) {
                    auto videoPayload = main->openPayload(assetIndex);
                    if (videoPayload && videoPayload->size() <= 256ULL * 1024ULL * 1024ULL) {
                        ++videoPayloadsScanned;
                        std::array<std::uint8_t, 64 * 1024 + 3> scanBuffer{};
                        std::uint64_t scanOffset = 0;
                        std::size_t payloadHits = 0;
                        while (scanOffset < videoPayload->size() && payloadHits < 16) {
                            const std::size_t carry = scanOffset == 0 ? 0 : 3;
                            if (carry) {
                                std::copy(scanBuffer.end() - static_cast<std::ptrdiff_t>(carry),
                                          scanBuffer.end(), scanBuffer.begin());
                            }
                            const auto count = static_cast<std::size_t>(
                                std::min<std::uint64_t>(64 * 1024, videoPayload->size() - scanOffset));
                            if (!videoPayload->readAt(scanOffset, scanBuffer.data() + carry, count)) {
                                videoPayloadScan << "READ_ERROR | " << asset.name
                                    << " | offset=" << scanOffset << "\n";
                                break;
                            }
                            const auto available = carry + count;
                            for (std::size_t p = 0; p + 4 <= available && payloadHits < 16; ++p) {
                                const bool bik = scanBuffer[p] == 'B' && scanBuffer[p + 1] == 'I'
                                    && scanBuffer[p + 2] == 'K';
                                const bool kb2 = scanBuffer[p] == 'K' && scanBuffer[p + 1] == 'B'
                                    && scanBuffer[p + 2] == '2';
                                if (bik || kb2) {
                                    const std::uint64_t absolute = scanOffset - carry + p;
                                    videoPayloadScan << (bik ? "BIK" : "KB2")
                                        << "_SIGNATURE | " << entry.path << " | " << asset.name
                                        << " | payload=" << assetIndex << " | offset=" << absolute
                                        << " | tag=" << static_cast<char>(scanBuffer[p])
                                        << static_cast<char>(scanBuffer[p + 1])
                                        << static_cast<char>(scanBuffer[p + 2])
                                        << static_cast<char>(scanBuffer[p + 3]) << "\n";
                                    ++payloadHits;
                                    ++videoSignaturesFound;
                                }
                            }
                            scanOffset += count;
                            if (count == 0) break;
                            if (scanOffset < videoPayload->size()) {
                                std::copy(scanBuffer.begin() + static_cast<std::ptrdiff_t>(available - carry),
                                          scanBuffer.begin() + static_cast<std::ptrdiff_t>(available),
                                          scanBuffer.end() - static_cast<std::ptrdiff_t>(carry));
                            }
                        }
                        if (payloadHits == 0) {
                            videoPayloadScan << "NO_BINK_SIGNATURE | " << asset.name
                                << " | bytes=" << videoPayload->size() << "\n";
                        }
                    } else {
                        videoPayloadScan << "SKIPPED | " << asset.name
                            << " | payload missing or exceeds 256 MiB\n";
                    }
                }

                const bool sceneNamedResource =
                    lowerName.find("cutsequence") != std::string::npos
                    || lowerName.find("cutscene") != std::string::npos
                    || lowerName.find("_movie") != std::string::npos
                    || lowerName.find("intro") != std::string::npos
                    || lowerName.find("attractmode") != std::string::npos;
                const bool cutsceneDependencyType =
                    asset.type == tod::assets::MainAssetType::fragment
                    || asset.type == tod::assets::MainAssetType::movie
                    || asset.type == tod::assets::MainAssetType::cutscene;
                if ((cutsceneDependencyType || sceneNamedResource)
                    && cutsceneDependencyCount < 240) {
                    auto dependencyPayload = main->openPayload(assetIndex);
                    cutsceneDependencyIndex << typeNames[type] << " | " << entry.path
                        << " | " << asset.name
                        << " | info=" << asset.infoOffset
                        << " | payload=" << assetIndex
                        << " | bytes=" << (dependencyPayload ? dependencyPayload->size() : 0)
                        << " | info-header=";
                    appendHexBytes(cutsceneDependencyIndex, infoSource.get(), asset.infoOffset, 32);
                    cutsceneDependencyIndex << " | payload-header=";
                    appendHexBytes(cutsceneDependencyIndex, dependencyPayload.get(), 0, 32);
                    cutsceneDependencyIndex << "\n";
                    ++cutsceneDependencyCount;
                }

                const bool cutsceneRelatedName =
                    lowerName.find("cutsequence") != std::string::npos
                    || lowerName.find("cutscene") != std::string::npos
                    || lowerName.find("_movie") != std::string::npos
                    || lowerName.find("intro") != std::string::npos
                    || lowerName.find("attractmode") != std::string::npos;
                if (cutsceneRelatedName
                    && (asset.type == tod::assets::MainAssetType::fragment
                        || asset.type == tod::assets::MainAssetType::movie
                        || asset.type == tod::assets::MainAssetType::cutscene)) {
                    ++cutsceneCandidateCount;
                    if (cutsceneCandidateCount <= 120) {
                        auto candidatePayload = main->openPayload(assetIndex);
                        cutsceneCandidates << "MAIN RESOURCE | " << entry.path
                            << " | type=" << typeNames[type]
                            << " | " << asset.name
                            << " | payload=" << assetIndex
                            << " | bytes=" << (candidatePayload ? candidatePayload->size() : 0)
                            << " | header=";
                        appendHexBytes(cutsceneCandidates, candidatePayload.get(), 0, 32);
                        cutsceneCandidates << "\n";
                    }
                }

                // Inspect only cutscene-control fragments identified by the resource index.
                // Bounded printable strings are evidence only, not a decoded node graph.
                const bool targetedCutsceneFragment =
                    asset.type == tod::assets::MainAssetType::fragment
                    && (lowerName.find("/cutsequences/cutscenes.fragment") != std::string::npos
                        || lowerName.find("/cutscenes/") != std::string::npos
                        || lowerName.find("cutscenedefault.fragment") != std::string::npos
                        || lowerName.find("_movie.fragment") != std::string::npos);
                if (targetedCutsceneFragment && targetedFragmentCount < 16) {
                    auto payload = main->openPayload(assetIndex);
                    targetedFragmentInspection << "\nTARGET " << asset.name
                        << " | MAIN=" << entry.path
                        << " | payload=" << assetIndex
                        << " | bytes=" << (payload ? payload->size() : 0)
                        << " | prefix=";
                    appendHexBytes(targetedFragmentInspection, payload.get(), 0, 64);
                    if (payload && payload->size() <= 65536) {
                        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(payload->size()));
                        if (bytes.empty() || payload->readAt(0, bytes.data(), bytes.size())) {
                            std::size_t strings = 0;
                            for (std::size_t pos = 0; pos < bytes.size() && strings < 100;) {
                                while (pos < bytes.size()
                                    && (bytes[pos] < 0x20 || bytes[pos] > 0x7E)) ++pos;
                                const std::size_t start = pos;
                                while (pos < bytes.size()
                                    && bytes[pos] >= 0x20 && bytes[pos] <= 0x7E) ++pos;
                                if (pos - start >= 4) {
                                    targetedFragmentInspection << "\n  str@" << start << ": ";
                                    targetedFragmentInspection.write(
                                        reinterpret_cast<const char*>(bytes.data() + start),
                                        static_cast<std::streamsize>(pos - start));
                                    ++strings;
                                }
                            }
                            targetedFragmentInspection << "\n  printable-strings=" << strings;
                        } else {
                            targetedFragmentInspection << "\n  payload-read=FAILED";
                        }
                    } else {
                        targetedFragmentInspection << "\n  string-scan=SKIPPED (payload over 64 KiB or unavailable)";
                    }
                    targetedFragmentInspection << "\n";
                    ++targetedFragmentCount;
                }

                // Bounded raw samples only: no undocumented fragment layout is assumed.
                if (isSharedMain && asset.type == tod::assets::MainAssetType::fragment
                    && fragmentDumpCount < 24) {
                    auto payload = main->openPayload(assetIndex);
                    fragmentInspector << "\n[" << fragmentDumpCount << "] " << asset.name
                        << "\nINFO offset=" << asset.infoOffset << " bytes=";
                    appendHexBytes(fragmentInspector, infoSource.get(), asset.infoOffset, 64);
                    fragmentInspector << "\nPAYLOAD index=" << assetIndex << " size="
                        << (payload ? payload->size() : 0) << " bytes=";
                    appendHexBytes(fragmentInspector, payload.get(), 0, 48);
                    fragmentInspector << "\n";
                    ++fragmentDumpCount;
                }
                if (usefulType && catalogLines < kMaxCatalogLines
                    && catalog.tellp() < static_cast<std::streampos>(kMaxCatalogChars)) {
                    if (catalogLines) catalog << "\n";
                    catalog << typeNames[type < 11 ? type : 0] << " | " << entry.path
                            << " | " << asset.name;
                    ++catalogLines;
                }
            }
        }

        std::ostringstream out;
        out << ((failedMain == 0 && mainCount > 0) ? "NAZ OK" : "NAZ PARTIAL")
            << "\nEntries: " << loaded.value->entries().size()
            << "\nMAIN found: " << mainCount
            << "\nMAIN parsed/indexed: " << parsedMain
            << "\nMAIN failed: " << failedMain
            << "\nResource descriptors: " << descriptors
            << "\n\nRESOURCE TYPE COUNTS:";
        for (std::size_t i = 0; i < typeCounts.size(); ++i)
            out << "\n" << typeNames[i] << ": " << typeCounts[i];
        out << "\n\nCUTSCENE PATH MATCHES IN NAZ (" << nazCutscenePathMatchCount
            << "; path inventory only, not playback validation):\n"
            << (nazCutscenePathMatchCount ? nazCutscenePathMatches.str()
                                          : "No referenced cutscene/video/audio paths matched NAZ entries");
        out << "\n\nCUTSCENE RESOURCE CANDIDATES (" << cutsceneCandidateCount
            << "; bounded index, not playback validation):\n"
            << (cutsceneCandidates.tellp() > 0 ? cutsceneCandidates.str()
                                               : "No standalone movie/cutscene files or named MAIN candidates found");
        out << "\n\nCUTSCENE DEPENDENCY INDEX (" << cutsceneDependencyCount
            << "; bounded descriptors across MAIN files, not decoder validation):\n"
            << (cutsceneDependencyCount ? cutsceneDependencyIndex.str()
                                        : "No fragment/movie/cutscene/sound/streamedSoundInfo descriptors found");
        if (levelFileCount)
            out << "\n\nLEVEL / MISSION FILES (" << levelFileCount
                << "):\n" << levelFiles.str();
        else
            out << "\n\nLEVEL / MISSION FILES: none found as standalone NAZ entries";
        if (catalogLines)
            out << "\n\nRESOURCE CATALOG (first " << catalogLines
                << " entries):\n" << catalog.str();
        if (fragmentDumpCount)
            out << "\n\nFRAGMENT RAW SAMPLES (" << fragmentDumpCount
                << ", bounded hex; not decoded):\n" << fragmentInspector.str();
        out << "\n\nBINK PAYLOAD SIGNATURE SCAN (" << videoPayloadsScanned
            << " movie/cutscene payloads; hits=" << videoSignaturesFound << "):\n"
            << (videoPayloadScan.tellp() > 0 ? videoPayloadScan.str()
                                             : "No movie/cutscene payloads were available to scan");
        if (targetedFragmentCount)
            out << "\n\nTARGETED CUTSCENE FRAGMENT INSPECTION (" << targetedFragmentCount
                << "; bounded printable strings, not node decoding):\n"
                << targetedFragmentInspection.str();
        return env->NewStringUTF(out.str().c_str());

    } catch (const std::exception& e) {
        return env->NewStringUTF(e.what());
    } catch (...) {
        return env->NewStringUTF("Unexpected NAZ validation failure");
    }
}

extern "C" JNIEXPORT jstring JNICALL
Java_dev_todjersey_android_MainActivity_nativeValidateTextures(
    JNIEnv* env, jclass, jstring directory) {
    if (!directory) return env->NewStringUTF("Missing directory");
    const std::string root = getJavaString(env, directory);
    if (root.empty()) return env->NewStringUTF("Cannot read directory");

    try {
        tod::assets::GameData data(root);
        auto archive = data.loadNaz("blocks.naz");
        if (!archive.value) return env->NewStringUTF("Cannot load blocks.naz");

        std::string sharedPath;
        for (const auto& entry : archive.value->entries()) {
            std::string lower = entry.path;
            std::transform(lower.begin(), lower.end(), lower.begin(),
                [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (lower.find("/shared/") != std::string::npos && endsWithMain(lower)) {
                sharedPath = entry.path;
                break;
            }
        }
        if (sharedPath.empty()) {
            std::ostringstream names;
            names << "Shared MAIN not found\nMAIN FILES FOUND:";
            for (const auto& entry : archive.value->entries())
                if (endsWithMain(entry.path)) names << "\n" << entry.path;
            return env->NewStringUTF(names.str().c_str());
        }

        auto main = data.loadMain(*archive.value, sharedPath);
        if (!main.value) return env->NewStringUTF("Cannot parse shared MAIN");
        tod::assets::ArchiveIssue issue{};
        auto assets = main.value->indexPcDescriptors(issue);
        if (!assets) return env->NewStringUTF("Cannot index shared MAIN descriptors");

        std::size_t found = 0, resolved = 0, decoded = 0, failed = 0;
        std::size_t bgra = 0, dxt1 = 0, other = 0, nextPayload = 0;
        std::uint32_t firstWidth = 0, firstHeight = 0;
        for (const auto& asset : *assets) {
            if (asset.type != tod::assets::MainAssetType::texture) continue;
            ++found;
            std::size_t payloadIndex = 0;
            tod::assets::TextureAssetInfo info{};
            if (!tod::assets::resolveTexturePayload(*main.value, asset, nextPayload,
                                                     payloadIndex, info, issue)) {
                ++failed;
                continue;
            }
            ++resolved;
            if (info.format == 1) ++bgra;
            else if (info.format == 7) ++dxt1;
            else ++other;

            tod::assets::RgbaImage image;
            if (tod::assets::decodeTexturePayload(*main.value, payloadIndex, info, image, issue)) {
                ++decoded;
                if (firstWidth == 0) { firstWidth = info.width; firstHeight = info.height; }
            } else {
                ++failed;
            }
        }

        std::ostringstream out;
        out << "TEXTURE TEST\nFound: " << found
            << "\nResolved: " << resolved << "\nDecoded: " << decoded
            << "\nFailed: " << failed << "\nBGRA format 1: " << bgra
            << "\nDXT1 format 7: " << dxt1 << "\nOther formats: " << other
            << "\nFirst size: " << firstWidth << "x" << firstHeight;
        return env->NewStringUTF(out.str().c_str());
    } catch (const std::exception& e) {
        return env->NewStringUTF(e.what());
    } catch (...) {
        return env->NewStringUTF("Unexpected texture validation failure");
    }
}

extern "C" JNIEXPORT jstring JNICALL
Java_dev_todjersey_android_MainActivity_nativeValidateModels(
    JNIEnv* env, jclass, jstring directory) {
    if (!directory) return env->NewStringUTF("Missing directory");
    const std::string root = getJavaString(env, directory);
    if (root.empty()) return env->NewStringUTF("Cannot read directory");

    try {
        tod::assets::GameData data(root);
        auto archive = data.loadNaz("blocks.naz");
        if (!archive.value) return env->NewStringUTF("Cannot load blocks.naz");

        tod::assets::ModelReader reader;
        std::size_t mainFiles = 0, indexedMain = 0, modelDescriptors = 0;
        std::size_t checked = 0, parsed = 0, failed = 0, emptyModels = 0;
        std::uint64_t meshes = 0, vertices = 0, indices = 0, skinnedMeshes = 0;
        std::ostringstream failures, emptyList, catalog;
        std::size_t failureLines = 0, emptyLines = 0, catalogLines = 0;

        for (const auto& entry : archive.value->entries()) {
            if (!endsWithMain(entry.path)) continue;
            ++mainFiles;
            auto main = data.loadMain(*archive.value, entry.path);
            if (!main.value) continue;
            tod::assets::ArchiveIssue issue{};
            auto assets = main.value->indexPcDescriptors(issue);
            if (!assets) continue;
            ++indexedMain;

            for (const auto& asset : *assets) {
                if (asset.type != tod::assets::MainAssetType::model) continue;
                ++modelDescriptors;
                ++checked;
                tod::assets::ModelResource model;
                issue = {};
                if (!reader.read(*main.value, asset, model, issue)) {
                    ++failed;
                    if (failureLines < 20) {
                        if (failureLines) failures << "\n";
                        failures << asset.name << " | ERROR: "
                                 << (issue.message ? issue.message : "unknown")
                                 << " | OFFSET: " << issue.offset;
                        ++failureLines;
                    }
                    continue;
                }
                ++parsed;
                meshes += model.meshes.size();
                std::uint64_t modelVertices = 0;
                std::uint64_t modelIndices = 0;
                std::size_t modelSkinnedMeshes = 0;
                for (const auto& mesh : model.meshes) {
                    modelVertices += mesh.vertices.size();
                    modelIndices += mesh.indices.size();
                    vertices += mesh.vertices.size();
                    indices += mesh.indices.size();
                    if (mesh.skinned) {
                        ++skinnedMeshes;
                        ++modelSkinnedMeshes;
                    }
                }
                if (catalogLines < 512) {
                    if (catalogLines) catalog << "\n";
                    catalog << model.name
                            << " | pivots: " << model.pivots.size()
                            << " | meshes: " << model.meshes.size()
                            << " | vertices: " << modelVertices
                            << " | indices: " << modelIndices
                            << " | textures: " << model.textures.size()
                            << " | skinned: " << modelSkinnedMeshes;
                    if (!model.textures.empty()) {
                        catalog << "\n  TEXTURES: ";
                        const std::size_t shown = std::min<std::size_t>(3, model.textures.size());
                        for (std::size_t texture = 0; texture < shown; ++texture) {
                            if (texture) catalog << ", ";
                            catalog << model.textures[texture];
                        }
                        if (model.textures.size() > shown) catalog << ", ...";
                    }
                    ++catalogLines;
                }
                if (model.meshes.empty()) {
                    ++emptyModels;
                    if (emptyLines < 10) {
                        if (emptyLines) emptyList << "\n";
                        emptyList << model.name << " | pivots: " << model.pivots.size();
                        ++emptyLines;
                    }
                }
            }
        }

        std::ostringstream out;
        out << "MODEL DIAGNOSTICS\nMAIN files: " << mainFiles
            << "\nMAIN indexed: " << indexedMain
            << "\nModel descriptors: " << modelDescriptors
            << "\nChecked: " << checked << "\nParsed: " << parsed
            << "\nFailed: " << failed << "\nEmpty models: " << emptyModels
            << "\nMeshes: " << meshes << "\nVertices: " << vertices
            << "\nIndices: " << indices << "\nSkinned meshes: " << skinnedMeshes;
        if (catalogLines) out << "\n\nMODEL CATALOG (first " << catalogLines
                               << " of " << parsed << "):\n" << catalog.str();
        if (failureLines) out << "\n\nFIRST FAILURES:\n" << failures.str();
        if (emptyLines) out << "\n\nEMPTY MODELS:\n" << emptyList.str();
        return env->NewStringUTF(out.str().c_str());
    } catch (const std::exception& e) {
        return env->NewStringUTF(e.what());
    } catch (...) {
        return env->NewStringUTF("Unexpected model validation failure");
    }
}

extern "C" JNIEXPORT jstring JNICALL
Java_dev_todjersey_android_MainActivity_nativeGetRendererStatus(
    JNIEnv* env, jclass, jlong handle) {
    const auto renderer = findRenderer(handle);
    if (!renderer) return env->NewStringUTF("RENDERER_NOT_FOUND");
    const std::string currentStatus = renderer->status();
    return env->NewStringUTF(currentStatus.c_str());
}

extern "C" JNIEXPORT jlong JNICALL
Java_dev_todjersey_android_MainActivity_nativeCreate(
    JNIEnv* env, jclass, jstring directory) {
    if (!directory) return 0;
    try {
        const std::string root = getJavaString(env, directory);
        if (root.empty()) return 0;
        auto renderer = std::make_shared<tod::RenderThread>(root);
        std::lock_guard<std::mutex> lock(registryMutex);
        if (nextHandle == std::numeric_limits<jlong>::max()) return 0;
        const jlong handle = nextHandle++;
        renderers.emplace(handle, std::move(renderer));
        return handle;
    } catch (const std::exception& e) {
        __android_log_print(ANDROID_LOG_ERROR, kTag, "Could not start renderer: %s", e.what());
        return 0;
    } catch (...) {
        __android_log_print(ANDROID_LOG_ERROR, kTag, "Could not start renderer: unknown error");
        return 0;
    }
}

extern "C" JNIEXPORT jboolean JNICALL
Java_dev_todjersey_android_MainActivity_nativeSetSurface(
    JNIEnv* env, jclass, jlong handle, jobject surface) {
    const auto renderer = findRenderer(handle);
    if (!renderer) return JNI_FALSE;

    tod::WindowRef window;
    if (surface) {
        auto* raw = ANativeWindow_fromSurface(env, surface);
        if (!raw) {
            __android_log_print(
                ANDROID_LOG_WARN, kTag,
                "Could not acquire ANativeWindow from Surface");
            return JNI_FALSE;
        }
        window = tod::WindowRef(raw, ANativeWindow_release);
    }

    renderer->setWindow(std::move(window));
    return JNI_TRUE;
}

extern "C" JNIEXPORT void JNICALL
Java_dev_todjersey_android_MainActivity_nativeResize(
    JNIEnv*, jclass, jlong handle, jint width, jint height) {
    if (const auto renderer = findRenderer(handle)) renderer->resize(width, height);
}

extern "C" JNIEXPORT void JNICALL
Java_dev_todjersey_android_MainActivity_nativeSetResumed(
    JNIEnv*, jclass, jlong handle, jboolean resumed) {
    if (const auto renderer = findRenderer(handle)) renderer->setResumed(resumed == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_dev_todjersey_android_MainActivity_nativeSetProceduralAnimation(
    JNIEnv*, jclass, jlong handle, jboolean enabled) {
    if (const auto renderer = findRenderer(handle))
        renderer->setProceduralAnimation(enabled == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_dev_todjersey_android_MainActivity_nativeSetLoadTest(
    JNIEnv*, jclass, jlong handle, jboolean enabled) {
    if (const auto renderer = findRenderer(handle))
        renderer->setLoadTestEnabled(enabled == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_dev_todjersey_android_MainActivity_nativeSetRamPreviewEnabled(
    JNIEnv*, jclass, jlong handle, jboolean enabled) {
    if (const auto renderer = findRenderer(handle))
        renderer->setRamPreviewEnabled(enabled == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_dev_todjersey_android_MainActivity_nativeSetOriginalAnimationEnabled(
    JNIEnv*, jclass, jlong handle, jboolean enabled) {
    if (const auto renderer = findRenderer(handle))
        renderer->setOriginalAnimationEnabled(enabled == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_dev_todjersey_android_MainActivity_nativeReloadResources(
    JNIEnv*, jclass, jlong handle) {
    if (const auto renderer = findRenderer(handle)) renderer->reloadResources();
}

extern "C" JNIEXPORT void JNICALL
Java_dev_todjersey_android_MainActivity_nativeDestroy(
    JNIEnv*, jclass, jlong handle) {
    std::shared_ptr<tod::RenderThread> renderer;
    {
        std::lock_guard<std::mutex> lock(registryMutex);
        const auto found = renderers.find(handle);
        if (found == renderers.end()) return;
        renderer = std::move(found->second);
        renderers.erase(found);
    }
    if (renderer) renderer->shutdown();
}


extern "C" JNIEXPORT jstring JNICALL
Java_dev_todjersey_android_MainActivity_nativeExtractNazEntry(
    JNIEnv* env, jclass, jstring directory, jstring entryPath, jstring outputPath) {
    if (!directory || !entryPath || !outputPath) {
        return env->NewStringUTF("Missing extraction argument");
    }
    const std::string root = getJavaString(env, directory);
    const std::string relative = getJavaString(env, entryPath);
    const std::string destination = getJavaString(env, outputPath);
    if (root.empty() || relative.empty() || destination.empty()
        || relative.find("..") != std::string::npos
        || relative.find('\\') != std::string::npos) {
        return env->NewStringUTF("Invalid extraction path");
    }
    std::string lower = relative;
    std::transform(lower.begin(), lower.end(), lower.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (lower.size() < 4 || lower.compare(lower.size() - 4, 4, ".bik") != 0) {
        return env->NewStringUTF("Only BIK entries can be extracted");
    }
    try {
        tod::assets::GameData data(root);
        auto archive = data.loadNaz("blocks.naz");
        if (!archive.value) {
            return env->NewStringUTF(archive.issue.message
                ? archive.issue.message : "Could not open blocks.naz");
        }
        tod::assets::ArchiveIssue issue{};
        auto source = archive.value->openEntry(relative, issue);
        if (!source) {
            return env->NewStringUTF(issue.message ? issue.message : "BIK entry not found");
        }
        constexpr std::uint64_t kMaxMovieBytes = 512ULL * 1024ULL * 1024ULL;
        if (source->size() < 44 || source->size() > kMaxMovieBytes) {
            return env->NewStringUTF("BIK entry size is outside the safe extraction range");
        }
        std::ofstream output(destination, std::ios::binary | std::ios::trunc);
        if (!output) return env->NewStringUTF("Cannot create extracted BIK file");
        std::array<char, 256 * 1024> buffer{};
        std::uint64_t offset = 0;
        while (offset < source->size()) {
            const auto count = static_cast<std::size_t>(
                std::min<std::uint64_t>(source->size() - offset, buffer.size()));
            if (!source->readAt(offset, buffer.data(), count)) {
                output.close();
                return env->NewStringUTF("Could not read BIK entry from NAZ");
            }
            output.write(buffer.data(), static_cast<std::streamsize>(count));
            if (!output) {
                output.close();
                return env->NewStringUTF("Could not write extracted BIK file");
            }
            offset += count;
        }
        output.flush();
        if (!output) return env->NewStringUTF("Could not finalize extracted BIK file");
        std::ostringstream result;
        result << "BIK extracted successfully: " << source->size() << " bytes";
        return env->NewStringUTF(result.str().c_str());
    } catch (const std::exception& error) {
        return env->NewStringUTF(error.what());
    } catch (...) {
        return env->NewStringUTF("Unexpected BIK extraction failure");
    }
}
