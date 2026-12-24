#include "assets/archive_readers.hpp"
#include "assets/dxt1_decoder.hpp"

#include <algorithm>
#include <iostream>
#include <string>

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    tod::assets::GameData data(argv[1]);
    auto mainResult = data.loadMain("shared.main");
    if (!mainResult.value) {
        std::cerr << "shared.main failed to load\n";
        return 1;
    }
    tod::assets::ArchiveIssue issue;
    auto index = mainResult.value->indexPcDescriptors(issue);
    if (!index) {
        std::cerr << "MAIN descriptor index failed: " << (issue.message ? issue.message : "unknown") << "\n";
        return 1;
    }
    constexpr const char* target = "/data/Textures/Hud/LoadScreens/pc_lores/start_loadscreen.bmp";
    for (std::size_t i = 0; i < index->size(); ++i) {
        const auto& item = (*index)[i];
        if (item.name != target) continue;
        if (item.type != tod::assets::MainAssetType::texture || i != 956) {
            std::cerr << "Startup texture descriptor does not match expected type/index\n";
            return 1;
        }
        auto payload = mainResult.value->openPayload(i);
        if (!payload || payload->size() != 262144) {
            std::cerr << "Startup texture payload size mismatch\n";
            return 1;
        }
        tod::assets::RgbaImage image;
        if (!tod::assets::decodeDxt1(*payload, 1024, 512, image, issue)) {
            std::cerr << "Real startup texture DXT1 decode failed: " << (issue.message ? issue.message : "unknown") << "\n";
            return 1;
        }
        if (image.pixels.size() != 1024U * 512U * 4U || image.pixels[4 * (250U * 1024U + 500U)] < 100) {
            std::cerr << "Decoded startup texture pixel validation failed\n";
            return 1;
        }
        std::cout << "Real startup texture passed: index 956, type texture, 1024x512, 262144-byte DXT1 -> RGBA8\n";
        return 0;
    }
    std::cerr << "Startup texture descriptor not found\n";
    return 1;
}
