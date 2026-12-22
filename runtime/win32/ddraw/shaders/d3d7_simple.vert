#version 450

layout(location = 0) in vec4 inPosition;
layout(location = 1) in vec4 inColor;
layout(location = 2) in vec2 inTexCoord;
layout(location = 3) in float inFog;   // D3D fog factor: 1 = unfogged, 0 = all fog colour
layout(location = 4) in vec2 inTexCoord1; // the coordinate set stage 1 samples
layout(location = 5) in vec2 inTexCoord2; // ... and stage 2
layout(location = 6) in vec4 inSpecular;  // specular colour (D3DTA_SPECULAR, SPECULARENABLE)
layout(location = 7) in vec3 inTexQ;      // per-stage divisor of projected coordinates (1 otherwise)

layout(location = 0) out vec4 fragColor;
layout(location = 1) out vec2 fragTexCoord;
layout(location = 2) out float fragFog;
layout(location = 3) out vec2 fragTexCoord1;
layout(location = 4) out vec2 fragTexCoord2;
layout(location = 5) out vec4 fragSpecular;
layout(location = 6) out vec3 fragTexQ;

void main() {
    gl_Position = inPosition;
    fragColor = inColor;
    fragTexCoord = inTexCoord;
    fragFog = inFog;
    fragTexCoord1 = inTexCoord1;
    fragTexCoord2 = inTexCoord2;
    fragSpecular = inSpecular;
    fragTexQ = inTexQ;
}
