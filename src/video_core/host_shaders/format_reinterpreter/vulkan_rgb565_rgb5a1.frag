// SPDX-License-Identifier: GPL-2.0-or-later
#version 450 core

layout(set = 0, binding = 0) uniform sampler2D source_tex;
layout(location = 0) out vec4 color;
layout(push_constant) uniform ReinterpretInfo {
    vec2 scale;
    vec2 offset;
    float to_rgb5a1;
};

void main() {
    ivec2 coord = ivec2(gl_FragCoord.xy) + ivec2(offset);
    vec4 value = texelFetch(source_tex, coord, 0);

    // Preserve the 16 guest bits when the host backs RGB5A1 with RGBA8.
    // Specifically, the low green bit becomes the high blue bit and
    // the low blue bit becomes alpha. Match the guest 5-to-8 expansion.
    if (to_rgb5a1 > 0.5) {
        uvec3 rgb = uvec3(round(value.rgb * vec3(31, 63, 31)));
        uvec3 dst = uvec3(rgb.r, rgb.g >> 1u, ((rgb.g & 1u) << 4u) | (rgb.b >> 1u));
        color = vec4(vec3((dst << 3u) | (dst >> 2u)) / 255.0, float(rgb.b & 1u));
    } else {
        uvec4 rgba = uvec4(round(value * 255.0));
        uvec3 dst = uvec3(rgba.r >> 3u, ((rgba.g >> 3u) << 1u) | (rgba.b >> 7u),
                          ((rgba.b >> 2u) & 30u) | (rgba.a >> 7u));
        color = vec4(vec3(dst) / vec3(31, 63, 31), 1.0);
    }
}
