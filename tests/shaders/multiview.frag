#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set = 1, binding = 0) uniform Camera { mat4 M_view; mat4 M_projection; mat4 M_invprojection; };
layout(set = 0, binding = 5) uniform texture2D S_table[8];
layout(push_constant) uniform Push { int entry; float width; float height; };
layout(location = 0) in vec3 view_position;
layout(location = 0) out vec4 result;
void main() {
    vec2 ndc = gl_FragCoord.xy / vec2(width, height) * 2 - 1;
    vec4 p = M_invprojection * vec4(ndc, gl_FragCoord.z, 1);       // X4's position from depth
    vec4 near_plane = M_invprojection * vec4(ndc, 1.0, 1.0);       // X4's starfield: a direction
    float direction = near_plane.x / near_plane.w * 10.0;
    result = vec4(p.x / p.w - view_position.x, direction, p.z / p.w - view_position.z, texelFetch(S_table[entry], ivec2(0), 0).r);
}
