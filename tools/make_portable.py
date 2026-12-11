"""The portable Windows release for RecompLauncher (https://github.com/elripalda/RecompLauncher):
dist/MML-<version>-windows-x64.zip, or a folder with the same files (--folder, to try it in the
launcher's developer tools). It holds what MML-Setup.exe installs, with these differences:
  - recomplauncher.json at the top, next to the program (the launcher reads it from there)
  - mml.ini and CAPCOM.AVI in defaults/ (copied into the game's data folder when it has none, so an
    update never replaces the player's settings)
  - Modernization/app-folder.txt, the marker Setup writes (the folder is the app's, not a game's)
None of the player's game files are in it. Run after build/build_release.bat (it assembles
dist/release/game-files); --fresh takes mml.dll and mml_run64.exe straight from native/build.

    python tools/make_portable.py [--folder DIR] [--fresh]
"""
import os
import re
import shutil
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
GAME_FILES = os.path.join(REPO, "dist", "release", "game-files")
CAPCOM = os.path.join(REPO, "dist", "release", "CAPCOM.AVI")
MARKER = ("This folder holds the Mega Man Legends Modernization Project app. Its start menu imports\n"
          "your games into it. Setup and the app's updates look for this file: leave it here.\n")


def version():
    text = open(os.path.join(REPO, "native", "src", "mml.h"), encoding="utf-8").read()
    m = re.search(r'#define\s+MML_NATIVE_BUILD\s+"([0-9][^" ]*)', text)
    return m.group(1) if m else "dev"


def stage(out):
    if not os.path.isdir(GAME_FILES):
        sys.exit("dist/release/game-files is missing: run build/build_release.bat first")
    shutil.copytree(GAME_FILES, out)
    if "--fresh" in sys.argv:
        build = os.path.join(REPO, "native", "build")
        shutil.copyfile(os.path.join(build, "mml.dll"), os.path.join(out, "mml.dll"))
        shutil.copyfile(os.path.join(build, "mml_run64.exe"), os.path.join(out, "mml_run64.exe"))
    defaults = os.path.join(out, "defaults")
    os.makedirs(defaults)
    shutil.move(os.path.join(out, "mml.ini"), os.path.join(defaults, "mml.ini"))
    if os.path.isfile(CAPCOM):
        shutil.copyfile(CAPCOM, os.path.join(defaults, "CAPCOM.AVI"))
    os.makedirs(os.path.join(out, "Modernization"), exist_ok=True)
    with open(os.path.join(out, "Modernization", "app-folder.txt"), "w", encoding="utf-8", newline="") as f:
        f.write(MARKER)
    shutil.copyfile(os.path.join(REPO, "recomplauncher.json"), os.path.join(out, "recomplauncher.json"))


def main():
    if "--folder" in sys.argv:
        out = sys.argv[sys.argv.index("--folder") + 1]
        shutil.rmtree(out, ignore_errors=True)
        stage(out)
        print("folder", out)
        return
    tmp = os.path.join(REPO, "dist", "portable-stage")
    shutil.rmtree(tmp, ignore_errors=True)
    stage(tmp)
    archive = os.path.join(REPO, "dist", "MML-%s-windows-x64.zip" % version())
    with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as z:
        for root, _, files in os.walk(tmp):
            for name in sorted(files):
                path = os.path.join(root, name)
                z.write(path, os.path.relpath(path, tmp).replace(os.sep, "/"))
    shutil.rmtree(tmp)
    print("built", archive)


if __name__ == "__main__":
    main()
