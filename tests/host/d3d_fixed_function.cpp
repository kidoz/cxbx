// Host coverage for the fixed-function vertex transform the HLE draw
// calls share: the FVF field layout, the row-vector composite, the viewport
// mapping, the screen-space record written for the backend, and the inputs
// that cannot draw.
#include "core/d3d_fixed_function.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>

namespace
{

using cxbx::d3d::FixedFunctionMatrix;
using cxbx::d3d::FixedFunctionSource;
using cxbx::d3d::FixedFunctionTransformResult;
using cxbx::d3d::FixedFunctionViewport;

constexpr std::uint32_t kNoField = cxbx::d3d::FixedFunctionNoField;

// D3DFVF values.
constexpr std::uint32_t kXyz = 0x002u;
constexpr std::uint32_t kXyzRhw = 0x004u;
constexpr std::uint32_t kNormal = 0x010u;
constexpr std::uint32_t kPSize = 0x020u;
constexpr std::uint32_t kDiffuse = 0x040u;
constexpr std::uint32_t kSpecular = 0x080u;
constexpr std::uint32_t kTex1 = 0x100u;
constexpr std::uint32_t kTex2 = 0x200u;
// Xbox texcoord-size codes, two bits per set from bit 16.
constexpr std::uint32_t kSet0Floats3 = 1u << 16;
constexpr std::uint32_t kSet0Floats4 = 2u << 16;
constexpr std::uint32_t kSet0Floats1 = 3u << 16;
constexpr std::uint32_t kSet1Floats3 = 1u << 18;

bool CheckLayout(std::uint32_t fvf, std::uint32_t stride,
                 std::uint32_t diffuseOffset, std::uint32_t texCoordOffset,
                 std::uint32_t texCoordFloats, const char* name)
{
    FixedFunctionSource source = {};
    if(cxbx::d3d::FixedFunctionSourceLayout(fvf, source) &&
       source.Stride == stride && source.DiffuseOffset == diffuseOffset &&
       source.TexCoordOffset == texCoordOffset &&
       source.TexCoordFloats == texCoordFloats)
    {
        return true;
    }
    std::fprintf(stderr, "%s layout mismatch\n", name);
    return false;
}

bool CheckRefusedFvf(std::uint32_t fvf, const char* name)
{
    FixedFunctionSource source = {};
    if(!cxbx::d3d::FixedFunctionUnlitSource(fvf, source))
    {
        return true;
    }
    std::fprintf(stderr, "%s must not take the transform\n", name);
    return false;
}

bool Near(float actual, float expected, const char* name)
{
    if(std::fabs(actual - expected) <= 1.0e-3f)
    {
        return true;
    }
    std::fprintf(stderr, "%s: expected %.5f, wrote %.5f\n", name, expected,
                 actual);
    return false;
}

bool CheckRunSourceLayouts()
{
    bool passed = true;
    passed &= CheckLayout(kXyz | kDiffuse, 16, 12, kNoField, 0, "xyz diffuse");
    // NORMAL and POINTSIZE sit between the position and the colour.
    passed &= CheckLayout(kXyz | kNormal | kPSize | kDiffuse | kTex1 |
                              kSet0Floats3,
                          44, 28, 32, 3, "xyz normal psize diffuse tex1");
    // SPECULAR is skipped: the colour stays where it is, the texcoord set
    // follows it. Later sets only size the vertex.
    passed &= CheckLayout(kXyz | kDiffuse | kSpecular | kTex2 |
                              kSet1Floats3,
                          40, 12, 20, 2, "xyz diffuse specular tex2");
    passed &= CheckLayout(kXyz | kTex1 | kSet0Floats4, 28, kNoField, 12, 4,
                          "xyz tex1 vec4");
    passed &= CheckLayout(kXyzRhw | kDiffuse | kSpecular | kTex1, 32, 16, 24, 2,
                          "xyzrhw diffuse specular tex1");
    passed &= CheckLayout(kXyzRhw | kPSize | kDiffuse | kTex2, 40, 20, 24, 2,
                          "xyzrhw point size diffuse tex2");
    passed &= CheckLayout(kXyzRhw | kSpecular | kTex1, 28, kNoField, 20, 2,
                          "xyzrhw specular tex1");
    passed &= CheckRefusedFvf(kXyzRhw | kDiffuse, "xyzrhw");
    passed &= CheckRefusedFvf(kDiffuse, "no position");
    passed &= CheckRefusedFvf(kXyz | kDiffuse | kTex1 | kSet0Floats1,
                              "one-float texcoord");
    return passed;
}

// The probe's scene: a quarter turn about z and a translation, a camera
// four units down +z, a 90-degree 4:3 projection with near 1 and far 101.
FixedFunctionMatrix QuarterTurnWorld(float dx, float dy)
{
    return { {
        { 0.0f, 1.0f, 0.0f, 0.0f },
        { -1.0f, 0.0f, 0.0f, 0.0f },
        { 0.0f, 0.0f, 1.0f, 0.0f },
        { dx, dy, 0.0f, 1.0f },
    } };
}

FixedFunctionMatrix SceneView()
{
    return { {
        { 1.0f, 0.0f, 0.0f, 0.0f },
        { 0.0f, 1.0f, 0.0f, 0.0f },
        { 0.0f, 0.0f, 1.0f, 0.0f },
        { 0.0f, 0.0f, 4.0f, 1.0f },
    } };
}

FixedFunctionMatrix SceneProjection()
{
    return { {
        { 0.75f, 0.0f, 0.0f, 0.0f },
        { 0.0f, 1.0f, 0.0f, 0.0f },
        { 0.0f, 0.0f, 1.01f, 1.0f },
        { 0.0f, 0.0f, -1.01f, 0.0f },
    } };
}

bool CheckRunComposite()
{
    // world * view * projection by hand: (x, y) turns into
    // (-y, x), moves to the world, the camera adds 4 to z, and the
    // projection scales x by the aspect, keeps w = z and maps z 1..101
    // to 0..1.
    const FixedFunctionMatrix expected = { {
        { 0.0f, 1.0f, 0.0f, 0.0f },
        { -0.75f, 0.0f, 0.0f, 0.0f },
        { 0.0f, 0.0f, 1.01f, 1.0f },
        { -1.5f, 2.0f, 3.03f, 4.0f },
    } };
    const FixedFunctionMatrix actual = cxbx::d3d::FixedFunctionComposite(
        QuarterTurnWorld(-2.0f, 2.0f), SceneView(), SceneProjection());
    bool passed = true;
    for(int row = 0; row < 4; ++row)
    {
        for(int column = 0; column < 4; ++column)
        {
            passed &= Near(actual.M[row][column], expected.M[row][column],
                           "composite entry");
        }
    }
    return passed;
}

// A screen-space record as the backend reads it.
struct Record
{
    float x;
    float y;
    float z;
    float rhw;
};

bool CheckPointSprite()
{
    cxbx::d3d::FixedFunctionPointSprite sprite;
    sprite.WorldView = SceneView();
    sprite.Scale = true;
    sprite.Size = 0.125f;
    sprite.A = 0.0f;
    sprite.C = 1.0f;
    const FixedFunctionViewport viewport = { 0, 0, 640, 480, 0, 1 };
    const float position[3] = { 3, 0, 0 }; // distance 5 after view translation
    FixedFunctionSource source = {};
    FixedFunctionTransformResult result = {};
    std::uint8_t output[20] = {};
    if(!cxbx::d3d::FixedFunctionUnlitSource(kXyz, source) ||
       !cxbx::d3d::FixedFunctionTransformVertices(
           SceneView(), viewport, source, sizeof(position),
           reinterpret_cast<const std::uint8_t*>(position), 1, output, sizeof(output), result, &sprite) ||
       result.Stream.Stride != sizeof(output))
    {
        return false;
    }
    float diameter = 0;
    std::memcpy(&diameter, output + 16, sizeof(diameter));
    return Near(diameter, 12, "point attenuation") &&
           Near(sprite.Diameter(0, 0, -4, 480), 64, "point maximum") &&
           Near(sprite.Diameter(0, 0, 100, 480), 1, "point minimum");
}

bool CheckRunScene()
{
    // Object (-0.5, -1) turns into world (-1, 1.5): clip (-0.75, 1.5,
    // 3.03, 4), so NDC (-0.1875, 0.375) and the pixel (260, 150) on the
    // 640x480 backbuffer, depth 0.7575.
    FixedFunctionSource source = {};
    const bool hasSource = cxbx::d3d::FixedFunctionUnlitSource(
        kXyz | kDiffuse, source);
    const FixedFunctionMatrix composite = cxbx::d3d::FixedFunctionComposite(
        QuarterTurnWorld(-2.0f, 2.0f), SceneView(), SceneProjection());
    const FixedFunctionViewport fullViewport = { 0, 0, 640, 480, 0.0f, 1.0f };

    struct Vertex
    {
        float x;
        float y;
        float z;
        std::uint32_t color;
    };
    const Vertex vertices[2] = {
        { -0.5f, -1.0f, 0.0f, 0x11223344u },
        { 0.5f, 1.0f, 0.0f, 0x55667788u },
    };
    std::uint8_t output[64] = {};
    FixedFunctionTransformResult result = {};
    const bool transformed = cxbx::d3d::FixedFunctionTransformVertices(
        composite, fullViewport, source, sizeof(Vertex),
        reinterpret_cast<const std::uint8_t*>(vertices), 2, output,
        sizeof(output), result);
    bool passed = hasSource && transformed && result.Unusable == 0 &&
                  result.Stream.Stride == 20 &&
                  result.Stream.DiffuseOffset == 16 &&
                  result.Stream.TexCoordOffset == kNoField;
    Record first = {};
    std::memcpy(&first, output, sizeof(first));
    std::uint32_t color = 0;
    std::memcpy(&color, output + 16, sizeof(color));
    passed &= Near(first.x, 260.0f, "scene x");
    passed &= Near(first.y, 150.0f, "scene y");
    passed &= Near(first.z, 0.7575f, "scene z");
    passed &= Near(first.rhw, 0.25f, "scene rhw");
    passed &= color == 0x11223344u;
    // The opposite corner of the rectangle: (140, 90).
    Record second = {};
    std::memcpy(&second, output + result.Stream.Stride, sizeof(second));
    passed &= Near(second.x, 140.0f, "scene corner x");
    passed &= Near(second.y, 90.0f, "scene corner y");

    // A live viewport scales the mapping: object (-1, 1) is world (-3, -3),
    // NDC (-0.5625, -0.75), pixel (70, 210) through a 320x240 viewport.
    const FixedFunctionMatrix translate = cxbx::d3d::FixedFunctionComposite(
        QuarterTurnWorld(-2.0f, -2.0f), SceneView(), SceneProjection());
    const FixedFunctionViewport quadrant = { 0, 0, 320, 240, 0.0f, 1.0f };
    const Vertex unit = { -1.0f, 1.0f, 0.0f, 0 };
    passed &= cxbx::d3d::FixedFunctionTransformVertices(
        translate, quadrant, source, sizeof(Vertex),
        reinterpret_cast<const std::uint8_t*>(&unit), 1, output,
        sizeof(output), result);
    Record scaled = {};
    std::memcpy(&scaled, output, sizeof(scaled));
    passed &= Near(scaled.x, 70.0f, "viewport x");
    passed &= Near(scaled.y, 210.0f, "viewport y");
    return passed;
}

bool CheckRunTexCoordRecord()
{
    // XYZ, POINTSIZE, DIFFUSE and a three-float texcoord set.
    const std::uint32_t fvf =
        kXyz | kPSize | kDiffuse | kTex1 | kSet0Floats3;
    FixedFunctionSource source = {};
    const bool hasSource =
        cxbx::d3d::FixedFunctionUnlitSource(fvf, source);
    struct Vertex
    {
        float x;
        float y;
        float z;
        float size;
        std::uint32_t color;
        float u;
        float v;
        float q;
    };
    const Vertex vertex = { 0.0f, 0.0f, 4.0f, 7.0f, 0x0A0B0C0Du, 0.25f, 0.5f,
                            0.75f };
    std::uint8_t output[64] = {};
    FixedFunctionTransformResult result = {};
    const FixedFunctionMatrix identity = { {
        { 1, 0, 0, 0 },
        { 0, 1, 0, 0 },
        { 0, 0, 1, 0 },
        { 0, 0, 0, 1 },
    } };
    const FixedFunctionViewport viewport = { 0, 0, 64, 64, 0.0f, 1.0f };
    const bool transformed = cxbx::d3d::FixedFunctionTransformVertices(
        identity, viewport, source, sizeof(Vertex) + 4,
        reinterpret_cast<const std::uint8_t*>(&vertex), 1, output,
        sizeof(output), result);
    bool passed = hasSource && transformed &&
                  result.Stream.Stride == 32 &&
                  result.Stream.TexCoordOffset == 20 &&
                  result.Stream.TexCoordSets ==
                      cxbx::d3d::FixedFunctionTexCoordVec3;
    std::uint32_t color = 0;
    std::memcpy(&color, output + 16, sizeof(color));
    float texcoord[3] = {};
    std::memcpy(texcoord, output + 20, sizeof(texcoord));
    passed &= color == 0x0A0B0C0Du;
    passed &= Near(texcoord[0], 0.25f, "texcoord u");
    passed &= Near(texcoord[1], 0.5f, "texcoord v");
    passed &= Near(texcoord[2], 0.75f, "texcoord q");

    // Four floats select the single-vec4 layout, two the float2 one.
    FixedFunctionSource wide = {};
    passed &= cxbx::d3d::FixedFunctionUnlitSource(
        kXyz | kDiffuse | kTex1 | kSet0Floats4, wide);
    passed &= cxbx::d3d::FixedFunctionOutputStream(wide).TexCoordSets ==
              cxbx::d3d::FixedFunctionTexCoordVec4;
    FixedFunctionSource pair = {};
    passed &= cxbx::d3d::FixedFunctionUnlitSource(
        kXyz | kDiffuse | kTex1, pair);
    passed &= cxbx::d3d::FixedFunctionOutputStream(pair).TexCoordSets ==
              cxbx::d3d::FixedFunctionTexCoordVec2;
    return passed;
}

bool CheckRunUnusableAndRefusals()
{
    FixedFunctionSource source = {};
    const bool hasSource = cxbx::d3d::FixedFunctionUnlitSource(
        kXyz | kDiffuse, source);
    const FixedFunctionMatrix identity = { {
        { 1, 0, 0, 0 },
        { 0, 1, 0, 0 },
        { 0, 0, 1, 0 },
        { 0, 0, 0, 1 },
    } };
    const FixedFunctionViewport viewport = { 0, 0, 640, 480, 0.0f, 1.0f };
    struct Vertex
    {
        float x;
        float y;
        float z;
        std::uint32_t color;
    };
    // The first vertex stays drawable (NDC (0.5, 0.5) is pixel (480, 120));
    // the second has no clip w to divide by.
    const float nan = std::nanf("");
    const Vertex vertices[2] = {
        { 0.5f, 0.5f, 1.0f, 0 },
        { nan, 0.0f, 1.0f, 0 },
    };
    std::uint8_t output[64] = {};
    FixedFunctionTransformResult result = {};
    const bool transformed = cxbx::d3d::FixedFunctionTransformVertices(
        identity, viewport, source, sizeof(Vertex),
        reinterpret_cast<const std::uint8_t*>(vertices), 2, output,
        sizeof(output), result);
    bool passed = hasSource && transformed && result.Unusable == 1;
    Record first = {};
    Record parked = {};
    std::memcpy(&first, output, sizeof(first));
    std::memcpy(&parked, output + result.Stream.Stride, sizeof(parked));
    passed &= Near(first.x, 480.0f, "finite x");
    passed &= Near(first.y, 120.0f, "finite y");
    passed &= parked.x == cxbx::d3d::FixedFunctionOffScreen &&
              parked.rhw == 0.0f;

    // Nothing can draw from these.
    const Vertex vertex = { 0, 0, 1, 0 };
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(&vertex);
    passed &= !cxbx::d3d::FixedFunctionTransformVertices(
        identity, viewport, source, sizeof(Vertex), bytes, 0, output,
        sizeof(output), result);
    passed &= !cxbx::d3d::FixedFunctionTransformVertices(
        identity, viewport, source, 8, bytes, 1, output, sizeof(output),
        result);
    passed &= !cxbx::d3d::FixedFunctionTransformVertices(
        identity, viewport, source, sizeof(Vertex), bytes, 1, output, 4,
        result);
    passed &= !cxbx::d3d::FixedFunctionTransformVertices(
        identity, viewport, source, sizeof(Vertex), nullptr, 1, output,
        sizeof(output), result);
    return passed;
}

bool CheckLighting()
{
    using namespace cxbx::d3d;
    // The world rotation takes +X to +Y. Translation must not affect normals.
    const std::uint32_t tokens[] = { 0x20000000, 0x40320000, 0x40160002,
                                     0x40220009, 0xFFFFFFFF };
    FixedFunctionSource source{};
    if(!FixedFunctionDeclaration(tokens, source) || source.NormalOffset != 12 ||
       !source.PackedNormal || source.DiffuseOffset != kNoField)
        return false;
    struct Vertex
    {
        float x, y, z;
        std::uint32_t normal;
        float u, v;
    };
    const Vertex vertices[] = { { 0, 0, 0, 1023, 0.25f, 0.75f },
                                { 0, 0, 0, 1024, 0.5f, 0.0f } };
    FixedFunctionLighting lighting;
    auto world = QuarterTurnWorld(3, 4);
    world.M[0][1] = 2.0f;
    lighting.SetWorld(world);
    lighting.Ambient = { 1, 1, 1 };
    lighting.Scene = lighting.Rgb(0xFF102030);
    lighting.Diffuse = { 1, 0.5f, 1 };
    lighting.Alpha = 0.5f;
    lighting.Lights[0] = { { 0, 1, 0 }, { 1, 1, 0 } };
    lighting.Count = 1;

    const auto* data = reinterpret_cast<const std::uint8_t*>(vertices);
    if(lighting.Shade(source, data) != 0x80906030u)
        return false;
    lighting.Normalize = true;
    FixedFunctionTransformResult result{};
    std::uint8_t output[56]{};
    const FixedFunctionViewport viewport = { 0, 0, 640, 480, 0, 1 };
    if(!FixedFunctionTransformVertices(world, viewport, source, sizeof(Vertex), data, 2,
                                       output, sizeof(output), result, nullptr, &lighting) ||
       result.Stream.Stride != 28 || result.Stream.DiffuseOffset != 16 ||
       result.Stream.TexCoordOffset != 20)
        return false;
    std::uint32_t front, back;
    std::memcpy(&front, output + 16, 4);
    std::memcpy(&back, output + 44, 4);
    if(front != 0x80FFA030u || back != 0x80102030u ||
       std::memcmp(output + 20, data + 16, 8) != 0)
        return false;

    // Only the lit output needs an extra DWORD for each vertex.
    if(FixedFunctionTransformVertices(world, viewport, source, sizeof(Vertex), data, 2,
                                      output, 48, result, nullptr, &lighting) ||
       !FixedFunctionTransformVertices(world, viewport, source, sizeof(Vertex), data, 2,
                                       output, 48, result) ||
       result.Stream.Stride != 24 || result.Stream.DiffuseOffset != kNoField ||
       result.Stream.TexCoordOffset != 16 || std::memcmp(output + 16, data + 16, 8) != 0)
        return false;

    // An untextured mesh gets the same generated diffuse field. An FVF
    // float3 normal and a vertex material source must also work.
    const std::uint32_t glove[] = { 0x20000000, 0x40320000, 0x40160002, 0xFFFFFFFF };
    if(!FixedFunctionDeclaration(glove, source) || source.Stride != 16 ||
       !FixedFunctionTransformVertices(world, viewport, source, 16, data, 1,
                                       output, 20, result, nullptr, &lighting) ||
       result.Stream.Stride != 20 || result.Stream.TexCoordOffset != kNoField ||
       std::memcmp(output + 16, &front, 4) != 0)
        return false;
    if(!FixedFunctionSourceLayout(kXyz | kNormal | kDiffuse, source) ||
       source.NormalOffset != 12 || source.PackedNormal)
        return false;
    struct ColoredVertex
    {
        float position[3], normal[3];
        std::uint32_t color;
    };
    const ColoredVertex vertex = { {}, { 1, 0, 0 }, 0x40112233u };
    lighting.VertexDiffuse = true;
    return lighting.Shade(source, reinterpret_cast<const std::uint8_t*>(&vertex)) == 0x40214230u;
}

bool CheckDeclarationLayout()
{
    using namespace cxbx::d3d;
    // Position, packed normal, diffuse, float2 UV.
    std::uint32_t tokens[] = { 0x20000000, 0x40320000, 0x40160002,
                               0x40400003, 0x40220009, 0xFFFFFFFF };
    FixedFunctionSource layout{};
    bool passed = FixedFunctionDeclaration(tokens, layout) &&
                  layout.Stride == 28 && layout.DiffuseOffset == 16 &&
                  layout.TexCoordOffset == 20 && layout.TexCoordFloats == 2;
    tokens[2] = 0x40320002;
    passed &= FixedFunctionDeclaration(tokens, layout) &&
              layout.Stride == 36 && layout.DiffuseOffset == 24;
    tokens[2] = 0x40400003;
    passed &= !FixedFunctionDeclaration(tokens, layout);
    tokens[2] = 0x20000001;
    passed &= !FixedFunctionDeclaration(tokens, layout);
    return passed;
}

int RunFixedFunctionTest()
{
    bool passed = true;
    passed &= CheckRunSourceLayouts();
    passed &= CheckDeclarationLayout();
    passed &= CheckLighting();
    passed &= CheckRunComposite();
    passed &= CheckRunScene();
    passed &= CheckPointSprite();
    passed &= CheckRunTexCoordRecord();
    passed &= CheckRunUnusableAndRefusals();
    if(passed)
    {
        std::printf("fixed-function transform: verified\n");
        return 0;
    }
    return 1;
}

} // namespace

int main() noexcept
{
    try
    {
        return RunFixedFunctionTest();
    }
    catch(const std::exception& error)
    {
        std::fprintf(stderr, "unexpected exception: %s\n", error.what());
    }
    catch(...)
    {
        std::fputs("unexpected non-standard exception\n", stderr);
    }
    return 1;
}
