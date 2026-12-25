#version 450
// pane_fx_frag.frag -- what the menu's pictures need beyond a plain image (Overlay/PaneFx.h). One
// pipeline per mode. The parameters come in the vertex colour:
//   Invert   colour and coverage as usual; the blending does the inverting
//   Grey     colour as usual, then without colour
//   Blend    the picture with the vertex colour over it, mixed in linear light as the composite does
//   Unsharp  r = cs_zoom.comp's amount / 1.3
//   filters  r = raw sharpness / 20 (0 = most), g = 1: halve the picture first,
//            b = (scale - 1) / 7, how much the game is enlarged on the screen
#extension GL_GOOGLE_include_directive : require

layout(constant_id = 0) const int c_mode = 0;
const int INVERT = 0, UNSHARP = 1, NEAREST = 2, LINEAR = 3, PIXEL = 4, FSR = 5, NIS = 6, GREY = 7, BLEND = 8;

layout(set = 0, binding = 0) uniform texture2D uTexture;
layout(set = 1, binding = 0) uniform sampler uSampler;
layout(location = 0) in vec4 iColor;
layout(location = 1) in vec2 iUV;
layout(location = 0) out vec4 oColor;

// The small game: one pixel of the texture, or the mean of two by two.
float g_ratio = 1.0;
vec3 pixelAt(vec2 p)
{
    vec2 size = vec2(textureSize(sampler2D(uTexture, uSampler), 0));
    return textureLod(sampler2D(uTexture, uSampler), (floor(p) + 0.5) * g_ratio / size, 0).rgb;
}
mat4x3 gather(vec2 p)      // in textureGather's order
{
    vec2 b = floor(p - 0.5) + 0.5;
    return mat4x3(pixelAt(b + vec2(0, 1)), pixelAt(b + vec2(1, 1)), pixelAt(b + vec2(1, 0)), pixelAt(b));
}

#define A_GPU 1
#define A_GLSL 1
#include "ffx_a.h"
#define FSR_EASU_F 1
#define FSR_RCAS_F 1
AF4 FsrEasuRF(AF2 p) { mat4x3 m = gather(p); return AF4(m[0].r, m[1].r, m[2].r, m[3].r); }
AF4 FsrEasuGF(AF2 p) { mat4x3 m = gather(p); return AF4(m[0].g, m[1].g, m[2].g, m[3].g); }
AF4 FsrEasuBF(AF2 p) { mat4x3 m = gather(p); return AF4(m[0].b, m[1].b, m[2].b, m[3].b); }
AF4 FsrRcasLoadF(ASU2 p);
void FsrRcasInputF(inout AF1 r, inout AF1 g, inout AF1 b) {}
#include "ffx_fsr1.h"

vec2 g_at;            // here, in pixels of the small game
float g_times;        // how much it is enlarged on the screen
AF4 FsrRcasLoadF(ASU2 p)
{
    AU4 con0, con1, con2, con3;
    FsrEasuCon(con0, con1, con2, con3, 1, 1, 1, 1, 1, 1);
    con0 = AU4(AU1_AF1(1.0), AU1_AF1(1.0), AU1_AF1(g_at.x + float(p.x) / g_times - 0.5), AU1_AF1(g_at.y + float(p.y) / g_times - 0.5));
    AF3 c;
    FsrEasuF(c, AU2(0), con0, con1, con2, con3);
    return AF4(c, 1);
}

vec3 bilinear(vec2 p)
{
    vec2 b = floor(p - 0.5), f = p - 0.5 - b;
    return mix(mix(pixelAt(b), pixelAt(b + vec2(1, 0)), f.x), mix(pixelAt(b + vec2(0, 1)), pixelAt(b + vec2(1, 1)), f.x), f.y);
}
// Unsharp, `beyond` 0: never outside of what is around it, no rings, no halos.
vec3 unsharp(vec3 c, vec3 around[8], float amount, float beyond)
{
    vec3 lo = c, hi = c, sum = vec3(0);
    for (int i = 0; i < 8; i++)
    {
        lo = min(lo, around[i]);
        hi = max(hi, around[i]);
        sum += around[i];
    }
    vec3 slack = (hi - lo) * beyond;
    return clamp(c + amount * (c - sum * 0.125), max(lo - slack, 0.0), min(hi + slack, 1.0));
}
const vec2 kAround[8] = vec2[8](vec2(-1, -1), vec2(0, -1), vec2(1, -1), vec2(-1, 0), vec2(1, 0), vec2(-1, 1), vec2(0, 1), vec2(1, 1));

void main()
{
    if (c_mode == INVERT)
    {
        vec4 c = iColor * texture(sampler2D(uTexture, uSampler), iUV);
        oColor = vec4(c.rgb * c.a, 0.0);     // blended as 1 - what is there
        return;
    }
    if (c_mode == GREY)
    {
        vec4 c = iColor * texture(sampler2D(uTexture, uSampler), iUV);
        oColor = vec4(vec3(dot(c.rgb, vec3(0.2126, 0.7152, 0.0722))), c.a);
        return;
    }
    if (c_mode == BLEND)
    {
        vec3 there = pow(texture(sampler2D(uTexture, uSampler), iUV).rgb, vec3(2.2));
        // Measured in the game: the HUD's layer holds colour times opacity, and the composite counts the
        // opacity once more.
        oColor = vec4(pow(there * (1.0 - iColor.a) + pow(iColor.rgb * iColor.a, vec3(2.2)) * iColor.a, vec3(1.0 / 2.2)), 1.0);
        return;
    }
    vec2 size = vec2(textureSize(sampler2D(uTexture, uSampler), 0));
    vec3 rgb;
    if (c_mode == UNSHARP)
    {
        vec3 around[8];
        for (int i = 0; i < 8; i++)
            around[i] = texture(sampler2D(uTexture, uSampler), iUV + kAround[i] / size).rgb;
        // In the menu the lens is a few times smaller than on the screen, where the filter raises the
        // fine contrast about twofold at most. The same amount would not be seen here: more, and a
        // little beyond the neighbours, comes to the same twofold.
        rgb = unsharp(texture(sampler2D(uTexture, uSampler), iUV).rgb, around, iColor.r * 2.0, 0.5 * iColor.r);
    }
    else
    {
        g_ratio = iColor.g > 0.5 ? 2.0 : 1.0;
        g_times = 1.0 + 7.0 * iColor.b;
        g_at = iUV * size / g_ratio;
        if (c_mode == NEAREST)                                    // the pixels of the screen, and which game pixel each takes
            rgb = pixelAt((floor(g_at * g_times) + 0.5) / g_times);
        else if (c_mode == PIXEL)                                 // composite.h's sampleBandLimited()
        {
            vec2 b = floor(g_at - 0.5), f = g_at - 0.5 - b;
            rgb = bilinear(b + 1.0 + 0.5 * sin(1.5707963 * clamp((f - 0.5) / min(1.0 / g_times, 0.25), -1.0, 1.0)));
        }
        else if (c_mode == FSR)
        {
            AU4 con;
            FsrRcasCon(con, iColor.r * 2.0);
            FsrRcasF(rgb.r, rgb.g, rgb.b, AU2(0), con);
        }
        else if (c_mode == NIS)                                   // ponytail: its look, not its code (that is a compute shader with tables)
        {
            vec3 around[8];
            for (int i = 0; i < 8; i++)
                around[i] = FsrRcasLoadF(ASU2(kAround[i])).rgb;
            rgb = unsharp(FsrRcasLoadF(ASU2(0)).rgb, around, 1.2 + 2.6 * (1.0 - iColor.r), 0.0);
        }
        else
            rgb = bilinear(g_at);
    }
    oColor = vec4(rgb, iColor.a);
}
