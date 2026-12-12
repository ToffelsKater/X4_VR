#version 450
#extension GL_EXT_samplerless_texture_functions : require
// Green comes through the copied scene, red through the input attachment, blue from an uploaded and a
// cleared image: each path that multiview does not cover by itself shows in one channel.
layout(set = 0, binding = 5) uniform texture2D S_table[53306];
layout(input_attachment_index = 0, set = 0, binding = 2) uniform subpassInput S_input;
layout(push_constant) uniform Push { int shadow; int scene; int upload; int cleared; };
layout(location = 0) out vec4 result;
void main() {
    result.r = subpassLoad(S_input).r;
    result.g = texelFetch(S_table[scene], ivec2(gl_FragCoord.xy), 0).g;
    result.b = texelFetch(S_table[upload], ivec2(3), 0).r * 0.5 + texelFetch(S_table[cleared], ivec2(3), 0).r * 0.5;
    result.a = 1;
}
