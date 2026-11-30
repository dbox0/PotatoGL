#version 430 core
// Editor ground grid on the y = 0 plane, drawn with the fullscreen triangle over the display.
// Each pixel's view ray is intersected with the plane; gl_FragDepth puts the hit in the scene,
// so objects hide it. 1 m, 10 m and 100 m lines, each fading out as its cells shrink under
// ~10 pixels; the X axis red, the Z axis blue.
uniform mat4 uViewProj;
uniform mat4 uInvViewProj;
uniform vec2 uInvSize;     // 1 / viewport size
uniform vec3 uCameraPos;
uniform float uFadeDistance;
out vec4 FragColor;

// Coverage of 1 px lines every `cell` metres, faded out as the cells get dense on screen
float gridLevel(vec2 p, float cell) {
    vec2 c = p / cell;
    vec2 w = max(fwidth(c), vec2(1e-6));
    vec2 g = abs(fract(c - 0.5) - 0.5) / w;
    float line = 1.0 - min(min(g.x, g.y), 1.0);
    return line * (1.0 - smoothstep(0.04, 0.12, max(w.x, w.y)));
}

float axisLine(float coord) {
    return 1.0 - min(abs(coord) / max(fwidth(coord), 1e-6) / 1.5, 1.0);
}

void main() {
    vec2 ndc = gl_FragCoord.xy * uInvSize * 2.0 - 1.0;
    vec4 nearH = uInvViewProj * vec4(ndc, -1.0, 1.0);
    vec4 farH = uInvViewProj * vec4(ndc, 1.0, 1.0);
    vec3 nearP = nearH.xyz / nearH.w;
    vec3 farP = farH.xyz / farH.w;
    float t = -nearP.y / (farP.y - nearP.y);
    if (!(t > 0.0 && t < 1.0))
        discard;
    vec3 p = mix(nearP, farP, t);

    float minor = gridLevel(p.xz, 1.0) * 0.18;
    float major = gridLevel(p.xz, 10.0) * 0.35;
    float huge = gridLevel(p.xz, 100.0) * 0.35;
    float alpha = max(minor, max(major, huge));
    vec3 color = vec3(0.75);

    float xAxis = axisLine(p.z);  // along X where z = 0
    float zAxis = axisLine(p.x);
    if (xAxis > 0.0 || zAxis > 0.0) {
        color = xAxis >= zAxis ? vec3(0.9, 0.25, 0.25) : vec3(0.25, 0.45, 0.95);
        alpha = max(alpha, max(xAxis, zAxis) * 0.8);
    }

    float fade = 1.0 - smoothstep(0.4 * uFadeDistance, uFadeDistance, length(p.xz - uCameraPos.xz));
    alpha *= fade;
    if (alpha < 0.004)
        discard;

    // A hair towards the camera, so a ground plane at y = 0 doesn't z-fight with the grid
    vec4 clip = uViewProj * vec4(mix(p, nearP, 1e-4), 1.0);
    gl_FragDepth = clip.z / clip.w * 0.5 + 0.5;
    FragColor = vec4(color, alpha);
}
