//SURGE:[Shader: Vertex]
#version 450
layout(location = 0) out vec2 vUV;

void main()
{
    vUV = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(vUV * 2.0 - 1.0, 0.0, 1.0);
}

//SURGE:[Shader: Fragment]
#version 450
// (Rid) Last step of TAAPass: the resolved history goes back into the main color, sharpened on the way (AMD's contrast adaptive
// sharpening, the cross shaped 5 tap version). The history blend softens the image a bit, this gives the crispness back without
// TAA's halos: the sharpening amount follows the local contrast, flat areas get none, edges near clipping get less
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D uHistory; // RGBA16F, same size as the target, point clamp

layout(push_constant) uniform SharpenParams
{
    float Sharpness; // 0 = plain copy, 1 = strongest
} uParams;

// CAS works on display-like values: sharpen in the same tonemapped space the resolve blends in, then back to HDR
vec3 Tonemap(vec3 c) { return c / (1.0 + max(c.r, max(c.g, c.b))); }
vec3 InverseTonemap(vec3 c) { return c / max(1.0 - max(c.r, max(c.g, c.b)), 1e-4); }

void main()
{
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    vec3 center = texelFetch(uHistory, pixel, 0).rgb;
    if (uParams.Sharpness <= 0.0)
    {
        outColor = vec4(center, 1.0);
        return;
    }

    ivec2 maxPixel = textureSize(uHistory, 0) - 1;
    vec3 e = Tonemap(center);
    vec3 b = Tonemap(texelFetch(uHistory, clamp(pixel + ivec2(0, -1), ivec2(0), maxPixel), 0).rgb);
    vec3 d = Tonemap(texelFetch(uHistory, clamp(pixel + ivec2(-1, 0), ivec2(0), maxPixel), 0).rgb);
    vec3 f = Tonemap(texelFetch(uHistory, clamp(pixel + ivec2(1, 0), ivec2(0), maxPixel), 0).rgb);
    vec3 h = Tonemap(texelFetch(uHistory, clamp(pixel + ivec2(0, 1), ivec2(0), maxPixel), 0).rgb);

    // Headroom to 0 and 1 of the neighbourhood decides how far it can sharpen without clipping
    vec3 minRGB = min(min(min(d, e), min(f, b)), h);
    vec3 maxRGB = max(max(max(d, e), max(f, b)), h);
    vec3 amplitude = clamp(min(minRGB, 2.0 - maxRGB) / max(maxRGB, vec3(1e-4)), 0.0, 1.0);
    amplitude = sqrt(amplitude);

    // Negative lobe: -1/8 (soft) to -1/5 (sharp)
    float peak = -1.0 / mix(8.0, 5.0, clamp(uParams.Sharpness, 0.0, 1.0));
    vec3 w = amplitude * peak;
    vec3 sharpened = clamp((b * w + d * w + f * w + h * w + e) / (1.0 + 4.0 * w), 0.0, 0.999);
    outColor = vec4(InverseTonemap(sharpened), 1.0);
}
