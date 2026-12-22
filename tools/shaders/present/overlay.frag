#version 450
#extension GL_GOOGLE_include_directive : require
// One circle of the touch controls over what is already in the target. Each step mixes the colour under it towards
// white or black, so the whole circle is an affine map of that colour: under * color.a + color.rgb, which the
// pipeline's blend applies (source ONE, destination SRC_ALPHA; the target's alpha is kept).
#include "overlay.glsl"
layout(location = 0) in vec2 up;
layout(location = 1) flat in int index;
layout(location = 0) out vec4 color;

// Glyph `g` at q (cells: x 0..5 left to right, y 0..7 top to bottom): 1 inside a lit cell.
float glyph(uint g, vec2 q) {
    if (g == 0u || g >= 25u || q.x < 0.0 || q.y < 0.0 || q.x >= 5.0 || q.y >= 7.0) return 0.0;
    uint f = g * 7u + uint(q.y);
    uint row = ov.font[f >> 2u][f & 3u];
    return float((row >> (4u - uint(q.x))) & 1u);
}

float label(uint g1, uint g2, vec2 q) {
    return max(glyph(g1, q), glyph(g2, q - vec2(6.0, 0.0)));
}

float mul = 1.0, add = 0.0;
void mix_to(float v, float t) { mul *= 1.0 - t, add = add * (1.0 - t) + v * t; }

// Keyboard atlas contains signed distances in packed nibbles.
float key_distance(uint offset, ivec2 size, ivec2 pt) {
    if (any(lessThan(pt, ivec2(0))) || any(greaterThanEqual(pt, size))) return 0.0;
    uint i = offset + uint(pt.y * size.x + pt.x);
    uint bits = ov.icons[i >> 5u][(i >> 3u) & 3u];
    return float((bits >> (4u * (i & 7u))) & 15u) / 15.0;
}
float keyboard_ink(uint slot, vec2 pos) {
    ivec2 size;
    vec2 extent;
    uint offset;
    if (slot == 27u) {
        // Reuse E, S and C from the overlay's single-letter SDF tiles.
        int col = clamp(int(floor(pos.x / .51 + 1.5)), 0, 2);
        pos.x -= float(col - 1) * .51;
        size = ivec2(24,24); extent = vec2(.60,.65);
        offset = (col == 0 ? 11u : col == 1 ? 13u : 21u) * 576u;
    } else if (slot == 26u) {
        size = ivec2(64,20); extent = vec2(3.6,1.1); offset = 14976u;
    } else if (slot == 9u || (slot >= 22u && slot <= 24u)) {
        uint n = slot == 9u ? 0u : slot - 21u;
        size = ivec2(36,16); extent = vec2(1.7,.8); offset = 12672u + n * 576u;
    } else {
        uint n = slot < 9u ? slot : slot <= 21u ? slot - 1u : 21u;
        size = ivec2(24,24); extent = vec2(1.45); offset = n * 576u;
    }
    vec2 q = (pos / extent + .5) * vec2(size) - .5;
    ivec2 p0 = ivec2(floor(q));
    vec2 f = fract(q);
    float d = mix(mix(key_distance(offset,size,p0),key_distance(offset,size,p0+ivec2(1,0)),f.x),
                  mix(key_distance(offset,size,p0+ivec2(0,1)),key_distance(offset,size,p0+ivec2(1)),f.x),f.y);
    float aa = max(fwidth(d), .025);
    return smoothstep(.5-aa*.5,.5+aa*.5,d);
}

// Alpha 0 with a label: the label alone, fully opaque (the FPS counter).
float coverage(uint slot, ivec2 pt) {
    if (any(lessThan(pt, ivec2(0))) || any(greaterThanEqual(pt, ivec2(32)))) return 0.0;
    uint i = slot * 1024u + uint(pt.y * 32 + pt.x);
    uint bits = ov.icons[i >> 5u][(i >> 3u) & 3u];
    return float((bits >> (4u * (i & 7u))) & 15u) / 15.0;
}

void main() {
    vec4 s = ov.shape[index];
    float id = floor(s.w * 0.25);
    float a = s.w - id * 4.0;
    vec2 v = vec2((up.x - s.x) * p.off.w, up.y - s.y);
    if (id < 1024.0 && (uint(id) & 31u) == 31u) {
        vec2 q = vec2(v.x / (2.0 * s.z * (32.0 / 50.0)) + 0.5, v.y / (2.0 * s.z) + 0.5);
        if (any(lessThan(q, vec2(0.0))) || any(greaterThanEqual(q, vec2(1.0)))) discard;
        uint pixel = uint(q.y * 50.0) * 32u + uint(q.x * 32.0);
        uint rgba = ov.cursor[pixel >> 2u][pixel & 3u];
        vec4 texel = unpackUnorm4x8(rgba);
        if (texel.a <= 0.003) discard;
        color = vec4(texel.rgb * texel.a, 1.0 - texel.a);
        return;
    }
    if (id >= 1024.0) {
        uint slot = uint(id) & 63u, style = (uint(id) - 1024u) >> 6u;
        vec2 pos = v / s.z;
        bool keyboard = style == 4u;
        if (keyboard && slot == 26u) pos.x /= 2.5;
        vec2 r = abs(pos) - .75;
        float dist = style == 4u ? length(max(r, 0.0)) + min(max(r.x,r.y),0.0) + .75 : length(pos);
        float aa = max(fwidth(dist),.008);
        float edge = 1.0 - smoothstep(1.0-aa, 1.0+aa, dist);
        if (edge == 0.0) discard;
        vec2 q = pos * (16.0/.82) + 15.5;
        ivec2 ip = ivec2(floor(q));
        vec2 f = fract(q);
        float mask = keyboard ? keyboard_ink(slot, v / s.z) :
            mix(mix(coverage(slot,ip),coverage(slot,ip+ivec2(1,0)),f.x),
                mix(coverage(slot,ip+ivec2(0,1)),coverage(slot,ip+ivec2(1)),f.x), f.y);
        vec3 ink = vec3(.965,.98,1.0);
        if (slot < 4u && (style == 1u || style == 2u)) {
            if (slot == 0u) ink = style == 1u ? vec3(.42,.96,.50) : vec3(.44,.73,1.0);
            if (slot == 1u) ink = vec3(1.0,.42,.42);
            if (slot == 2u) ink = style == 1u ? vec3(.43,.74,1.0) : vec3(1.0,.55,.82);
            if (slot == 3u) ink = style == 1u ? vec3(1.0,.84,.28) : vec3(.33,.96,.82);
        }
        float ring = smoothstep(.96-aa,.96+aa,dist);
        float k = min(1.0, a*4.1);
        float front = max(mask,ring*.62) * k;
        float back = min(.88,a*2.6);
        vec3 base = mix(vec3(.042,.056,.09),ink*.42,smoothstep(.22,.45,a));
        color = vec4(edge * mix(base*back,ink,front), 1.0 - edge*(front + back*(1.0-front)));
        return;
    }
    float d = length(v);
    if (d < s.z) {
        mix_to(1.0, a);
        uint g1 = uint(id) & 31u, g2 = uint(id) >> 5u;
        if (g1 != 0u) {
            vec2 q = v / (s.z * 0.1) + vec2(g2 != 0u ? 5.5 : 2.5, 3.5);
            float k = a > 0.0 ? min(1.0, a * 3.5) : 1.0;
            mix_to(0.0, 0.6 * k * label(g1, g2, q - vec2(0.35)));
            mix_to(1.0, k * label(g1, g2, q));
        }
    } else if (d < s.z + 0.005) {
        mix_to(1.0, min(1.0, a * 3.0));
    } else {
        discard;
    }
    color = vec4(vec3(add), mul);
}
