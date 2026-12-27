#pragma once

#include "MapImageGenerator.h"

#include <cstdint>

enum class CanyonBiome : std::uint8_t {
    FloorLv1 = 0,
    FloorLv1Side = 1,
    FloorLv2 = 2,
    FloorLv2Side = 3,
    FloorLv3 = 4,
    FloorLv3Side = 5,
    FloorLv4 = 6,
    FloorLv4Side = 7,
    FloorLv5 = 8,
    FloorLv5Side = 9,
    Cliff = 10,
    Hole = 11,
    RiverLv1 = 12,
    RiverLv2 = 13,
    RiverLv3 = 14,
    Stair = 15,
    Bridge = 16,
};

inline std::uint8_t CanyonBiomeId(CanyonBiome biome) {
    return static_cast<std::uint8_t>(biome);
}

class CanyonMapImageGenerator : public MapImageGenerator {
public:
    explicit CanyonMapImageGenerator(MapGenParams params);

    bool Generate(MapPlan& outPlan, std::string& outError) override;
    MapGenColor BiomeToColor(std::uint8_t biome) const override;
};
