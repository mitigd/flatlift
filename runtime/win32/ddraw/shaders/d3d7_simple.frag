#version 450

layout(location = 0) in vec4 fragColor;
layout(location = 1) in vec2 fragTexCoord;
layout(location = 2) in float fragFog;
layout(location = 3) in vec2 fragTexCoord1;
layout(location = 4) in vec2 fragTexCoord2;
layout(location = 5) in vec4 fragSpecular;
layout(location = 6) in vec3 fragTexQ; // D3DTTFF_PROJECTED divisors, divided per pixel

layout(location = 0) out vec4 outColor;

// Stage n's texture at set n (the same per-texture sets).
layout(set = 0, binding = 0) uniform sampler2D texSampler;
layout(set = 1, binding = 0) uniform sampler2D texSampler1;
layout(set = 2, binding = 0) uniform sampler2D texSampler2;

// Direct3D fixed-function texture stages 0-2 (D3DTOP_* ops on D3DTA_* args) and
// the D3DRENDERSTATE_ALPHATESTENABLE compare. Matches D3DStageConstants.
layout(push_constant) uniform Stages {
    uint colorOp;
    uint colorArg1;
    uint colorArg2;
    uint alphaOp;
    uint alphaArg1;
    uint alphaArg2;
    uint alphaFunc; // D3DCMP_*; 0 = alpha test off
    uint alphaRef;  // 0..255
    uint colorKey;  // COLORKEYENABLE with a keyed texture: keyed texels (alpha 0) are not drawn
    uint fogEnable; // D3DRENDERSTATE_FOGENABLE
    uint fogColor;  // D3DRENDERSTATE_FOGCOLOR, 0x00RRGGBB
    uint colorOp1;  // stage 1; D3DTOP_DISABLE (1) ends the cascade after stage 0
    uint colorArg1_1;
    uint colorArg2_1;
    uint alphaOp1;
    uint alphaArg1_1;
    uint alphaArg2_1;
    uint tfactor;   // D3DRENDERSTATE_TEXTUREFACTOR, 0xAARRGGBB
    uint colorOp2;  // stage 2
    uint colorArg1_2;
    uint colorArg2_2;
    uint alphaOp2;
    uint alphaArg1_2;
    uint alphaArg2_2;
    vec4 bumpMat;   // the bump stage's D3DTSS_BUMPENVMAT00, 01, 10, 11
    float bumpLScale;
    float bumpLOffset;
    uint specularEnable; // D3DRENDERSTATE_SPECULARENABLE: add the specular colour after the stages
    uint cubeMask;  // bit n: stage n's texture is a cube map (atlas below), coordinates (uv, q)
} pc;

// A cube map is uploaded as one 2D image, its faces +X, -X, +Y, -Y, +Z, -Z
// stacked top to bottom (each mip level likewise). The major axis of the
// direction picks the face; the face coordinates follow the cube map rule
// (the OpenGL table, with row 0 the face's first stored row as in Direct3D).
vec2 cubeAtlas(sampler2D s, vec3 d) {
    vec3 a = abs(d);
    float face, ma;
    vec2 st;
    if (a.x >= a.y && a.x >= a.z) {
        ma = a.x;
        if (d.x >= 0.0) { face = 0.0; st = vec2(-d.z, -d.y); } else { face = 1.0; st = vec2(d.z, -d.y); }
    } else if (a.y >= a.z) {
        ma = a.y;
        if (d.y >= 0.0) { face = 2.0; st = vec2(d.x, d.z); } else { face = 3.0; st = vec2(d.x, -d.z); }
    } else {
        ma = a.z;
        if (d.z >= 0.0) { face = 4.0; st = vec2(d.x, -d.y); } else { face = 5.0; st = vec2(-d.x, -d.y); }
    }
    vec2 uv = (st / max(ma, 1e-20) + 1.0) * 0.5;
    // Keep the filter footprint inside the face (rows above and below are other faces).
    float faceRows = float(textureSize(s, 0).y) / 6.0;
    uv.y = clamp(uv.y, 0.5 / faceRows, 1.0 - 0.5 / faceRows);
    return vec2(uv.x, (uv.y + face) / 6.0);
}

// Stage n's texel: a cube map looks up the direction (uv, q); otherwise q is
// the D3DTTFF_PROJECTED divisor (1 when not projected).
vec4 sampleStage(sampler2D s, uint n, vec2 uv, float q, vec2 offset) {
    if ((pc.cubeMask & (1u << n)) != 0u) return texture(s, cubeAtlas(s, vec3(uv, q)));
    return texture(s, uv / q + offset);
}

vec4 unpackArgb(uint c) {
    return vec4((c >> 16) & 0xFFu, (c >> 8) & 0xFFu, c & 0xFFu, c >> 24) / 255.0;
}

vec4 stageArg(uint a, vec4 current, vec4 tex) {
    uint sel = a & 0x0Fu;
    vec4 v = (sel == 0u) ? fragColor               // D3DTA_DIFFUSE
           : (sel == 2u) ? tex                     // D3DTA_TEXTURE
           : (sel == 3u) ? unpackArgb(pc.tfactor)  // D3DTA_TFACTOR
           : (sel == 4u) ? fragSpecular            // D3DTA_SPECULAR
           : current;                              // D3DTA_CURRENT
    if ((a & 0x20u) != 0u) v = vec4(v.a);   // D3DTA_ALPHAREPLICATE
    if ((a & 0x10u) != 0u) v = 1.0 - v;     // D3DTA_COMPLEMENT
    return v;
}

vec4 stageOp(uint op, vec4 a1, vec4 a2, vec4 current, vec4 tex) {
    switch (op) {
    case 2u:  return a1;                              // SELECTARG1
    case 3u:  return a2;                              // SELECTARG2
    case 5u:  return a1 * a2 * 2.0;                   // MODULATE2X
    case 6u:  return a1 * a2 * 4.0;                   // MODULATE4X
    case 7u:  return a1 + a2;                         // ADD
    case 8u:  return a1 + a2 - 0.5;                   // ADDSIGNED
    case 9u:  return (a1 + a2 - 0.5) * 2.0;           // ADDSIGNED2X
    case 10u: return a1 - a2;                         // SUBTRACT
    case 11u: return a1 + a2 - a1 * a2;               // ADDSMOOTH
    case 12u: return mix(a2, a1, fragColor.a);        // BLENDDIFFUSEALPHA
    case 13u: return mix(a2, a1, tex.a);              // BLENDTEXTUREALPHA
    case 14u: return mix(a2, a1, unpackArgb(pc.tfactor).a); // BLENDFACTORALPHA
    case 15u: return a1 + a2 * (1.0 - tex.a);         // BLENDTEXTUREALPHAPM
    case 16u: return mix(a2, a1, current.a);          // BLENDCURRENTALPHA
    case 18u: return vec4(a1.rgb + a1.a * a2.rgb, a1.a);         // MODULATEALPHA_ADDCOLOR
    case 19u: return vec4(a1.rgb * a2.rgb + a1.a, a1.a);         // MODULATECOLOR_ADDALPHA
    case 20u: return vec4((1.0 - a1.a) * a2.rgb + a1.rgb, a1.a); // MODULATEINVALPHA_ADDCOLOR
    case 21u: return vec4((1.0 - a1.rgb) * a2.rgb + a1.a, a1.a); // MODULATEINVCOLOR_ADDALPHA
    case 24u: return vec4(clamp(dot(a1.rgb - 0.5, a2.rgb - 0.5) * 4.0, 0.0, 1.0)); // DOTPRODUCT3
    default:  return a1 * a2;                         // MODULATE, unsupported ops
    }
}

// One stage: colour and alpha ops on their arguments, clamped as the hardware does
// between stages. D3DTOP_DISABLE on the alpha op passes CURRENT's alpha through.
vec4 runStage(uint cop, uint ca1, uint ca2, uint aop, uint aa1, uint aa2, vec4 current, vec4 tex) {
    vec3 rgb = stageOp(cop, stageArg(ca1, current, tex), stageArg(ca2, current, tex), current, tex).rgb;
    float a = (aop == 1u) ? current.a
            : stageOp(aop, stageArg(aa1, current, tex), stageArg(aa2, current, tex), current, tex).a;
    return clamp(vec4(rgb, a), 0.0, 1.0);
}

bool alphaPasses(uint func, uint a, uint ref) {
    switch (func) {
    case 1u: return false;      // NEVER
    case 2u: return a <  ref;   // LESS
    case 3u: return a == ref;   // EQUAL
    case 4u: return a <= ref;   // LESSEQUAL
    case 5u: return a >  ref;   // GREATER
    case 6u: return a != ref;   // NOTEQUAL
    case 7u: return a >= ref;   // GREATEREQUAL
    default: return true;       // ALWAYS
    }
}

// D3DTOP_BUMPENVMAP(LUMINANCE) state carried to the next stage: the offset added to
// its texture coordinates and the factor its texture colour is scaled by.
vec2 bumpOffset = vec2(0.0);
float bumpLum = 1.0;

// Stage op `cop` on `tex`, updating CURRENT. A bump stage leaves CURRENT's colour
// and perturbs the next stage's lookup with its du/dv (stored offset by 128).
vec4 applyStage(uint cop, uint ca1, uint ca2, uint aop, uint aa1, uint aa2, vec4 current, vec4 tex) {
    if (cop == 22u || cop == 23u) { // BUMPENVMAP, BUMPENVMAPLUMINANCE
        vec2 d = (tex.rg * 255.0 - 128.0) / 128.0;
        bumpOffset = vec2(pc.bumpMat.x * d.x + pc.bumpMat.z * d.y, pc.bumpMat.y * d.x + pc.bumpMat.w * d.y);
        bumpLum = (cop == 23u) ? clamp(tex.b * pc.bumpLScale + pc.bumpLOffset, 0.0, 1.0) : 1.0;
        float a = (aop == 1u) ? current.a
                : stageOp(aop, stageArg(aa1, current, tex), stageArg(aa2, current, tex), current, tex).a;
        return vec4(current.rgb, clamp(a, 0.0, 1.0));
    }
    return runStage(cop, ca1, ca2, aop, aa1, aa2, current, tex);
}

// Sample after a bump stage: offset coordinates, luminance-scaled colour.
vec4 bumped(vec4 tex) {
    tex.rgb *= bumpLum;
    bumpOffset = vec2(0.0);
    bumpLum = 1.0;
    return tex;
}

void main() {
    vec4 tex = sampleStage(texSampler, 0u, fragTexCoord, fragTexQ.x, vec2(0.0));
    if (pc.colorKey != 0u && tex.a < 0.5)
        discard;
    vec4 color = fragColor; // CURRENT at stage 0 is the diffuse colour
    if (pc.colorOp != 1u) { // D3DTOP_DISABLE at stage 0 leaves the diffuse colour
        color = applyStage(pc.colorOp, pc.colorArg1, pc.colorArg2,
                           pc.alphaOp, pc.alphaArg1, pc.alphaArg2, color, tex);
        if (pc.colorOp1 != 1u) {
            vec4 tex1 = bumped(sampleStage(texSampler1, 1u, fragTexCoord1, fragTexQ.y, bumpOffset));
            color = applyStage(pc.colorOp1, pc.colorArg1_1, pc.colorArg2_1,
                               pc.alphaOp1, pc.alphaArg1_1, pc.alphaArg2_1, color, tex1);
            if (pc.colorOp2 != 1u) {
                vec4 tex2 = bumped(sampleStage(texSampler2, 2u, fragTexCoord2, fragTexQ.z, bumpOffset));
                color = applyStage(pc.colorOp2, pc.colorArg1_2, pc.colorArg2_2,
                                   pc.alphaOp2, pc.alphaArg1_2, pc.alphaArg2_2, color, tex2);
            }
        }
    }
    if (pc.specularEnable != 0u) color.rgb += fragSpecular.rgb;
    color = clamp(color, 0.0, 1.0);
    if (pc.fogEnable != 0u) { // fog blends colour only; alpha is untouched
        vec3 fogRgb = vec3((pc.fogColor >> 16) & 0xFFu, (pc.fogColor >> 8) & 0xFFu, pc.fogColor & 0xFFu) / 255.0;
        color.rgb = mix(fogRgb, color.rgb, clamp(fragFog, 0.0, 1.0));
    }
    if (pc.alphaFunc != 0u && !alphaPasses(pc.alphaFunc, uint(color.a * 255.0 + 0.5), pc.alphaRef))
        discard;
    outColor = color;
}
