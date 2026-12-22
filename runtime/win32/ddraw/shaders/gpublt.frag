#version 450
// DirectDraw Blt of a raw 16-bit source surface into a D3D render target on the GPU
// (plain and colour-keyed copies). The source is the guest's pixels unconverted
// (R16_UINT), so the colour key compares raw values exactly as blit.cpp does, and the
// expansion is Rgba16Table's bit replication: the 565/555 writeback recovers every
// source value unchanged. Drawn with msaa_fullscreen.vert; the scissor is the dest rect.
layout(set = 0, binding = 0) uniform usampler2D srcImage;

layout(push_constant) uniform Push {
    ivec2 dstOrigin; // dest pixel that srcOrigin maps to (1:1, no stretch)
    ivec2 srcOrigin;
    uint keyLow;     // source colour key range, raw values
    uint keyHigh;
    uint flags;      // bit 0: source colour key, bit 1: 555 (else 565)
} pc;

layout(location = 0) out vec4 outColor;

void main() {
    ivec2 d = ivec2(gl_FragCoord.xy);
    uint v = texelFetch(srcImage, pc.srcOrigin + (d - pc.dstOrigin), 0).r;
    if ((pc.flags & 1u) != 0u && v >= pc.keyLow && v <= pc.keyHigh) discard;
    bool is555 = (pc.flags & 2u) != 0u;
    uint r = is555 ? (v >> 10) & 0x1Fu : (v >> 11) & 0x1Fu;
    uint g = is555 ? ((v >> 5) & 0x1Fu) << 1 : (v >> 5) & 0x3Fu;
    uint b = v & 0x1Fu;
    uvec3 c = uvec3((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2));
    outColor = vec4(vec3(c) / 255.0, 1.0);
}
