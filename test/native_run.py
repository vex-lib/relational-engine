"""Strict migrated native IO/NIO owner suite, with assertions and ASan/UBSan.

The engine owns every storage/I/O object; only SpinLock and Crypto computation
come from Vexspoke. Vexspoke may own higher-level io policy (VexHome) above re,
but no native allocator/file implementation.
"""
from pathlib import Path
import argparse
import os
import subprocess
import tempfile

SUITE = Path(__file__).resolve().parent
WORKSPACE = SUITE.parents[1]
ENGINE = WORKSPACE / "re"
CPU = WORKSPACE / "vexspoke"
LIB = WORKSPACE.parent / "lib"

assert not (CPU / "nio/mem.c").exists()
assert not (CPU / "io/mem.c").exists()
assert not (CPU / "io/file.c").exists()
sources = [ENGINE / "nio/mem.c", ENGINE / "nio/pool.c", ENGINE / "nio/arena.c",
           ENGINE / "nio/transient.c",
           ENGINE / "atomic/spin_lock.c",
           *sorted((ENGINE / "io").rglob("*.c")),
           ENGINE / "io/dialog/re_file_dialog_cocoa.m",
           *sorted((ENGINE / "clipboard").glob("*.c")),
           ENGINE / "clipboard/clipboard_mac.m",
           *sorted((ENGINE / "exception").glob("*.c")),
           *sorted((ENGINE / "hash").glob("*.c")),
           *sorted((ENGINE / "primitive").glob("*.c")),
           *sorted((ENGINE / "struct").glob("*.c")),
           *sorted((ENGINE / "substrate").rglob("*.c")),
           *sorted((ENGINE / "thread").glob("*.c")),
           *sorted((ENGINE / "type").glob("*.c")),
           *sorted((LIB / "debug").glob("*.c")),
           *sorted((LIB / "lang").glob("*.c")),
           *sorted((LIB / "vector").glob("*.c")),
           *sorted((LIB / "matrix").glob("*.c")),
           *sorted((LIB / "quaternion").glob("*.c"))]
owners = [SUITE / "re_test.c", SUITE / "re_manual_test.c"]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--owner", choices=[p.stem for p in owners])
parser.add_argument("--suite", help="optional single suite filter passed to re_test")
parser.add_argument("--mode", choices=["strict", "release", "sanitized", "thread"])
args = parser.parse_args()
if args.owner:
    owners = [p for p in owners if p.stem == args.owner]
modes = [("strict", []), ("release", []), ("sanitized", ["-fsanitize=address,undefined"])]
if args.mode == "thread":
    modes = [("thread", ["-fsanitize=thread"])]
elif args.mode:
    modes = [mode for mode in modes if mode[0] == args.mode]
with tempfile.TemporaryDirectory(prefix="re-native-", dir=os.environ.get("TMPDIR")) as tmp:
    tmp = Path(tmp)
    for mode, sanitizer in modes:
        flags = ["-std=gnu23", "-Wall", "-Wextra", "-Werror", "-O2", "-UNDEBUG",
                 "-mcpu=apple-m1", "-mmacosx-version-min=14.0",
                 "-I" + str(WORKSPACE), "-I" + str(ENGINE), "-I" + str(CPU),
                 "-I" + str(LIB), "-I" + str(LIB / "lang"), *sanitizer]
        if mode != "release":
            flags.append("-DDEBUG_BORROW_CHECK")
        objects = []
        for index, source in enumerate(sources):
            obj = tmp / f"{mode}-{index}.o"
            arc = ["-fobjc-arc"] if source.suffix == ".m" else []
            src_flags = [f for f in flags if not (source.suffix == ".m" and f == "-I" + str(CPU))]
            subprocess.run(["clang", *src_flags, *arc, "-c", str(source), "-o", str(obj)],
                           check=True, timeout=60)
            objects.append(str(obj))
        for owner in owners:
            binary = tmp / f"{mode}-{owner.stem}"
            owner_objects = objects
            owner_flags = []
            run_args = [str(binary)]
            if owner.stem == "re_test":
                # Compile-time page-allocator substitution only in re_test's arena.o:
                # no production test hooks, and re_manual_test retains real pool.
                injected = tmp / f"{mode}-injected-arena.o"
                subprocess.run(["clang", *flags, "-DMemoryPool_allocPages=MemTest_allocPages",
                                "-c", str(sources[2]), "-o", str(injected)],
                               check=True, timeout=60)
                owner_objects = [objects[0], objects[1], str(injected), *objects[3:]]
                owner_flags = ["-DMEM_TEST_FAULTS=1"]
                if args.suite:
                    run_args.append(args.suite)
            subprocess.run(["clang", *flags, *owner_flags, str(owner), *owner_objects, "-framework", "AppKit", "-o", str(binary)],
                           check=True, timeout=60)
            result = subprocess.run(run_args, timeout=15)
            if result.returncode == 77:
                assert owner.name == "re_manual_test.c", owner
                print(f"SKIP: {mode} {owner.relative_to(SUITE)} (system clipboard)", flush=True)
                continue
            result.check_returncode()
            print(f"PASS: {mode} {owner.relative_to(SUITE)}", flush=True)
print("Completed selected native owners; see individual PASS/SKIP results; macOS only")
