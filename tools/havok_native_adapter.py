"""Pinned MOPP entry adapter. Default-off policy lives in the host try hook."""
import hashlib


def adapt(address,text):
    del address  # splitsecond/address-0 whole-TU hook
    marker="    RECOMP_ENTER(0x006EB020u);"
    tag="    /* HAVOK_NATIVE_ENTRY */"
    if marker not in text or tag in text:return text
    start=text.index("void sub_006EB020(void) {")
    end=text.index("\n}",start)+2
    body=text[start:end]+"\n"
    if hashlib.sha256(body.encode()).hexdigest() != "1185dc740a138d337e7f9af4e19582dbe7cea687ca2a0349f343b804dc30f888":
        raise ValueError("Havok native oracle changed; revalidate before regenerating")
    hook="""
    /* HAVOK_NATIVE_ENTRY */
    RECOMP_REGS_OUT();
    if(ss_havok_native_try()) { RECOMP_REGS_IN(); return; }
    RECOMP_REGS_IN();
"""
    text=text.replace(marker,marker+hook,1)
    include='#include "functions.h"\n'
    if include not in text:raise ValueError("Havok native: missing functions.h")
    return text.replace(include,include+'extern int ss_havok_native_try(void);\n',1)
