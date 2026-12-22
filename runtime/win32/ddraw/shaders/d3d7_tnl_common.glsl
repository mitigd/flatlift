// Direct3D 7 fixed-function T&L shared by d3d7_tnl.vert (draws) and
// d3d7_process.comp (IDirect3DVertexBuffer7::ProcessVertices): the constant
// block, lighting and fog. Define TNL_SET and TNL_BINDING before including.
// Mirrors the CPU path in d3d_internal.cpp (LightVertex, FogFactor).

struct Light {
    vec4 diffuseType;     // rgb; w: D3DLIGHT_POINT=1, SPOT=2, DIRECTIONAL=3
    vec4 ambientRange;    // rgb; w: range
    vec4 specularFalloff; // rgb; w: falloff
    vec4 posAtt0;         // world position; w: attenuation0
    vec4 dirAtt1;         // unit direction the light shines along; w: attenuation1
    vec4 att2Cos;         // attenuation2, cos(theta / 2), cos(phi / 2); w: 1 = pre-D3D7 attenuation
};

// Matches TnlConstants in d3d_internal.cpp. D3D matrices are stored row-major,
// so as GLSL (column-major) matrices M * v computes Direct3D's v * M.
layout(std140, set = TNL_SET, binding = TNL_BINDING) uniform Tnl {
    mat4 wvp;
    mat4 world;
    mat4 worldView;
    mat4 texMat[3];
    vec4 baseAlpha;  // emissive + global ambient * material ambient; w: material alpha
    vec4 eyePower;   // world-space eye; w: specular power
    vec4 viewDir;    // world-space view direction (non-local viewer); w: viewport height
    vec4 fogParams;  // start, end, density; w: viewport width
    uvec4 flags;     // x: kF* bits, y: light count, z: fog mode (D3DFOG_*)
    uvec4 texSetup[3]; // x: set components (0: none), y: TCI generation, z: D3DTTFF_COUNTn, w: 1 projected, 2 cube map
    Light lights[8];
} u;

const uint kFNormal = 1u, kFDiffuse = 2u, kFSpecular = 4u, kFLighting = 8u;
const uint kFSpecLight = 16u, kFLocalViewer = 32u, kFFog = 64u, kFFogSpecular = 128u;
const uint kFFogRange = 256u, kFFogTable = 512u, kFWFog = 1024u, kFTexLocalViewer = 2048u;
const uint kFCamera = 4096u, kFEmissiveVC = 8192u;

bool finite(float v) { return !isnan(v) && !isinf(v); }

void lightVertex(vec3 pos, vec3 nrm, vec3 emissive, out vec4 color, out vec4 specular) {
    vec3 p = (u.world * vec4(pos, 1.0)).xyz;
    vec3 n = mat3(u.world) * nrm;
    float nl = length(n);
    if (nl > 0.0) n /= nl;

    vec3 col = u.baseAlpha.rgb + emissive;
    vec3 spec = vec3(0.0);
    vec3 V = u.viewDir.xyz;
    bool specOn = (u.flags.x & kFSpecLight) != 0u;
    if (specOn && (u.flags.x & kFLocalViewer) != 0u) {
        vec3 e = u.eyePower.xyz - p;
        float el = length(e);
        if (el > 0.0) V = e / el;
    }
    for (uint i = 0u; i < u.flags.y; i++) {
        Light l = u.lights[i];
        vec3 L;
        float atten = 1.0;
        if (l.diffuseType.w == 3.0) {
            L = -l.dirAtt1.xyz;
        } else {
            vec3 d = l.posAtt0.xyz - p;
            float dist = length(d);
            if (dist > l.ambientRange.w) continue;
            L = dist > 0.0 ? d / dist : vec3(0.0);
            if (l.att2Cos.w != 0.0) {
                // Before D3D7: att0 + att1*d' + att2*d'^2, d' = (range - d) / range.
                float dp = l.ambientRange.w > 0.0 ? (l.ambientRange.w - dist) / l.ambientRange.w : 0.0;
                atten = l.posAtt0.w + l.dirAtt1.w * dp + l.att2Cos.x * dp * dp;
            } else {
                float den = l.posAtt0.w + l.dirAtt1.w * dist + l.att2Cos.x * dist * dist;
                atten = den > 0.0 ? 1.0 / den : 1.0;
            }
            if (l.diffuseType.w == 2.0) {
                float rho = -dot(L, l.dirAtt1.xyz);
                if (rho <= l.att2Cos.z) continue;
                if (rho < l.att2Cos.y) {
                    float span = l.att2Cos.y - l.att2Cos.z;
                    float t = span > 0.0 ? (rho - l.att2Cos.z) / span : 1.0;
                    float falloff = l.specularFalloff.w;
                    atten *= (falloff == 1.0) ? t : pow(t, falloff);
                }
            }
        }
        float ndotl = max(0.0, dot(n, L));
        col += atten * (l.ambientRange.rgb + ndotl * l.diffuseType.rgb);
        if (specOn && ndotl > 0.0) {
            vec3 h = L + V;
            float hl = length(h);
            float ndoth = hl > 0.0 ? max(0.0, dot(n, h) / hl) : 0.0;
            // Power 0 is a full highlight wherever the light reaches (pow(x, 0) = 1,
            // also for x = 0, which GLSL's pow leaves undefined).
            float sp = u.eyePower.w == 0.0 ? 1.0 : pow(ndoth, u.eyePower.w);
            spec += atten * sp * l.specularFalloff.rgb;
        }
    }
    vec3 c = vec3(finite(col.r) ? col.r : 0.0, finite(col.g) ? col.g : 0.0, finite(col.b) ? col.b : 0.0);
    vec3 s = vec3(finite(spec.r) ? spec.r : 0.0, finite(spec.g) ? spec.g : 0.0, finite(spec.b) ? spec.b : 0.0);
    color = vec4(clamp(c, 0.0, 1.0), clamp(u.baseAlpha.a, 0.0, 1.0));
    specular = vec4(clamp(s, 0.0, 1.0), 1.0);
}

float fogFactor(float d) {
    float v;
    float start = u.fogParams.x, end = u.fogParams.y, density = u.fogParams.z;
    switch (u.flags.z) {
    case 1u: v = exp(-d * density); break;
    case 2u: v = exp(-(d * density) * (d * density)); break;
    case 3u: v = (end != start) ? (end - d) / (end - start) : (d < start ? 1.0 : 0.0); break;
    default: return 1.0;
    }
    return finite(v) ? clamp(v, 0.0, 1.0) : 1.0;
}

