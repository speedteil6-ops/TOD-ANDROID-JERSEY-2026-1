#pragma once

#include "assets/game_data.hpp"

namespace tod::assets {

class TodNazDecoder final : public NazDecoder {
public:
    std::unique_ptr<NazArchive> decode(std::unique_ptr<ByteSource> source) const override;
    std::unique_ptr<NazArchive> decode(std::unique_ptr<ByteSource> source,
                                       ArchiveIssue& issue) const override;
};

class TodMainDecoder final : public MainDecoder {
public:
    std::unique_ptr<MainResources> decode(std::unique_ptr<ByteSource> source) const override;
    std::unique_ptr<MainResources> decode(std::unique_ptr<ByteSource> source,
                                          ArchiveIssue& issue) const override;
};

} // namespace tod::assets
