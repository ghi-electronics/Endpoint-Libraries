"""Live audio on an SAI (I2S and TDM): SaiPlayback and SaiRecording, the same
classes as .NET's GHIElectronics.Endpoint.Devices.Sai. 16-bit samples,
interleaved (left, right, left, ...), written and read as they come.

    import array
    import GHIElectronics.Endpoint.Pins
    from GHIElectronics.Endpoint.Core import SaiController
    from GHIElectronics.Endpoint.Pins import EPN256
    from GHIElectronics.Endpoint.Devices.Sai import SaiPlayback, SaiRecording

    SaiController.Initialize(EPN256.Sai.I2s0)

    with SaiPlayback(EPN256.Sai.I2s0, sampleRate=48000, channels=2) as playback:
        playback.Start()
        heardAt = playback.Write(samples)   # queued; heard when Position reaches heardAt
        playback.WaitUntilPlayed(5)

    with SaiRecording(EPN256.Sai.I2s0, sampleRate=48000, channels=2) as recording:
        recording.Start()
        buffer = array.array("h", bytes(480 * 2 * 2))   # 10 ms
        recording.Read(buffer)

Samples are an array("h") (or another buffer of 16-bit numbers), a list of
numbers, or bytes of 16-bit little-endian PCM, as many services send audio.
Times are a datetime.timedelta or a number of seconds. For WAV files use
GHIElectronics.Endpoint.Devices.Sound's SoundDevice with
SaiController.GetPlaybackDeviceName and GetRecordingDeviceName.
"""

import array
import ctypes
import datetime

from GHIElectronics.Endpoint.Core import ArgumentException, SaiController
from GHIElectronics.Endpoint.Core._native import native

__all__ = ["SaiPlayback", "SaiRecording"]


def _seconds(value, default):
    if value is None:
        return default
    if isinstance(value, datetime.timedelta):
        return value.total_seconds()
    return float(value)


def _pcm(samples):
    """The samples as bytes of 16-bit PCM, and how many samples they are"""
    if isinstance(samples, (list, tuple)):
        data = array.array("h", samples).tobytes()
    else:
        view = memoryview(samples)
        if view.itemsize == 1:
            data = view.tobytes()
            if len(data) % 2 != 0:
                raise ArgumentException("16-bit samples: an even number of bytes")
        elif view.itemsize == 2:
            data = view.tobytes()
        else:
            raise ArgumentException("Give 16-bit samples: array('h'), a list of numbers, or bytes of 16-bit PCM")
    return data, len(data) // 2


class SaiPlayback:
    """Plays live audio on an SAI: 16-bit samples, written as they come.

    Write queues samples and returns at once (it waits only while the queue
    is full). From Start until Stop the SAI sends without a break: queued
    samples, or silence while the queue is empty, so there are no clicks when
    the program is late and the SAI's clocks keep running.

    Positions are counted in frames (one sample per channel) from Start.
    Write returns the position at which the written audio will be heard and
    Position is the frame being heard now, so a program can show something
    exactly when it is heard (for example, move a mouth). Clear drops what is
    queued (to stop speaking at once).
    """

    def __init__(self, port, sampleRate=48000, channels=2, queueLength=None, latency=None):
        """Opens the SAI for playback. SaiController.Initialize must have been called for it.

        port: the SAI, for example EPN256.Sai.I2s0
        sampleRate: frames per second. The SAI's own rates (48 kHz, 16 kHz, ...)
            are sent as they are; others are converted
        channels: 1 or 2
        queueLength: audio the queue can hold (default 10 s)
        latency: the SAI's buffer (default 40 ms): less is heard sooner, more
            is safer when the program is busy
        """
        self._handle = None
        if port is None:
            raise ArgumentException("port is None")
        device = SaiController.GetPlaybackDeviceName(port)
        queue_seconds = _seconds(queueLength, 10.0)
        handle = native.out_handle()
        actual = native.out_double()
        native.saiplayback_create(port.encode(), device.encode(), sampleRate, channels, queue_seconds,
                                  _seconds(latency, 0.04), native.ref(handle), native.ref(actual))
        self._handle = handle.value
        self._port = port
        self._sampleRate = sampleRate
        self._channels = channels
        self._queueLength = datetime.timedelta(seconds=queue_seconds)
        self._latency = datetime.timedelta(seconds=actual.value)

    def _h(self):
        if self._handle is None:
            raise native.disposed("SaiPlayback")
        return self._handle

    def _state(self):
        running, underruns = native.out_int(), native.out_int()
        native.saiplayback_state(self._h(), native.ref(running), native.ref(underruns))
        return running.value != 0, underruns.value

    @property
    def Port(self):
        """The SAI, for example EPN256.Sai.I2s0"""
        return self._port

    @property
    def SampleRate(self):
        """Frames per second"""
        return self._sampleRate

    @property
    def Channels(self):
        """1 (mono) or 2 (stereo); samples are interleaved"""
        return self._channels

    @property
    def Latency(self):
        """The SAI's own buffer: audio given to it is heard this much later (a timedelta)"""
        return self._latency

    @property
    def QueueLength(self):
        """How much audio the queue holds; Write waits while it is full (a timedelta)"""
        return self._queueLength

    @property
    def IsRunning(self):
        """True from Start to Stop"""
        return self._state()[0]

    @property
    def Underruns(self):
        """How many times the SAI ran out of samples (the program could not keep up)"""
        return self._state()[1]

    def Start(self):
        """Starts sending: queued audio, then silence while nothing is queued. Positions count from here."""
        native.saiplayback_start(self._h())

    def Stop(self):
        """Stops sending at once and empties the queue. The SAI's clocks stop unless something records."""
        native.saiplayback_stop(self._h())

    def Write(self, samples):
        """Queues interleaved samples (a whole number of frames): an array("h"),
        a list of numbers, or bytes of 16-bit little-endian PCM. Waits only
        while the queue is full. Returns the position (frame) at which the
        first sample will be heard."""
        data, count = _pcm(samples)
        position = native.out_int64()
        native.saiplayback_write(self._h(), ctypes.c_char_p(data), count, native.ref(position))
        return position.value

    def Clear(self):
        """Drops the queued audio that has not reached the SAI (at most Latency more is heard)"""
        native.saiplayback_clear(self._h())

    @property
    def Position(self):
        """The frame being heard now, counted from Start"""
        position = native.out_int64()
        native.saiplayback_position(self._h(), native.ref(position))
        return position.value

    @property
    def EndPosition(self):
        """The position at which audio written now would be heard (after everything queued)"""
        position = native.out_int64()
        native.saiplayback_end_position(self._h(), native.ref(position))
        return position.value

    @property
    def Pending(self):
        """Written audio not heard yet (in the queue and the SAI's buffer), a
        timedelta. Zero once the last written sample has been heard: the
        silence sent between writes does not count."""
        seconds = native.out_double()
        native.saiplayback_pending(self._h(), native.ref(seconds))
        return datetime.timedelta(seconds=seconds.value)

    def WaitUntilPlayed(self, timeout):
        """Waits until everything written has been heard. timeout: a timedelta
        or seconds. Returns False if the timeout passed first."""
        played = native.out_int()
        native.saiplayback_wait_until_played(self._h(), _seconds(timeout, 0.0), native.ref(played))
        return played.value != 0

    def Dispose(self):
        """Stops and closes the SAI's playback. A recording on the same SAI keeps its clocks."""
        if self._handle is not None:
            handle, self._handle = self._handle, None
            native.saiplayback_dispose(handle)

    def __enter__(self):
        return self

    def __exit__(self, *exception):
        self.Dispose()

    def __del__(self):
        try:
            self.Dispose()
        except Exception:
            pass


class SaiRecording:
    """Records live audio from an SAI: 16-bit samples, read as they come.

    On an SAI whose recording runs on the playback clocks (EPM815's I2S2),
    Start keeps the clocks running: if this program has no SaiPlayback on the
    SAI, one is started that sends silence, and it gives way when the program
    opens its own. Playback and recording then must use the same sample rate.

    Samples are interleaved (channel 0, channel 1, channel 0, ...).
    """

    def __init__(self, port, sampleRate=48000, channels=2, latency=None):
        """Opens the SAI for recording. SaiController.Initialize must have been called for it.

        port: the SAI, for example EPN256.Sai.I2s0
        sampleRate: frames per second. The SAI's own rates (48 kHz, 16 kHz, ...)
            come as they are; others are converted
        channels: 1 or 2
        latency: the SAI's buffer (default 100 ms): Read must keep up with it
        """
        self._handle = None
        if port is None:
            raise ArgumentException("port is None")
        device = SaiController.GetRecordingDeviceName(port)
        playback_device = SaiController.GetPlaybackDeviceName(port)
        handle = native.out_handle()
        actual = native.out_double()
        native.sairecording_create(port.encode(), device.encode(), playback_device.encode(), sampleRate, channels,
                                   _seconds(latency, 0.1), native.ref(handle), native.ref(actual))
        self._handle = handle.value
        self._port = port
        self._sampleRate = sampleRate
        self._channels = channels
        self._latency = datetime.timedelta(seconds=actual.value)

    def _h(self):
        if self._handle is None:
            raise native.disposed("SaiRecording")
        return self._handle

    def _state(self):
        running, overruns = native.out_int(), native.out_int()
        native.sairecording_state(self._h(), native.ref(running), native.ref(overruns))
        return running.value != 0, overruns.value

    @property
    def Port(self):
        """The SAI, for example EPN256.Sai.I2s0"""
        return self._port

    @property
    def SampleRate(self):
        """Frames per second"""
        return self._sampleRate

    @property
    def Channels(self):
        """1 or 2; samples are interleaved"""
        return self._channels

    @property
    def Latency(self):
        """The SAI's buffer: Read must be called at least this often (a timedelta)"""
        return self._latency

    @property
    def IsRunning(self):
        """True from Start to Stop"""
        return self._state()[0]

    @property
    def Overruns(self):
        """How many times samples were lost because Read was not called soon enough"""
        return self._state()[1]

    def Start(self):
        """Starts recording (and the SAI's clocks, if nothing plays)"""
        native.sairecording_start(self._h())

    def Stop(self):
        """Stops recording; samples not read yet are dropped"""
        native.sairecording_stop(self._h())

    def Read(self, buffer):
        """Fills buffer with interleaved samples (a whole number of frames),
        waiting for them as needed. buffer: an array("h") (or another writable
        buffer of 16-bit numbers), or a bytearray for 16-bit little-endian PCM
        bytes. Returns how many it read: all of them (samples for an array,
        bytes for a bytearray). Raises TimeoutException when no audio came for
        a second (the SAI's clocks do not run)."""
        view = memoryview(buffer)
        if view.itemsize not in (1, 2):
            raise ArgumentException("Give a buffer of 16-bit samples: array('h') or a bytearray")
        pointer, size = native.writable(buffer)
        if size % 2 != 0:
            raise ArgumentException("16-bit samples: an even number of bytes")
        native.sairecording_read(self._h(), pointer, size // 2)
        return len(view)

    def Dispose(self):
        """Stops and closes the SAI's recording"""
        if self._handle is not None:
            handle, self._handle = self._handle, None
            native.sairecording_dispose(handle)

    def __enter__(self):
        return self

    def __exit__(self, *exception):
        self.Dispose()

    def __del__(self):
        try:
            self.Dispose()
        except Exception:
            pass
