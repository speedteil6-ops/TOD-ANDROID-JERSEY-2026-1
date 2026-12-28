#include "assets/animation_reader.hpp"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <vector>

using namespace tod::assets;

namespace {

class MemorySource final : public ByteSource {
public:
    explicit MemorySource(std::vector<std::uint8_t> bytes) : bytes_(std::move(bytes)) {}
    std::uint64_t size() const noexcept override { return bytes_.size(); }
    bool readAt(std::uint64_t offset, void* destination, std::size_t count) const noexcept override {
        if (offset > bytes_.size() || count > bytes_.size() - offset || (count && !destination)) {
            return false;
        }
        if (count) {
            std::memcpy(destination, bytes_.data() + static_cast<std::size_t>(offset), count);
        }
        return true;
    }
    std::vector<std::uint8_t>& bytes() noexcept { return bytes_; }
private:
    std::vector<std::uint8_t> bytes_;
};

void putU16(std::vector<std::uint8_t>& b, std::size_t o, std::uint16_t v) {
    b[o] = static_cast<std::uint8_t>(v);
    b[o + 1] = static_cast<std::uint8_t>(v >> 8);
}
void putI16(std::vector<std::uint8_t>& b, std::size_t o, std::int16_t v) {
    std::uint16_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    putU16(b, o, bits);
}
void putU32(std::vector<std::uint8_t>& b, std::size_t o, std::uint32_t v) {
    for (unsigned i = 0; i < 4; ++i) {
        b[o + i] = static_cast<std::uint8_t>(v >> (i * 8));
    }
}
void putF32(std::vector<std::uint8_t>& b, std::size_t o, float v) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    putU32(b, o, bits);
}

MemorySource makeAnimation() {
    constexpr std::size_t kSize = 0x400;
    constexpr std::size_t kTrackStart = 0x100;
    constexpr std::size_t kPositionWords = 16;
    constexpr std::size_t kRotationWords = 28;
    std::vector<std::uint8_t> b(kSize, 0);

    putU32(b, 0x00, 9);                 // animation asset type
    putU32(b, 0x28, 2);                 // two frames
    putU32(b, 0x5C, 0xA4);              // relative pointer to 0x100
    putU32(b, 0x60, 0x80);              // 0x80 words in the track block
    putU16(b, 0x64, 1);                 // one position channel
    putU16(b, 0x66, 1);                 // one rotation channel

    putU32(b, kTrackStart, 1);          // one channel
    putU32(b, kTrackStart + 4, kPositionWords);
    putU32(b, kTrackStart + 8, kRotationWords);
    putU32(b, kTrackStart + 12, 0x4002); // built-in channel name #2 = Pelvis

    const std::size_t p = kTrackStart + kPositionWords * 4;
    putF32(b, p + 0, 1.0F);
    putF32(b, p + 4, 2.0F);
    putF32(b, p + 8, 3.0F);
    putF32(b, p + 12, 4.0F);
    putF32(b, p + 16, 5.0F);
    putF32(b, p + 20, 6.0F);

    const std::size_t r = kTrackStart + kRotationWords * 4;
    // Raw file order is W, X, Y, Z. The reader must not conjugate here.
    putI16(b, r + 0, 16384);
    putI16(b, r + 2, 8192);
    putI16(b, r + 4, -8192);
    putI16(b, r + 6, 4096);
    putI16(b, r + 8, 32767);
    putI16(b, r + 10, 0);
    putI16(b, r + 12, 0);
    putI16(b, r + 14, 0);

    return MemorySource(std::move(b));
}

void testDecodeFramesAndRawQuaternion() {
    auto source = makeAnimation();
    AnimationResource animation;
    ArchiveIssue issue{};
    assert(AnimationReader{}.read(source, "/data/animations/test.animation", animation, issue));
    assert(animation.name == "/data/animations/test.animation");
    assert(animation.frameRate == 30.0F);
    assert(animation.frameCount == 2);
    assert(animation.positionTrackCount == 1);
    assert(animation.rotationTrackCount == 1);
    assert(animation.tracks.size() == 1);

    const auto& track = animation.tracks[0];
    assert(track.boneName == "Pelvis");
    assert(track.positions.size() == 2);
    assert(track.rotations.size() == 2);
    assert(std::fabs(track.positions[0].value.x - 1.0F) < 0.0001F);
    assert(std::fabs(track.positions[0].value.y - 2.0F) < 0.0001F);
    assert(std::fabs(track.positions[0].value.z - 3.0F) < 0.0001F);
    assert(std::fabs(track.positions[1].value.x - 4.0F) < 0.0001F);
    // The reader returns normalized WXYZ data in the engine-neutral XYZW struct.
    assert(std::fabs(track.rotations[0].value.x - 0.4F) < 0.001F);
    assert(std::fabs(track.rotations[0].value.y + 0.4F) < 0.001F);
    assert(std::fabs(track.rotations[0].value.z - 0.2F) < 0.001F);
    assert(std::fabs(track.rotations[0].value.w - 0.8F) < 0.001F);
}

void testReadAnimationAssetAtInfoOffset() {
    auto standalone = makeAnimation();
    constexpr std::size_t kAssetOffset = 0x80;
    std::vector<std::uint8_t> bytes(kAssetOffset, 0xCC);
    bytes.insert(bytes.end(),
                 standalone.bytes().begin(),
                 standalone.bytes().end());
    MemorySource info(std::move(bytes));

    AnimationResource animation;
    ArchiveIssue issue{};
    assert(AnimationReader{}.read(
        info, kAssetOffset, "/data/animations/embedded.animation",
        animation, issue));
    assert(animation.frameCount == 2);
    assert(animation.tracks.size() == 1);
    assert(animation.tracks[0].boneName == "Pelvis");
    assert(animation.tracks[0].rotations.size() == 2);
}

void testRejectNullTrackPointer() {
    auto source = makeAnimation();
    putU32(source.bytes(), 0x5C, 0x80000000U);
    AnimationResource animation;
    ArchiveIssue issue{};
    assert(!AnimationReader{}.read(source, "bad.animation", animation, issue));
    assert(issue.message != nullptr);
}

} // namespace

int main() {
    testDecodeFramesAndRawQuaternion();
    testReadAnimationAssetAtInfoOffset();
    testRejectNullTrackPointer();
    std::cout << "All animation reader regression tests passed\n";
    return 0;
}
