1>2# : vim: set ft=python: ^
'''
@echo off & cd %~dp0.. & bin\\uv.exe run python "%~dpf0" %* & exit /b ::'''

# Prepares the WebKit source that ports/webkit-win/portfile.cmake builds.  It
# cannot be fetched from the portfile itself: vcpkg builds its own PATH for
# portfiles, and gcloud is not on it.  Failing here is fatal.
#
# Default: check out WEBKIT_REF from stock WebKit (WebKit/WebKit) into
# external/webkit, as a shallow, blobless, sparse checkout without the test
# suites and website content (a few GB instead of tens), and apply
# ports/webkit-win/patches. external/webkit is managed by this script: local
# changes there are discarded whenever WEBKIT_REF or the patches change.
# Develop patches in a separate WebKit clone (../webkit, see LocalDebug).
#
# ORION_USE_KAGI_GCS=1: download Kagi's pruned tarball of its fork
# (kagisearch/webkit) from Kagi's private GCS bucket into vcpkg's downloads
# directory instead.  Needs a @kagi.com gcloud account.

import hashlib
import os
import shutil
import subprocess
import sys
from pathlib import Path

BUCKET = "gs://kagi-orion-windows-artifacts/webkit-src"
DOWNLOADS = Path("external/vcpkg/downloads")

WEBKIT_URL = "https://github.com/WebKit/WebKit.git"
WEBKIT_DIR = Path("external/webkit")
PATCHES_DIR = Path("ports/webkit-win/patches")
# Hash of the applied patches; ports/webkit-win/portfile.cmake checks it.
PATCHES_STAMP = WEBKIT_DIR / ".git" / "orion-patches"
# Everything except the test suites and website content, which the build
# does not need and which make up most of the repository.
SPARSE_PATTERNS = [
    "/*",
    "!/LayoutTests/",
    "!/JSTests/",
    "!/PerformanceTests/",
    "!/Websites/",
    "!/ManualTests/",
]


def git(*args: str, cwd: Path = WEBKIT_DIR, check: bool = True,
        capture: bool = False) -> subprocess.CompletedProcess:
    return subprocess.run(["git", *args], cwd=cwd, check=check, text=True,
                          capture_output=capture)


def head_of(repo: Path) -> str:
    if not (repo / ".git").exists():
        return ""
    r = git("rev-parse", "HEAD", cwd=repo, check=False, capture=True)
    return r.stdout.strip() if r.returncode == 0 else ""


def patches() -> list[Path]:
    return sorted(PATCHES_DIR.glob("*.patch"), key=lambda p: p.name)


def patches_hash() -> str:
    # Same as the portfile: sha256 over "<name> <sha256 of file>\n" lines.
    lines = "".join(f"{p.name} {hashlib.sha256(p.read_bytes()).hexdigest()}\n"
                    for p in patches())
    return hashlib.sha256(lines.encode()).hexdigest()


def applied_hash() -> str:
    return PATCHES_STAMP.read_text().strip() if PATCHES_STAMP.exists() else ""


def fetch_upstream(ref: str) -> int:
    want = patches_hash()
    head = head_of(WEBKIT_DIR)
    if head == ref and applied_hash() == want:
        return 0
    if not shutil.which("git"):
        print("git not found.", file=sys.stderr)
        return 1

    if not (WEBKIT_DIR / ".git").exists():
        print(f"Creating sparse WebKit checkout in {WEBKIT_DIR}...", flush=True)
        WEBKIT_DIR.mkdir(parents=True, exist_ok=True)
        git("init", "--quiet")
        git("remote", "add", "origin", WEBKIT_URL)
        # Blobless partial clone: blobs are fetched only for checked-out paths.
        git("config", "core.repositoryformatversion", "1")
        git("config", "extensions.partialClone", "origin")
        git("config", "remote.origin.promisor", "true")
        git("config", "remote.origin.partialclonefilter", "blob:none")
        # WebKit has paths longer than MAX_PATH, and its scripts expect LF.
        git("config", "core.longpaths", "true")
        git("config", "core.autocrlf", "false")
        git("sparse-checkout", "set", "--no-cone", *SPARSE_PATTERNS)

    PATCHES_STAMP.unlink(missing_ok=True)
    if head != ref:
        print(f"Fetching WebKit {ref} from {WEBKIT_URL}...", flush=True)
        git("fetch", "--depth", "1", "--filter=blob:none", "origin", ref)
        print("Checking out (downloads the source files, this takes a while)...", flush=True)
        git("checkout", "--quiet", "--force", "--detach", "FETCH_HEAD")
        if head_of(WEBKIT_DIR) != ref:
            print(f"Checkout of {ref} failed.", file=sys.stderr)
            return 1

    # Start from the pristine commit: drop earlier patches and local edits.
    git("reset", "--quiet", "--hard", ref)
    git("clean", "--quiet", "-fd")
    for patch in patches():
        print(f"Applying {patch.name}...", flush=True)
        r = git("apply", "--whitespace=nowarn", str(patch.resolve()), check=False)
        if r.returncode != 0:
            print(f"{patch.name} does not apply to WebKit {ref}.", file=sys.stderr)
            return 1
    PATCHES_STAMP.write_text(want + "\n")
    return 0


def fetch_kagi_tarball(ref: str) -> int:
    name = f"webkit-src-{ref}.tar.zst"
    gcloud = shutil.which("gcloud.cmd") or shutil.which("gcloud")
    if not gcloud:
        print("gcloud not found.", file=sys.stderr)
        return 1

    temp = DOWNLOADS / "temp"
    temp.mkdir(parents=True, exist_ok=True)
    print(f"Fetching {name}...", flush=True)
    fetch = subprocess.run(
        [gcloud, "storage", "cp",
         f"{BUCKET}/{name}", f"{BUCKET}/{name}.sha256", str(temp)]
    )
    if fetch.returncode != 0:
        print(f"No published tarball for {ref}.", file=sys.stderr)
        return 1

    expected = (temp / f"{name}.sha256").read_text().split()[0]
    with open(temp / name, "rb") as f:
        actual = hashlib.file_digest(f, "sha256").hexdigest()
    if actual != expected:
        print(f"{name} failed its checksum.", file=sys.stderr)
        return 1

    (temp / name).replace(DOWNLOADS / name)
    return 0


def main() -> int:
    ref = Path("ports/webkit-win/WEBKIT_REF").read_text().strip()
    if (DOWNLOADS / f"webkit-src-{ref}.tar.zst").exists():
        return 0
    if os.environ.get("ORION_USE_KAGI_GCS") == "1":
        return fetch_kagi_tarball(ref)
    try:
        return fetch_upstream(ref)
    except subprocess.CalledProcessError as e:
        print(f"git failed: {e}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
