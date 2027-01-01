"""Local macOS packaging checks. Run python -B -m unittest tools.test_release_mac."""

import base64
import hashlib
import json
from pathlib import Path
import plistlib
import subprocess
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET

from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey

from tools import livemix_macos_bundle as bundle
from tools import release_mac as mac


def encoded(data):
    return base64.b64encode(data).decode("ascii")


class CommandLineTests(unittest.TestCase):
    def test_parser_errors_hide_argument_values(self):
        tool = [sys.executable, "-B", mac.__file__]
        fake = r"C:\Test Folder\PrivateTestValue"
        verify = ["verify", "--mode", "development", "--version", "0.35.1",
                  "--work", "unused", "--sha256", "0"*64]
        for args in (["--key", fake, *verify], [*verify, "--account-file", fake],
                     [*verify, "--key=" + fake], ["sign", "--mode", fake]):
            with self.subTest(args=args):
                result = subprocess.run([*tool, *args], capture_output=True)
                self.assertEqual(result.returncode, 2)
                self.assertEqual(result.stdout, b"")
                self.assertEqual(result.stderr.strip(), b"Invalid arguments. Use --help for usage.")
        help_text = subprocess.run([*tool, "appcast", "--help"], capture_output=True, check=True)
        self.assertIn(b"--notes", help_text.stdout)
        self.assertEqual(help_text.stderr, b"")


class MacReleaseTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.work = Path(tmp.name)
        self.release = mac.Release("development", "0.35.1", "0.35.1.1", "http://127.0.0.1:18765")
        self.public = mac.Release("public", "0.35.1", "0.35.1.1")
        self.data = b"local test payload"
        self.sha = hashlib.sha256(self.data).hexdigest()
        private = Ed25519PrivateKey.generate()
        self.key = encoded(private.public_key().public_bytes_raw())
        self.seed = self.work / "test-key"
        self.seed.write_text(encoded(private.private_bytes_raw()), encoding="ascii")

    def xml(self, notes=None):
        mac.write_appcast(self.work, self.release, self.data, self.key, self.seed, self.sha, notes)
        return (self.work / mac.APPCAST).read_bytes()

    def verify(self, xml):
        mac.verify_appcast(xml, self.release, self.data, self.key, self.sha)

    def test_local_feed_and_mac_only_rebuild(self):
        xml = self.xml()
        self.verify(xml)
        item = ET.fromstring(xml).find("channel/item")
        self.assertIsNone(item.find("description"))
        self.assertEqual(item.findtext(mac.SP + "shortVersionString"), "0.35.1")
        self.assertEqual(item.findtext(mac.SP + "version"), "0.35.1.1")
        self.assertEqual(item.findtext(mac.SP + "minimumSystemVersion"), "13.0")
        self.assertEqual(item.find("enclosure").get("url"), "http://127.0.0.1:18765/LiveMix-Mac-0.35.1.dmg")
        with self.assertRaises(mac.PackError):
            mac.verify_appcast(xml, self.public, self.data, self.key, self.sha)
        with self.assertRaises(mac.PackError):
            mac.verify_appcast(xml, self.release, self.data, self.key, "0"*64)

    def test_optional_html_notes(self):
        plain = self.xml()
        fragment = ('<h2>테스트 · Test · テスト</h2>\n'
                    '<a href="https://example.invalid/?a=1&amp;b=2">링크</a><code>]]></code>')
        notes = self.work / "notes.html"
        notes.write_bytes(fragment.encode("utf-8"))
        xml = self.xml(notes)
        self.verify(xml)
        self.assertIn(b"<description><![CDATA[", xml)
        item = ET.fromstring(xml).find("channel/item")
        html = item.findtext("description")
        self.assertIn('<meta charset="utf-8">', html)
        self.assertEqual(html.split("<body>")[1].split("</body>")[0], fragment)
        self.assertEqual(item.find("enclosure").attrib, ET.fromstring(plain).find("channel/item/enclosure").attrib)
        with self.assertRaises(mac.PackError):
            self.verify(xml.replace(b"</item>", b"<enclosure/></item>"))
        self.assertEqual(self.xml(), plain)

    def test_sign_rejects_mixed_files_before_accessing_signer_or_account(self):
        inputs = [self.work / name for name in ("LiveMix", "Info.plist", "CodeResources")]
        for path in inputs:
            path.write_bytes(path.name.encode())
        bundle.write_record(self.work / "prepare.json", bundle.fingerprints(*inputs))
        missing = self.work / "not-used"
        for path in inputs:
            with self.subTest(file=path.name):
                original = path.read_bytes()
                path.write_bytes(original + b" other build")
                with self.assertRaisesRegex(mac.PackError, "prepared files mismatch"):
                    mac.sign_main(self.work, missing, missing, missing, self.public, self.key)
                path.write_bytes(original)

    def test_signed_handoff_is_bound_to_original_main(self):
        original = {"executable": hashlib.sha256(b"build B").hexdigest(),
                    "plist": self.sha, "resources": self.sha}
        signed = self.work / "LiveMix.signed"
        signed.write_bytes(b"signed B")
        bundle.write_record(self.work / "prepare.json", original)
        record = bundle.signing_record(original, signed)
        bundle.write_record(self.work / "signed.json", record)
        self.assertEqual(bundle.check_signed(self.work, original), record)
        self.assertEqual(record["original_executable"], original["executable"])
        self.assertEqual(record["files"]["executable"], bundle.digest(signed))
        signed.write_bytes(b"signed A")
        with self.assertRaisesRegex(mac.PackError, "signed files mismatch"):
            bundle.check_signed(self.work, original)
        other = {**original, "executable": hashlib.sha256(b"build A").hexdigest()}
        bundle.write_record(self.work / "signed.json", bundle.signing_record(other, signed))
        with self.assertRaisesRegex(mac.PackError, "signed files mismatch"):
            bundle.check_signed(self.work, original)

    def test_bad_enclosure_and_versions(self):
        xml = self.xml()
        for field, wrong in [("url", "http://127.0.0.1:18765/another.dmg"),
                             ("length", str(len(self.data) + 1)), (mac.SP + "edSignature", encoded(bytes(64)))]:
            with self.subTest(field=field), self.assertRaises(mac.PackError):
                root = ET.fromstring(xml)
                root.find("channel/item/enclosure").set(field, wrong)
                self.verify(ET.tostring(root))
        for field in ("version", "shortVersionString", "minimumSystemVersion"):
            with self.subTest(field=field), self.assertRaises(mac.PackError):
                root = ET.fromstring(xml)
                root.find("channel/item/" + mac.SP + field).text = "0.35.2"
                self.verify(ET.tostring(root))
        changed = b"X" + self.data[1:]
        with self.assertRaisesRegex(mac.PackError, "signature"):
            mac.verify_appcast(xml, self.release, changed, self.key, hashlib.sha256(changed).hexdigest())

    def test_single_item_and_enclosure(self):
        xml = self.xml()
        for path, child in [(".", "channel"), ("channel", "item"), ("channel/item", "enclosure"),
                            ("channel", "enclosure"), ("channel/item", mac.SP + "version")]:
            with self.subTest(child=child), self.assertRaises(mac.PackError):
                root = ET.fromstring(xml)
                ET.SubElement(root.find(path), child)
                self.verify(ET.tostring(root))

    def test_explicit_feed_and_origin(self):
        self.assertEqual(self.public.url, "https://github.com/dnakrhs2-crypto/livemix/releases/download/"
                         "livemix-mac-v0.35.1/LiveMix-Mac-0.35.1.dmg")
        self.assertEqual(self.public.feed, "https://github.com/dnakrhs2-crypto/livemix/releases/download/"
                         "livemix-mac-feed/appcast-mac.xml")
        for mode, base in [("public", self.release.local_base), ("development", mac.DOWNLOAD)]:
            with self.assertRaises(mac.PackError):
                mac.Release(mode, "0.35.1", "0.35.1", base)
        with self.assertRaises(mac.PackError):
            mac.Release("development", "0.35.1", "0.35.2.1")

    def test_exact_public_requirements(self):
        expected = 'identifier "com.gomtwigim.LiveMix" and certificate root = H"be388fa7995d0b8e299517452a156368f1e93683"'
        ok = {"arm64": expected, "x86_64": expected}
        bundle.check_requirements(ok)
        for cpu in ok:
            with self.subTest(cpu=cpu), self.assertRaises(mac.PackError):
                bundle.check_requirements({**ok, cpu: expected + " or true"})
        with self.assertRaises(mac.PackError):
            bundle.check_requirements({"arm64": expected})

    def test_both_slice_settings_and_disabled_development(self):
        info = {"SUFeedURL": self.public.feed, "SUPublicEDKey": self.key,
                "SUEnableAutomaticChecks": False, "SUAllowsAutomaticUpdates": False}
        data = ("\0" + self.public.feed + "\0" + self.key + "\0").encode()
        good = [("arm64", data), ("x86_64", data)]
        mac.check_updates(info, good, self.public, self.key)
        for missing in (self.public.feed, self.key):
            with self.subTest(missing=missing), self.assertRaises(mac.PackError):
                mac.check_updates(info, [good[0], ("x86_64", data.replace(missing.encode(), b""))],
                                  self.public, self.key)
        with self.assertRaises(mac.PackError):
            mac.check_updates({**info, "SUFeedURL": self.release.feed}, good, self.public, self.key)
        off = mac.Release("development", "0.35.1", "0.35.1")
        mac.check_updates({}, [("arm64", b""), ("x86_64", b"")], off, "")
        with self.assertRaises(mac.PackError):
            mac.check_updates({}, good, off, "")

    def test_wrong_key_cannot_create_appcast(self):
        other = Ed25519PrivateKey.generate().public_key()
        with self.assertRaises(mac.PackError):
            mac.write_appcast(self.work, self.release, self.data, encoded(other.public_bytes_raw()),
                              self.seed, self.sha)
        self.assertFalse((self.work / mac.APPCAST).exists())

    def test_loader_paths(self):
        path = "@executable_path/../Frameworks"
        lib = "@rpath/" + bundle.LAME
        text = (f" platform 1\n minos 13.0\n name /usr/lib/libSystem.B.dylib (offset 24)\n"
                f" name {lib} (offset 24)\n path {path} (offset 12)\n")
        bundle.check_loads(text, {lib}, {path}, "13.0")
        for bad in [text.replace(lib, "/tmp/build/lib.dylib"), text + " path /tmp/build (offset 12)\n",
                    text.replace("13.0", "14.0")]:
            with self.assertRaises(mac.PackError):
                bundle.check_loads(bad, {lib}, {path}, "13.0")

    def test_bundle_identity_and_raw_manifest_stamp(self):
        entries = {}
        files = {}
        codes = ("G176", "GAtl", "Gbbt", "GDns", "GEQP", "GLA2", "GLim", "GPC3", "GPDS", "Gpq4", "GTm3")
        for name, code in zip(sorted(bundle.G_IDS), codes, strict=True):
            entry = {"identifier": "com.studiofx." + name.replace("-", "").lower(),
                     "cid": "ABCDEF019182FAEB" + ("Stfx" + code).encode().hex().upper(),
                     "slices": dict.fromkeys(bundle.CPUS)}
            entries[name + ".vst3"] = entry
            for part in ("Info.plist", "MacOS/" + name, "PkgInfo", "Resources/moduleinfo.json",
                         "_CodeSignature/CodeResources"):
                files[f"VST3/{name}.vst3/Contents/{part}"] = {}
        path = self.work / "manifest.json"
        doc = {"destination": "LiveMix.app/Contents/PlugIns/VST3", "files": files, "bundles": entries}
        path.write_bytes(json.dumps(doc).encode())
        first = bundle.Manifest(path)
        path.write_bytes(path.read_bytes() + b"\r\n")
        second = bundle.Manifest(path)
        self.assertNotEqual(first.id, second.id)
        self.assertEqual(json.loads(second.stamp), {"schema": 1, "id": hashlib.sha256(path.read_bytes()).hexdigest()})
        seal = self.work / "CodeResources"
        sealed = {"PlugIns/VST3/" + n: {"cdhash": bytes(20)} for n in entries}
        sealed["Resources/bundled_plugins.json"] = {"hash2": hashlib.sha256(second.stamp).digest()}
        seal.write_bytes(plistlib.dumps({"files2": sealed}))
        second.check_seal(seal)
        with self.assertRaises(mac.PackError):
            first.check_seal(seal)
        del sealed["PlugIns/VST3/G-Atlas.vst3"]
        seal.write_bytes(plistlib.dumps({"files2": sealed}))
        with self.assertRaises(mac.PackError):
            second.check_seal(seal)
        entries["G-Atlas.vst3"]["cid"] = entries["G-ProQ4.vst3"]["cid"]
        path.write_bytes(json.dumps(doc).encode())
        with self.assertRaises(mac.PackError):
            bundle.Manifest(path)
        del entries["G-Atlas.vst3"]
        path.write_bytes(json.dumps(doc).encode())
        with self.assertRaises(mac.PackError):
            bundle.Manifest(path)


if __name__ == "__main__":
    unittest.main()
