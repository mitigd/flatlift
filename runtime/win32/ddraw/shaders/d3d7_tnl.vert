#version 450
#extension GL_GOOGLE_include_directive : require
// Direct3D 7 fixed-function transform, lighting, fog and texture coordinates for
// untransformed (D3DFVF_XYZ) vertices, read straight from the game's vertex
// layout. Mirrors the CPU path in d3d_internal.cpp (UnpackVertices, LightVertex,
// FogFactor) and feeds d3d7_simple.frag the same varyings.
//
// Rebuild after editing: tools/embed-shaders.sh (writes d3d7_tnl_vert.h).

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;    // unused without D3DFVF_NORMAL
layout(location = 2) in vec4 inDiffuse;   // D3DCOLOR bytes B,G,R,A
layout(location = 3) in vec4 inSpecular;  // D3DCOLOR bytes B,G,R,A
layout(location = 4) in vec4 inTex0;      // the coordinate set each stage reads
layout(location = 5) in vec4 inTex1;
layout(location = 6) in vec4 inTex2;

layout(location = 0) out vec4 fragColor;
layout(location = 1) out vec2 fragTexCoord;
layout(location = 2) out float fragFog;
layout(location = 3) out vec2 fragTexCoord1;
layout(location = 4) out vec2 fragTexCoord2;
layout(location = 5) out vec4 fragSpecular;
layout(location = 6) out vec3 fragTexQ;

#define TNL_SET 3
#define TNL_BINDING 0
#include "d3d7_tnl_common.glsl"

void main() {
    const uint f = u.flags.x;
    vec4 pos = vec4(inPos, 1.0);
    vec4 clip = u.wvp * pos;
    gl_Position = vec4(clip.x, -clip.y, clip.z, clip.w);
    // Snap to 1/16 pixel like D3D hardware, so shared edges computed through different
    // matrices land on the same position instead of cracking open (dotted seams).
    if (u.fogParams.w > 0.0 && clip.w > 0.0) {
        vec2 vp = vec2(u.fogParams.w, u.viewDir.w);
        vec2 px = (gl_Position.xy / clip.w * 0.5 + 0.5) * vp;
        px = round(px * 16.0) / 16.0;
        gl_Position.xy = (px / vp * 2.0 - 1.0) * clip.w;
    }

    vec4 color = vec4(1.0);
    vec4 specular = vec4(0.0, 0.0, 0.0, 1.0);
    if ((f & kFLighting) != 0u) {
        // The vertex diffuse is only the emissive material source here (COLORVERTEX).
        vec3 emis = (f & kFEmissiveVC) != 0u ? inDiffuse.zyx : vec3(0.0);
        lightVertex(inPos, inNormal, emis, color, specular);
    } else {
        if ((f & kFDiffuse) != 0u) color = inDiffuse.zyxw;
        if ((f & kFSpecular) != 0u) specular = inSpecular.zyxw;
    }
    fragColor = color;
    fragSpecular = specular;

    float fog = 1.0;
    if ((f & kFFog) != 0u) {
        if ((f & kFFogSpecular) != 0u) {
            if ((f & kFSpecular) != 0u) fog = inSpecular.w;
        } else {
            vec3 e = (u.worldView * pos).xyz;
            float d;
            if ((f & kFFogRange) != 0u) d = length(e);
            else if ((f & kFFogTable) != 0u && (f & kFWFog) == 0u) d = clip.w != 0.0 ? clip.z / clip.w : 0.0;
            else d = e.z;
            fog = fogFactor(d);
        }
    }
    fragFog = fog;

    // Camera-space position, normal and reflection vector for generated coordinates.
    vec3 camPos = vec3(0.0), camNrm = vec3(0.0), camRefl = vec3(0.0);
    if ((f & kFCamera) != 0u) {
        camPos = (u.worldView * pos).xyz;
        if ((f & kFNormal) != 0u) camNrm = mat3(u.worldView) * inNormal;
        float nl = length(camNrm);
        if (nl > 0.0) camNrm /= nl;
        vec3 e = vec3(0.0, 0.0, 1.0);
        float pl = length(camPos);
        if ((f & kFTexLocalViewer) != 0u && pl > 0.0) e = camPos / pl;
        camRefl = e - 2.0 * dot(camNrm, e) * camNrm;
    }

    vec2 uv[3];
    float q[3];
    for (int s = 0; s < 3; s++) {
        uvec4 ts = u.texSetup[s];
        vec4 raw = s == 0 ? inTex0 : s == 1 ? inTex1 : inTex2;
        // The generated 3-vector or the set's components, then 1 after the last
        // component and 0 beyond (a 2D set's matrix translation is in row 3).
        vec4 v = vec4(0.0);
        uint n;
        if (ts.y != 0u) {
            v.xyz = ts.y == 1u ? camNrm : ts.y == 2u ? camPos : camRefl;
            n = 3u;
        } else {
            n = ts.x;
            for (uint c = 0u; c < n; c++) v[c] = raw[c];
        }
        if (n < 4u) v[n] = 1.0;
        q[s] = 1.0;
        if (ts.z == 0u) {
            uv[s] = vec2(n > 0u ? v.x : 0.0, n > 1u ? v.y : 0.0);
            if (ts.w == 2u) q[s] = v.z; // cube map: the third component of the direction
            continue;
        }
        vec4 o = u.texMat[s] * v;
        uv[s] = vec2(o.x, ts.z > 1u ? o.y : 0.0);
        if (ts.w == 2u) {
            q[s] = o.z;
        } else if (ts.w != 0u) {
            float d = o[ts.z - 1u];
            q[s] = (d != 0.0 && finite(d)) ? d : 1e-7;
        }
    }
    fragTexCoord = uv[0];
    fragTexCoord1 = uv[1];
    fragTexCoord2 = uv[2];
    fragTexQ = vec3(q[0], q[1], q[2]);
}
