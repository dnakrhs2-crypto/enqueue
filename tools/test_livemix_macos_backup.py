"""Temporary files only. Synthetic Mach-O images keep this test independent of the Mac build."""

import contextlib
import hashlib
import io
import json
from pathlib import Path
import struct
import tempfile
import traceback
import unittest

if __package__:
    from . import livemix_macos_backup as backup
else:
    import livemix_macos_backup as backup


ARM64 = 0x0100000C
X86_64 = 0x01000007
MARKER = struct.pack("<12sI", b"LM.WebDAV", 1)
EMPTY = MARKER + bytes(4 + 32 + 4096)
SLICE_SIZE = 16384
DATA = 4096


def thin(cpu, subtype):
    def segment(name, section, start, size, pos, length):
        return (struct.pack("<II16sQQQQIIII", 0x19, 152, name, start, size, start, size, 7, 3, 1, 0)
                + struct.pack("<16s16sQQI28x", section, name, pos, length, pos))

    header = struct.pack("<8I", 0xFEEDFACF, cpu, subtype, 2, 2, 304, 0, 0)
    commands = (segment(b"__TEXT", b"__text", 0, DATA, 512, 64)
                + segment(b"__DATA", b"__lm_backup", DATA, SLICE_SIZE - DATA, DATA, len(EMPTY)))
    return ((header + commands).ljust(DATA, b"\0") + EMPTY).ljust(SLICE_SIZE, b"\0")


def universal(wide=False):
    arches = [(X86_64, 3), (ARM64, 0)]
    table = struct.pack(">II", 0xCAFEBABF if wide else 0xCAFEBABE, len(arches))
    for i, (cpu, subtype) in enumerate(arches, 1):
        table += struct.pack(">IIQQI4x" if wide else ">5I", cpu, subtype, SLICE_SIZE * i, SLICE_SIZE, 14)
    return table.ljust(SLICE_SIZE, b"\0") + b"".join(thin(*arch) for arch in arches)


class BackupAccountTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.exe = Path(temp.name) / "LiveMix"
        self.account = self.exe.with_name("private-input.json")
        self.fields = dict(url="https://nas.example.invalid:5006/", share="/backup space",
                           user="demo-account", password="fake 한글!: +")
        self.account.write_text(json.dumps(self.fields, ensure_ascii=False), encoding="utf-8-sig")
        self.exe.write_bytes(universal())

    def reject(self, fn):
        original = self.exe.read_bytes()
        with self.assertRaises(backup.BackupAccountError):
            fn(self.exe, self.account)
        self.assertTrue(self.exe.read_bytes() == original)

    def test_fill_both_slices_and_verify_without_writing(self):
        for wide in (False, True):
            before = universal(wide)
            self.exe.write_bytes(before)
            self.reject(backup.check_backup_account)
            self.assertIsNone(backup.fill_backup_account(self.exe, self.account))
            data = "\n".join(self.fields.values()).encode().hex().encode()
            slot = MARKER + struct.pack("<I", len(data)) + hashlib.sha256(data).digest() + data.ljust(4096, b"\0")
            expected = before.replace(EMPTY, slot)
            self.assertTrue(self.exe.read_bytes() == expected and expected.count(slot) == 2)
            self.assertTrue(all(v.encode() not in expected for v in self.fields.values()))
            self.assertIsNone(backup.check_backup_account(self.exe, self.account))
            self.assertTrue(self.exe.read_bytes() == expected)
            self.reject(backup.fill_backup_account)

    def test_reject_thin_duplicate_cpu_mismatched_header_and_invalid_ranges(self):
        data = universal()
        for pos, change in ((4, b"\0\0\0\1"), (28, struct.pack(">I", X86_64)),
                            (SLICE_SIZE + 4, struct.pack("<I", ARM64)),
                            (SLICE_SIZE + 12, struct.pack("<I", 6)),  # MH_DYLIB
                            (36, struct.pack(">I", SLICE_SIZE)),     # overlapping slices
                            (40, struct.pack(">I", SLICE_SIZE + 1)),
                            (SLICE_SIZE + 32 + 152 + 72 + 48, struct.pack("<I", SLICE_SIZE - 1))):
            self.exe.write_bytes(data[:pos] + change + data[pos+len(change):])
            self.reject(backup.fill_backup_account)
            self.reject(backup.check_backup_account)
        self.exe.write_bytes(thin(ARM64, 0))
        self.reject(backup.fill_backup_account)
        specialized = bytearray(data)
        struct.pack_into(">I", specialized, 12, 8)  # x86_64h in both the table and the Mach header
        struct.pack_into("<I", specialized, SLICE_SIZE + 8, 8)
        self.exe.write_bytes(specialized)
        self.reject(backup.fill_backup_account)

    def test_missing_duplicate_and_misplaced_markers(self):
        data = universal()
        missing = data.replace(MARKER, bytes(len(MARKER)), 1)
        for broken in (missing, data + MARKER, missing + MARKER, data.replace(b"__lm_backup", b"__wrong_tag")):
            self.exe.write_bytes(broken)
            self.reject(backup.fill_backup_account)

    def test_one_unfilled_slice_or_corrupt_length_content_and_padding(self):
        backup.fill_backup_account(self.exe, self.account)
        data = self.exe.read_bytes()
        pos = 2 * SLICE_SIZE + DATA
        for delta, replacement in ((0, EMPTY), (16, struct.pack("<I", 4097)), (52, b"xx"), (len(EMPTY)-1, b"!")):
            start = pos + delta
            self.exe.write_bytes(data[:start] + replacement + data[start + len(replacement):])
            self.reject(backup.check_backup_account)
            self.reject(backup.fill_backup_account)
        self.exe.write_bytes(data)
        for name in self.fields:
            changed = dict(self.fields)
            changed[name] = "https://other.invalid" if name == "url" else "different"
            self.account.write_text(json.dumps(changed), encoding="utf-8")
            self.reject(backup.check_backup_account)

    def test_invalid_input_and_failures_disclose_nothing(self):
        capture = io.StringIO()
        with contextlib.redirect_stdout(capture), contextlib.redirect_stderr(capture):
            valid = json.dumps(self.fields).encode()
            inputs = [None, b"\xff", b"{", b"[]", b"{}", b'{"user": "other", ' + valid[1:]]
            for key, bad in (("url", "http://127.0.0.1"), ("url", "https://host.invalid:70000"),
                             ("url", "https://host.invalid/path"), ("url", "https://[wrong]"),
                             ("share", "///"), ("user", " "), ("password", ""), ("password", None),
                             ("password", "x\0y"), ("password", "z"*2049)):
                inputs.append(json.dumps(dict(self.fields, **{key: bad})).encode())
            inputs.extend([valid[:-1], valid])
            for raw in inputs:
                if raw is None:
                    self.account.unlink()
                else:
                    self.account.write_bytes(raw)
                for fn in (backup.check_backup_account, backup.fill_backup_account):
                    path = self.account.with_name("private-exe") if raw == valid else self.exe
                    try:
                        fn(path, self.account)
                    except backup.BackupAccountError as error:
                        self.assertTrue(error.__context__ is None)
                        trace = traceback.format_exc()
                        self.assertTrue(all(v not in trace for v in
                                            (*self.fields.values(), self.fields["password"].encode().hex(),
                                             "private-input", "private-exe", json.dumps(self.fields))))
                    else:
                        self.fail("invalid input accepted")
            self.assertTrue(self.exe.read_bytes() == universal())
            backup.fill_backup_account(self.exe, self.account)
            backup.check_backup_account(self.exe, self.account)
        self.assertFalse(capture.getvalue())


if __name__ == "__main__":
    unittest.main()
