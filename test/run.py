#!/usr/bin/env python3
"""Run the PC tests: the module's own source files against simulated hardware. Needs a C compiler for the PC: gcc, clang, or $CC."""
from pathlib import Path
import os, shutil, subprocess, sys, tempfile

ROOT = Path(__file__).resolve().parents[1]
MONO = ROOT / "third_party/monocypher/src"


def main():
    compiler = os.environ.get("CC") or shutil.which("gcc") or shutil.which("clang") or shutil.which("cc")
    if not compiler:
        sys.exit("no C compiler found: install gcc or clang, or set CC")
    failed = []
    with tempfile.TemporaryDirectory() as temp:
        temp = Path(temp)
        log = (ROOT / "src/log.inc").read_text(encoding="utf-8")
        start = log.index("static unsigned now_ms(void)")
        (temp / "now_ms.h").write_text(
            "static int hz = 500;\nstatic unsigned tick;\nstatic unsigned tickGet(void) { return tick; }\n"
            + log[start:log.index("\n}\n", start) + 3])
        for name in ("clock", "touch", "airplay", "mic", "player", "session"):
            print("--", name, flush=True)
            program = temp / (name + ".exe")
            crypto = [str(MONO / "monocypher.c"), str(MONO / "optional/monocypher-ed25519.c")] if name in ("airplay", "mic") else []
            command = [compiler, "-O2", "-w", "-I", str(temp), "-I", str(MONO), "-I", str(MONO / "optional"),
                       str(ROOT / "test" / (name + "_test.c")), *crypto, "-o", str(program)]
            if sys.platform != "win32":
                command.append("-lm")
            if subprocess.run(command).returncode or subprocess.run([str(program)]).returncode:
                failed.append(name)
    print("FAILED: " + ", ".join(failed) if failed else "ALL PASS")
    return bool(failed)


if __name__ == "__main__":
    sys.exit(main())
