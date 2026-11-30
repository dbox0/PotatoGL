#version 430 core
// One triangle covering the screen at the far plane, drawn where the scene left depth at 1.
// uRayBasis maps NDC xy to a world-space view ray; the ray is linear in NDC, so the
// interpolated vDirection is exact. Not normalized.
uniform mat3 uRayBasis;
out vec3 vDirection;

void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2) * 2.0 - 1.0;
    vDirection = uRayBasis * vec3(p, 1.0);
    gl_Position = vec4(p, 1.0, 1.0);
}
