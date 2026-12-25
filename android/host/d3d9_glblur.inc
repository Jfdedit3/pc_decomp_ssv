/* Option gles-blur: the motion blur of quality 2 and 3 (pixel shader 51940210) finds the matrix of a pixel's object by its
 * number instead of by 96 comparisons. Included by the unit that includes d3d9_srgb.inc.
 *
 * The alpha of the picture is the number of the object, 0 to 31. Shader model 3 can not index constants in a pixel shader, so the
 * game's shader compares the number with every one of the 32 and takes c96 + 4n, c97 + 4n and c99 + 4n, for every pixel of the
 * screen. The translated text keeps the used constants without gaps: rows 2 + 3n, 3 + 3n and 4 + 3n of ps_uniforms_vec4. Other
 * numbers find nothing and get zeros, as before. The replaced lines are known by their hash; any other text stays as it is. */
static char *blur_source(const char *source)
{
    static const char begin[] = "\tps_r1.w = ps_r1.w + -ps_r2.x;\n", end[] = "\tps_r3.y = dot(ps_r2, ps_r0);\n";
    static const char own[] =
        "\tps_r3.zw = ps_c0.zw;\n"
        "\t{\n"
        "\t\thighp int port_n = ps_r1.w < 31.5 ? 3 * int(ps_r1.w + 0.5) : -1;\n"
        "\t\tps_r1.w = port_n < 0 ? 0.0 : dot(ps_uniforms_vec4[port_n + 4], ps_r0);\n"
        "\t\tps_r1.w = ((ps_r1.w == 0.0) ? FLT_MAX : 1.0 / ps_r1.w);\n"
        "\t\tps_r3.x = port_n < 0 ? 0.0 : dot(ps_uniforms_vec4[port_n + 2], ps_r0);\n"
        "\t\tps_r3.y = port_n < 0 ? 0.0 : dot(ps_uniforms_vec4[port_n + 3], ps_r0);\n"
        "\t}\n";
    const char *from = strstr(source, begin), *to = from ? strstr(from, end) : NULL;
    if (!to) return strdup(source);
    from += sizeof begin - 1;
    to += sizeof end - 1;
    uint32_t hash = 2166136261u;
    for (const char *p = from; p < to; ++p) hash = (hash ^ (uint8_t)*p) * 16777619u;
    if (hash != 0x98F0928Eu) return strdup(source);
    char *text = malloc(strlen(source) + sizeof own);
    if (!text) void_fatal("Cannot allocate GLES blur variant");
    sprintf(text, "%.*s%s%s", (int)(from - source), source, own, to);
    return text;
}
