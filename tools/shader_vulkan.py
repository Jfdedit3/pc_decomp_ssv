"""Crashday native Vulkan shader layout, ported for Split/Second SM3."""
import re, struct, subprocess
from pathlib import Path
GLSLC = Path.home()/"AppData/Local/Android/Sdk/ndk/30.0.16248370/shader-tools/windows-x86_64/glslc.exe"
VARYING_LOC = {}
PREC_WORD = re.compile(r"\b(?:lowp|mediump|highp)\s+")


def check_stock_uniforms(glsl, pixel, unis):
    """Keep the generated std140 layout in sync with pack_library_ubo."""
    stage = "ps" if pixel else "vs"
    registers = sum(count or 1 for typ, _reg, count, const, _name in unis if typ == 0 and not const)
    expected = [f"uniform vec4 {stage}_uniforms_vec4[{registers}];"] if registers else []
    if pixel:
        if "uniform vec2 vposFlip;" in glsl:
            expected += ["uniform vec2 vposFlip;"]
        expected += ["uniform int vpAlphaFunc;", "uniform float vpAlphaRef;"]
    else:
        expected += ["uniform float vpFlip;", "uniform vec2 vpHalfPixel;", "uniform vec2 portRoll;"]
    actual = [line.strip() for line in glsl.splitlines()
              if line.strip().startswith("uniform ") and not line.strip().startswith("uniform sampler")]
    if actual != expected or registers + (2 if pixel else 3) > 259:
        raise ValueError(f"Unexpected {stage} uniform layout: {actual}")


def mediump_highp_temporaries(glsl):
    """Whole-register, whole-shader dependency closure for precision sinks.

    Track assignments backwards (including swizzled writes and register reuse)
    from texture calls, depth writes and comparisons, including alpha testing.
    This deliberately overestimates dependencies.
    """
    temp = r"\b(?:ps_)?r\d+\b"
    keep = set()
    # Alpha testing compares ps_oC0 inside a helper, without naming its
    # temporary inputs at the call site. Track that output as a sink too.
    alpha_test = bool(re.search(r"\bvoid_alpha_test\s*\(", glsl))
    for call in re.finditer(r"\b(?:texture\w*|texelFetch\w*)\s*\(", glsl):
        start, depth, end = call.end(), 1, call.end()
        while end < len(glsl) and depth:
            depth += (glsl[end] == "(") - (glsl[end] == ")")
            end += 1
        # All arguments includes coordinates, projection, derivatives and LOD.
        keep.update(re.findall(temp, glsl[start:end]))
    assignments = []
    for statement in glsl.split(";"):
        if alpha_test and re.search(r"\bps_oC0(?:\.[xyzwrgba]+)?\s*[+*/-]?=(?!=)", statement):
            keep.update(re.findall(temp, statement))
        if "gl_FragDepth" in statement or re.search(r"[<>]|==|!=|\b(?:greaterThan|lessThan|equal|notEqual)\w*\s*\(", statement):
            keep.update(re.findall(temp, statement))
        for m in re.finditer(r"\b((?:ps_)?r\d+)(?:\.[xyzwrgba]+)?\s*[+*/-]?=(?!=)(.*)", statement, re.S):
            assignments.append((m[1], set(re.findall(temp, m[2]))))
    while True:
        before = len(keep)
        for dest, sources in assignments:
            if dest in keep:
                keep.update(sources)
        if len(keep) == before:
            return keep


def vulkanize(glsl: str, pixel: int, attr_names, ps_mediump=False):
    """GLSL ES (loose uniforms, GL clip space) -> Vulkan GLSL 450.

    Non-sampler uniforms become one std140 vec4 each inside set=stage binding 0
    (a vec4 array keeps its name and its element count). Scalars and short
    vectors are the .x/.xy/.xyz of that slot. Samplers are set=stage binding 1+.
    Vertex attributes get the same locations glBindAttribLocation uses.
    The GL depth remap is dropped: Vulkan NDC z is already 0..1.
    Fragment defaults allow relaxed arithmetic, but varyings, uniform slots and
    all register temporaries retain high precision to protect texture coordinates.
    """
    protected = mediump_highp_temporaries(glsl) if pixel and ps_mediump else set()
    block = []
    macros = []
    samplers = []
    body = []
    stage_set = 1 if pixel else 0
    for line in glsl.splitlines():
        stripped = line.strip()
        if stripped.startswith("precision "):
            continue
        if stripped.startswith("#version"):
            body.append("#version 450")
            continue
        if not pixel and "gl_Position.z = gl_Position.z * 2.0 - gl_Position.w;" in line:
            continue
        line = PREC_WORD.sub("", line)
        stripped = line.strip()
        # Vulkan fragment coordinates already have the D3D upper-left origin.
        if pixel and stripped == "uniform vec2 vposFlip;":
            body.append("#define vposFlip vec2(1.0, 0.0)")
            continue
        samp = re.match(r"uniform\s+(sampler\w+)\s+(\w+)\s*;", stripped)
        if samp:
            samplers.append((samp.group(1), samp.group(2)))
            continue
        uni = re.match(r"uniform\s+(\w+)\s+(\w+)\s*(?:\[\s*(\d+)\s*\])?\s*;", stripped)
        if uni:
            typ, name, count = uni.group(1), uni.group(2), uni.group(3)
            if typ == "vec4" and count:
                block.append(f"    vec4 {name}[{count}];")
            elif typ == "vec4":
                block.append(f"    vec4 {name};")
            elif typ == "vec3":
                block.append(f"    vec4 cdr_{name};")
                macros.append(f"#define {name} cdr_{name}.xyz")
            elif typ == "vec2":
                block.append(f"    vec4 cdr_{name};")
                macros.append(f"#define {name} cdr_{name}.xy")
            elif typ == "float":
                block.append(f"    vec4 cdr_{name};")
                macros.append(f"#define {name} cdr_{name}.x")
            elif typ == "int":
                block.append(f"    vec4 cdr_{name};")
                if pixel and name == "vpAlphaFunc":
                    macros.append("layout(constant_id = 0) const int vpAlphaFunc = 8;")
                else:
                    macros.append(f"#define {name} int(cdr_{name}.x + 0.5)")
            else:
                raise RuntimeError(f"unhandled uniform {typ} {name}")
            continue
        vary = re.match(r"(?:centroid\s+)?(in|out)\s+vec4\s+(io_\d+_\d+)\s*;", stripped)
        if vary:
            kind, name = vary.group(1), vary.group(2)
            if name not in VARYING_LOC:
                VARYING_LOC[name] = len(VARYING_LOC)
            precision = "highp " if pixel and kind == "in" else ""
            qualifier = "centroid " if stripped.startswith("centroid ") else ""
            body.append(f"layout(location={VARYING_LOC[name]}) {qualifier}{kind} {precision}vec4 {name};")
            continue
        if pixel:
            # Register reuse and swizzled writes make tracking only UV copies
            # fragile. Keep every MojoShader temporary register highp instead.
            line = re.sub(r"\bvec4\s+((?:ps_)?r\d+)\b", r"highp vec4 \1", line)
            if ps_mediump:
                line = re.sub(r"highp vec4 ((?:ps_)?r\d+)\b",
                              lambda m: ("highp" if m[1] in protected else "mediump") + " vec4 " + m[1], line)
                line = re.sub(r"\bvec4\s+(ps_t\d+)\b", r"highp vec4 \1", line)
            if stripped == "void_alpha_test();":
                body.append("    if (vpAlphaFunc != 8) void_alpha_test();")
                continue
            outc = re.match(r"out\s+vec4\s+(ps_oC\d+)\s*;", stripped)
            if outc:
                idx = int(re.search(r"(\d+)$", outc.group(1)).group(1))
                body.append(f"layout(location={idx}) out vec4 {outc.group(1)};")
                continue
        else:
            inn = re.match(r"in\s+vec4\s+(\w+)\s*;", stripped)
            if inn and inn.group(1) in attr_names:
                body.append(f"layout(location={attr_names[inn.group(1)]}) in vec4 {inn.group(1)};")
                continue
        body.append(line)
    insert = []
    if pixel:
        insert += ["precision mediump float;", "precision mediump int;",
                   "precision mediump sampler2D;"]
        insert += [f"precision mediump {typ};" for typ in
                   sorted({typ for typ, _name in samplers} - {"sampler2D"})]
        block = [line.replace("vec4 ", "highp vec4 ", 1) for line in block]
    if block:
        insert.append(f"layout(std140, set={stage_set}, binding=0) uniform CdrBlock {{")
        insert.extend(block)
        insert.append("};")
        insert.extend(macros)
    for i, (typ, name) in enumerate(samplers):
        precision = "highp " if pixel and ps_mediump else ""
        insert.append(f"layout(set={stage_set}, binding={i + 1}) uniform {precision}{typ} {name};")
    if body and body[0].startswith("#version"):
        body = [body[0]] + insert + body[1:]
    else:
        body = ["#version 450"] + insert + body
    return "\n".join(body) + "\n"


def spirv(glsl: str, pixel: int, work: Path, tag: str, attr_names, ps_mediump=False):
    src = work / f"{tag}.vk.glsl"
    dst = work / f"{tag}.spv"
    src.write_text(vulkanize(glsl, pixel, attr_names, ps_mediump), encoding="utf-8", newline="\n")
    stage = "frag" if pixel else "vert"
    proc = subprocess.run(
        [str(GLSLC), "--target-env=vulkan1.0", "-O", f"-fshader-stage={stage}", str(src), "-o", str(dst)],
        capture_output=True)
    if proc.returncode != 0:
        err = proc.stderr.decode("latin1", "replace")
        raise RuntimeError(f"{tag}\n{err}")
    words = struct.unpack("<" + "I" * (dst.stat().st_size // 4), dst.read_bytes())
    return words

