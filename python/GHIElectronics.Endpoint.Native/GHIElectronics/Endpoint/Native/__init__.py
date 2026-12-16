"""Low power and restart of Endpoint, with the same API as TinyCLR's Power
(and the .NET GHIElectronics.Endpoint.Native):

    from datetime import datetime, timedelta
    from GHIElectronics.Endpoint.Pins import EPDomino24
    from GHIElectronics.Endpoint.Native import Power, ResetSource, WakeupEdge

    if Power.GetResetSource() == ResetSource.LowPowerRtc:
        print("woken by the RTC")

    Power.WakeupEdge = WakeupEdge.Falling
    Power.Shutdown(EPDomino24.WakeupPin.PA0, datetime.now() + timedelta(minutes=10))

The board's USB connection to the PC ends while the board sleeps or is off,
so a debugging session ends too. The RESET button always starts the board
again. To keep the RTC's time while the board is off, charge its backup
supercapacitor with RtcController.SetChargeMode.

DeviceInformation tells the firmware version and what starts at boot:

    from GHIElectronics.Endpoint.Native import DeviceInformation

    print("Firmware", DeviceInformation.Version)
    DeviceInformation.EnableAutoRun("/data/apps/MyApp/main.py")
"""

import datetime as _datetime
import json as _json
import os as _os
from enum import IntEnum

from GHIElectronics.Endpoint.Core._native import native

__all__ = ["DeviceInformation", "Power", "ResetSource", "WakeupEdge"]


class ResetSource(IntEnum):
    """Reasons reported by Power.GetResetSource"""
    Other = 0
    PowerOn = 1             # power was connected
    ResetPin = 2            # the RESET button, also to wake the board from Power.Shutdown
    BrownoutReset = 4       # the supply dipped below the brown-out threshold
    SystemReset = 8         # a software restart, for example Power.Reset
    WatchdogReset = 16      # the watchdog expired without being reset
    LowPowerRtc = 32        # woken from Power.Shutdown by the RTC at the wakeup time
    LowPowerWakeupPin = 64  # woken from Power.Shutdown by a wakeup pin


class WakeupEdge(IntEnum):
    """Polarity of the wakeup pins"""
    Falling = 0  # the pin gets a pull-up
    Rising = 1   # the pin gets a pull-down


_WakeupEdge = WakeupEdge


def _milliseconds(wakeupTime):
    """Milliseconds since 1970 UTC, or -1 for datetime.max (no RTC wakeup).
    A naive datetime is local time, as datetime.timestamp reads it."""
    if wakeupTime.replace(tzinfo=None) == _datetime.datetime.max:
        return -1
    return int(wakeupTime.timestamp() * 1000)


class Power:
    """Sleep, power off with wakeup, restart and the start reason"""

    WakeupEdge = _WakeupEdge.Falling
    """Polarity used by Shutdown when waking from a pin. Applies to every pin in the wakeup mask."""

    @staticmethod
    def Reset():
        """Restarts the board. The program runs again if it is set to start at boot."""
        native.power_reset()

    @staticmethod
    def Sleep(wakeupTime=_datetime.datetime.max):
        """Pauses the board in low power until a watched GPIO pin changes (one
        waited on for its edge) or the wakeup time comes, within a month;
        datetime.max for pins only. Then returns, with the program and its
        state as they were."""
        native.power_sleep(_milliseconds(wakeupTime))

    @staticmethod
    def Shutdown(wakeupPins, wakeupTime):
        """Powers the board off until one of the wakeup pins changes with
        Power.WakeupEdge or the RTC reaches the wakeup time. The board then
        starts again from the beginning: GetResetSource tells which woke it.
        Does not return.

        wakeupPins: OR-combined WakeupPin values of the board, for example
        EPM815.WakeupPin.PA0 | EPM815.WakeupPin.PC13, or 0 for the RTC only.
        wakeupTime: when the RTC starts the board, within a month; datetime.max
        for pins only.

        Raises ArgumentException when there is no wakeup source, or when
        wakeupPins has a value that is not a WakeupPin."""
        native.power_shutdown(int(wakeupPins), int(Power.WakeupEdge), _milliseconds(wakeupTime))

    @staticmethod
    def GetResetSource():
        """Why the board started this time"""
        source = native.out_int()
        native.power_get_reset_source(native.ref(source))
        return ResetSource(source.value)


class _DeviceInformationType(type):
    # Version, Build and AutoRun read like properties on the class itself, as
    # in .NET and C++: DeviceInformation.Version

    @property
    def Version(cls):
        """Firmware version, for example 0.5.8.0. Empty if the firmware did not stamp one."""
        return cls._os_release("VERSION_ID")

    @property
    def Build(cls):
        """Date the firmware was built, as yyyy-MM-dd. Empty if the firmware did not stamp one."""
        return cls._os_release("BUILD_ID")

    @property
    def AutoRun(cls):
        """The program set to start at boot, or None if there is none."""
        try:
            with open(cls._AUTO_RUN_FILE) as f:
                return _json.load(f).get("path")
        except (FileNotFoundError, ValueError):
            return None


class DeviceInformation(metaclass=_DeviceInformationType):
    """Board identity, firmware version, and what starts at boot (the same as
    .NET's and C++'s DeviceInformation): DeviceInformation.Version,
    DeviceInformation.Build, DeviceInformation.AutoRun,
    DeviceInformation.EnableAutoRun(path), DeviceInformation.DisableAutoRun(),
    DeviceInformation.SdBoot()"""

    # endpoint-agent reads this at boot and starts what it names, the same file
    # "endpoint-cli autostart" and Endpoint Config write
    _AUTO_RUN_FILE = "/data/config/autostart.json"

    @staticmethod
    def _os_release(key):
        with open("/etc/os-release") as f:
            for line in f:
                if line.startswith(key + "="):
                    value = line[len(key) + 1:].strip()
                    return value[1:-1] if len(value) >= 2 and value[0] == '"' else value
        return ""

    @staticmethod
    def EnableAutoRun(path):
        """Makes the given program start at boot, in its own folder. Replaces any
        program already set. path: the full path on the board, for example
        /data/apps/MyApp/main.py."""
        _os.makedirs(_os.path.dirname(DeviceInformation._AUTO_RUN_FILE), exist_ok=True)
        settings = {"path": path, "args": [], "env": {}, "cwd": _os.path.dirname(path) or "/"}
        temp = DeviceInformation._AUTO_RUN_FILE + ".tmp"
        with open(temp, "w") as f:
            _json.dump(settings, f)
            f.flush()
            _os.fsync(f.fileno())  # on the card now: a reset right after keeps it
        _os.replace(temp, DeviceInformation._AUTO_RUN_FILE)
        _os.sync()

    @staticmethod
    def DisableAutoRun():
        """Stops any program from starting at boot."""
        try:
            _os.remove(DeviceInformation._AUTO_RUN_FILE)
        except FileNotFoundError:
            pass
        _os.sync()  # on the card now: a reset right after keeps it

    @staticmethod
    def SdBoot():
        """True when the board started from a removable SD card, False when it
        started from the on-board eMMC."""
        mounts = []
        with open("/proc/mounts") as f:
            mounts = [line.split(" ") for line in f]
        # The card holding the board's storage (the root is a system image file)
        source = next((m[0] for m in mounts if len(m) > 1 and m[1] == "/storage"), None) or \
            next((m[0] for m in mounts if len(m) > 1 and m[1] == "/"), None)
        if not source or not source.startswith("/dev/"):
            return False
        partition = source[len("/dev/"):]
        for disk in _os.listdir("/sys/block"):
            if partition == disk or _os.path.isdir("/sys/block/%s/%s" % (disk, partition)):
                try:
                    with open("/sys/block/%s/device/type" % disk) as f:
                        return f.read().strip().startswith("SD")
                except OSError:
                    return False
        return False
