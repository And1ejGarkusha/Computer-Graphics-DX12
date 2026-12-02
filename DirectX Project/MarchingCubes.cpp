#include "MarchingCubes.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <vector>

namespace
{
    int CornerFromPos(int x, int y, int z)
    {
        static constexpr int kLookup[2][2][2] =
        {
            { { 0, 3 }, { 4, 7 } },
            { { 1, 2 }, { 5, 6 } }
        };
        return kLookup[x][y][z];
    }

    struct CanonicalCase
    {
        uint8_t Mask;
        int8_t Tris[16];
    };

    static constexpr CanonicalCase kCanonicalCases[] =
    {
        { 0x00, { -1 } },
        { 0xFF, { -1 } },

        { 0x01, { 0, 8, 3, -1 } },

        { 0x03, { 1, 8, 3,  9, 8, 1, -1 } },
        { 0x05, { 0, 8, 3,  1, 2, 10, -1 } },
        { 0x41, { 0, 8, 3,  10, 6, 5, -1 } },

        { 0x07, { 2, 8, 3,  2, 10, 8,  10, 9, 8, -1 } },
        { 0x43, { 1, 8, 3,  9, 8, 1,  10, 6, 5, -1 } },
        { 0x25, { 0, 8, 3,  1, 2, 10,  9, 5, 4, -1 } },

        { 0x0F, { 9, 8, 10,  10, 8, 11, -1 } },
        { 0x1B, { 1, 9, 4,  1, 4, 7,  1, 7, 11,  1, 11, 2, -1 } },
        { 0x17, { 2, 10, 9,  2, 9, 7,  2, 7, 3,  7, 9, 4, -1 } },
        { 0xC3, { 1, 8, 3,  9, 8, 1,  5, 10, 11,  5, 11, 7, -1 } },
        { 0x87, { 2, 8, 3,  2, 10, 8,  10, 9, 8,  11, 7, 6, -1 } },
        { 0xA5, { 0, 8, 3,  1, 2, 10,  9, 5, 4,  11, 7, 6, -1 } },

        { 0xF8, { 2, 3, 8,  2, 8, 10,  10, 8, 9, -1 } },
        { 0xBC, { 1, 3, 8,  1, 8, 9,  1, 9, 10,  9, 5, 10,  5, 6, 10, -1 } },
        { 0xDA, { 0, 1, 9,  8, 4, 5,  8, 5, 10,  8, 10, 2,  8, 2, 3, -1 } },

        { 0xFC, { 1, 3, 8,  9, 1, 8, -1 } },
        { 0xFA, { 0, 3, 8,  0, 2, 3,  0, 1, 2,  2, 1, 10, -1 } },
        { 0xBE, { 0, 3, 8,  10, 5, 6, -1 } },

        { 0xFE, { 0, 3, 8, -1 } }
    };
}

const MarchingCubesTables& MarchingCubesTables::Get()
{
    static MarchingCubesTables instance;
    return instance;
}

MarchingCubesTables::MarchingCubesTables()
{
    BuildTables();
    VerifyTables();
}

void MarchingCubesTables::BuildTables()
{
    for (int mask = 0; mask < 256; ++mask)
    {
        uint16_t edgeMask = 0;
        for (int e = 0; e < 12; ++e)
        {
            bool a = (mask & (1 << kEdgeCorners[e][0])) != 0;
            bool b = (mask & (1 << kEdgeCorners[e][1])) != 0;
            if (a != b)
                edgeMask |= (uint16_t)(1u << e);
        }
        EdgeTable[mask] = edgeMask;
        TriTable[mask].fill(-1);
    }

    int edgeLookup[8][8];
    for (int i = 0; i < 8; ++i)
        for (int j = 0; j < 8; ++j)
            edgeLookup[i][j] = -1;
    for (int e = 0; e < 12; ++e)
    {
        edgeLookup[kEdgeCorners[e][0]][kEdgeCorners[e][1]] = e;
        edgeLookup[kEdgeCorners[e][1]][kEdgeCorners[e][0]] = e;
    }

    static constexpr int kPerms[6][3] =
    {
        { 0, 1, 2 },
        { 1, 2, 0 },
        { 2, 0, 1 },
        { 0, 2, 1 },
        { 2, 1, 0 },
        { 1, 0, 2 }
    };
    static constexpr int kPermDet[6] = { +1, +1, +1, -1, -1, -1 };

    std::array<bool, 256> populated{};

    for (int p = 0; p < 6; ++p)
    {
        for (int f = 0; f < 8; ++f)
        {
            int flipSign = ((f & 1) ? -1 : 1) * ((f & 2) ? -1 : 1) * ((f & 4) ? -1 : 1);
            int det = kPermDet[p] * flipSign;

            int cornerMap[8];
            for (int c = 0; c < 8; ++c)
            {
                int src[3] = { kCornerOffsets[c][0], kCornerOffsets[c][1], kCornerOffsets[c][2] };
                int dst[3];
                for (int a = 0; a < 3; ++a)
                {
                    dst[a] = src[kPerms[p][a]];
                    if (f & (1 << a))
                        dst[a] = 1 - dst[a];
                }
                cornerMap[c] = CornerFromPos(dst[0], dst[1], dst[2]);
            }

            int edgeMap[12];
            for (int e = 0; e < 12; ++e)
            {
                int ca = cornerMap[kEdgeCorners[e][0]];
                int cb = cornerMap[kEdgeCorners[e][1]];
                edgeMap[e] = edgeLookup[ca][cb];
                assert(edgeMap[e] >= 0);
            }

            for (const CanonicalCase& cc : kCanonicalCases)
            {
                int newMask = 0;
                for (int c = 0; c < 8; ++c)
                {
                    if (cc.Mask & (1 << c))
                        newMask |= (1 << cornerMap[c]);
                }

                if (populated[newMask])
                    continue;

                populated[newMask] = true;
                int outIdx = 0;
                for (int i = 0; i < 15 && cc.Tris[i] != -1; i += 3)
                {
                    int e0 = edgeMap[cc.Tris[i + 0]];
                    int e1 = edgeMap[cc.Tris[i + 1]];
                    int e2 = edgeMap[cc.Tris[i + 2]];
                    if (det < 0)
                        std::swap(e1, e2);
                    TriTable[newMask][outIdx++] = (int8_t)e0;
                    TriTable[newMask][outIdx++] = (int8_t)e1;
                    TriTable[newMask][outIdx++] = (int8_t)e2;
                }
                TriTable[newMask][outIdx] = -1;
            }
        }
    }

    for (int m = 0; m < 256; ++m)
        assert(populated[m]);
}

void MarchingCubesTables::VerifyTables() const
{
    static constexpr float kEdgeMid[12][3] =
    {
        { 0.5f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.5f }, { 0.5f, 0.0f, 1.0f }, { 0.0f, 0.0f, 0.5f },
        { 0.5f, 1.0f, 0.0f }, { 1.0f, 1.0f, 0.5f }, { 0.5f, 1.0f, 1.0f }, { 0.0f, 1.0f, 0.5f },
        { 0.0f, 0.5f, 0.0f }, { 1.0f, 0.5f, 0.0f }, { 1.0f, 0.5f, 1.0f }, { 0.0f, 0.5f, 1.0f }
    };

    static constexpr int kFaceEdges[6][4] =
    {
        { 0, 1, 2, 3 },
        { 4, 5, 6, 7 },
        { 0, 9, 4, 8 },
        { 2, 10, 6, 11 },
        { 3, 11, 7, 8 },
        { 1, 10, 5, 9 }
    };

    static constexpr int kFaceCorners[6][4] =
    {
        { 0, 1, 2, 3 },
        { 4, 5, 6, 7 },
        { 0, 1, 5, 4 },
        { 3, 2, 6, 7 },
        { 0, 3, 7, 4 },
        { 1, 2, 6, 5 }
    };

    auto edgeOnFace = [&](int e, int f) -> bool
        {
            for (int k = 0; k < 4; ++k)
                if (kFaceEdges[f][k] == e) return true;
            return false;
        };

    std::array<std::array<std::array<int, 12>, 12>, 256> net{};

    for (int m = 0; m < 256; ++m)
    {
        uint16_t usedMask = 0;
        int i = 0;
        for (; i < 15 && TriTable[m][i] != -1; i += 3)
        {
            int e0 = TriTable[m][i + 0];
            int e1 = TriTable[m][i + 1];
            int e2 = TriTable[m][i + 2];
            assert(e0 >= 0 && e0 < 12 && e1 >= 0 && e1 < 12 && e2 >= 0 && e2 < 12);
            assert(e0 != e1 && e1 != e2 && e2 != e0);

            usedMask |= (uint16_t)((1u << e0) | (1u << e1) | (1u << e2));

            float ax = kEdgeMid[e1][0] - kEdgeMid[e0][0];
            float ay = kEdgeMid[e1][1] - kEdgeMid[e0][1];
            float az = kEdgeMid[e1][2] - kEdgeMid[e0][2];
            float bx = kEdgeMid[e2][0] - kEdgeMid[e0][0];
            float by = kEdgeMid[e2][1] - kEdgeMid[e0][1];
            float bz = kEdgeMid[e2][2] - kEdgeMid[e0][2];
            float nx = ay * bz - az * by;
            float ny = az * bx - ax * bz;
            float nz = ax * by - ay * bx;
            assert(nx * nx + ny * ny + nz * nz > 1e-6f);

            net[m][e0][e1] += 1; net[m][e1][e0] -= 1;
            net[m][e1][e2] += 1; net[m][e2][e1] -= 1;
            net[m][e2][e0] += 1; net[m][e0][e2] -= 1;
        }
        assert(TriTable[m][i] == -1);
        assert(usedMask == EdgeTable[m]);

        for (int u = 0; u < 12; ++u)
        {
            for (int v = u + 1; v < 12; ++v)
            {
                if (net[m][u][v] != 0)
                {
                    assert(net[m][u][v] == 1 || net[m][u][v] == -1);
                    bool sharedFace = false;
                    for (int f = 0; f < 6; ++f)
                        if (edgeOnFace(u, f) && edgeOnFace(v, f))
                            sharedFace = true;
                    assert(sharedFace);
                }
            }
        }
    }

    struct FacePair
    {
        int FaceA, FaceB;
        int EdgeAtoB[12];
    };
    FacePair pairs[3] =
    {
        { 1, 0, { -1,-1,-1,-1,  0, 1, 2, 3, -1,-1,-1,-1 } },
        { 3, 2, { -1,-1, 0,-1, -1,-1, 4,-1, -1,-1, 9, 8 } },
        { 5, 4, { -1, 3,-1,-1, -1, 7,-1,-1, -1, 8,11,-1 } }
    };

    for (const auto& fp : pairs)
    {
        for (int mA = 0; mA < 256; ++mA)
        {
            int sigA = 0;
            for (int k = 0; k < 4; ++k)
                if (mA & (1 << kFaceCorners[fp.FaceA][k])) sigA |= (1 << k);

            for (int mB = 0; mB < 256; ++mB)
            {
                int sigB = 0;
                for (int k = 0; k < 4; ++k)
                    if (mB & (1 << kFaceCorners[fp.FaceB][k])) sigB |= (1 << k);

                if (sigA != sigB) continue;

                for (int ia = 0; ia < 4; ++ia)
                {
                    for (int ja = 0; ja < 4; ++ja)
                    {
                        if (ia == ja) continue;
                        int ua = kFaceEdges[fp.FaceA][ia];
                        int va = kFaceEdges[fp.FaceA][ja];
                        int ub = fp.EdgeAtoB[ua];
                        int vb = fp.EdgeAtoB[va];
                        assert(net[mA][ua][va] == -net[mB][ub][vb]);
                    }
                }
            }
        }
    }
}