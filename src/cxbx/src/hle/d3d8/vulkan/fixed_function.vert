#version 450

layout(push_constant) uniform Viewport
{
    vec4 viewport;
    // Texcoord layout mode for this draw: 0 broadcasts set 0 to every
    // stage (legacy single-vec2 layouts); 4 keeps the program's per-stage
    // sets with their projective q.
    layout(offset = 96) uint texCoordSets;
    // Bit 0: the draw supplies the o[FOG] fog coordinate at location 6;
    // without it the varying falls back to 1.0 (no fog).
    // Bit 1: the draw supplies the secondary vertex color at location 7.
    // Bits 2 and 3 indicate diffuse and a supported point diameter.
    layout(offset = 100) uint attributeBits;
} pc;
layout(location = 0) in vec4 inPosition;
layout(location = 1) in vec4 inColor;
layout(location = 2) in vec4 inTexCoord[4];
layout(location = 6) in float inFog;
layout(location = 7) in vec4 inSpecular;
layout(location = 8) in float inPointSize;
layout(location = 6) out vec4 specular;
layout(location = 0) out vec4 color;
layout(location = 1) out vec4 texCoord[4];
layout(location = 5) out float fogValue;

void main()
{
    color = (pc.attributeBits & 4u) != 0u ? inColor : vec4(1.0);
    gl_PointSize = (pc.attributeBits & 8u) != 0u ? inPointSize : 1.0;
    specular = (pc.attributeBits & 2u) != 0u ? inSpecular : vec4(0.0);
    fogValue = (pc.attributeBits & 1u) != 0u ? inFog : 1.0;
    if(pc.texCoordSets == 4u)
    {
        texCoord = inTexCoord;
    }
    else if(pc.texCoordSets == 5u)
    {
        // Single vec4 set (shadow-map u/v/r/q): broadcast set 0; sets 1..3
        // have no bound attributes.
        texCoord = vec4[4](inTexCoord[0], inTexCoord[0], inTexCoord[0],
                           inTexCoord[0]);
    }
    else if(pc.texCoordSets == 3u)
    {
        // Single vec3 set (cube-map directions): broadcast set 0 with a
        // neutral projective q.
        texCoord = vec4[4](vec4(inTexCoord[0].xyz, 1.0),
                           vec4(inTexCoord[0].xyz, 1.0),
                           vec4(inTexCoord[0].xyz, 1.0),
                           vec4(inTexCoord[0].xyz, 1.0));
    }
    else
    {
        texCoord = vec4[4](inTexCoord[0], inTexCoord[0], inTexCoord[0],
                           inTexCoord[0]);
    }
    // A pretransformed vertex's rhw only forms the clip w (the perspective
    // weight of the interpolants): its screen position never depends on it.
    // Arx Fatalis stores its menu glyph vertices with rhw 0 and z 0 and
    // expects them on the same pixels as its rhw 1 quads. The reciprocal of
    // 0 would make every clip component infinite or NaN and drop the
    // primitive, so a reciprocal that is not a finite non-zero number falls
    // back to an affine w of 1.
    float w = 1.0 / inPosition.w;
    if(isnan(w) || isinf(w) || w == 0.0)
    {
        w = 1.0;
    }
    vec2 ndc = ((inPosition.xy + 0.5 - pc.viewport.xy) / pc.viewport.zw) * 2.0 - 1.0;
    gl_Position = vec4(ndc * w, inPosition.z * w, w);
}
