#version 300 es
precision highp float;
precision highp int;

in vec3 TexCoords;
layout(binding = TU_DIFFUSE) uniform samplerCube skybox;
// 1, or less when the real star field (starField.vs) is drawn over the cubemap: its painted
// stars are in an undocumented frame, so they fade and the Milky Way's glow stays.
uniform float dim;

out vec4 fragColor;

void main() {
    fragColor = texture(skybox, TexCoords) * dim;
}