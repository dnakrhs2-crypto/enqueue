"""LiveMix macOS bundle checks. Only stage copies are modified."""

import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import shutil
import struct
import subprocess

CPUS = ("arm64", "x86_64")
BUNDLE_ID = "com.gomtwigim.LiveMix"
REQUIREMENT = ('identifier "com.gomtwigim.LiveMix" and certificate root = '
               'H"be388fa7995d0b8e299517452a156368f1e93683"')
MAIN = "MacOS/LiveMix"
STAMP = "Resources/bundled_plugins.json"
VST = "PlugIns/VST3"
OBS = "PlugIns/OBS/livemix-obs.plugin"
LAME = "libmp3lame.0.dylib"
SPARKLE = "Sparkle.framework"
SPARKLE_ID = "@rpath/Sparkle.framework/Versions/B/Sparkle"
MENU_SHA = "a7802c95af11d73bd8903ceddb027c5ebe71809fe340075abb9a21468dee425d"
USAGE = ("NSMicrophoneUsageDescription", "NSLocalNetworkUsageDescription")
# JUCE PluginDescription.uniqueId measured by the Universal 2 G host.
G_IDS = {
    "G-1176AE": 0xb0b1b148, "G-Atlas": 0xb0c1ee7e, "G-BBTubes": 0xb0e2dc86,
    "G-Denoise": 0xb0c4e885, "G-EQP1A": 0xb0c5cb62, "G-LA2A": 0xb0ccbb44,
    "G-Limiter": 0xb0cce37f, "G-ProC3": 0xb0d0bd45, "G-ProDS": 0xb0d0be65,
    "G-ProQ4": 0xb0f0eb46, "G-Timeless3": 0xb0d4e745,
}
G_NAMES = {name + ".vst3" for name in G_IDS}


class PackError(Exception):
    """Only fixed diagnostics and known product names should reach the console."""


def require(ok, reason):
    if not ok:
        raise PackError(reason)


def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def run(*cmd, cwd=None):
    # Never echo command lines, private paths, or a signing tool's diagnostics.
    result = subprocess.run(cmd, cwd=cwd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    require(result.returncode == 0, f"{Path(cmd[0]).name} failed ({result.returncode})")
    return result.stdout


def read_plist(path):
    return plistlib.loads(path.read_bytes())


def check_cid(name, cid):
    require(re.fullmatch(r"ABCDEF019182FAEB53746678[0-9A-F]{8}", cid), "G VST3 vendor or CID")
    uid = 0
    for word in struct.unpack(">4I", bytes.fromhex(cid)):
        uid = (uid * 31 + word) & 0xffffffff
    require(uid == G_IDS[name], f"{name} JUCE uniqueId")


class Manifest:
    def __init__(self, path):
        raw = path.read_bytes()
        self.id = hashlib.sha256(raw).hexdigest()
        self.stamp = ('{"schema":1,"id":"' + self.id + '"}\n').encode("ascii")
        data = json.loads(raw)
        self.files, self.bundles = data["files"], data["bundles"]
        require(data["destination"] == "LiveMix.app/Contents/" + VST
                and set(self.bundles) == G_NAMES, "G manifest destination or bundle set")
        expected = set()
        for name in G_IDS:
            entry = self.bundles[name + ".vst3"]
            check_cid(name, entry["cid"])
            identifier = "com.studiofx." + name.lower().replace("-", "")
            require(entry["identifier"] == identifier and set(entry["slices"]) == set(CPUS),
                    f"{name} manifest identifier or CPUs")
            for item in ("Info.plist", "PkgInfo", "MacOS/" + name,
                         "Resources/moduleinfo.json", "_CodeSignature/CodeResources"):
                expected.add(f"VST3/{name}.vst3/Contents/{item}")
        require(set(self.files) == expected, "G manifest file set")

    def check_plugins(self, folder):
        require(not folder.is_symlink() and {p.name for p in folder.iterdir()} == G_NAMES,
                "VST3 must contain exactly the 11 G bundles")
        found = set()
        for path in folder.rglob("*"):
            require(not path.is_symlink(), "link in G plug-ins")
            if path.is_dir():
                continue
            key = "VST3/" + path.relative_to(folder).as_posix()
            item = self.files.get(key)
            require(item and path.is_file() and path.stat().st_size == item["bytes"]
                    and digest(path) == item["sha256"], "G file size or SHA-256 mismatch")
            found.add(key)
        require(found == set(self.files), "missing G files")
        for name in G_IDS:
            bundle = folder / (name + ".vst3")
            expected = self.bundles[bundle.name]
            info = read_plist(bundle / "Contents/Info.plist")
            require(info["CFBundleIdentifier"] == expected["identifier"]
                    and info["CFBundleExecutable"] == info["CFBundleName"] == name,
                    f"{name} bundle identity")
            # JUCE's VST3 moduleinfo uses trailing commas.
            raw = (bundle / "Contents/Resources/moduleinfo.json").read_text(encoding="utf-8")
            module = json.loads(re.sub(r",\s*([}\]])", r"\1", raw))
            audio = [c for c in module["Classes"] if c["Category"] == "Audio Module Class"]
            require(len(audio) == 1 and audio[0]["CID"] == expected["cid"]
                    and audio[0]["Name"] == module["Name"] == name
                    and audio[0]["Vendor"] == module["Factory Info"]["Vendor"] == "gom",
                    f"{name} module identity")

    def check_seal(self, resources):
        files = read_plist(resources)["files2"]
        expected = {VST + "/" + name for name in G_NAMES}
        require({key for key in files if key.startswith(VST + "/") or key.endswith(".vst3")} == expected
                and all(files[key].get("cdhash") for key in expected), "G seals in CodeResources")
        require(files[STAMP]["hash2"] == hashlib.sha256(self.stamp).digest(), "bundled_plugins.json seal")

    def check_app(self, contents, sparkle):
        seen = set()
        for path in contents.rglob("*"):
            if path.name.lower() in ("manifest.json", "bundled_plugins.json") or path.suffix.lower() in (
                    ".vst3", ".plugin", ".dylib", ".framework"):
                seen.add(path.relative_to(contents).as_posix())
            require("onnxruntime" not in path.name.lower() and path.suffix.lower() not in
                    (".dll", ".onnx", ".sdk", ".tbd", ".a"), "unexpected runtime or SDK")
        expected = {STAMP, OBS, "Frameworks/" + LAME}
        if sparkle:
            expected.add("Frameworks/" + SPARKLE)
        expected.update(VST + "/" + n for n in G_NAMES)
        require(seen == expected, "component or manifest in wrong location")
        require((contents / STAMP).read_bytes() == self.stamp, "bundled_plugins.json id or schema")
        self.check_plugins(contents / VST)


def check_info(info, version, build):
    fields = {"CFBundleIdentifier": BUNDLE_ID, "CFBundleName": "LiveMix",
              "CFBundleExecutable": "LiveMix", "CFBundlePackageType": "APPL",
              "CFBundleShortVersionString": version, "CFBundleVersion": build,
              "LSMinimumSystemVersion": "13.0"}
    for key, value in fields.items():
        require(info.get(key) == value, f"Info.plist {key}")
    for key in USAGE:
        require(info.get(key, "").strip(), f"Info.plist {key}")
    require(not any(key in info for key in ("LSEnvironment", "DYLD_LIBRARY_PATH")), "app load environment")


def check_documents(info):
    extensions = set()
    for doc in info.get("CFBundleDocumentTypes", []):
        require(doc.get("CFBundleTypeRole") == "Editor", "document role")
        extensions.update(doc.get("CFBundleTypeExtensions", []))
    require(extensions == {"livemix", "lmrec"}, "LiveMix document extensions")


def main_slices(executable):
    """Windows can check the actual bytes in each architecture without Xcode."""
    data = executable.read_bytes()
    magic, count = struct.unpack_from(">II", data)
    require(magic in (0xcafebabe, 0xcafebabf) and count == 2, "Universal 2 main required")
    arch = struct.Struct(">5I" if magic == 0xcafebabe else ">IIQQII")
    cpus = {0x0100000c: "arm64", 0x01000007: "x86_64"}
    end = 8 + count * arch.size
    entries = [arch.unpack_from(data, 8 + i * arch.size) for i in range(count)]
    require({e[0] for e in entries} == set(cpus), "main CPU pair")
    for cpu, _, start, size, *_ in sorted(entries, key=lambda e: e[2]):
        require(end <= start and size >= 32 and start + size <= len(data), "main CPU range")
        header = struct.unpack_from("<4I", data, start)
        require(header[:2] == (0xfeedfacf, cpu) and header[3] == 2, "Mach-O main executable")
        end = start + size
        yield cpus[cpu], data[start:end]


def check_desktop(contents):
    info = read_plist(contents / "Info.plist")
    check_documents(info)
    assets = contents / "Resources"
    icon = info["CFBundleIconFile"]
    require(icon == Path(icon).name and (assets / icon).read_bytes().startswith(b"icns"), "app icon")
    # LiveMixMenuIcon embeds the 640-byte menu template in JUCE BinaryData.
    for cpu, image in main_slices(contents / MAIN):
        require(any(hashlib.sha256(image[m.start():m.start() + 640]).hexdigest() == MENU_SHA
                    for m in re.finditer(b"\x89PNG\r\n\x1a\n", image)), f"{cpu} menu template")
    for lang, pattern in (("ko", r"[\uac00-\ud7a3]"), ("en", r"^[\x20-\x7e]+$"), ("ja", r"[\u3040-\u30ff]")):
        path = assets / f"{lang}.lproj/InfoPlist.strings"
        values = plistlib.loads(run("plutil", "-convert", "xml1", "-o", "-", path))
        for key in USAGE:
            text = values.get(key, "").strip()
            require(re.search(pattern, text), f"{lang} {key}")
        require(values[USAGE[0]] != values[USAGE[1]], f"{lang} duplicate permission text")


def verify(path):
    run("codesign", "--verify", "--strict", "--deep", "--all-architectures", path)


def check_requirements(requirements):
    require(requirements == dict.fromkeys(CPUS, REQUIREMENT), "public designated requirement mismatch")


def designated(app):
    result = {}
    for cpu in CPUS:
        output = run("codesign", "-d", "-r-", "--arch", cpu, app).decode()
        lines = re.findall(r"^designated => (.*)$", output, re.MULTILINE)
        require(len(lines) == 1, f"{cpu} designated requirement missing")
        result[cpu] = lines[0]
    return result


def check_loads(text, libraries, rpaths, minimum):
    platform = re.findall(r"^\s*platform (\S+)", text, re.MULTILINE)
    versions = re.findall(r"^\s*minos (\S+)", text, re.MULTILINE)
    require(platform in (["1"], ["macos"], ["MACOS"]) and versions in ([minimum], [minimum + ".0"]),
            "Mach-O minimum macOS")
    paths = re.findall(r"^\s*path (.+) \(offset \d+\)", text, re.MULTILINE)
    require(set(paths) == rpaths, "unexpected or missing LC_RPATH")
    names = re.findall(r"^\s*name (.+) \(offset \d+\)", text, re.MULTILINE)
    external = {n for n in names if not n.startswith(("/usr/lib/", "/System/Library/"))}
    require(names and external == libraries, "Mach-O dependencies or install name")


def binary(path, *, libraries=(), rpaths=(), minimum="13.0"):
    require(path.is_file() and os.access(path, os.X_OK), "missing executable")
    require(set(run("lipo", "-archs", path).decode().split()) == set(CPUS), "Universal 2 required")
    for cpu in CPUS:
        loads = run("otool", "-arch", cpu, "-l", path).decode()
        try:
            check_loads(loads, set(libraries), set(rpaths), minimum)
        except PackError as exc:
            raise PackError(f"{path.name} {cpu} {exc}") from None


def check_sparkle(framework):
    root = framework / "Versions/B"
    require(os.readlink(framework / "Versions/Current") == "B", "Sparkle version link")
    for name in ("Sparkle", "Resources", "Autoupdate", "Updater.app", "XPCServices"):
        require((framework / name).resolve(strict=True) == root / name, "Sparkle framework links")
    info = read_plist(root / "Resources/Info.plist")
    require(info["CFBundleIdentifier"] == "org.sparkle-project.Sparkle"
            and info["CFBundleShortVersionString"] == "2.11.2"
            and digest(root / "Sparkle") == "e7d667a8074a1494f81e016d64ba1a0b62d566af84901f5a18d351d52a25197d",
            "Sparkle identity")
    for item in ("Autoupdate", "Updater.app/Contents/MacOS/Updater",
                 "XPCServices/Downloader.xpc/Contents/MacOS/Downloader",
                 "XPCServices/Installer.xpc/Contents/MacOS/Installer"):
        binary(root / item, minimum="12.0")
    binary(root / "Sparkle", libraries=[SPARKLE_ID], minimum="12.0")
    verify(framework)


def check_components(contents, sparkle):
    frameworks = contents / "Frameworks"
    require({p.name for p in frameworks.iterdir()} == ({LAME, SPARKLE} if sparkle else {LAME}),
            "framework set")
    require({p.name for p in (contents / "MacOS").iterdir()} == {"LiveMix"}, "main executable set")
    libs = ["@rpath/" + LAME]
    if sparkle:
        check_sparkle(frameworks / SPARKLE)
        libs.append(SPARKLE_ID)
    binary(contents / MAIN, libraries=libs,
           rpaths=["@executable_path/../Frameworks"])
    require(digest(frameworks / LAME) == "9571a76381f6040e27b21e3c7f8d19fc61ad4867fc410904cb80bbe0d08882c5",
            "LAME build mismatch")
    binary(frameworks / LAME, libraries=["@rpath/" + LAME])
    verify(frameworks / LAME)
    require({p.name for p in (contents / "PlugIns").iterdir()} == {"VST3", "OBS"}
            and {p.name for p in (contents / "PlugIns/OBS").iterdir()} == {"livemix-obs.plugin"},
            "plug-in directories")
    obs = contents / OBS
    info = read_plist(obs / "Contents/Info.plist")
    require(info["CFBundleIdentifier"] == "com.gomtwigim.livemix-obs"
            and info["CFBundleExecutable"] == "livemix-obs"
            and info["CFBundleVersion"] == info["CFBundleShortVersionString"] == "0.17.2"
            and info["LSMinimumSystemVersion"] == "13.0", "OBS identity or version")
    for locale in ("en-US", "ko-KR"):
        require((obs / f"Contents/Resources/locale/{locale}.ini").stat().st_size, "OBS locale")
    binary(obs / "Contents/MacOS/livemix-obs", libraries=["@rpath/libobs.framework/Versions/A/libobs"])
    verify(obs)
    for name in G_IDS:
        bundle = contents / VST / (name + ".vst3")
        binary(bundle / "Contents/MacOS" / name)
        verify(bundle)


# Original distribution files, copied individually. Never copy an SDK tree.
NOTICES = {
    "LAME/COPYING": ("lame/licenses/COPYING", "bfe4a52dc4645385f356a8e83cc54216a293e3b6f1cb4f79f5fc0277abf937fd"),
    "LAME/LICENSE": ("lame/licenses/LICENSE", "7a40cbd8818c57e5285e83c772a459a996d1662c824a879836b97b473c07cae4"),
    "LAME/LAME.txt": ("lame/licenses/LAME.txt", "e0391ec30688448d88b2b745f4a3d5990b3371909e452bcc3f7388580bded0f6"),
    "OBS/COPYING": ("obs-studio-31.1.1/COPYING", "8177f97513213526df2cf6184d8ff986c675afb514d4e68a404010521b880643"),
}

LAME_BUILD = """LAME 3.100, LGPL-2.0-or-later
Use the unmodified source archive and SHA-256 in LAME.txt. Run the following
from an empty directory with src set to the absolute unpacked source directory.

export MACOSX_DEPLOYMENT_TARGET=13.0
lib=libmp3lame.0.dylib
for arch in arm64 x86_64; do
  cpu=$arch
  if [ "$arch" = arm64 ]; then cpu=aarch64; fi
  mkdir "$arch"
  (
    cd "$arch"
    CC="clang -arch $arch" CFLAGS="-O3 -fPIC" "$src/configure" \\
      --build="$cpu-apple-darwin" --host="$cpu-apple-darwin" \\
      --disable-shared --enable-static --disable-frontend --disable-decoder \\
      --disable-gtktest --disable-nasm --disable-dependency-tracking
    make -C libmp3lame
    clang -dynamiclib -arch "$arch" -Wl,-force_load,libmp3lame/.libs/libmp3lame.a \\
      -install_name "@rpath/$lib" -current_version 0.0.0 -compatibility_version 0.0.0 -o "$lib"
  )
done
lipo -create "arm64/$lib" "x86_64/$lib" -output "$lib"
codesign --force -s - --timestamp=none "$lib"
"""


def notices(contents, sparkle, sdk=None):
    root = contents / "Resources/Licenses"
    if sparkle:
        require(digest(contents / "Resources/Sparkle-LICENSE.txt")
                == "389a4e4e9a32f059775b13a06e25a591445ba229d2838d26dd3e7c0c45127cfe",
                "Sparkle license mismatch")
    for dest, (source, expected) in NOTICES.items():
        target = root / dest
        if sdk and not target.exists():
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(sdk / source, target)
        require(digest(target) == expected, "license mismatch")
    recipe = root / "LAME/BUILD.txt"
    if sdk:
        recipe.write_text(LAME_BUILD, encoding="ascii")
    require(recipe.read_text(encoding="ascii") == LAME_BUILD, "LAME build instructions")


def check_links(app):
    # All code and resources must be inside this copy, including framework links.
    for path in app.rglob("*"):
        if path.is_symlink():
            require(path.is_relative_to(app / "Contents/Frameworks" / SPARKLE)
                    and not os.path.isabs(os.readlink(path))
                    and path.resolve(strict=True).is_relative_to(app / "Contents/Frameworks" / SPARKLE),
                    "unexpected bundle symlink")


def assemble(work, source, obs, sdk, manifest_path, manifest, sparkle):
    """Copy only existing build outputs. Keep their inner signatures byte-for-byte."""
    require(source.name == "LiveMix.app" and obs.name == "livemix-obs.plugin", "build product name")
    plugins = manifest_path.parent / "VST3"
    manifest.check_plugins(plugins)
    check_links(source)
    require({p.name for p in source.iterdir()} == {"Contents"}, "unexpected app root")
    verify(source)
    check_links(obs)
    verify(obs)
    image = work / "image"
    image.mkdir()
    app = image / "LiveMix.app"
    shutil.copytree(source, app, symlinks=True)
    contents = app / "Contents"
    (contents / "PlugIns").mkdir(exist_ok=True)
    shutil.copytree(plugins, contents / VST, symlinks=True)
    shutil.copytree(obs, contents / OBS, symlinks=True)
    with (contents / STAMP).open("xb") as stamp:
        stamp.write(manifest.stamp)
    notices(contents, sparkle, sdk)
    (image / "Applications").symlink_to("/Applications", target_is_directory=True)
    return app


def seal(app, manifest, sparkle):
    contents = app / "Contents"
    check_components(contents, sparkle)
    manifest.check_app(contents, sparkle)
    # The nested code was signed during its build. Signing it again would change
    # the G manifest or Sparkle's original signatures. Seal the outer bundle last.
    run("codesign", "--force", "--timestamp=none", "--sign", "-", app)
    verify(app)
    manifest.check_app(contents, sparkle)
    manifest.check_seal(contents / "_CodeSignature/CodeResources")
    return app_fingerprints(contents)


def fingerprints(main, info, resources):
    return {"executable": digest(main), "plist": digest(info), "resources": digest(resources)}


def app_fingerprints(contents):
    return fingerprints(contents / MAIN, contents / "Info.plist", contents / "_CodeSignature/CodeResources")


def write_record(path, record):
    path.write_text(json.dumps(record, indent=2) + "\n", encoding="ascii")


def check_prepared(work, original):
    path = work / "prepare.json"
    require(path.is_file() and json.loads(path.read_bytes()) == original, "prepared files mismatch")


def signing_record(original, signed):
    # Only the executable changes. Preserve the hash of the sealed input as well.
    return {"original_executable": original["executable"],
            "files": {**original, "executable": digest(signed)}}


def check_signed(work, original):
    check_prepared(work, original)
    record = signing_record(original, work / "LiveMix.signed")
    path = work / "signed.json"
    require(path.is_file() and json.loads(path.read_bytes()) == record, "signed files mismatch")
    return record


def check_image(image, manifest, sparkle, public):
    require({p.name for p in image.iterdir() if not p.name.startswith(".")} == {"LiveMix.app", "Applications"}
            and os.readlink(image / "Applications") == "/Applications", "DMG contents or shortcut")
    app = image / "LiveMix.app"
    require(app.is_dir() and not app.is_symlink(), "DMG app")
    contents = app / "Contents"
    verify(app)
    if public:
        check_requirements(designated(app))
    manifest.check_app(contents, sparkle)
    manifest.check_seal(contents / "_CodeSignature/CodeResources")
    notices(contents, sparkle)
    return app_fingerprints(contents)


def install_signed_main(work, manifest, sparkle, public):
    image = work / "image"
    app = image / "LiveMix.app"
    require(not image.is_symlink() and not app.is_symlink(), "unexpected stage link")
    check_links(app)
    before = check_image(image, manifest, sparkle, False)
    main = app / "Contents" / MAIN
    signed = work / "LiveMix.signed"
    require(signed.is_file() and not signed.is_symlink(), "signed main required")
    handoff = check_signed(work, before)
    signed.chmod(0o755)
    signed.replace(main)
    require(check_image(image, manifest, sparkle, public) == handoff["files"], "signed handoff mismatch")
    return handoff


def make_dmg(work, filename, manifest, sparkle, public, expected):
    dmg = work / filename
    mount = work / "mount"
    mount.mkdir()
    try:
        run("hdiutil", "create", "-srcfolder", work / "image", "-volname", "LiveMix",
            "-fs", "HFS+", "-format", "UDZO", dmg)
        run("hdiutil", "attach", "-readonly", "-nobrowse", "-noautoopen", "-mountpoint", mount, dmg)
        try:
            require(os.path.ismount(mount), "DMG mount")
            require(check_image(mount, manifest, sparkle, public) == expected, "DMG app mismatch")
        finally:
            run("hdiutil", "detach", mount)
        require(not os.path.ismount(mount), "DMG detach")
    finally:
        if mount.exists() and not os.path.ismount(mount):
            mount.rmdir()
    return dmg
