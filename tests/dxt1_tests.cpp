#include "assets/dxt1_decoder.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <memory>
#include <vector>

namespace {
class MemorySource final : public tod::assets::ByteSource {
public:
    explicit MemorySource(std::vector<std::uint8_t> bytes) : bytes_(std::move(bytes)) {}
    std::uint64_t size() const noexcept override { return bytes_.size(); }
    bool readAt(std::uint64_t offset, void* destination, std::size_t count) const noexcept override {
        if (offset > bytes_.size() || count > bytes_.size() - offset || (count && !destination)) return false;
        if (count) std::copy_n(bytes_.data() + offset, count, static_cast<std::uint8_t*>(destination));
        return true;
    }
private:
    std::vector<std::uint8_t> bytes_;
};
}

int main() {
    using namespace tod::assets;
    ArchiveIssue issue;
    RgbaImage image;
    // One 4x4 DXT1 block: red endpoint selected for every pixel.
    MemorySource red({0x00,0xF8, 0xE0,0x07, 0,0,0,0});
    if (!decodeDxt1(red, 4, 4, image, issue) || image.width != 4 || image.height != 4
        || image.pixels.size() != 64 || image.pixels[0] != 255 || image.pixels[1] != 0
        || image.pixels[2] != 0 || image.pixels[3] != 255) {
        std::cerr << "DXT1 opaque color test failed\n"; return 1;
    }
    // c0 <= c1 and selector 3 is the transparent DXT1 palette entry.
    MemorySource transparent({0x00,0x00, 0xFF,0xFF, 0xFF,0xFF,0xFF,0xFF});
    if (!decodeDxt1(transparent, 4, 4, image, issue) || image.pixels[3] != 0) {
        std::cerr << "DXT1 transparent mode test failed\n"; return 1;
    }
    MemorySource shortBlock({0,0,0,0});
    if (decodeDxt1(shortBlock, 4, 4, image, issue) || !issue.message) {
        std::cerr << "DXT1 payload bounds test failed\n"; return 1;
    }
    if (decodeDxt1(red, 5, 4, image, issue) || !issue.message) {
        std::cerr << "DXT1 dimension validation test failed\n"; return 1;
    }
    std::cout << "DXT1 tests passed: opaque, transparent, bounds, dimensions\n";
    return 0;
}
