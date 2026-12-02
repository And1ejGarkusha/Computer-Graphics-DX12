#pragma once

#include <array>
#include <cstdint>

struct MarchingCubesTables
{
    static constexpr int kCornerOffsets[8][3] =
    {
        { 0, 0, 0 },
        { 1, 0, 0 },
        { 1, 0, 1 },
        { 0, 0, 1 },
        { 0, 1, 0 },
        { 1, 1, 0 },
        { 1, 1, 1 },
        { 0, 1, 1 }
    };

    static constexpr int kEdgeCorners[12][2] =
    {
        { 0, 1 }, { 1, 2 }, { 2, 3 }, { 3, 0 },
        { 4, 5 }, { 5, 6 }, { 6, 7 }, { 7, 4 },
        { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 }
    };

    static constexpr int kEdgeOwner[12][4] =
    {
        { 0, 0, 0, 0 },
        { 1, 0, 0, 2 },
        { 0, 0, 1, 0 },
        { 0, 0, 0, 2 },
        { 0, 1, 0, 0 },
        { 1, 1, 0, 2 },
        { 0, 1, 1, 0 },
        { 0, 1, 0, 2 },
        { 0, 0, 0, 1 },
        { 1, 0, 0, 1 },
        { 1, 0, 1, 1 },
        { 0, 0, 1, 1 }
    };

    std::array<uint16_t, 256> EdgeTable{};
    std::array<std::array<int8_t, 16>, 256> TriTable{};

    static const MarchingCubesTables& Get();

private:
    MarchingCubesTables();
    void BuildTables();
    void VerifyTables() const;
};