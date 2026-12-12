#version 450
#extension GL_EXT_samplerless_texture_functions : require
// Colors stick to the surface, so a moved eye sees them at other pixels. The shadow map is single-layer.
layout(set = 0, binding = 5) uniform texture2D S_table[53306];
layout(push_constant) uniform Push { int shadow; int scene; int upload; int cleared; };
layout(location = 0) in vec3 view_position;
layout(location = 0) out vec4 result;
void main() { result = vec4(fract(view_position * 4), 1) * texelFetch(S_table[shadow], ivec2(0), 0).r; }
