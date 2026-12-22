#version 450
// Post pass over the presented frame, drawn before the overlay:
//  - the per-game color grade (neutral values: brightness 0, contrast 1,
//    gamma 1, saturation 1, vibrance 0), and
//  - the ambient fill: letterbox / pillarbox bars outside the game image show
//    a blurred, dimmed, enlarged copy of the game, so its colors carry out to
//    the screen edges instead of black.
layout(set = 0, binding = 0) uniform sampler2D srcImage;   // copy of the frame; mip chain when filling

layout(push_constant) uniform Params {
    vec4  content;      // game image in target pixels: x0, y0, x1, y1 (may reach past the edges)
    float brightness;   // added after contrast, -1..1
    float contrast;     // around mid grey
    float gamma;        // >1 brightens mid tones
    float saturation;   // 0 = greyscale
    float vibrance;     // saturation boost weighted toward muted colors
    uint  srgbTarget;   // target format is *_SRGB: sampled values are linear
    uint  flags;        // 1 = grade, 2 = ambient fill
    float blurLod;      // mip level the fill samples
    float ambientIntensity;  // fill brightness multiplier, 0..1
    float ambientSaturation; // fill saturation, 0..1.5
    float ambientShadow;     // inner shadow strength where fill meets game, 0..1
    float ambientVignette;   // outer edge darkening strength, 0..1
} pc;

layout(location = 0) out vec4 outColor;

const uint kGrade = 1u;
const uint kAmbient = 2u;
const vec3 kLuma = vec3(0.2126, 0.7152, 0.0722);

vec3 linearToSrgb(vec3 c) {
    return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c));
}

vec3 srgbToLinear(vec3 c) {
    return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c));
}

vec3 Grade(vec3 c) {
    c = pow(max(c, vec3(0.0)), vec3(1.0 / pc.gamma));
    c = (c - 0.5) * pc.contrast + 0.5 + pc.brightness;

    c = mix(vec3(dot(c, kLuma)), c, pc.saturation);

    float chroma = max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b));
    float vib = 1.0 + pc.vibrance * (1.0 - clamp(chroma, 0.0, 1.0));
    return mix(vec3(dot(c, kLuma)), c, vib);
}

// Color for a pixel outside the game image (display-encoded, before grading).
vec3 Ambient(vec2 p) {
    vec2 ext = vec2(textureSize(srcImage, 0));
    vec2 lo = clamp(pc.content.xy, vec2(0.0), ext);
    vec2 hi = clamp(pc.content.zw, vec2(0.0), ext);
    vec2 size = max(hi - lo, vec2(1.0));
    vec2 center = (lo + hi) * 0.5;

    // Clamp straight to the nearest game edge with a constant LOD across the
    // bar so features extend horizontally without inward drift or radial streaks.
    vec2 q = clamp(p, lo, hi);

    float maxLod = max(float(textureQueryLevels(srcImage) - 1), 0.0);
    float lod = clamp(pc.blurLod + 0.5, 0.0, maxLod);

    // Keep every tap's filter footprint inside the game image (lod + 1 >= ceil(lod)).
    float texel = exp2(min(lod + 1.0, maxLod));
    vec2 qlo = min(lo + texel, center);
    vec2 qhi = max(hi - texel, center);

    // Spiral of taps on the coarse level: a wide, smooth blur for little work.
    const int kTaps = 16;
    float radius = exp2(lod) * 3.0;
    vec3 sum = vec3(0.0);
    for (int i = 0; i < kTaps; ++i) {
        float a = float(i) * 2.39996323;   // golden angle
        float r = radius * sqrt((float(i) + 0.5) / float(kTaps));
        vec2 t = clamp(q + r * vec2(cos(a), sin(a)), qlo, qhi);
        sum += textureLod(srcImage, t / ext, lod).rgb;
    }
    vec3 c = sum / float(kTaps);   // averaged as sampled (linear light for *_SRGB)
    if (pc.srgbTarget != 0u) c = linearToSrgb(c);
    return c;
}

// Keeps the fill behind the game: dimmer and softer, with a shadow where it
// meets the image and darker toward the outer screen edges.
vec3 Recede(vec3 c, vec2 p) {
    vec2 ext = vec2(textureSize(srcImage, 0));
    c = mix(vec3(dot(c, kLuma)), c, pc.ambientSaturation) * pc.ambientIntensity;

    vec2 out2 = max(max(pc.content.xy - p, p - pc.content.zw), vec2(0.0));
    float d = length(out2);
    float shadow = 1.0 - pc.ambientShadow * exp(-d / (0.035 * ext.y));

    // Distance from the image edge relative to the bar's width, 0 at the game.
    vec2 bar = max(max(pc.content.xy, ext - pc.content.zw), vec2(1.0));
    float far = max(out2.x / bar.x, out2.y / bar.y);
    float edge = 1.0 - pc.ambientVignette * smoothstep(0.4, 1.0, far);
    return c * shadow * edge;
}

void main() {
    vec2 p = gl_FragCoord.xy;
    bool fill = (pc.flags & kAmbient) != 0u &&
                (any(lessThan(p, pc.content.xy)) || any(greaterThanEqual(p, pc.content.zw)));

    vec3 c;
    if (fill) {
        c = Ambient(p);
    } else {
        c = texelFetch(srcImage, ivec2(p), 0).rgb;
        if (pc.srgbTarget != 0u) c = linearToSrgb(c);
    }
    if ((pc.flags & kGrade) != 0u) c = Grade(c);
    if (fill) c = Recede(clamp(c, 0.0, 1.0), p);

    c = clamp(c, 0.0, 1.0);
    if (pc.srgbTarget != 0u) c = srgbToLinear(c);
    outColor = vec4(c, 1.0);
}
