"""Offline LiveMix packaging. Python 3.11+, macOS and Windows.

Mac prepare -> Windows sign -> Mac dmg -> Windows appcast / verify.
Send LiveMix, Info.plist, CodeResources and prepare.json to Windows for signing.
Return LiveMix.signed and signed.json. Keep the Windows inputs and outputs
for appcast, which also needs the DMG and dmg.json from the Mac.
"""

import argparse
import base64
from dataclasses import dataclass
import hashlib
import json
from pathlib import Path
import re
import shutil
import sys
import tempfile
import xml.etree.ElementTree as ET

if __name__ == "__main__" and not __package__:
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from tools import livemix_macos_bundle as bundle
from tools.livemix_macos_bundle import PackError, digest, require

DOWNLOAD = "https://github.com/dnakrhs2-crypto/livemix/releases/download"
APPCAST = "appcast-mac.xml"
PUBLIC_FEED = f"{DOWNLOAD}/livemix-mac-feed/{APPCAST}"
NS = "http://www.andymatuschak.org/xml-namespaces/sparkle"
ET.register_namespace("sparkle", NS)
SP = "{" + NS + "}"
RCODESIGN_SHA = "4763d9e8a66a01a5cff91ad77071ec8a7032f2ebd103ba78fccddab397bb5dea"


@dataclass(frozen=True)
class Release:
    mode: str
    version: str
    build: str
    local_base: str = ""

    def __post_init__(self):
        require(self.mode in ("public", "development"), "choose public or development")
        require(re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", self.version)
                and re.fullmatch(re.escape(self.version) + r"(?:\.[0-9]+)?", self.build),
                "invalid display or build version")
        if self.local_base:
            match = re.fullmatch(r"http://(?:127\.0\.0\.1|localhost):([0-9]{1,5})", self.local_base)
            require(not self.public and match and 0 < int(match[1]) <= 65535, "invalid local origin")

    @property
    def public(self):
        return self.mode == "public"

    @property
    def feed(self):
        if self.public:
            return PUBLIC_FEED
        return f"{self.local_base}/{APPCAST}" if self.local_base else ""

    @property
    def filename(self):
        return f"LiveMix-Mac-{self.version}.dmg"

    @property
    def url(self):
        if self.public:
            return f"{DOWNLOAD}/livemix-mac-v{self.version}/{self.filename}"
        require(self.local_base, "development appcast needs --local-base")
        return f"{self.local_base}/{self.filename}"


def decode(value, length):
    try:
        raw = base64.b64decode(value, validate=True)
    except ValueError:
        raise PackError("invalid Base64") from None
    require(len(raw) == length and base64.b64encode(raw).decode() == value, "invalid Ed25519 data")
    return raw


def public_key(path):
    require(path, "--public-key-file required")
    value = path.read_text(encoding="ascii").strip()
    decode(value, 32)
    return value


def check_updates(info, slices, release, key):
    """Check the shared settings and both Mach-O slices independently."""
    feed = release.feed
    require(bool(feed) == bool(key), "feed and public key must be supplied together")
    for field, expected in (("SUFeedURL", feed), ("SUPublicEDKey", key)):
        require(info.get(field, "") == expected, f"Info.plist {field} mismatch")
    if feed:
        require(info.get("SUEnableAutomaticChecks") is False and info.get("SUAllowsAutomaticUpdates") is False,
                "Sparkle must leave automatic checks and installation to LiveMix")
    for cpu, data in slices:
        if feed:
            for expected in (feed, key):
                literal = b"\0" + expected.encode("ascii") + b"\0"
                require(literal in data, f"{cpu} update settings mismatch")
        if not release.public:
            require(PUBLIC_FEED.encode() not in data, f"{cpu} production feed in development app")


def check_main(info, main, release, key):
    bundle.check_info(info, release.version, release.build)
    check_updates(info, bundle.main_slices(main), release, key)


def check_mac_input(app, release, key):
    contents = app / "Contents"
    bundle.check_links(app)
    check_main(bundle.read_plist(contents / "Info.plist"), contents / bundle.MAIN, release, key)
    bundle.check_desktop(contents)
    require((contents / "Frameworks" / bundle.SPARKLE).is_dir() == bool(release.feed),
            "Sparkle must match update settings")
    return bool(release.feed)


def sign_main(work, rcodesign, certificate, account_file, release, key):
    """Use the Windows-only PEM, which contains the certificate and private key."""
    original = bundle.fingerprints(work / "LiveMix", work / "Info.plist", work / "CodeResources")
    bundle.check_prepared(work, original)
    require(not release.public or account_file, "public signing needs --account-file")
    require(digest(rcodesign) == RCODESIGN_SHA, "expected rcodesign 0.29.0 for Windows x86_64")
    info = bundle.read_plist(work / "Info.plist")
    check_main(info, work / "LiveMix", release, key)
    with tempfile.TemporaryDirectory(dir=work) as tmp:
        main = Path(tmp) / "LiveMix"
        signed = Path(tmp) / "LiveMix.signed"
        shutil.copyfile(work / "LiveMix", main)
        if account_file:
            from tools.livemix_macos_backup import fill_backup_account, check_backup_account
            length = main.stat().st_size
            fill_backup_account(main, account_file)
            require(main.stat().st_size == length, "backup insertion changed executable length")
            check_backup_account(main, account_file)
        bundle.run(rcodesign.resolve(), "sign", "--config-file", "/dev/null", "--timestamp-url", "none",
                   "--pem-file", certificate.resolve(), "--binary-identifier", bundle.BUNDLE_ID,
                   "--info-plist-file", "Info.plist", "--code-resources-file", "CodeResources",
                   main, signed, cwd=work)
        if account_file:
            check_backup_account(signed, account_file)
        check_main(info, signed, release, key)
        signed.replace(work / "LiveMix.signed")
    record = bundle.signing_record(original, work / "LiveMix.signed")
    bundle.write_record(work / "signed.json", record)
    return record


def image_record(dmg, release, manifest, handoff):
    return {"mode": release.mode, "version": release.version, "build": release.build,
            "manifest": manifest.id, **handoff, "dmg": release.filename,
            "bytes": dmg.stat().st_size, "sha256": digest(dmg)}


def disk_image(work, release, manifest, sparkle, handoff):
    dmg = bundle.make_dmg(work, release.filename, manifest, sparkle, release.public, handoff["files"])
    record = image_record(dmg, release, manifest, handoff)
    bundle.write_record(work / "dmg.json", record)
    print("DMG mounted, verified and detached", record["bytes"], record["sha256"])


def verify_handoff(work, release, manifest, key, account_file):
    # Match the actual mounted image back to the files signed on Windows.
    signed = work / "LiveMix.signed"
    info = work / "Info.plist"
    resources = work / "CodeResources"
    manifest.check_seal(resources)
    original = bundle.fingerprints(work / "LiveMix", info, resources)
    handoff = bundle.check_signed(work, original)
    dmg = work / release.filename
    record = json.loads((work / "dmg.json").read_bytes())
    require(record == image_record(dmg, release, manifest, handoff), "DMG or signing handoff mismatch")
    if release.public:
        require(account_file, "public appcast needs --account-file")
        from tools.livemix_macos_backup import check_backup_account
        check_backup_account(signed, account_file)
    # A development build without Sparkle may also be used to test the local XML.
    if release.public or "Frameworks/Sparkle.framework" in bundle.read_plist(resources)["files2"]:
        check_main(bundle.read_plist(info), signed, release, key)
    else:
        bundle.check_info(bundle.read_plist(info), release.version, release.build)
    return record


def wrap_notes_for_feed(fragment):
    """Give Sparkle's HTML document explicit text and background colours."""
    return ('<html><head><meta charset="utf-8"><style>'
            'body{background:#ffffff;color:#151515;font-family:-apple-system,sans-serif;'
            'font-size:13px;margin:8px 12px;}'
            'h2{font-size:17px;margin:4px 0 8px;} li{margin:4px 0;} code{background:#f0f0f0;padding:0 3px;}'
            '</style></head><body>' + fragment + '</body></html>')


def appcast_xml(release, length, signature, notes_html=None):
    root = ET.Element("rss", version="2.0")
    channel = ET.SubElement(root, "channel")
    ET.SubElement(channel, "title").text = "LiveMix"
    item = ET.SubElement(channel, "item")
    ET.SubElement(item, "title").text = "LiveMix " + release.version
    ET.SubElement(item, SP + "version").text = release.build
    ET.SubElement(item, SP + "shortVersionString").text = release.version
    ET.SubElement(item, SP + "minimumSystemVersion").text = "13.0"
    if notes_html is not None:
        ET.SubElement(item, "description")
    ET.SubElement(item, "enclosure", {"url": release.url, "length": str(length),
                                     "type": "application/octet-stream", SP + "edSignature": signature})
    ET.indent(root)
    xml = ET.tostring(root, encoding="utf-8", xml_declaration=True) + b"\n"
    if notes_html is not None:
        # ElementTree has no CDATA node. Split literal terminators across sections.
        html = notes_html.replace("]]>", "]]]]><![CDATA[>")
        description = f"<description><![CDATA[{html}]]></description>"
        xml = xml.replace(b"<description />", description.encode("utf-8"), 1)
    return xml


def verify_appcast(xml, release, data, key, sha256):
    from cryptography.exceptions import InvalidSignature
    from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PublicKey
    require(data and hashlib.sha256(data).hexdigest() == sha256, "DMG SHA-256 mismatch")
    root = ET.fromstring(xml)
    require(root.tag == "rss" and root.get("version") == "2.0", "RSS 2.0 required")

    def one(parent, tag):
        nodes = list(root.iter(tag))
        require(len(nodes) == 1 and nodes[0] in parent, f"expected a single {tag}")
        return nodes[0]

    channel = one(root, "channel")
    item = one(channel, "item")
    descriptions = item.findall("description")
    require(len(descriptions) <= 1 and not any(len(d) for d in descriptions), "invalid item description")
    for name, expected in (("version", release.build), ("shortVersionString", release.version),
                           ("minimumSystemVersion", "13.0")):
        require(one(item, SP + name).text == expected, f"sparkle:{name} mismatch")
    enclosure = one(item, "enclosure")
    require(enclosure.get("url") == release.url, "enclosure URL mismatch")
    require(enclosure.get("length") == str(len(data)), "enclosure length mismatch")
    require(enclosure.get("type") == "application/octet-stream", "enclosure type mismatch")
    signature = decode(enclosure.get(SP + "edSignature", ""), 64)
    try:
        Ed25519PublicKey.from_public_bytes(decode(key, 32)).verify(signature, data)
    except InvalidSignature:
        raise PackError("Ed25519 signature mismatch") from None
    return item.findtext("description")


def write_appcast(work, release, data, key, key_file, sha256, notes=None):
    from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
    notes_html = wrap_notes_for_feed(notes.read_text(encoding="utf-8-sig")) if notes is not None else None
    # WinSparkle 0.9.4 generate-key writes a Base64-encoded 32-byte seed.
    private = Ed25519PrivateKey.from_private_bytes(decode(key_file.read_text(encoding="ascii").strip(), 32))
    require(private.public_key().public_bytes_raw() == decode(key, 32), "update signing key mismatch")
    signature = base64.b64encode(private.sign(data)).decode()
    xml = appcast_xml(release, len(data), signature, notes_html)
    require(verify_appcast(xml, release, data, key, sha256) == notes_html, "appcast notes mismatch")
    (work / APPCAST).write_bytes(xml)


def run(args):
    release = Release(args.mode, args.version, args.build or args.version, args.local_base)
    work = args.work.resolve()
    mac = args.command in ("prepare", "dmg")
    require(sys.platform == ("darwin" if mac else "win32"), "wrong host for this step")
    if args.command == "verify":
        verify_appcast((work / APPCAST).read_bytes(), release, (work / release.filename).read_bytes(),
                       public_key(args.public_key_file), args.sha256)
        print("Verified", APPCAST, release.filename, args.sha256)
        return
    manifest = bundle.Manifest(args.manifest)
    key = public_key(args.public_key_file) if release.feed or args.public_key_file else ""
    if mac:
        require(work.is_relative_to(Path.home() / "lm/stage/pack"), "use a new stage under ~/lm/stage/pack")
        if args.command == "prepare":
            sparkle = check_mac_input(args.app.resolve(), release, key)
            work.mkdir(parents=True)
            app = bundle.assemble(work, args.app.resolve(), args.obs.resolve(), args.sdk, args.manifest,
                                  manifest, sparkle)
            original = bundle.seal(app, manifest, sparkle)
            bundle.write_record(work / "prepare.json", original)
            print("Prepared", release.mode, release.build, "manifest", manifest.id)
        else:
            app = work / "image/LiveMix.app"
            sparkle = check_mac_input(app, release, key)
            handoff = bundle.install_signed_main(work, manifest, sparkle, release.public)
            check_mac_input(app, release, key)
            bundle.check_components(app / "Contents", sparkle)
            disk_image(work, release, manifest, sparkle, handoff)
    elif args.command == "sign":
        manifest.check_seal(work / "CodeResources")
        handoff = sign_main(work, args.rcodesign, args.certificate, args.account_file, release, key)
        print("Signed", release.mode, release.build, handoff["files"]["executable"])
    elif args.command == "appcast":
        require(release.feed, "development appcast needs --local-base")
        record = verify_handoff(work, release, manifest, key, args.account_file)
        data = (work / release.filename).read_bytes()
        write_appcast(work, release, data, key, args.key, record["sha256"], args.notes)
        verify_appcast((work / APPCAST).read_bytes(), release, data, key, record["sha256"])
        if release.public:
            print("BACKUP: verified arm64 and x86_64")
            print("GPLUGINS: 11 plugins")
        print("Verified", APPCAST, release.filename, len(data), record["sha256"])


class PackParser(argparse.ArgumentParser):
    def error(self, message):
        # argparse includes rejected values (including credential paths) in message.
        self.exit(2, "Invalid arguments. Use --help for usage.\n")


def main():
    parser = PackParser(description=__doc__)
    commands = parser.add_subparsers(required=True, dest="command")
    for name, help_text in (("prepare", "Mac: inspect and seal a fresh copy of LiveMix.app"),
                            ("sign", "Windows: fill and sign the main executable"),
                            ("dmg", "Mac: verify the returned main and create and mount the image"),
                            ("appcast", "Windows: match the image, sign it and verify the XML"),
                            ("verify", "Windows: check an existing local DMG and XML with a public key")):
        p = commands.add_parser(name, help=help_text)
        p.add_argument("--mode", choices=("development", "public"), required=True)
        p.add_argument("--version", required=True, help="CFBundleShortVersionString")
        p.add_argument("--build", help="CFBundleVersion, defaults to --version")
        p.add_argument("--work", type=Path, required=True)
        p.add_argument("--public-key-file", type=Path, help="Base64 public key for an update-enabled build")
        p.add_argument("--local-base", default="", help="development only, e.g. http://127.0.0.1:18765")
        if name != "verify":
            p.add_argument("--manifest", type=Path, required=True, help="reviewed G manifest.json")
        if name in ("sign", "appcast"):
            p.add_argument("--account-file", type=Path, help="Windows only, required for public")
        if name == "prepare":
            for option in ("--app", "--obs", "--sdk"):
                p.add_argument(option, type=Path, required=True)
        elif name == "sign":
            p.add_argument("--rcodesign", type=Path, required=True)
            p.add_argument("--certificate", type=Path, required=True, help="combined PEM, Windows only")
        elif name == "appcast":
            p.add_argument("--key", type=Path, required=True, help="WinSparkle private key, Windows only")
            p.add_argument("--notes", type=Path, help="optional UTF-8 HTML fragment for the update window")
        elif name == "verify":
            p.add_argument("--sha256", required=True, help="SHA-256 recorded on the Mac")
    args = parser.parse_args()
    try:
        run(args)
    except PackError as exc:
        sys.exit(f"Stopped: {exc}")
    except Exception as exc:
        # OS and signing exceptions may carry private paths or input values.
        sys.exit(f"Stopped during {args.command} ({type(exc).__name__})")


if __name__ == "__main__":
    main()
