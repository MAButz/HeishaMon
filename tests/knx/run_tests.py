"""Build and run the host-side KNX tests and simulator.

The firmware's KNX module (HeishaMon/HeishaKnx*.cpp) and the unmodified
thelsing/knx stack are compiled for this computer and run on a simulated bus.
Only g++ and python3 are needed; no Arduino toolchain, no device, no network.

  python3 tests/knx/run_tests.py            build, run the tests and the scenarios
  python3 tests/knx/run_tests.py --build    build only (for tests/knx/build/knx_sim)

The stack sources are taken from, in this order: $KNX_LIB_DIR, the Arduino
library folder, tests/knx/build/knx (cloned on first use).
"""

from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import json
import os
import re
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
HERE = Path(__file__).resolve().parent
SKETCH = ROOT / "HeishaMon"
OUT = HERE / "build"
EXE = ".exe" if os.name == "nt" else ""

KNX_REPOSITORY = "https://github.com/thelsing/knx.git"
KNX_COMMIT = "980c047ad7fc5e27bf2fae95e48acde5d5e0b4fd"  # the version the tests were written against

# The same switches the firmware is built with (scripts/build_*_knx.sh).
KNX_FLAGS = ["-DUSE_KNX", "-DMASK_VERSION=0x57B0", "-DKNX_NO_AUTOMATIC_GLOBAL_INSTANCE",
             "-DKNX_NO_PRINT", "-DSMALL_GROUPOBJECT"]
# Group address limits of the two boards (HeishaKnx.h).
BOARDS = {"esp32": [], "esp8266": ["-DHEISHA_KNX_MAX_TX=32", "-DHEISHA_KNX_MAX_RX=16"]}
SUITES = ["text", "device", "encode", "decode", "limits", "empty"]


def find_knx_library():
    candidates = []
    if os.environ.get("KNX_LIB_DIR"):
        candidates.append(Path(os.environ["KNX_LIB_DIR"]))
    candidates.append(OUT / "knx")
    arduino_cli = shutil.which("arduino-cli")
    if arduino_cli:
        user = subprocess.run([arduino_cli, "config", "get", "directories.user"],
                              capture_output=True, text=True).stdout.strip()
        if user:
            candidates.append(Path(user) / "libraries" / "knx")
    candidates += [Path.home() / "Arduino" / "libraries" / "knx",
                   Path.home() / "Documents" / "Arduino" / "libraries" / "knx"]
    for candidate in candidates:
        if (candidate / "src" / "knx" / "bau57B0.cpp").is_file():
            return candidate
    git = shutil.which("git")
    if not git:
        raise SystemExit("thelsing/knx not found: set KNX_LIB_DIR or install git")
    target = OUT / "knx"
    print(f"cloning {KNX_REPOSITORY} into {target}")
    subprocess.run([git, "clone", "--quiet", KNX_REPOSITORY, str(target)], check=True)
    subprocess.run([git, "-C", str(target), "checkout", "--quiet", KNX_COMMIT], check=True)
    return target


def up_to_date(obj, source):
    """True if the object file is newer than its source and every header it was built from
    (the compiler lists them in the .d file next to the object)."""
    dependencies = obj.with_suffix(".d")
    if not obj.is_file() or not dependencies.is_file():
        return False
    text = dependencies.read_text(encoding="utf-8", errors="replace").replace("\\\n", " ")
    files = [f.replace("\\ ", " ") for f in re.split(r"(?<!\\)\s+", text.partition(": ")[2]) if f]
    built = obj.stat().st_mtime
    return all(os.path.isfile(f) and os.path.getmtime(f) < built for f in files + [str(source)])


def compile_objects(compiler, sources, flags, directory):
    """Compile every source to an object file, skipping the ones that are up to date."""
    directory.mkdir(parents=True, exist_ok=True)
    stamp = directory / "flags.txt"
    command_line = " ".join(flags)
    fresh = stamp.is_file() and stamp.read_text(encoding="utf-8") == command_line
    jobs = []
    objects = []
    for source in sources:
        obj = directory / (source.stem + ".o")
        objects.append(obj)
        if not (fresh and up_to_date(obj, source)):
            jobs.append([compiler, "-std=c++17", "-MMD", "-c", str(source), "-o", str(obj)] + flags)
    with ThreadPoolExecutor(max_workers=os.cpu_count() or 2) as pool:
        for result in pool.map(lambda job: subprocess.run(job, capture_output=True, text=True), jobs):
            if result.returncode != 0:
                raise SystemExit(result.stderr or result.stdout)
    stamp.write_text(command_line, encoding="utf-8")
    return objects


def generate_stubs():
    """decode.h/commands.h reference the heat pump decode and command functions from their
    tables. KNX only needs the names in those tables, so the functions become empty stubs."""
    text = (SKETCH / "decode.h").read_text(encoding="utf-8") + (SKETCH / "commands.h").read_text(encoding="utf-8")
    lines = ['#include <Arduino.h>', '#include <stdlib.h>', '#include <string.h>', '#include "commands.h"', '#include "decode.h"',
             '#include "HeishaKnxTopicAccess.h"', '#include "HeishaKnxCommandAccess.h"']
    for result, signature in re.findall(r"^(String|unsigned int) ([^;\n]+);", text, re.M):
        lines.append(f"{result} {signature} {{ return " + ('"0"' if result == "String" else "0") + "; }")
    stubs = OUT / "heatpump_stubs.cpp"
    content = "\n".join(lines) + "\n"
    if not stubs.is_file() or stubs.read_text(encoding="utf-8") != content:
        stubs.write_text(content, encoding="utf-8")
    return stubs


def build():
    compiler = shutil.which("g++")
    if not compiler:
        raise SystemExit("g++ is required")
    OUT.mkdir(parents=True, exist_ok=True)
    library = find_knx_library()
    print(f"thelsing/knx: {library}")

    warnings = ["-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-unknown-pragmas"]
    stack_flags = KNX_FLAGS + ["-O1", "-w", "-I" + str(library / "src"), "-include", str(HERE / "sim" / "host_compat.h")]
    stack = compile_objects(compiler, sorted((library / "src" / "knx").glob("*.cpp")), stack_flags, OUT / "stack")
    udp = compile_objects(compiler, [HERE / "sim" / "SimUdp.cpp"], ["-O1"] + warnings, OUT / "udp")
    stubs = generate_stubs()

    executables = {}
    for board, limits in BOARDS.items():
        # the part of the firmware that talks to the stack, and the simulation around it
        knx_flags = KNX_FLAGS + limits + warnings + ["-O1", "-g", "-I" + str(library / "src"), "-I" + str(SKETCH),
                                                    "-I" + str(HERE / "sim"), "-include", str(HERE / "sim" / "host_compat.h")]
        knx = compile_objects(compiler, [SKETCH / "HeishaKnx.cpp", HERE / "sim" / "SimPlatform.cpp",
                                         HERE / "test_knx.cpp", HERE / "knx_sim.cpp"], knx_flags, OUT / board / "knx")
        # the part that reads the real decode.h/commands.h tables, on the Arduino shims of the Modbus tests
        names_flags = ["-DUSE_KNX"] + limits + ["-O1", "-w", "-I" + str(ROOT / "tests" / "modbus" / "stubs"), "-I" + str(SKETCH)]
        names = compile_objects(compiler, [SKETCH / "HeishaKnxNames.cpp", stubs], names_flags, OUT / board / "names")
        shared = [str(o) for o in knx if o.stem in ("HeishaKnx", "SimPlatform")] + [str(o) for o in names + stack + udp]
        libraries = ["-lws2_32"] if os.name == "nt" else []
        for program in ("test_knx", "knx_sim"):
            executable = OUT / board / (program + EXE)
            main = [str(o) for o in knx if o.stem == program]
            subprocess.run([compiler, "-o", str(executable)] + main + shared + libraries, check=True)
            executables[(board, program)] = executable
    return executables


def check_names_json(test_knx):
    """The list of selectable values and commands, as the KNX web page gets it from /knxdata."""
    result = subprocess.run([str(test_knx), "json"], capture_output=True, text=True)
    try:
        assert result.returncode == 0, result.stderr
        document = json.loads(result.stdout)
        values, commands = document["values"], document["commands"]
        decode = (SKETCH / "decode.h").read_text(encoding="utf-8")
        commands_h = (SKETCH / "commands.h").read_text(encoding="utf-8")
        expected_values = sum(int(n) for n in re.findall(r"#define NUMBER_OF_(?:TOPICS|TOPICS_EXTRA|OPT_TOPICS) (\d+)", decode))
        expected_commands = len(re.findall(r'^\s*\{ "Set\w+",', commands_h, re.M))
        rule_triggers = int(re.search(r"#define HEISHA_KNX_RULE_COUNT (\d+)", (SKETCH / "HeishaKnx.h").read_text(encoding="utf-8")).group(1))
        assert len(values) == expected_values, f"{len(values)} values, decode.h has {expected_values}"
        assert len(commands) == expected_commands - 1 + rule_triggers, f"{len(commands)} commands, commands.h has {expected_commands}"  # SetCurves
        assert ["DHWOneShot", "1.001"] in commands
        for name, dpt in values + commands:
            assert re.fullmatch(r"[A-Za-z0-9_]+", name) and re.fullmatch(r"\d+\.\d{3}", dpt), (name, dpt)
        assert "SetCurves" not in [name for name, _ in commands]
        assert ["SetForceDHW", "1.001"] in commands and ["Main_Outlet_Temp", "9.001"] in values
    except (AssertionError, KeyError, ValueError, AttributeError) as error:
        print(f"FAIL: json ({error})")
        return False
    print(f"PASS: json ({len(values)} values, {len(commands)} commands)")
    return True


def check_builtin_rules():
    """The ruleset built into the firmware is the documented and tested example ruleset."""
    example = (ROOT / "Examples/Rules/KNX-DHW-One-Shot/rules.txt").read_text(encoding="utf-8").replace("\r\n", "\n")
    header = (SKETCH / "HeishaKnxRules.h").read_text(encoding="utf-8").replace("\r\n", "\n")
    builtin = re.search(r'knxDhwOneShotRules\[\] PROGMEM = R"====\(\n(.*?)\)===="', header, re.S).group(1)
    marker = re.search(r'knxDhwOneShotMarker\[\] PROGMEM = "([^"]+)"', header).group(1)
    same = builtin == example and any(line.startswith(marker) for line in example.split("\n"))
    print("PASS: built-in rules match Examples/Rules/KNX-DHW-One-Shot" if same else
          "FAIL: HeishaMon/HeishaKnxRules.h differs from Examples/Rules/KNX-DHW-One-Shot/rules.txt")
    return same


def run(executables):
    failed = not check_builtin_rules()
    for board in BOARDS:
        print(f"\n=== {board} limits ===")
        for suite in SUITES:
            failed |= subprocess.run([str(executables[(board, "test_knx")]), suite]).returncode != 0
        failed |= not check_names_json(executables[(board, "test_knx")])
    print("\n=== scenarios ===")
    for scenario in sorted((HERE / "scenarios").glob("*.txt")):
        result = subprocess.run([str(executables[("esp32", "knx_sim")]), "--quiet", str(scenario)])
        print(("PASS: " if result.returncode == 0 else "FAIL: ") + scenario.name)
        failed |= result.returncode != 0
    if failed:
        raise SystemExit("KNX tests failed")
    print("\nAll KNX tests passed")


if __name__ == "__main__":
    built = build()
    if "--build" not in sys.argv[1:]:
        run(built)
    else:
        print("simulator: " + str(built[("esp32", "knx_sim")]))
