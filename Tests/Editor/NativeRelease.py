"""Development/CI only. Inspect a configured minimal export on its target OS."""
from pathlib import Path
import ctypes as c
import hashlib
import json
import os
import plistlib
import re
import shutil
import subprocess
import sys
import tempfile


def check(ok, reason):
    if not ok:
        raise RuntimeError(reason)


def output(*args):
    return subprocess.check_output(args, text=True)


def windows(exe, original):
    # Read resources via the system loader, independent of the branding parser.
    kernel = c.windll.kernel32
    user = c.windll.user32
    version = c.windll.version
    ptr = c.c_void_p
    for func in (kernel.LoadLibraryExW, kernel.FindResourceW, kernel.LoadResource,
                 kernel.LockResource, user.LoadImageW):
        func.restype = ptr

    def resources(path, branded):
        module = ptr(kernel.LoadLibraryExW(str(path), None, 0x22))
        check(module, path)
        try:
            manifest = ptr(kernel.FindResourceW(module, 1, 24))
            check(manifest, "Missing application manifest")
            size = kernel.SizeofResource(module, manifest)
            data = kernel.LockResource(ptr(kernel.LoadResource(module, manifest)))
            check(size and data, "Unreadable manifest")
            if branded:
                for width in (16, 32, 256):
                    icon = ptr(user.LoadImageW(module, 1, 1, width, width, 0))
                    check(icon, "Cannot load application icon")
                    user.DestroyIcon(icon)
            return c.string_at(data, size)
        finally:
            kernel.FreeLibrary(module)

    check(resources(exe, True) == resources(original, False), "Application manifest changed")
    size = version.GetFileVersionInfoSizeW(str(exe), None)
    data = c.create_string_buffer(size)
    check(size and version.GetFileVersionInfoW(str(exe), 0, size, data), "No version")
    for field, expected in {"ProductName": title, "FileDescription": title,
                            "OriginalFilename": "Minimal.exe", "InternalName": identifier,
                            "FileVersion": package["engine"], "ProductVersion": package["engine"]}.items():
        value = ptr()
        length = c.c_uint()
        check(version.VerQueryValueW(data, "\\StringFileInfo\\040904B0\\" + field,
                                     c.byref(value), c.byref(length)), field)
        check(c.wstring_at(value) == expected, field)
    tool = shutil.which("dumpbin")
    if not tool:
        vswhere = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/Installer/vswhere.exe"
        base = output(vswhere, "-latest", "-products", "*", "-property", "installationPath").strip()
        tool = sorted(Path(base).glob("VC/Tools/MSVC/*/bin/Hostx64/x64/dumpbin.exe"))[-1]
    headers = output(tool, "/headers", exe)
    check(re.search(r"8664 machine", headers, re.I) and re.search(r"2 subsystem \(Windows GUI\)", headers, re.I),
          "Expected x64 GUI executable")
    imports = output(tool, "/dependents", exe)
    print(imports)
    check(not re.search(r"VCRUNTIME|MSVCP\d|MSVCR\d|CONCRT\d|VCOMP\d|UCRTBASE|api-ms-win-crt-", imports, re.I),
          "Unexpected VC runtime dependency")


def mac(folder, original):
    contents = folder / "Minimal.app/Contents"
    plist = contents / "Info.plist"
    subprocess.run(["plutil", "-lint", plist], check=True)
    metadata = plistlib.loads(plist.read_bytes())
    arch = "arm64" if target.endswith("arm64") else "x86_64"
    minimum = package["minimum"]
    for field, value in {"CFBundleIdentifier": identifier, "CFBundleExecutable": "Minimal",
                         "CFBundleDisplayName": title, "CFBundleIconFile": "Minimal.icns",
                         "LSMinimumSystemVersion": minimum}.items():
        check(metadata[field] == value, field)
    check((contents / "Resources/Minimal.icns").read_bytes().startswith(b"icns"), "Missing icon")
    player = contents / "MacOS/Minimal"
    check(output("lipo", "-archs", player).strip() == arch, arch)
    commands = output("otool", "-l", player)
    check(re.search(r"^\s*(minos|version)\s+" + re.escape(minimum) + r"(\.0)?\s*$", commands, re.M),
          "Incorrect Mach-O deployment target")
    check(player.read_bytes() == original.read_bytes(), "Modified player")
    if arch == "arm64":
        # Verify detached from the unsigned bundle. No new signature is generated.
        with tempfile.TemporaryDirectory() as tmp:
            copy = shutil.copy(player, Path(tmp) / "Minimal")
            subprocess.run(["codesign", "--verify", "--verbose", copy], check=True)
    return player, contents / "Resources/Minimal.schuimm"


def linux(folder):
    player = folder / "Minimal"
    check("Advanced Micro Devices X86-64" in output("readelf", "-h", player), "ELF architecture")
    desktop = (folder / (identifier + ".desktop.in")).read_text()
    for field in ("Name=" + title, "Icon=" + identifier, "StartupWMClass=" + identifier, "Exec=%%EXEC%%"):
        check(field in desktop.splitlines(), field)
    check((folder / "icons/hicolor/256x256/apps/org.example.minimal.png").is_file(), "hicolor icon")
    helper = folder / "install-desktop-entry.sh"
    with tempfile.TemporaryDirectory() as data:
        env = dict(os.environ, XDG_DATA_HOME=data)
        entry = Path(data) / "applications/org.example.minimal.desktop"
        subprocess.run([helper], env=env, check=True)
        check("%%EXEC%%" not in entry.read_text(), "Desktop installation")
        subprocess.run([helper, "--uninstall"], env=env, check=True)
        check(not entry.exists(), "Desktop removal")
    return player, folder / "Minimal.schuimm"


title = "A < B & 星"
identifier = "org.example.minimal"
root, packages = map(lambda value: Path(value).resolve(), sys.argv[1:3])
target = sys.argv[3]
folder = root / target
original = packages / target / "Player"
package = json.loads(original.with_name("Package.json").read_text())
if "--transferred" in sys.argv:
    for name in {"Linux-x64": ["Minimal", "install-desktop-entry.sh"],
                 "Windows-x64": []}.get(target, ["Minimal.app/Contents/MacOS/Minimal"]):
        (folder / name).chmod(0o755)
if target.startswith("macOS"):
    exe, archive = mac(folder, original)
elif target.startswith("Windows"):
    exe, archive = folder / "Minimal.exe", folder / "Minimal.schuimm"
    windows(exe, original)
else:
    exe, archive = linux(folder)
check(os.access(exe, os.X_OK), "Executable permissions")
check(hashlib.sha256(archive.read_bytes()).hexdigest() == (root / "Archive.sha256").read_text().strip(),
      "Archive differs from compiler output")
with tempfile.TemporaryDirectory() as cwd:
    subprocess.run([exe, "--validate-release"], check=True, cwd=cwd, timeout=60)
    print("Validated startup without graphics", target, flush=True)
    if target == "Linux-x64" or "--graphics" in sys.argv:
        subprocess.run([exe, "--frames", "8", "--no-audio", "--no-error-dialog"], check=True, cwd=cwd, timeout=60)
        print("Graphical execution passed", target)
    # Negative tests operate on a private copy, never on a published folder.
    isolated = Path(cwd) / "copy"
    shutil.copytree(folder, isolated)
    game = isolated / archive.relative_to(folder)
    for damage in ("corrupt", "missing"):
        if damage == "corrupt":
            with game.open("r+b") as stream:
                stream.seek(64)
                byte = stream.read(1)[0]
                stream.seek(64)
                stream.write(bytes([byte ^ 1]))
        else:
            game.unlink()
        result = subprocess.run([isolated / exe.relative_to(folder), "--validate-release"], cwd=cwd, timeout=60)
        check(result.returncode == 1, "Expected controlled rejection of " + damage + " archive")
