#version 450
// Copies the 1x colour image into every sample of the multisampled colour image.
layout(set = 0, binding = 0) uniform sampler2D srcColor;
layout(location = 0) out vec4 outColor;
void main() {
    outColor = texelFetch(srcColor, ivec2(gl_FragCoord.xy), 0);
}
