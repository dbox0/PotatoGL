#version 430 core
// Cubemap sky; an HDRI panorama is converted to the cubemap on import
in vec3 vDirection;
out vec4 FragColor;

layout(binding = 0) uniform samplerCube uSkybox;
uniform vec3 uTint;
uniform float uIntensity;

void main() {
    FragColor = vec4(texture(uSkybox, vDirection).rgb * uTint * uIntensity, 1.0);
}
