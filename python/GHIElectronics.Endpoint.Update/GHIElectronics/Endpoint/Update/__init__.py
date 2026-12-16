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
the previous version by itself. The application can end that wait early with
InFieldUpdate.Confirm().

IndicatorPin shows a board's update without a screen: the LED blinks while
Load makes progress, goes on when the update fails or is stuck for 10 s, and is
off otherwise (also during FlashAndReset and after the restart).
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
    project key), firmware-too-old (the application needs newer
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
        self.IndicatorPin = None
        """A pin with an LED that shows the update (None: no LED): it blinks
        while Load makes progress, goes on when the update fails or is stuck for
        10 s, and is off otherwise. The pin must be free: Load raises when it is
        in use. The application must not use it during the update."""
        self.IndicatorActiveState = 1
        """The pin's value that lights the LED: PinValue.High (1, the default) or PinValue.Low (0)"""

    def _h(self):
        if self._handle is None:
            raise native.disposed("InFieldUpdate")
        return self._handle

    def Load(self, stream, progress=None):
        """Reads the whole package from stream (a binary file or anything with
        read(), or bytes) and checks it: for this board, enough space, signed by
        GHI Electronics (firmware), made with the project key when the board
        holds one (application), not damaged. Any version installs: newer, the
        same, or older than what the board runs.
        progress, if given, is called with the bytes read and the package size.
        Raises InFieldUpdateException when the package is refused."""
        self._loaded = False
        self._firmware = None
        self._application = None
        pin = -1 if self.IndicatorPin is None else int(self.IndicatorPin)
        native.update_set_indicator(self._h(), pin, 1 if int(self.IndicatorActiveState) else 0)
        native.update_begin(self._h(), 1)  # any version installs: newer, the same, or older
        if isinstance(stream, (bytes, bytearray, memoryview)):
            data = bytes(stream)
            chunks = (data[i:i + _CHUNK] for i in range(0, len(data), _CHUNK))
        else:
            chunks = iter(lambda: stream.read(_CHUNK), b"")
        accepted = native.out_int()
        try:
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
        except BaseException:
            # The stream or progress failed: end the board's side now (it refuses
            # the cut package, frees the update for others, and the LED shows it)
            self._finish()
            raise
        ok, reason, message, firmware, application = self._finish()
        if not ok:
            raise InFieldUpdateException(reason, message)
        self._firmware = firmware or None
        self._application = application or None
        self._loaded = True

    def _finish(self):
        ok = native.out_int()
        reason = ctypes.create_string_buffer(64)
        message = ctypes.create_string_buffer(512)
        firmware = ctypes.create_string_buffer(64)
        application = ctypes.create_string_buffer(64)
        native.update_finish(self._h(), native.ref(ok), reason, 64, message, 512, firmware, 64, application, 64)
        return (bool(ok.value), reason.value.decode(), message.value.decode(errors="replace"),
                firmware.value.decode(), application.value.decode())

    def VerifyFirmware(self):
        """The firmware version that Load loaded, or None"""
        return self._firmware

    def VerifyApplication(self):
        """The application version that Load loaded, or None"""
        return self._application

    @staticmethod
    def Confirm():
        """After an update, tells the board that the new version works: the
        board keeps it now instead of after its 30-second check. Call it once
        the application has checked what matters to it (network, sensors...);
        if it never does, the board keeps the old rule. Returns False when no
        update waits to be confirmed, so it is safe to call at every start."""
        waiting = native.out_int()
        native.update_confirm(native.ref(waiting))
        return bool(waiting.value)

    def FlashAndReset(self):
        """Switches to what Load loaded and restarts the board. Does not return."""
        if not self._loaded:
            raise InvalidOperationException("Load a package first.")
        reason = ctypes.create_string_buffer(b"internal", 64)
        message = ctypes.create_string_buffer(b"The update could not be applied.", 512)
        native.update_apply(reason, 64, message, 512)
        try:
            native.update_show_failure(self._h())
        except Exception:
            pass  # the LED cannot show it (pin taken meanwhile): the update's own error matters more
        raise InFieldUpdateException(reason.value.decode(), message.value.decode(errors="replace"))

    def Dispose(self):
        if self._handle is not None:
            native.update_dispose(self._handle)
            self._handle = None

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.Dispose()
