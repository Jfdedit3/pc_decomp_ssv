/* Method from back-on-air (xenophobentx, MIT), src/deband.cpp.
 * Copyright (c) 2026 xenophobentx; see THIRD_PARTY_NOTICES.md. */
static char *boa_deband_source(const char *source, int linear)
{
    const char *mainp = strstr(source, "void main(");
    if (!mainp || !strstr(source, "ps_oC0")) return strdup(source);
    char *text = malloc(strlen(source) + 1024);
    if (!text) void_fatal("Cannot allocate picture variant");
    sprintf(text, "%.*svoid boa_deband_main(%s\nvoid main() {\n boa_deband_main();\n"
        " highp float n = (fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) - 0.5) / 255.0;\n"
        " ps_oC0.rgb += vec3(n) %s;\n}\n", (int)(mainp-source), source, mainp+10,
        linear ? "* max(2.2749 * pow(max(ps_oC0.rgb, vec3(0.0)), vec3(1.0/1.714)), vec3(1.0/12.92))" : "");
    return text;
}

/* back-on-air src/postfx.cpp (xenophobentx, MIT). FXAA 3.11 method: Timothy Lottes/NVIDIA.
 * Five-tap contrast adaptive sharpening: AMD CAS method, using unfiltered neighbours after FXAA. */
static char *boa_filter_source(const char *source, uint32_t key)
{
    static const char read[] = "ps_r1 = texture2D(ps_s10, ps_v0.xy);";
    const char *at = strstr(source, read), *mainp = strstr(source, "void main(");
    if (!at || !mainp) return strdup(source);
    /* c110 is the grade's normalized view rectangle, also used by its vignette. */
    static const char neighbors[] = "highp vec3 boa_b, boa_d, boa_f, boa_h;\n"
    "vec2 boa_uv(vec2 uv) { vec2 h = 0.5 / vec2(textureSize(ps_s10, 0)); return clamp(uv, ps_c110.xy + h, max(ps_c110.xy + h, ps_c110.xy + ps_c110.zw - h)); }\n";
    static const char fxaa[] =
    "float Luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }\n"
    "vec4 At(vec2 uv, vec2 o) { return textureLod(ps_s10, boa_uv(uv + o / vec2(textureSize(ps_s10, 0))), 0.0); }\n"
    "float LumaAt(vec2 uv) { return Luma(textureLod(ps_s10, boa_uv(uv), 0.0).rgb); }\n"
    "vec4 boa_fxaa(vec2 uv) {\n"
    "  vec2 texel = 1.0 / vec2(textureSize(ps_s10, 0));\n"
    "  vec4 centre = At(uv, vec2(0, 0));\n"
    "  float lumaM = Luma(centre.rgb);\n"
    "  boa_b = At(uv, vec2(0, -1)).rgb; float lumaN = Luma(boa_b);\n"
    "  boa_h = At(uv, vec2(0, 1)).rgb; float lumaS = Luma(boa_h);\n"
    "  boa_d = At(uv, vec2(-1, 0)).rgb; float lumaW = Luma(boa_d);\n"
    "  boa_f = At(uv, vec2(1, 0)).rgb; float lumaE = Luma(boa_f);\n"
    "  float rangeMax = max(max(lumaM, lumaN), max(max(lumaS, lumaW), lumaE));\n"
    "  float rangeMin = min(min(lumaM, lumaN), min(min(lumaS, lumaW), lumaE));\n"
    "  float range = rangeMax - rangeMin;\n"
    "  if (range < max(0.0625, rangeMax * 0.125)) return centre;\n"
    "\n"
    "  float lumaNW = Luma(At(uv, vec2(-1, -1)).rgb);\n"
    "  float lumaNE = Luma(At(uv, vec2(1, -1)).rgb);\n"
    "  float lumaSW = Luma(At(uv, vec2(-1, 1)).rgb);\n"
    "  float lumaSE = Luma(At(uv, vec2(1, 1)).rgb);\n"
    "  float edgeHorz = abs(-2.0 * lumaW + (lumaNW + lumaSW)) + abs(-2.0 * lumaM + (lumaN + lumaS)) * 2.0 +\n"
    "                   abs(-2.0 * lumaE + (lumaNE + lumaSE));\n"
    "  float edgeVert = abs(-2.0 * lumaS + (lumaSW + lumaSE)) + abs(-2.0 * lumaM + (lumaW + lumaE)) * 2.0 +\n"
    "                   abs(-2.0 * lumaN + (lumaNW + lumaNE));\n"
    "  bool horzSpan = edgeHorz >= edgeVert;\n"
    "\n"
    "  float luma1 = horzSpan ? lumaN : lumaW;\n"
    "  float luma2 = horzSpan ? lumaS : lumaE;\n"
    "  float gradient1 = luma1 - lumaM;\n"
    "  float gradient2 = luma2 - lumaM;\n"
    "  bool steeper1 = abs(gradient1) >= abs(gradient2);\n"
    "  float gradient = max(abs(gradient1), abs(gradient2));\n"
    "  float lengthSign = horzSpan ? texel.y : texel.x;\n"
    "  if (steeper1) lengthSign = -lengthSign;\n"
    "  float lumaLocalAverage = 0.5 * ((steeper1 ? luma1 : luma2) + lumaM);\n"
    "\n"
    "  float lumaAverage = ((lumaN + lumaS + lumaW + lumaE) * 2.0 + (lumaNW + lumaNE + lumaSW + lumaSE)) * (1.0 / 12.0);\n"
    "  float subpixC = clamp(abs(lumaAverage - lumaM) / range, 0.0, 1.0);\n"
    "  float subpixF = (-2.0 * subpixC + 3.0) * subpixC * subpixC;\n"
    "\n"
    "  vec2 pos = uv;\n"
    "  vec2 along = horzSpan ? vec2(texel.x, 0.0) : vec2(0.0, texel.y);\n"
    "  if (horzSpan) pos.y += lengthSign * 0.5; else pos.x += lengthSign * 0.5;\n"
    "  float gradientScaled = gradient * 0.25;\n"
    "  vec2 posN = pos - along;\n"
    "  vec2 posP = pos + along;\n"
    "  float endN = LumaAt(posN) - lumaLocalAverage;\n"
    "  float endP = LumaAt(posP) - lumaLocalAverage;\n"
    "  bool doneN = abs(endN) >= gradientScaled;\n"
    "  bool doneP = abs(endP) >= gradientScaled;\n"
    "  const float steps[7] = float[7](1.5, 2.0, 2.0, 2.0, 2.0, 4.0, 8.0);\n"
    "  for (int i = 0; i < 7; ++i) {\n"
    "    if (!doneN) { posN -= along * steps[i]; endN = LumaAt(posN) - lumaLocalAverage; doneN = abs(endN) >= gradientScaled; }\n"
    "    if (!doneP) { posP += along * steps[i]; endP = LumaAt(posP) - lumaLocalAverage; doneP = abs(endP) >= gradientScaled; }\n"
    "  }\n"
    "\n"
    "  float distN = horzSpan ? uv.x - posN.x : uv.y - posN.y;\n"
    "  float distP = horzSpan ? posP.x - uv.x : posP.y - uv.y;\n"
    "  bool nearerN = distN < distP;\n"
    "  float endNearer = nearerN ? endN : endP;\n"
    "  float span = distN + distP;\n"
    "  float distNearer = nearerN ? distN : distP;\n"
    "  bool goodSpan = (endNearer < 0.0) != (lumaM - lumaLocalAverage < 0.0);\n"
    "  float pixelOffset = goodSpan ? 0.5 - distNearer / span : 0.0;\n"
    "  pixelOffset = max(pixelOffset, subpixF * subpixF * 0.75);\n"
    "  vec2 o = uv;\n"
    "  if (horzSpan) o.y += pixelOffset * lengthSign; else o.x += pixelOffset * lengthSign;\n"
    "  return vec4(textureLod(ps_s10, boa_uv(o), 0.0).rgb, centre.a);\n"
    "}\n";
    static const char cas[] =
    "\n"
    "uniform highp float boa_strength;\n"
    "highp vec3 boa_cas(highp vec3 e) {\n"
    "  highp vec3 mn = min(e, min(min(boa_b, boa_d), min(boa_f, boa_h)));\n"
    "  highp vec3 mx = max(e, max(max(boa_b, boa_d), max(boa_f, boa_h)));\n"
    "  highp vec3 amp = sqrt(clamp(min(mn, 2.0 - mx) / max(mx, vec3(1e-4)), 0.0, 1.0));\n"
    "  highp vec3 w = amp * (-1.0 / mix(8.0, 5.0, boa_strength));\n"
    "  return clamp((e + (boa_b + boa_d + boa_f + boa_h) * w) / (1.0 + 4.0 * w), 0.0, 1.0);\n"
    "}\n";
    char *text = malloc(strlen(source) + sizeof fxaa + sizeof cas + 2048);
    if (!text) void_fatal("Cannot allocate grade variant");
    int aa = !!(key & 1u << 21), sharpen = !!(key & 1u << 23);
    sprintf(text, "%.*s%s%s%s%.*s", (int)(mainp-source), source, neighbors, aa ? fxaa : "", sharpen ? cas : "",
        (int)(at-mainp), mainp);
    if (aa) strcat(text, "ps_r1 = boa_fxaa(ps_v0.xy);\n");
    else strcat(text, "ps_r1 = texture2D(ps_s10, ps_v0.xy);\n"
        "boa_b = textureLod(ps_s10, boa_uv(ps_v0.xy + vec2(0,-1)/vec2(textureSize(ps_s10,0))),0.0).rgb;\n"
        "boa_h = textureLod(ps_s10, boa_uv(ps_v0.xy + vec2(0, 1)/vec2(textureSize(ps_s10,0))),0.0).rgb;\n"
        "boa_d = textureLod(ps_s10, boa_uv(ps_v0.xy + vec2(-1,0)/vec2(textureSize(ps_s10,0))),0.0).rgb;\n"
        "boa_f = textureLod(ps_s10, boa_uv(ps_v0.xy + vec2( 1,0)/vec2(textureSize(ps_s10,0))),0.0).rgb;\n");
    if (sharpen) strcat(text, "ps_r1.rgb = boa_cas(ps_r1.rgb);\n");
    strcat(text, at + sizeof read - 1);
    return text;
}
