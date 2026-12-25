#version 450
#extension GL_ARB_sparse_texture2 : enable
layout(set = 0, binding = 0) uniform sampler2D s_clamp_max;
layout(set = 0, binding = 1) uniform sampler2D s_nearmip_max;
layout(set = 0, binding = 2) uniform sampler2D s_nearmip_min;
layout(set = 0, binding = 3) uniform sampler2D s_lin_max;
layout(set = 0, binding = 4) uniform sampler2D s_lin_avg;
layout(location = 0) out float o;
void main()
{
    /* The same reads as minmax-test.comp, one per pixel of a row */
    int i = int(gl_FragCoord.x);
    vec4 t;
    if (i == 0)
        o = textureLod(s_clamp_max, vec2(0.5), 1.0).r;
    else if (i == 1)
        o = textureLod(s_nearmip_max, vec2(0.3), 0.5).r;
    else if (i == 2)
        o = textureLod(s_nearmip_min, vec2(0.3), 0.5).r;
    else if (i == 3) {
        sparseTextureLodARB(s_lin_max, vec2(0.5), 0.0, t);
        o = t.r;
    } else if (i == 4) {
        int code = sparseTextureLodARB(s_lin_max, vec2(0.5), 0.0, t);
        o = sparseTexelsResidentARB(code) ? 1.0 : 0.0;
    } else if (i == 5)
        o = textureLod(s_lin_max, vec2(0.5), 0.0).r;
    else if (i == 6)
        o = textureLod(s_lin_max, vec2(0.5), 0.5).r;
    else
        o = textureLod(s_lin_avg, vec2(0.5), 0.0).r;
}
