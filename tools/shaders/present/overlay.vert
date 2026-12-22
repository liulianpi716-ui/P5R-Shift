#version 450
#extension GL_GOOGLE_include_directive : require
// One quad per circle (instance = circle), the ring included: upright uv in, host clip space out.
#include "overlay.glsl"
layout(location = 0) out vec2 up;
layout(location = 1) flat out int index;
void main() {
    vec4 s = ov.shape[gl_InstanceIndex];
    vec2 corner = vec2(float(gl_VertexIndex & 1), float(gl_VertexIndex >> 1)) * 2.0 - 1.0;
    bool cursor = s.w < 4096.0 && (uint(floor(s.w * 0.25)) & 31u) == 31u;
    float r = cursor ? s.z : s.z + 0.006;
    uint label = uint(floor(s.w * .25));
    bool space = label == 1024u + 64u * 4u + 26u;
    float width = cursor ? r * (32.0 / 50.0) : (space ? r * 2.5 + .006 : r);
    up = s.xy + corner * vec2(width / p.off.w, r);
    // up = R * uv + off with R a quarter turn or a flip: uv = transpose(R) * (up - off).
    vec2 uv = transpose(mat2(p.rot.xy, p.rot.zw)) * (up - p.off.xy);
    index = gl_InstanceIndex;
    gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);
}
