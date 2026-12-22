"""Pack the add-on, the launcher library and the help files into a single-file installer and test its file operations.

usage: build_installer.py --version TEXT [--engine LITHTECH_EXE --launcher TRON_EXE --game GAME_DIR]

Needs the results of build.py, launcher.py and manual.py and the MSVC x86 build tools. With --engine and
--launcher (the two programs from Killer App Mod 1.1b) and --game (for the English help files) the
installation tests run in a temporary folder.
"""
import argparse
import hashlib
import os
import shutil
import subprocess
import tempfile
from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parent.parent
SOURCE = ROOT / "src/installer"
WORK = ROOT / "build/installer"
STARTER = "e62a52aa11336d4b9f20b8b9332f04f78c4b82de8ecb5475dcdda5c7051a5ce5"
MANUALS = ("Tron.chm", "Multiplayer_Expansion_Patch_Help.chm")
VSWHERE = Path(os.environ.get("ProgramFiles(x86)", "")) / "Microsoft Visual Studio/Installer/vswhere.exe"


def icon(path):
    """A light trail turning a corner."""
    s = 256
    image = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    d = ImageDraw.Draw(image)
    d.rounded_rectangle((8, 8, s - 9, s - 9), 48, fill=(6, 18, 40, 255))
    for width, color in ((34, (0, 80, 150, 255)), (18, (40, 190, 255, 255)), (6, (225, 250, 255, 255))):
        d.line((48, 196, 128, 196, 128, 76, 208, 76), fill=color, width=width, joint="curve")
    image.save(path, sizes=[(n, n) for n in (16, 20, 24, 32, 48, 64, 128, 256)])


def cabinet(files, target):
    ddf = target.with_suffix(".ddf")
    ddf.write_text("\n".join((
        ".Set CabinetNameTemplate=" + target.name, '.Set DiskDirectoryTemplate="%s"' % target.parent, ".Set MaxDiskSize=0",
        ".Set Cabinet=on", ".Set Compress=on", ".Set CompressionType=LZX", ".Set CompressionMemory=21",
        ".Set InfFileName=nul", ".Set RptFileName=nul", *('"%s" %s' % (path, name) for name, path in files.items()))) + "\n", encoding="ascii")
    subprocess.run(["makecab", "/F", str(ddf)], check=True, stdout=subprocess.DEVNULL)


def environment():
    """Batch lines that make the x86 build tools available."""
    vs = subprocess.run([str(VSWHERE), "-latest", "-products", "*", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                         "-property", "installationPath"], capture_output=True, text=True, check=True).stdout.strip()
    return 'set "PATH=%s;%%PATH%%"\ncall "%s\\VC\\Auxiliary\\Build\\vcvars32.bat" >nul || exit /b 1' % (VSWHERE.parent, vs)


def compile_all():
    flags = "/nologo /std:c++17 /W4 /WX /O2 /MT /EHsc /utf-8 /DUNICODE /D_UNICODE /D_WIN32_WINNT=0x0601"
    libs = "user32.lib gdi32.lib advapi32.lib ole32.lib shell32.lib setupapi.lib bcrypt.lib"
    script = WORK / "build.cmd"
    script.write_text("\n".join((
        "@echo off", environment(), "rc /nologo installer.rc || exit /b 1",
        "cl %s core.cpp main.cpp installer.res /Fe:installer.exe /link /SUBSYSTEM:WINDOWS,6.01 /MANIFEST:NO %s || exit /b 1" % (flags, libs),
        'cl %s core.cpp "%s" /Fe:addon_files_test.exe /link /MANIFEST:EMBED %s || exit /b 1' % (flags, ROOT / "tests/installer_test.cpp", libs))) + "\n")
    r = subprocess.run(["cmd", "/d", "/c", str(script)], cwd=WORK, capture_output=True, text=True, errors="replace")
    if r.returncode:
        raise SystemExit("build_installer: compilation failed\n" + r.stdout + r.stderr)


def original_starter(path):
    """The program that Steam starts, as Steam delivers it, also when the installer has changed it."""
    data = path.read_bytes().replace(b'<requestedExecutionLevel level="asInvoker"            uiAccess', b'<requestedExecutionLevel level="requireAdministrator" uiAccess')
    copy = WORK / "TronLauncher.exe"
    copy.write_bytes(data)
    if hashlib.sha256(data).hexdigest() != STARTER:
        raise SystemExit("build_installer: unknown TronLauncher.exe")
    return copy


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--version", required=True)
    p.add_argument("--engine", type=Path)
    p.add_argument("--launcher", type=Path)
    p.add_argument("--game", type=Path)
    a = p.parse_args()
    library = ROOT / "build/launcher/TRONC.dll"
    archive = ROOT / "build/addon/Tron2_zh-CN.rez"
    manuals = [ROOT / "build/manual" / name for name in MANUALS]
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    WORK.mkdir(parents=True, exist_ok=True)
    for f in SOURCE.iterdir():
        shutil.copy2(f, WORK / f.name)
    icon(WORK / "app.ico")
    files = {"addon.rez": archive, "launcher.dll": library, "manual1.chm": manuals[0], "manual2.chm": manuals[1]}
    cabinet(files, WORK / "payload.cab")
    (WORK / "payload.txt").write_bytes("".join(line + "\n" for line in [a.version] + [hashlib.sha256(f.read_bytes()).hexdigest() for f in files.values()]).encode("ascii"))
    compile_all()
    if a.engine and a.launcher and a.game:
        originals = [a.game / (name + ".en") if (a.game / (name + ".en")).exists() else a.game / name for name in MANUALS]
        starter = original_starter(a.game / "TronLauncher.exe")
        with tempfile.TemporaryDirectory() as folder:
            subprocess.run([str(WORK / "addon_files_test.exe"), folder, str(a.engine.resolve()), str(a.launcher.resolve()), str(WORK / "payload.cab"), str(WORK / "payload.txt"), *map(str, originals), str(starter)], check=True)
    target = ROOT / "dist" / ("Tron2-zh-CN-%s.exe" % a.version)
    target.parent.mkdir(exist_ok=True)
    shutil.copy2(WORK / "installer.exe", target)
    print("%s, %d bytes, sha256 %s, add-on sha256 %s" % (target.name, target.stat().st_size, hashlib.sha256(target.read_bytes()).hexdigest(), digest))


if __name__ == "__main__":
    main()
