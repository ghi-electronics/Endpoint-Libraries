"""In-field update, with the same API as TinyCLR (and the .NET
GHIElectronics.Endpoint.Update): installs an update package (.epu) from any
stream, a network download, a USB drive, an SD card. The package can hold the
firmware from GHI Electronics, the application, or both; endpoint-cli makes
application packages ("endpoint-cli pack app").

    from GHIElectronics.Endpoint.Update import InFieldUpdate

    update = InFieldUpdate()
    with open("/data/MyProduct-1.2.0.epu", "rb") as stream:
        update.Load(stream)
    print("Installing", update.VerifyApplication())
    update.FlashAndReset()

Load reads and checks the whole package; nothing on the board changes until
FlashAndReset. After the restart the new version must keep running for 30
seconds (and the application, if it starts at boot) or the board goes back to
the previous version by itself.
"""

import ctypes

from GHIElectronics.Endpoint.Core._errors import InvalidOperationException
from GHIElectronics.Endpoint.Core._native import native

__all__ = ["InFieldUpdate", "InFieldUpdateException"]

_CHUNK = 65536


class InFieldUpdateException(Exception):
    """The board refused an update package or could not install it. Reason is
    why: wrong-board, not-enough-space, invalid-signature (firmware not signed
    by GHI Electronics), wrong-key (application not made with this board's
    project key), older-version, firmware-too-old (the application needs newer
    firmware), wrong-base (a changed-files package for another installed
    version), corrupted, or internal."""

    def __init__(self, reason, message):
        super().__init__(message)
        self.Reason = reason


class InFieldUpdate:
    def __init__(self):
        """Raises NotImplementedException on a board without in-field update"""
        handle = native.out_handle()
        native.update_create(native.ref(handle))
        self._handle = handle
        self._firmware = None
        self._application = None
        self._loaded = False
        self.AllowOlderVersion = False
        """Accept a package older than what the board runs (False: refused)"""

    def _h(self):
        if self._handle is None:
            raise native.disposed("InFieldUpdate")
        return self._handle

    def Load(self, stream, progress=None):
        """Reads the whole package from stream (a binary file or anything with
        read(), or bytes) and checks it: for this board, enough space, signed by
        GHI Electronics (firmware), made with the project key when the board
        holds one (application), newer than what the board runs, not damaged.
        progress, if given, is called with the bytes read and the package size.
        Raises InFieldUpdateException when the package is refused."""
        self._loaded = False
        self._firmware = None
        self._application = None
        native.update_begin(self._h(), 1 if self.AllowOlderVersion else 0)
        if isinstance(stream, (bytes, bytearray, memoryview)):
            data = bytes(stream)
            chunks = (data[i:i + _CHUNK] for i in range(0, len(data), _CHUNK))
        else:
            chunks = iter(lambda: stream.read(_CHUNK), b"")
        accepted = native.out_int()
        for chunk in chunks:
            if not chunk:
                break
            native.update_write(self._h(), bytes(chunk), len(chunk), native.ref(accepted))
            if progress is not None:
                done, total = native.out_int64(), native.out_int64()
                native.update_progress(self._h(), native.ref(done), native.ref(total))
                progress(done.value, total.value)
            if not accepted.value:
                break
        ok = native.out_int()
        reason = ctypes.create_string_buffer(64)
        message = ctypes.create_string_buffer(512)
        firmware = ctypes.create_string_buffer(64)
        application = ctypes.create_string_buffer(64)
        native.update_finish(self._h(), native.ref(ok), reason, 64, message, 512, firmware, 64, application, 64)
        if not ok.value:
            raise InFieldUpdateException(reason.value.decode(), message.value.decode(errors="replace"))
        self._firmware = firmware.value.decode() or None
        self._application = application.value.decode() or None
        self._loaded = True

    def VerifyFirmware(self):
        """The firmware version that Load loaded, or None"""
        return self._firmware

    def VerifyApplication(self):
        """The application version that Load loaded, or None"""
        return self._application

    def FlashAndReset(self):
        """Switches to what Load loaded and restarts the board. Does not return."""
        if not self._loaded:
            raise InvalidOperationException("Load a package first.")
        reason = ctypes.create_string_buffer(b"internal", 64)
        message = ctypes.create_string_buffer(b"The update could not be applied.", 512)
        native.update_apply(reason, 64, message, 512)
        raise InFieldUpdateException(reason.value.decode(), message.value.decode(errors="replace"))

    def Dispose(self):
        if self._handle is not None:
            native.update_dispose(self._handle)
            self._handle = None

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.Dispose()
