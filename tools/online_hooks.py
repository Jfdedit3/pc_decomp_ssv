"""Checked online entry, local-mode exit and offline credential serialization hooks."""
import re

UNITS = {'functions_0007.c': ('save',), 'functions_0027.c': ('entry', 'lan', 'local')}
SITES = {
    'save': (r'^[^\n]*RECOMP_CALL(?:_SN?\([^,]+,\s*|(?:_N)?\()sub_00A28A70\); /\* 0x0041A29E:[^\n]*',
             '    RECOMP_REGS_OUT(); ss_online_before_save(); RECOMP_REGS_IN();\n', 'ss_online_before_save', False),
    'entry': (r'^L_0047F15C:',
              '\n    RECOMP_REGS_OUT(); int _online_ok = ss_online_entry(); RECOMP_REGS_IN();\n    if (!_online_ok) goto L_0047F486;\n', 'ss_online_entry', True),
    'lan': (r'^L_0047F25D:', '\n    RECOMP_REGS_OUT(); ss_online_stop(); RECOMP_REGS_IN();\n', 'ss_online_stop', True),
    'local': (r'^\s*MEM8(?:\([a-z]+ \+ 0x139\)|_D\([a-z]+,\s*313\)) = [^\n]*0x0047EDB1:[^\n]*',
              '\n    if (LO8(eax)) { RECOMP_REGS_OUT(); ss_online_stop(); RECOMP_REGS_IN(); }\n', 'ss_online_stop', True),
}


def online_hooks(text, source=None):
    binary = isinstance(text, bytes)
    if binary:
        text = text.decode('utf-8')
    name = str(source).replace('\\', '/').rsplit('/', 1)[-1] if source else None
    if name is None:
        name = 'functions_0007.c' if 'void sub_0041A150(' in text else 'functions_0027.c' if 'void sub_0047F560(' in text else None
    expected = UNITS.get(name, ())
    for key, (pattern, _, _, _) in SITES.items():
        if key not in expected and (re.search(pattern, text, re.M) or f'/* online {key} */' in text):
            raise RuntimeError(f'online {key}: unexpected site in {name}')
    for key in expected:
        pattern, hook, function, append = SITES[key]
        matches = list(re.finditer(pattern, text, re.M))
        if len(matches) != 1:
            raise RuntimeError(f'online {key}: expected one site in {name}, found {len(matches)}')
        marker = f'/* online {key} */'
        count = text.count(marker)
        if count > 1:
            raise RuntimeError(f'online {key}: duplicate hook in {name}')
        if count and text.count(marker + '\n' + hook) != 1:
            raise RuntimeError(f'online {key}: incomplete hook in {name}')
        if not count:
            site = matches[0]
            at = site.end() if append else site.start()
            text = text[:at] + ('\n' if append else '') + marker + '\n' + hook + text[at:]
        declaration = f'extern {"int" if key == "entry" else "void"} {function}(void);'
        if declaration not in text:
            if text.count('#include "functions.h"') != 1:
                raise RuntimeError(f'online {key}: missing or duplicate functions.h in {name}')
            text = text.replace('#include "functions.h"', '#include "functions.h"\n' + declaration, 1)
    return text.encode('utf-8') if binary else text


def check_online_sources(sources):
    files = {p.name: p for p in sources}
    for name in UNITS:
        if name not in files:
            raise RuntimeError(f'online hooks: missing {name}')
        online_hooks(files[name].read_bytes(), name)
