"""Exact pin timing for Endpoint, with the same API as .NET's
GHIElectronics.Endpoint.Devices.Signals:

    from GHIElectronics.Endpoint.Pins import EPM815
    from GHIElectronics.Endpoint.Devices.Gpio import GpioController, PinEventTypes, PinValue
    from GHIElectronics.Endpoint.Devices.Signals import DigitalSignal

    gpio = GpioController()
    signal = DigitalSignal(gpio.OpenPin(EPM815.Gpio.Pin.PA5))

    def generated(sender, e):
        print(e.EndValue, e.Aborted, e.Played)

    signal.Generated += generated
    signal.Generate([1000, 2000, 1000, 2000], PinValue.High)   # nanoseconds; returns at once
    signal.WaitForFinished(1)                                   # seconds or a timedelta

    def captured(sender, e):
        print(len(e.Durations), e.InitialValue, e.Aborted, e.Overrun)   # nanoseconds

    signal.Captured += captured
    signal.Capture(100, PinEventTypes.Rising, 1)

The board's coprocessor plays and measures the signals, so their timing does
not depend on what the program or Linux does meanwhile. Events come on the library's
thread. A DigitalSignal stays alive until it is disposed.
"""

import ctypes
import datetime

from GHIElectronics.Endpoint.Core._errors import ArgumentException, ArgumentOutOfRangeException
from GHIElectronics.Endpoint.Core._event import Event
from GHIElectronics.Endpoint.Core._native import DigitalSignalCallback, DigitalSignalCapturedCallback, native
from GHIElectronics.Endpoint.Devices.Gpio import PinEventTypes, PinValue

__all__ = ["DigitalSignal", "DigitalSignalCapturedEventArgs", "DigitalSignalGeneratedEventArgs", "PinEventTypes",
           "PinValue"]


def _milliseconds(timeout):
    if isinstance(timeout, datetime.timedelta):
        timeout = timeout.total_seconds()
    return max(0, int(round(float(timeout) * 1000)))


class DigitalSignalGeneratedEventArgs:
    def __init__(self, endValue, aborted, played):
        self.EndValue = endValue
        """The level the pin holds now"""
        self.Aborted = aborted
        """True if Abort (or Dispose) stopped the signal"""
        self.Played = played
        """How many durations completed"""

    def __repr__(self):
        return f"DigitalSignalGeneratedEventArgs({self.EndValue.name}, Aborted={self.Aborted}, Played={self.Played})"


class DigitalSignalCapturedEventArgs:
    def __init__(self, durations, initialValue, aborted, overrun):
        self.Durations = durations
        """The time between each edge and the next, in nanoseconds: as many as
        asked, or fewer if the timeout came first"""
        self.InitialValue = initialValue
        """The level during the first duration (High after a rising edge)"""
        self.Aborted = aborted
        """True if Abort (or Dispose) stopped the capture"""
        self.Overrun = overrun
        """True if edges came too close together and some were lost"""

    def __repr__(self):
        return (f"DigitalSignalCapturedEventArgs({len(self.Durations)} durations, {self.InitialValue.name}, "
                f"Aborted={self.Aborted}, Overrun={self.Overrun})")


class DigitalSignal:
    """Plays a list of durations on a pin with exact timing, or measures the
    durations between the pin's edges. Generate: the pin starts at the given
    level and changes level at the end of every duration, then keeps the
    level the signal ended at. Capture: the pin is an input and the time of
    each edge is recorded. Until the first Generate the pin is not driven.
    Dispose gives the pin back as the GpioPin it was.
    EPM815: PA5, PH10, PB9 and PE5."""

    def __init__(self, pin):
        """pin: a GpioPin, from GpioController.OpenPin"""
        self._pin_number = pin.PinNumber
        self._event = Event()
        self._handle = None
        self._captured_event = Event()
        self._callback = DigitalSignalCallback(self._finished)  # kept: the library calls them
        self._captured_callback = DigitalSignalCapturedCallback(self._capture_ended)
        handle = native.out_handle()
        native.digitalsignal_create(self._pin_number, native.ref(handle))
        self._handle = handle
        resolution = native.out_double()
        minimum, fast = ctypes.c_uint64(), ctypes.c_uint64()
        capacity = native.out_uint32()
        native.digitalsignal_info(handle, native.ref(resolution), native.ref(minimum), native.ref(fast),
                                  native.ref(capacity))
        self._resolution = resolution.value
        self._minimum = minimum.value
        self._capacity = capacity.value
        capture_capacity = native.out_uint32()
        native.digitalsignal_capture_capacity(handle, native.ref(capture_capacity))
        self._capture_capacity = capture_capacity.value
        native.digitalsignal_set_finished(handle, self._callback, None)
        native.digitalsignal_set_captured(handle, self._captured_callback, None)
        native.keep_alive(self)

    @property
    def PinNumber(self):
        return self._pin_number

    @property
    def Resolution(self):
        """The timer's step in nanoseconds (about 4.8 on EPM815): durations are rounded to it"""
        return self._resolution

    @property
    def MinimumDuration(self):
        """The shortest duration, in nanoseconds"""
        return self._minimum

    @property
    def Capacity(self):
        """The most durations one Generate takes"""
        return self._capacity

    @property
    def CaptureCapacity(self):
        """The most durations one Capture records"""
        return self._capture_capacity

    @property
    def IsBusy(self):
        """True while a signal plays or a capture records"""
        busy = native.out_int()
        native.digitalsignal_is_busy(self._h(), native.ref(busy))
        return busy.value != 0

    @property
    def Generated(self):
        """The signal ended (or was aborted): handler(sender, e). Add with +=, remove with -="""
        return self._event

    @Generated.setter
    def Generated(self, value):
        if value is not self._event:
            raise TypeError("Use += and -= to add and remove an event handler")

    def Generate(self, durations, startValue):
        """Starts playing the durations (nanoseconds) and returns at once.
        startValue: PinValue.High or PinValue.Low, the level during the first duration."""
        values = list(durations)
        for d in values:
            if d <= 0:
                raise ArgumentOutOfRangeException("Durations must be positive")
        array = (ctypes.c_uint64 * len(values))(*[int(d) for d in values])
        native.digitalsignal_generate(self._h(), array, len(values), 1 if startValue == PinValue.High else 0)

    @property
    def Captured(self):
        """The capture ended (or was aborted): handler(sender, e). Add with +=, remove with -="""
        return self._captured_event

    @Captured.setter
    def Captured(self, value):
        if value is not self._captured_event:
            raise TypeError("Use += and -= to add and remove an event handler")

    def Capture(self, count, edge, timeout=None):
        """Starts measuring and returns at once: from the first edge of the kind
        given, records count durations, or fewer if timeout passes first.
        edge: PinEventTypes.Rising, Falling, or Rising | Falling for either.
        timeout: a timedelta or seconds. Capture(count, timeout) starts at
        either edge. The pin stops being driven. Durations are measured to
        Resolution with timeouts up to about 20 s; longer timeouts make the
        steps coarser."""
        if timeout is None:
            if isinstance(edge, PinEventTypes):
                raise ArgumentException("Give the timeout too: Capture(count, edge, timeout)")
            edge, timeout = PinEventTypes.Rising | PinEventTypes.Falling, edge
        if count <= 0:
            raise ArgumentOutOfRangeException("count must be at least 1")
        kind = int(edge) & 3
        if kind == 0:
            raise ArgumentException("edge must be Rising, Falling, or both")
        if isinstance(timeout, datetime.timedelta):
            timeout = timeout.total_seconds()
        nanoseconds = int(round(float(timeout) * 1e9))
        if nanoseconds <= 0:
            raise ArgumentOutOfRangeException("timeout must be longer than 0")
        native.digitalsignal_capture(self._h(), int(count), kind, nanoseconds)

    def WaitForFinished(self, timeout):
        """Waits until the signal or capture ends. timeout: a timedelta or
        seconds. Returns False if it still runs after the timeout."""
        finished = native.out_int()
        native.digitalsignal_wait(self._h(), _milliseconds(timeout), native.ref(finished))
        return finished.value != 0

    def Abort(self):
        """Stops the signal (the pin keeps its level) or the capture. Nothing happens if idle."""
        native.digitalsignal_abort(self._h())

    def Dispose(self):
        """Stops a signal or capture that runs and gives the pin back"""
        if self._handle is not None:
            native.digitalsignal_dispose(self._handle)
            self._handle = None
            native.let_go(self)

    def _h(self):
        if self._handle is None:
            raise native.disposed("DigitalSignal")
        return self._handle

    def _finished(self, context, end_high, aborted, played):
        self._event(self, DigitalSignalGeneratedEventArgs(PinValue.High if end_high else PinValue.Low,
                                                          aborted != 0, played))

    def _capture_ended(self, context, count, start_high, aborted, overrun):
        values = (ctypes.c_uint64 * max(count, 1))()
        have = native.out_int()
        native.digitalsignal_capture_result(self._h(), values, count, native.ref(have), None, None, None)
        durations = [values[i] for i in range(min(count, have.value))]
        self._captured_event(self, DigitalSignalCapturedEventArgs(durations,
                                                                  PinValue.High if start_high else PinValue.Low,
                                                                  aborted != 0, overrun != 0))

    def __enter__(self):
        return self

    def __exit__(self, *exception):
        self.Dispose()

    def __del__(self):
        self.Dispose()
