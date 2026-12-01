#version 300 es
// webgpu: replaced - point sprites (gl_PointSize/gl_PointCoord); WebGPU will draw the small bodies as instanced quads (docs/ARCHITECTURE.md §15)
// permutations: PICK
//
// Additive points (premultiplied, blended One/One), round once they are more than a couple of
// pixels; PICK writes the object's id into the R32UI pick target instead (gfx/IdPicker.h).

#ifdef PICK
flat in uint vId;
layout(location = 0) out uvec4 pickId;
#else
flat in vec4 vColor;
flat in float vSize;
out vec4 fragColor;
#endif

void main() {
#ifdef PICK
    pickId = uvec4(vId, 0u, 0u, 0u);
#else
    float alpha = vColor.a;
    if (vSize > 2.0) {
        vec2 c = gl_PointCoord * 2.0 - 1.0;
        alpha *= 1.0 - smoothstep(0.55, 1.0, dot(c, c));
    }
    fragColor = vec4(vColor.rgb * alpha, alpha);
#endif
}
