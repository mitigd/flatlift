#version 450
// Copies the 1x depth image (guest z-buffer uploads) into the multisampled depth image.
layout(set = 0, binding = 0) uniform sampler2D srcDepth;
void main() {
    gl_FragDepth = texelFetch(srcDepth, ivec2(gl_FragCoord.xy), 0).r;
}
