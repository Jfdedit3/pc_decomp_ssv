"""Embed the pinned, unmodified AMD FSR headers for the GLES shader compiler."""
import hashlib
import json
import subprocess
from pathlib import Path

from third_party import submodule

ROOT = Path(__file__).resolve().parents[1]

FILES = {
    "ffx_a.h": "f60e2722fcd13989523b9164d776ab382b3692791767f3bf8bb19967f763f3fb",
    "ffx_fsr1.h": "93c3922362ea7fc99cbcc698ca30c98de4f8c246d1fbb0b09e015ddef38ce3a5",
}


def generate_fsr1(folder):
    source = submodule("fidelityfx-fsr")
    parts = ["/* Generated from third_party/fidelityfx-fsr; AMD MIT license is retained in both headers. */\n"]
    for file, name in (("ffx_a.h", "fsr1_types_source"), ("ffx_fsr1.h", "fsr1_filter_source")):
        data = subprocess.run(["git", "-C", str(source), "show", "HEAD:ffx-fsr/" + file],
                              check=True, capture_output=True).stdout
        if hashlib.sha256(data).hexdigest() != FILES[file]:
            raise ValueError("Pinned FSR1 source changed: " + file)
        shader = data.decode("utf-8")
        if file == "ffx_fsr1.h":
            # GLES requires unsigned literals for assignments to uvec components.
            for original, fixed in (("con3[2]=con3[3]=0;", "con3[2]=con3[3]=0u;"),
                                    ("con[2]=0;", "con[2]=0u;"), ("con[3]=0;", "con[3]=0u;")):
                if shader.count(original) != 1:
                    raise ValueError("FSR1 GLES literal seam changed: " + original)
                shader = shader.replace(original, fixed)
        parts.append("static const char " + name + "[] =\n")
        parts.extend(json.dumps(line, ensure_ascii=True) + "\n" for line in shader.splitlines(True))
        parts.append(";\n")
    result = "".join(parts)
    target = Path(folder) / "fsr1_programs.inc"
    if not target.exists() or target.read_text(encoding="utf-8") != result:
        target.write_text(result, encoding="utf-8")
    return target
