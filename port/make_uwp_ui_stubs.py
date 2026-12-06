"""Generate des_uwp_ui_stubs.c: __imp_ stubs for the wrapper UI's desktop-only imports.

Reads llvm-objdump -p output of the packaged host and emits one stub per imported function,
for the DLLs the console's AppContainer does not provide. Names already stubbed by
des_uwp_desktop_stubs.c are skipped, so the two files never define the same pointer.

    python make_uwp_ui_stubs.py <objdump -p output> <des_uwp_desktop_stubs.c> <des_uwp_ui_stubs.c>
"""

import re
import sys
from pathlib import Path

BANNED = {
    "ADVAPI32.dll", "SETUPAPI.dll", "SHELL32.dll", "WINHTTP.dll", "dbghelp.dll",
    "wevtapi.dll", "IMM32.dll", "USER32.dll", "d3d11.dll",
}

dump = Path(sys.argv[1]).read_text(errors="replace").splitlines()
existing = set(re.findall(r"DES_UWP_STUB\((\w+)\)", Path(sys.argv[2]).read_text(errors="replace")))

current = None
found: dict[str, list[str]] = {}
for line in dump:
    m = re.match(r"\s+DLL Name: (\S+)", line)
    if m:
        current = m.group(1)
        found.setdefault(current, [])
        continue
    m = re.match(r"\s+\d+\s+(\w+)\s*$", line)
    if m and current in BANNED:
        name = m.group(1)
        if name not in existing and name not in found[current]:
            found[current].append(name)

out = [
    "/* des_uwp_ui_stubs.c: __imp_ stubs for the wrapper UI's desktop-only imports.",
    " *",
    " * des_uwp_desktop_stubs.c closes the host half's user32 and gdi32 entry points. Linking",
    " * the wrapper UI adds imports from DLLs the console does not provide: advapi32, imm32,",
    " * setupapi, shell32, user32, winhttp, d3d11, dbghelp and wevtapi. They are reached only",
    " * from desktop paths (crash reports, the first Python download, the IME, driver-reset",
    " * queries), so a stub returning 0 is enough.",
    " */",
    "",
    "/* Both forms: a dllimport call goes through __imp_<name>, and a call to a function whose",
    " * declaration is not dllimport binds <name> directly (dbghelp and shell32 are declared",
    " * that way). Either one resolves to the same stub. */",
    "#define DES_UWP_STUB(name)                                       \\",
    "    static long long des_uwp_stub_##name(void) { return 0; }     \\",
    "    void* __imp_##name = (void*)&des_uwp_stub_##name;            \\",
    "    long long name(void) { return 0; }",
    "",
]
total = 0
for dll in sorted(found):
    names = found[dll]
    if not names:
        continue
    out.append(f"/* {dll} */")
    for name in names:
        out.append(f"DES_UWP_STUB({name});")
        total += 1
    out.append("")

Path(sys.argv[3]).write_text("\n".join(out) + "\n", encoding="utf-8")
print(f"stubs: {total} functions from {len([d for d in found if found[d]])} DLLs")
for dll in sorted(found):
    if found[dll]:
        print(f"  {dll}: {len(found[dll])}")
