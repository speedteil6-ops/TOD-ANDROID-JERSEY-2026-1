#include "assets/archive_readers.hpp"
#include "assets/model_reader.hpp"

#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>

using namespace tod::assets;

namespace {

class FileSource final : public ByteSource {
public:
    explicit FileSource(const std::string& path)
        : file_(path, std::ios::binary | std::ios::ate) {
        if (!file_) return;
        const auto end = file_.tellg();
        if (end < 0) {
            file_.close();
            return;
        }
        size_ = static_cast<std::uint64_t>(end);
        file_.seekg(0, std::ios::beg);
    }

    bool valid() const noexcept { return file_.is_open(); }
    std::uint64_t size() const noexcept override { return size_; }

    bool readAt(std::uint64_t offset, void* destination,
                std::size_t count) const noexcept override {
        if (!valid() || offset > size_ || count > size_ - offset
            || (count != 0 && !destination)) return false;
        if (count == 0) return true;
        file_.clear();
        file_.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
        file_.read(static_cast<char*>(destination), static_cast<std::streamsize>(count));
        return file_.gcount() == static_cast<std::streamsize>(count);
    }

private:
    mutable std::ifstream file_;
    std::uint64_t size_ = 0;
};

} // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Usage: tod_model_fixture_tests <shared.main>\n";
        return 2;
    }
    auto source = std::make_unique<FileSource>(argv[1]);
    if (!source->valid()) {
        std::cerr << "Could not open shared.main fixture\n";
        return 2;
    }

    ArchiveIssue issue{};
    auto main = TodMainDecoder{}.decode(std::move(source), issue);
    if (!main) {
        std::cerr << "MAIN decode failed: " << (issue.message ? issue.message : "unknown")
                  << " at " << issue.offset << '\n';
        return 1;
    }
    auto descriptors = main->indexPcDescriptors(issue);
    if (!descriptors) {
        std::cerr << "MAIN descriptor index failed: " << (issue.message ? issue.message : "unknown")
                  << " at " << issue.offset << '\n';
        return 1;
    }
    ModelReader reader;
    std::size_t modelCount = 0;
    std::size_t decodedCount = 0;
    std::size_t skinnedMeshes = 0;
    std::size_t rigidMeshes = 0;
    std::uint64_t vertices = 0;
    bool foundChicken = false;
    bool foundRam = false;

    for (const auto& descriptor : *descriptors) {
        if (descriptor.type != MainAssetType::model) continue;
        ++modelCount;
        ModelResource model;
        if (!reader.read(*main, descriptor, model, issue)) {
            std::cerr << "Model decode failed: " << descriptor.name << ": "
                      << (issue.message ? issue.message : "unknown")
                      << " at " << issue.offset << '\n';
            return 1;
        }
        ++decodedCount;
        foundChicken = foundChicken || descriptor.name == "/data/animals/chicken/chicken.model";
        foundRam = foundRam || descriptor.name == "/data/characters/ram/ram.model";
        for (const auto& mesh : model.meshes) {
            vertices += mesh.vertices.size();
            if (mesh.skinned) ++skinnedMeshes;
            else ++rigidMeshes;
        }
    }

    if (modelCount == 0 || decodedCount != modelCount || !foundChicken || !foundRam
        || skinnedMeshes == 0 || rigidMeshes == 0 || vertices == 0) {
        std::cerr << "Model fixture coverage checks failed\n";
        return 1;
    }
    std::cout << "Decoded " << decodedCount << '/' << modelCount
              << " MAIN model resources; meshes: " << (skinnedMeshes + rigidMeshes)
              << " (skinned " << skinnedMeshes << ", rigid " << rigidMeshes
              << "), vertices: " << vertices << '\n';
    return 0;
}
