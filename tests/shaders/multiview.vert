#version 450
// Our own small shader with X4's block names and bindings (see multiview_fixture.hpp).
layout(set = 3, binding = 0) uniform World { mat4 M_worldviewprojection; mat4 M_world; };
#ifdef WITH_CAMERA
layout(set = 1, binding = 0) uniform Camera { mat4 M_view; mat4 M_projection; mat4 M_invprojection; };
#endif
layout(location = 0) out vec3 view_position;
void main() {
    vec4 corner = vec4((gl_VertexIndex & 1) * 2 - 1, (gl_VertexIndex >> 1) * 2 - 1, 0, 1);
    view_position = (M_world * corner).xyz;
    gl_Position = M_worldviewprojection * corner;
#ifdef WITH_CAMERA
    gl_Position.z *= M_view[0][0];
#endif
}
