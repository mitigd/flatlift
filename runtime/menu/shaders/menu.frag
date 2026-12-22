#version 450
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;
layout(set = 0, binding = 0) uniform sampler2D menuImage;
layout(push_constant) uniform Options { int srgb; } options;
void main() {
    color = texture(menuImage, uv);
    // The software canvas is in display space; sRGB attachments encode on store.
    if (options.srgb != 0)
        color.rgb = mix(color.rgb / 12.92, pow((color.rgb + 0.055) / 1.055, vec3(2.4)),
                        greaterThan(color.rgb, vec3(0.04045)));
}
