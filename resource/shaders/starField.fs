#version 300 es
// webgpu: replaced - point sprites (gl_PointCoord); WebGPU will draw the star field as instanced quads (docs/ARCHITECTURE.md §15)
// permutations: PICK
//
// A star's soft profile (observeSprite.fs's), additive and premultiplied; PICK writes its id
// into the R32UI pick target instead. (starField.vs's OBSERVE changes nothing here.)

#ifdef PICK
flat in uint vId;
layout(location = 0) out uvec4 pickId;
#else
flat in vec4 vColor;
out vec4 fragColor;
#endif

void main() {
#ifdef PICK
    pickId = uvec4(vId, 0u, 0u, 0u);
#else
    vec2 c = gl_PointCoord * 2.0 - 1.0;
    float profile = exp(-dot(c, c) * 1.8);
    float alpha = vColor.a * profile;
    fragColor = vec4(vColor.rgb * alpha, alpha);
#endif
}
