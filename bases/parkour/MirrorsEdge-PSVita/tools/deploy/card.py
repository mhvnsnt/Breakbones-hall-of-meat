"""The memory card of the console as a drive of this PC (the USB mode of VitaShell). install.py --drive uses it.

A read after a write must come from the card, not from the memory of Windows. So files are written through, flushed, and
read back without the cache. The same works on a plain folder, to rehearse an install: a folder is never ejected.
"""
import ctypes
import hashlib
import mmap
import os
import re
import shutil
import sys
import time
import uuid
from pathlib import Path

from release import EBOOT, Refused

BLOCK = 1 << 20
WINDOWS = os.name == "nt"
REMOVABLE = 2
MARGIN = 200 << 20  # bytes that stay free


def kernel():
    k = ctypes.WinDLL("kernel32", use_last_error=True)
    k.CreateFileW.restype = ctypes.c_void_p
    k.CreateFileW.argtypes = [ctypes.c_wchar_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p]
    k.ReadFile.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint32, ctypes.c_void_p, ctypes.c_void_p]
    k.DeviceIoControl.argtypes = [ctypes.c_void_p, ctypes.c_uint32, ctypes.c_void_p, ctypes.c_uint32, ctypes.c_void_p, ctypes.c_uint32,
                                  ctypes.c_void_p, ctypes.c_void_p]
    k.CloseHandle.argtypes = k.FlushFileBuffers.argtypes = [ctypes.c_void_p]
    return k


def opened(k, path, access, share, flags):
    handle = k.CreateFileW(str(path), access, share, None, 3, flags, None)  # OPEN_EXISTING
    if handle == ctypes.c_void_p(-1).value:
        raise ctypes.WinError(ctypes.get_last_error())
    return handle


def pieces(path):
    """The bytes of a file as the card holds them."""
    if not WINDOWS:
        with open(path, "rb") as f:
            os.fsync(f.fileno())
            if sys.platform == "darwin":
                import fcntl
                fcntl.fcntl(f.fileno(), fcntl.F_NOCACHE, 1)
            else:
                os.posix_fadvise(f.fileno(), 0, 0, os.POSIX_FADV_DONTNEED)
            while piece := f.read(BLOCK):
                yield piece
        return
    k = kernel()
    handle = opened(k, path, 0x80000000, 1, 0x20000000 | 0x08000000)  # GENERIC_READ, no buffering, in sequence
    room = mmap.mmap(-1, BLOCK)  # starts at a page, as an unbuffered read asks
    view = (ctypes.c_char * BLOCK).from_buffer(room)
    try:
        count = ctypes.c_uint32()
        while True:
            if not k.ReadFile(handle, view, BLOCK, ctypes.byref(count), None):
                raise ctypes.WinError(ctypes.get_last_error())
            if not count.value:
                return
            yield room[:count.value]
    finally:
        k.CloseHandle(handle)
        del view
        room.close()


def sha256(path):
    sha = hashlib.sha256()
    for piece in pieces(path):
        sha.update(piece)
    return sha.hexdigest()


def write(path, data):
    """Write a file whole and read it back from the card."""
    with open(path, "wb") as f:
        f.write(data)
        f.flush()
        os.fsync(f.fileno())
    if sha256(path) != hashlib.sha256(data).hexdigest():
        raise Refused(f"read-back differs: {path}")


def drive_type(letter):
    return ctypes.windll.kernel32.GetDriveTypeW(letter + ":\\") if WINDOWS else None


def root_of(name, app, data):
    """The folder that stands for the partition of the console: a drive "X:", or a plain folder for a rehearsal.
    app, data: the folders of the game below it. Another drive than the card of this console is refused."""
    letter = re.fullmatch(r"([A-Za-z]):[\\/]?", name)
    if letter:
        if not WINDOWS:
            raise Refused("a drive letter works with the Python of Windows only")
        if letter[1].upper() == os.environ.get("SystemDrive", "C:")[0].upper() or drive_type(letter[1]) != REMOVABLE:
            raise Refused(f"{name} is not a removable drive")
        root = Path(letter[1].upper() + ":\\")
    else:
        root = Path(name).resolve()
        if root == Path(root.anchor):
            raise Refused(f"{name}: name a drive as X:")
    for folder, inside in ((app, EBOOT), (app, "sce_sys/param.sfo"), (data, "")):
        if not (root / folder / inside).exists():
            raise Refused(f"{name} does not hold {folder}/{inside}: this is not the card with the game")
    title = app.rpartition("/")[2].encode()
    if title not in (root / app / "sce_sys/param.sfo").read_bytes():
        raise Refused(f"{name}: {app} is not the app {title.decode()}")
    return root, letter[1].upper() if letter else None


def check_room(root, needed):
    free = shutil.disk_usage(root).free
    if free < needed + MARGIN:
        raise Refused(f"{free / 1e6:.0f} MB free on the card, {needed / 1e6:.0f} MB to write")


def disk_number(k, path):
    """The number Windows gives the disk behind a drive or a disk path, or nothing."""
    try:
        handle = opened(k, path, 0, 3, 0)  # no access: a question to the driver only
    except OSError:
        return None
    try:
        answer, count = (ctypes.c_uint32 * 3)(), ctypes.c_uint32()  # type, number, partition
        done = k.DeviceIoControl(handle, 0x002D1080, None, 0, answer, 12, ctypes.byref(count), None)  # IOCTL_STORAGE_GET_DEVICE_NUMBER
        return (answer[0], answer[1]) if done else None
    finally:
        k.CloseHandle(handle)


def usb_device(k, letter):
    """The USB device that shows this drive, as a node of the device tree, or nothing."""
    cm, node = ctypes.WinDLL("cfgmgr32"), ctypes.c_uint32()
    disks = uuid.UUID("53f56307-b6bf-11d0-94f2-00a0c91efb8b").bytes_le  # GUID_DEVINTERFACE_DISK
    instance_id = uuid.UUID("78c34fc8-104a-4aca-9ea4-524d52996e57").bytes_le + (256).to_bytes(4, "little")  # DEVPKEY_Device_InstanceId
    size = ctypes.c_uint32()
    wanted = disk_number(k, f"\\\\.\\{letter}:")
    if not wanted or cm.CM_Get_Device_Interface_List_SizeW(ctypes.byref(size), disks, None, 0):
        return None
    paths = ctypes.create_unicode_buffer(size.value)
    if cm.CM_Get_Device_Interface_ListW(disks, None, paths, size, 0):
        return None
    for path in filter(None, paths[:].split("\0")):
        if disk_number(k, path) != wanted:
            continue
        name, kind, size = ctypes.create_unicode_buffer(400), ctypes.c_uint32(), ctypes.c_uint32(800)
        if (cm.CM_Get_Device_Interface_PropertyW(path, instance_id, ctypes.byref(kind), name, ctypes.byref(size), 0)
                or cm.CM_Locate_DevNodeW(ctypes.byref(node), name, 0) or cm.CM_Get_Parent(ctypes.byref(node), node, 0)
                or cm.CM_Get_Device_IDW(node, name, 400, 0)):
            return None
        return node if name.value.upper().startswith("USB\\") else None
    return None


def eject(letter):
    """Flush the drive and take its USB device off, as "Safely remove" does. Returns what the person must still do, or nothing.
    The console answers IOCTL_STORAGE_EJECT_MEDIA with an error, so the device is asked to leave and not its medium."""
    k = kernel()
    count = ctypes.c_uint32()
    try:
        handle = opened(k, f"\\\\.\\{letter}:", 0xC0000000, 3, 0)  # read and write, shared
    except OSError as e:
        return f"cannot open the drive ({e}): eject {letter}: by hand before the cable leaves"
    try:
        if not k.FlushFileBuffers(handle):
            return f"Windows did not write everything: eject {letter}: by hand before the cable leaves"
        for _ in range(30):  # something still reads the drive for a moment after a long copy: seen once in three
            if k.DeviceIoControl(handle, 0x00090018, None, 0, None, 0, ctypes.byref(count), None):  # FSCTL_LOCK_VOLUME
                break
            time.sleep(1)
        else:
            return f"a program still uses the drive: close its windows and eject {letter}: by hand"
    finally:
        k.CloseHandle(handle)  # gives the lock back: Windows itself closes the volume below
    device = usb_device(k, letter)
    if device is None:
        return f"the USB device of the drive was not found: eject {letter}: by hand"
    veto, who = ctypes.c_uint32(), ctypes.create_unicode_buffer(260)
    for _ in range(5):  # a virus scan or a window may hold it for a moment
        error = ctypes.WinDLL("cfgmgr32").CM_Request_Device_EjectW(device, ctypes.byref(veto), who, 260, 0)
        if not error and not veto.value:
            break
        time.sleep(1)
    else:
        return f"Windows did not eject the drive (error {error}, refused by {veto.value} {who.value}): eject {letter}: by hand"
    for _ in range(50):
        if drive_type(letter) == 1:  # no such drive
            return None
        time.sleep(.1)
    return f"{letter}: is still shown: eject it by hand"


def copy_pack(source, path, expected):
    """Continue a verified prefix, flush, and read back before publishing a pack."""
    partial = path.with_name(path.name + ".part")
    if partial.is_symlink() or path.is_symlink():
        raise Refused("archive path is a link: " + str(path))
    with source.open("rb") as src:
        copied = 0
        if partial.is_file():
            for chunk in pieces(partial):
                if src.read(len(chunk)) != chunk:
                    break
                copied += len(chunk)
            src.seek(copied)
        if copied:
            print(f"resuming {path.name} at byte {copied}", flush=True)
        with partial.open("r+b" if partial.exists() else "xb") as dst:
            dst.truncate(copied)
            dst.seek(copied)
            while chunk := src.read(BLOCK):
                dst.write(chunk)
            dst.flush()
            os.fsync(dst.fileno())
    if sha256(partial) != expected:
        raise Refused(f"read-back differs: {path.name}")
    partial.replace(path)
