"""Windows packaging step for the LiveMix Universal 2 main executable.

fill_backup_account(executable, account_file) fills an empty build in place,
invalidating its old signature. check_backup_account(executable, account_file)
is read-only and works before and after signing. Both require explicit paths,
return None on success and raise BackupAccountError to stop packaging on failure.
Neither operation signs, verifies a code signature, publishes or logs anything.

Pass the main Mach-O file (not the .app directory) and a UTF-8 JSON file with
string fields url, share, user, password. Use a fresh, empty executable, then
fill, check, sign externally and check again. Never package after an exception.
"""

import hashlib
import ipaddress
import json
from pathlib import Path
import re
import struct


class BackupAccountError(RuntimeError):
    """A packaging failure. Messages never contain account data or paths."""


# BackupServerMac.cpp, __DATA,__lm_backup. The version is part of the marker.
_MARKER = struct.pack("<12sI", b"LM.WebDAV", 1)
_CAPACITY = 4096
_SIZE = len(_MARKER) + 4 + 32 + _CAPACITY
_EMPTY = _MARKER.ljust(_SIZE, b"\0")
_SUBTYPES = {0x0100000C: 0, 0x01000007: 3}  # arm64 and x86_64 (generic)


def _valid_url(value):
    # Match WebDavBackup::validateBaseUrl, including a bracketed IPv6 host and
    # an optional trailing slash. Never accept userinfo, a path or a query.
    match = re.fullmatch(r"https://(\[[^\]]+\]|[\w.-]+)(?::([0-9]{1,5}))?/*",
                         value.strip(), re.IGNORECASE)
    if not match:
        return False
    host, port = match.groups()
    if port is not None and not 1 <= int(port) <= 65535:
        return False
    if host.startswith("["):
        if "%" in host:
            return False
        ipaddress.IPv6Address(host[1:-1])
        return True
    return "_" not in host and not host.startswith(".") and not host.endswith(".") and ".." not in host


def _unique_fields(pairs):
    fields = dict(pairs)
    if len(fields) != len(pairs):
        raise ValueError
    return fields


def _account_slot(account_file):
    try:
        obj = json.loads(Path(account_file).read_text(encoding="utf-8-sig"), object_pairs_hook=_unique_fields)
        values = [obj[name] for name in ("url", "share", "user", "password")]
        if not all(isinstance(v, str) and v and not re.search(r"[\x00-\x1f\x7f]", v) for v in values):
            raise ValueError
        url, share, user, _ = values
        if not _valid_url(url) or not share.strip().lstrip("/").strip() or not user.strip() or ":" in user:
            raise ValueError
        # Reversible representation only. SHA-256 detects damaged data.
        data = "\n".join(values).encode("utf-8").hex().encode("ascii")
    except (OSError, TypeError, KeyError, ValueError, RecursionError):
        pass
    else:
        if len(data) > _CAPACITY:
            raise BackupAccountError("Backup account exceeds the reserved space.")
        return _MARKER + struct.pack("<I", len(data)) + hashlib.sha256(data).digest() + data.ljust(_CAPACITY, b"\0")
    # Raise outside the handler so neither JSONDecodeError.doc nor OS errors
    # (which may include input paths) are chained into a packager traceback.
    raise BackupAccountError("Cannot read a valid backup account.")


def _require(condition):
    if not condition:
        raise BackupAccountError("Invalid Universal 2 executable or backup section.")


def _slice_offset(image, cpu, subtype, start, size):
    # mach_header_64, MH_EXECUTE, followed by size-checked load commands.
    _require(size >= 32 and start + size <= len(image))
    magic, arch, sub, kind, count, nbytes = struct.unpack_from("<6I", image, start)
    _require((magic, arch, sub, kind) == (0xFEEDFACF, cpu, subtype, 2))
    position = start + 32
    end = position + nbytes
    _require(end <= start + size and count <= nbytes // 8)
    slot = None
    has_code = False
    for _ in range(count):
        _require(position + 8 <= end)
        cmd, length = struct.unpack_from("<II", image, position)
        _require(length >= 8 and length % 8 == 0 and position + length <= end)
        if cmd == 0x19:  # LC_SEGMENT_64
            _require(length >= 72)
            segment, addr, vmsize, offset, filesize, _, _, sections = struct.unpack_from(
                "<16s4Q3I", image, position + 8)
            _require(length == 72 + 80 * sections and offset + filesize <= size)
            for i in range(sections):
                section = position + 72 + 80 * i
                name, parent, address, span, filepos = struct.unpack_from("<16s16sQQI", image, section)
                name = name.rstrip(b"\0")
                if name not in (b"__text", b"__lm_backup"):
                    continue
                flags, = struct.unpack_from("<I", image, section + 64)
                _require(parent == segment and flags & 0xFF == 0)  # S_REGULAR, backed by file data
                _require(span > 0 and filepos >= 32 + nbytes and offset <= filepos
                         and filepos + span <= offset + filesize and address + span <= addr + vmsize
                         and address - addr == filepos - offset)
                if name == b"__text":
                    _require(segment.rstrip(b"\0") == b"__TEXT")
                    has_code = True
                else:
                    _require(slot is None and segment.rstrip(b"\0") == b"__DATA" and span == _SIZE)
                    slot = start + filepos
        position += length
    _require(position == end and has_code and slot is not None and image.startswith(_MARKER, slot))
    return slot


def _offsets(image):
    _require(len(image) >= 8)
    magic, count = struct.unpack_from(">II", image)
    _require(magic in (0xCAFEBABE, 0xCAFEBABF) and count == 2)
    entry = struct.Struct(">5I" if magic == 0xCAFEBABE else ">IIQQII")
    table_end = 8 + count * entry.size
    _require(len(image) >= table_end and image.count(_MARKER) == 2)
    slices = [entry.unpack_from(image, 8 + i * entry.size) for i in range(count)]
    _require({s[0]: s[1] & 0x00FFFFFF for s in slices} == _SUBTYPES)
    offsets = []
    previous_end = table_end
    for cpu, sub, start, size, alignment, *_ in sorted(slices, key=lambda s: s[2]):
        _require(start >= previous_end and alignment < 64 and start % (1 << alignment) == 0)
        offsets.append(_slice_offset(image, cpu, sub, start, size))
        previous_end = start + size
    return offsets


def _verify(image, expected):
    for pos in _offsets(image):
        if image[pos:pos + _SIZE] != expected:
            raise BackupAccountError("Backup account mismatch in one or both slices.")


def fill_backup_account(executable, account_file):
    """Fill and re-read both empty slots. A partially filled or previously used file is rejected."""
    slot = _account_slot(account_file)
    try:
        with Path(executable).open("r+b") as stream:
            image = stream.read()
            positions = _offsets(image)
            if any(image[p:p + _SIZE] != _EMPTY for p in positions):
                raise BackupAccountError("Backup account slots are not empty.")
            del image
            for pos in positions:
                stream.seek(pos)
                stream.write(slot)
            stream.seek(0)
            _verify(stream.read(), slot)
        return
    except (OSError, TypeError, ValueError):
        pass
    raise BackupAccountError("Cannot fill the main executable.")


def check_backup_account(executable, account_file):
    """Verify both complete slots against the given account without changing the file."""
    slot = _account_slot(account_file)
    try:
        _verify(Path(executable).read_bytes(), slot)
        return
    except (OSError, TypeError, ValueError):
        pass
    raise BackupAccountError("Cannot read the main executable.")
