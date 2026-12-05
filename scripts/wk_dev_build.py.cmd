1>2# : ^
''' vim: set ft=python:
@echo off & setlocal & cd %~dp0.. & set "VSCMD_VER=" & set "INCLUDE=" & set "EXTERNAL_INCLUDE=" & set "LIB=" & set "LIBPATH=" & call "%~dp0..\vsenv.bat" || exit /b 1 & bin\\uv.exe run python "%~dpf0" %* & exit /b ::'''

# Incremental Release build of external/webkit, for working on WebKit
# itself (media player, patches) without a full vcpkg rebuild each time.
#
# external/webkit is the checkout that scripts/fetch_webkit_src.py.cmd made,
# with ports/webkit-win/patches applied; edit it in place while developing,
# then turn the edits into a patch in ports/webkit-win/patches. The build
# lives in external/webkit-build (configured the way the vcpkg port does,
# Release only). The first build takes as long as the vcpkg one; later ones
# rebuild only what changed.
#
# After building, the WebKit binaries are copied over the ones from vcpkg in
# vcpkg_installed (so Orion builds keep using them) and into Orion's Release
# output (engines\webkit), ready to run. A vcpkg rebuild of webkit-win puts
# the vcpkg binaries back.
#
#   scripts\wk_dev_build.py.cmd             configure if needed, build, install
#   scripts\wk_dev_build.py.cmd --no-install
#   scripts\wk_dev_build.py.cmd --check     compile only the Orion media
#                                           player files, to see errors fast
#
# The build keeps going past compile errors, so one run shows all of them,
# and its output is also written to external/webkit-build/wk_build.log.

import os
import shutil
import subprocess
import sys
from pathlib import Path

src = Path("external/webkit")
build = Path("external/webkit-build")
options = Path("ports/webkit-win/webkit-options.cmake")
prefix = Path("vcpkg_installed/x64-windows")
tools = Path("external/vcpkg/downloads/tools")
orion_out = Path("Orion/bin/x64/Release/net10.0-windows10.0.26100.0/win-x64/engines/webkit")

# WebKit's own binaries (everything else in build/bin comes from vcpkg ports).
BINARIES = [
    "JavaScriptCore.dll", "WebKit2.dll", "libEGL.dll", "libGLESv2.dll",
    "WebKitWebProcess.exe", "WebKitNetworkProcess.exe", "WebKitGPUProcess.exe",
]

if not (src / "Source" / "WebKit" / "CMakeLists.txt").exists():
    print("external/webkit not found. Run scripts\\fetch_webkit_src.py.cmd first.", file=sys.stderr)
    sys.exit(1)
if not (prefix / "include").exists():
    print("vcpkg_installed not found. Run vcpkg.cmd install first.", file=sys.stderr)
    sys.exit(1)

# The pinned clang-cl from vcpkg-tools.json (clang 21+ miscompiles WebKit:
# https://github.com/llvm/llvm-project/issues/191588).
vcpkg = Path("external/vcpkg/vcpkg.exe")
r = subprocess.run([str(vcpkg), "fetch", "clang-cl", f"--z-tool-data-file={Path('vcpkg-tools.json').resolve()}"],
                   capture_output=True, text=True)
if r.returncode != 0:
    print("Failed to fetch the pinned clang-cl via vcpkg.", file=sys.stderr)
    sys.exit(1)
clang_cl = Path(r.stdout.strip().splitlines()[-1]).resolve()

# Perl, Python, Ruby and gperf, as vcpkg acquired them for the port.
tool_dirs = []
for pattern in ["perl/*/perl/bin", "python/*", "ruby/*/bin", "gperf/bin", "gperf/*/bin"]:
    matches = sorted(tools.glob(pattern))
    if matches:
        tool_dirs.append(str(matches[0].resolve()))
env = os.environ.copy()
env["PATH"] = os.pathsep.join([str(clang_cl.parent)] + tool_dirs + [env.get("PATH", "")])

def find_tool(name):
    for d in tool_dirs:
        for candidate in (Path(d) / f"{name}.exe", Path(d) / name):
            if candidate.exists():
                return str(candidate)
    return shutil.which(name, path=env["PATH"])

# Configure on the first build, and again when the shared options changed
# (an existing cache keeps its values unless the options file forces them).
cache = build / "CMakeCache.txt"
if not (build / "build.ninja").exists() or not cache.exists() or options.stat().st_mtime > cache.stat().st_mtime:
    args = [
        "cmake", "-C", str(options.resolve()), "-S", str(src), "-B", str(build), "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=Release",
        f"-DCMAKE_PREFIX_PATH={prefix.resolve()}",
    ]
    if ruby := find_tool("ruby"):
        args.append(f"-DRuby_EXECUTABLE={ruby}")
    if gperf := find_tool("gperf"):
        args.append(f"-DGPERF_EXECUTABLE={gperf}")
    r = subprocess.run(args, env=env)
    if r.returncode != 0:
        sys.exit(r.returncode)

# The Windows media player files (ports/webkit-win/patches), for --check.
CHECK_OBJECTS = [
    f"Source/WebCore/CMakeFiles/WebCore.dir/platform/graphics/win/{name}.cpp.obj"
    for name in ("MediaPlayerPrivateMediaEngine", "MediaSourcePrivateMediaEngine",
                 "SourceBufferPrivateMediaEngine", "MediaPlayerPrivateMediaFoundation")
]

command = ["cmake", "--build", str(build)]
if "--check" in sys.argv:
    command += ["--target"] + CHECK_OBJECTS
# -k 0: keep going after a failed command, to report every error at once.
command += ["--", "-k", "0"]

log_path = build / "wk_build.log"
with open(log_path, "w", encoding="utf-8", errors="replace") as log:
    process = subprocess.Popen(command, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    for raw in process.stdout:
        line = raw.decode("utf-8", errors="replace")
        sys.stdout.write(line)
        sys.stdout.flush()
        log.write(line)
    returncode = process.wait()
if returncode != 0:
    print(f"\nBuild failed. The output is in {log_path}.", file=sys.stderr)
    sys.exit(returncode)

if "--no-install" in sys.argv or "--check" in sys.argv:
    sys.exit(0)
for name in BINARIES:
    built = build / "bin" / name
    if not built.exists():
        print(f"missing {built}", file=sys.stderr)
        sys.exit(1)
    for dest in (prefix / "bin", orion_out):
        if dest.exists():
            shutil.copy2(built, dest / name)
print(f"Installed {len(BINARIES)} WebKit binaries into {prefix / 'bin'} and {orion_out}.")
