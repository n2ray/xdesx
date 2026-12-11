#version 450
#extension GL_EXT_nonuniform_qualifier : require
layout(set = 0, binding = 0) uniform sampler uSamplers[];
layout(set = 0, binding = 1) uniform texture2D uImage;
layout(push_constant) uniform Push { uint packed; } pc;
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 color;
void main() {
    uint index = (pc.packed >> 16) & 0xffffu;
    color = texture(sampler2D(uImage, uSamplers[nonuniformEXT(index)]), vUV);
}
