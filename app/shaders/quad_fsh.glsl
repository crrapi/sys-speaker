#version 460
layout (location = 0) in vec2 vLocal;
layout (location = 1) flat in vec4 vShape;
layout (location = 2) in vec4 vColor;
layout (location = 3) flat in float vMode;

layout (location = 0) out vec4 outColor;

layout (binding = 0) uniform sampler2D tex;

void main()
{
    if (vMode < 0.5) {
        // Rounded box distance; a stroke keeps a band of width vShape.w inside the edge.
        vec2 q = abs(vLocal) - vShape.xy + vShape.z;
        float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - vShape.z;
        if (vShape.w > 0.0) d = abs(d + vShape.w * 0.5) - vShape.w * 0.5;
        float aa = max(fwidth(d), 0.0001);
        float cov = clamp(0.5 - d / aa, 0.0, 1.0);
        outColor = vec4(vColor.rgb, vColor.a * cov);
    } else if (vMode < 1.5) {
        outColor = vec4(vColor.rgb, vColor.a * texture(tex, vLocal).r);
    } else if (vMode < 2.5) {
        outColor = texture(tex, vLocal) * vColor;
    } else {
        // Texture masked by a rounded box; vShape.xy is the half size in logical pixels.
        vec2 p = (vLocal - 0.5) * 2.0 * vShape.xy;
        vec2 q = abs(p) - vShape.xy + vShape.z;
        float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - vShape.z;
        float aa = max(fwidth(d), 0.0001);
        float cov = clamp(0.5 - d / aa, 0.0, 1.0);
        outColor = texture(tex, vLocal) * vColor;
        outColor.a *= cov;
    }
}
