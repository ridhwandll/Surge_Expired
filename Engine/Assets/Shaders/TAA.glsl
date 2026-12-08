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
// (Rid) Temporal anti-aliasing resolve (TAAPass, desktop + Full PBR): this frame's jittered image is blended into the history of the
// previous ones. Every frame samples another sub-pixel position (Halton 2, 3), so a still pixel converges to a 8+ sample supersampled one.
// What keeps it from ghosting: the history is fetched where the surface was last frame (reprojection, or the object's own motion from
// VelocityPass), clipped to the colors around the pixel this frame (variance clipping in YCoCg), and weighted less the faster it moves
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outHistory;

layout(set = 0, binding = 0) uniform sampler2D uCurrent;  // Main pass color (jittered), linear clamp
layout(set = 0, binding = 1) uniform sampler2D uHistory;  // Last frame's result (RGBA16F), linear clamp
layout(set = 0, binding = 2) uniform sampler2D uDepth;    // Main pass depth, point clamp
layout(set = 0, binding = 3) uniform sampler2D uVelocity; // VelocityPass (RG16F, UV units), point clamp. 1e4 = no moving object there

layout(push_constant) uniform TAAParams
{
    mat4 Reprojection; // Last frame's unjittered view projection * inverse(this frame's jittered one): pixel + depth -> last frame's clip space
    vec4 TexelSize;    // xy: 1 / size, zw: size
    vec2 Jitter;       // This frame's NDC jitter
    float Feedback;    // History weight of a still pixel
    int Flags;         // Bit 0: the history is valid, bit 1: VelocityPass wrote object motion this frame
} uParams;

// Luma/chroma: the clipping box is far tighter around real colors than in RGB
vec3 RGBToYCoCg(vec3 c) { return vec3(dot(c, vec3(0.25, 0.5, 0.25)), dot(c, vec3(0.5, 0.0, -0.5)), dot(c, vec3(-0.25, 0.5, -0.25))); }
vec3 YCoCgToRGB(vec3 c) { float t = c.x - c.z; return vec3(t + c.y, c.x + c.z, t - c.y); }

// Karis' weighting: blending in a tonemapped space keeps one very bright sample (a specular glint) from dominating its neighbours
vec3 Tonemap(vec3 c) { return c / (1.0 + max(c.r, max(c.g, c.b))); }
vec3 InverseTonemap(vec3 c) { return c / max(1.0 - max(c.r, max(c.g, c.b)), 1e-4); }

// Bicubic Catmull-Rom history fetch in 5 bilinear taps (Jimenez): bilinear alone softens the image a little more every frame
vec3 SampleHistory(vec2 uv)
{
    vec2 samplePos = uv * uParams.TexelSize.zw;
    vec2 texPos1 = floor(samplePos - 0.5) + 0.5;
    vec2 f = samplePos - texPos1;
    vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    vec2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    vec2 w3 = f * f * (-0.5 + 0.5 * f);
    vec2 w12 = w1 + w2;
    vec2 texPos0 = (texPos1 - 1.0) * uParams.TexelSize.xy;
    vec2 texPos3 = (texPos1 + 2.0) * uParams.TexelSize.xy;
    vec2 texPos12 = (texPos1 + w2 / w12) * uParams.TexelSize.xy;

    vec3 result = textureLod(uHistory, vec2(texPos12.x, texPos0.y), 0.0).rgb * (w12.x * w0.y);
    result += textureLod(uHistory, vec2(texPos0.x, texPos12.y), 0.0).rgb * (w0.x * w12.y);
    result += textureLod(uHistory, texPos12, 0.0).rgb * (w12.x * w12.y);
    result += textureLod(uHistory, vec2(texPos3.x, texPos12.y), 0.0).rgb * (w3.x * w12.y);
    result += textureLod(uHistory, vec2(texPos12.x, texPos3.y), 0.0).rgb * (w12.x * w3.y);
    float weight = w12.x * w0.y + w0.x * w12.y + w12.x * w12.y + w3.x * w12.y + w12.x * w3.y;
    return max(result / weight, vec3(0.0)); // The negative lobes can ring below 0 on hard edges
}

// Pulls the history toward the box center until it is inside (Playdead's clip): unlike a clamp it keeps the history's hue
vec3 ClipToBox(vec3 history, vec3 boxMin, vec3 boxMax)
{
    vec3 center = 0.5 * (boxMax + boxMin);
    vec3 extents = 0.5 * (boxMax - boxMin) + 1e-5;
    vec3 offset = history - center;
    vec3 units = abs(offset / extents);
    float maxUnit = max(units.x, max(units.y, units.z));
    return maxUnit > 1.0 ? center + offset / maxUnit : history;
}

void main()
{
    vec2 uv = vUV;

    // 3x3 neighbourhood: color moments for the clipping box, and the closest depth (moving edges take the foreground's motion, no halo)
    vec3 current = vec3(0.0);
    vec3 m1 = vec3(0.0);
    vec3 m2 = vec3(0.0);
    float closestDepth = 2.0;
    vec2 closestUV = uv;
    for (int y = -1; y <= 1; y++)
    {
        for (int x = -1; x <= 1; x++)
        {
            vec2 tapUV = uv + vec2(x, y) * uParams.TexelSize.xy;
            vec3 c = RGBToYCoCg(Tonemap(textureLod(uCurrent, tapUV, 0.0).rgb));
            if (x == 0 && y == 0)
                current = c;
            m1 += c;
            m2 += c * c;

            float depth = textureLod(uDepth, tapUV, 0.0).r;
            if (depth < closestDepth)
            {
                closestDepth = depth;
                closestUV = tapUV;
            }
        }
    }

    // Where this surface was last frame: a moving object's own motion, else the camera's reprojection of the depth
    vec2 historyUV;
    vec2 velocity = (uParams.Flags & 2) != 0 ? textureLod(uVelocity, closestUV, 0.0).xy : vec2(1e4);
    if (velocity.x < 1e3)
        historyUV = uv - velocity;
    else
    {
        vec4 previous = uParams.Reprojection * vec4(uv * 2.0 - 1.0, closestDepth, 1.0);
        historyUV = (previous.xy / previous.w) * 0.5 + 0.5 + uParams.Jitter * 0.5; // The pixel's own sample is jittered, the history is not
    }

    bool historyValid = (uParams.Flags & 1) != 0 && all(greaterThanEqual(historyUV, vec2(0.0))) && all(lessThanEqual(historyUV, vec2(1.0)));
    vec3 result = current;
    if (historyValid)
    {
        // Variance clipping (Salvi): mean +- 1.25 sigma, grown to always contain this frame's own sample
        vec3 mean = m1 * (1.0 / 9.0);
        vec3 sigma = sqrt(max(m2 * (1.0 / 9.0) - mean * mean, vec3(0.0)));
        vec3 boxMin = min(mean - 1.25 * sigma, current);
        vec3 boxMax = max(mean + 1.25 * sigma, current);
        vec3 history = ClipToBox(RGBToYCoCg(Tonemap(SampleHistory(historyUV))), boxMin, boxMax);

        // Fast motion trusts the history less (it was resampled, so it is softer), still pixels converge
        float motionPixels = length((uv - historyUV) * uParams.TexelSize.zw);
        float feedback = mix(uParams.Feedback, 0.75, clamp(motionPixels * (1.0 / 16.0), 0.0, 1.0));
        result = mix(current, history, feedback);
    }

    outHistory = vec4(InverseTonemap(YCoCgToRGB(result)), 1.0);
}
