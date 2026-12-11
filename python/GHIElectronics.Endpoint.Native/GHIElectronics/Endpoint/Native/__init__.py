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
"""

import datetime as _datetime
from enum import IntEnum

from GHIElectronics.Endpoint.Core._native import native

__all__ = ["Power", "ResetSource", "WakeupEdge"]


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
