"""Sound of Endpoint, with the API of .NET IoT's SoundDevice (Iot.Device.Media):
play WAV and MP3, record WAV, volume and mute, on any sound card of the board.

    from GHIElectronics.Endpoint.Devices.Sound import SoundConnectionSettings, SoundDevice

    with SoundDevice.Create(SoundConnectionSettings()) as sound:   # the first sound card
        sound.Play("/media/usb0/beep.wav")
        sound.PlayMp3("/media/usb0/song.mp3")
        sound.Record(5, "/data/voice.wav")       # 5 s from the microphone

A USB sound card is "hw:1" (the DeviceName of its UsbHostController event):
with more than one card, give it as PlaybackDeviceName, RecordingDeviceName and
MixerDeviceName ("hw:" names are opened as "plughw:", which converts any WAV
to what the card plays). Play, PlayMp3 and Record wait until they are done.
Volumes are in the card's own units, as on .NET.

For live audio (a stream of samples, such as speech recognition from the
microphone or speech as it arrives), SoundPlayback and SoundRecording, the same
classes as .NET's and C++'s:

    import array
    from GHIElectronics.Endpoint.Devices.Sound import SoundPlayback, SoundRecording

    with SoundPlayback("hw:1", sampleRate=48000, channels=2) as playback:
        playback.Start()
        heardAt = playback.Write(samples)   # queued; heard when Position reaches heardAt
        playback.WaitUntilPlayed(5)

    with SoundRecording("hw:1", sampleRate=16000, channels=1) as recording:
        recording.Start()
        buffer = array.array("h", bytes(160 * 2))   # 10 ms
        recording.Read(buffer)
"""

import array
import ctypes
import datetime
import os

from GHIElectronics.Endpoint.Core import ArgumentException
from GHIElectronics.Endpoint.Core._native import native

__all__ = ["SoundConnectionSettings", "SoundDevice", "SoundPlayback", "SoundRecording"]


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


class SoundConnectionSettings:
    """Which sound card plays, records and has the volume controls, and how recordings sound"""

    def __init__(self):
        self.PlaybackDeviceName = "default"
        self.RecordingDeviceName = "default"
        self.MixerDeviceName = "default"
        self.RecordingSampleRate = 8000
        self.RecordingChannels = 2
        self.RecordingBitsPerSample = 16

    def __repr__(self):
        return (f"SoundConnectionSettings(PlaybackDeviceName={self.PlaybackDeviceName!r}, "
                f"RecordingDeviceName={self.RecordingDeviceName!r}, MixerDeviceName={self.MixerDeviceName!r}, "
                f"RecordingSampleRate={self.RecordingSampleRate}, RecordingChannels={self.RecordingChannels}, "
                f"RecordingBitsPerSample={self.RecordingBitsPerSample})")


def _is_path(value):
    return isinstance(value, (str, os.PathLike))


class SoundDevice:
    @staticmethod
    def Create(settings, unmute=True):
        """A sound device; unmute: turn the sound on (playback and recording), as .NET does"""
        return SoundDevice(settings, unmute)

    def __init__(self, settings, unmute=True):
        self._settings = settings
        handle = native.out_handle()
        native.sound_create(settings.PlaybackDeviceName.encode(), settings.RecordingDeviceName.encode(),
                            settings.MixerDeviceName.encode(), int(settings.RecordingSampleRate),
                            int(settings.RecordingChannels), int(settings.RecordingBitsPerSample), 1 if unmute else 0,
                            native.ref(handle))
        self._handle = handle

    @property
    def Settings(self):
        return self._settings

    def _h(self):
        if self._handle is None:
            raise native.disposed("SoundDevice")
        return self._handle

    def _volume(self, capture):
        volume = native.out_int64()
        native.sound_get_volume(self._h(), capture, native.ref(volume))
        return volume.value

    def _mute(self, capture):
        mute = native.out_int()
        native.sound_get_mute(self._h(), capture, native.ref(mute))
        return bool(mute.value)

    @property
    def PlaybackVolume(self):
        """The card's playback volume, in its own units"""
        return self._volume(0)

    @PlaybackVolume.setter
    def PlaybackVolume(self, value):
        native.sound_set_volume(self._h(), 0, int(value))

    @property
    def PlaybackMute(self):
        return self._mute(0)

    @PlaybackMute.setter
    def PlaybackMute(self, value):
        native.sound_set_mute(self._h(), 0, 1 if value else 0)

    @property
    def RecordingVolume(self):
        """The card's recording volume, in its own units"""
        return self._volume(1)

    @RecordingVolume.setter
    def RecordingVolume(self, value):
        native.sound_set_volume(self._h(), 1, int(value))

    @property
    def RecordingMute(self):
        return self._mute(1)

    @RecordingMute.setter
    def RecordingMute(self, value):
        native.sound_set_mute(self._h(), 1, 1 if value else 0)

    def _play(self, source, mp3):
        if _is_path(source):
            native.sound_play_file(self._h(), os.fsencode(source), mp3)
        else:
            data = source.read() if hasattr(source, "read") else bytes(source)
            pointer, length, keep = native.readable(data)
            native.sound_play_buffer(self._h(), pointer, length, mp3)

    def Play(self, wav):
        """Plays a WAV: a file's path, an open file (binary) or its bytes"""
        self._play(wav, 0)

    def PlayMp3(self, mp3):
        """Plays an MP3: a file's path, an open file (binary) or its bytes"""
        self._play(mp3, 1)

    def Record(self, recordTimeSeconds, output):
        """Records a WAV for the given seconds into a file's path or an open file (binary)"""
        if _is_path(output):
            native.sound_record_file(self._h(), int(recordTimeSeconds), os.fsencode(output))
            return
        s = self._settings
        size = 44 + int(recordTimeSeconds) * s.RecordingSampleRate * s.RecordingChannels * s.RecordingBitsPerSample // 8
        buffer = ctypes.create_string_buffer(size)
        length = native.out_int()
        native.sound_record_buffer(self._h(), int(recordTimeSeconds), buffer, size, native.ref(length))
        output.write(buffer.raw[:length.value])

    def StartRecording(self, outputFilePath):
        """Records a WAV file in the background until StopRecording"""
        native.sound_start_recording(self._h(), os.fsencode(outputFilePath))

    def StopRecording(self):
        native.sound_stop_recording(self._h())

    def Dispose(self):
        if self._handle is not None:
            native.sound_dispose(self._handle)
            self._handle = None

    def __enter__(self):
        return self

    def __exit__(self, *exception):
        self.Dispose()

    def __del__(self):
        self.Dispose()


class SoundPlayback:
    """Plays live audio on a sound card, such as a USB one: 16-bit samples,
    written as they come (SoundDevice plays whole files).

    Write queues samples and returns at once (it waits only while the queue
    is full). From Start until Stop the card plays without a break: queued
    samples, or silence while the queue is empty, so there are no clicks when
    the program is late.

    Positions are counted in frames (one sample per channel) from Start.
    Write returns the position at which the written audio will be heard and
    Position is the frame being heard now, so a program can show something
    exactly when it is heard. Clear drops what is queued (to stop speaking at once).
    """

    def __init__(self, deviceName, sampleRate=48000, channels=2, queueLength=None, latency=None):
        """Opens the sound card for playback.

        deviceName: "hw:1" (the DeviceName of its UsbHostController event) or
            another ALSA name
        sampleRate: frames per second; what the card does not take itself is converted
        channels: 1 or 2
        queueLength: audio the queue can hold (default 10 s)
        latency: the card's buffer (default 40 ms): less is heard sooner, more
            is safer when the program is busy
        """
        self._handle = None
        if deviceName is None:
            raise ArgumentException("deviceName is None")
        queue_seconds = _seconds(queueLength, 10.0)
        handle = native.out_handle()
        actual = native.out_double()
        native.soundplayback_create(deviceName.encode(), sampleRate, channels, queue_seconds,
                                    _seconds(latency, 0.04), native.ref(handle), native.ref(actual))
        self._handle = handle.value
        self._deviceName = deviceName
        self._sampleRate = sampleRate
        self._channels = channels
        self._queueLength = datetime.timedelta(seconds=queue_seconds)
        self._latency = datetime.timedelta(seconds=actual.value)

    def _h(self):
        if self._handle is None:
            raise native.disposed("SoundPlayback")
        return self._handle

    def _state(self):
        running, underruns = native.out_int(), native.out_int()
        native.saiplayback_state(self._h(), native.ref(running), native.ref(underruns))
        return running.value != 0, underruns.value

    @property
    def DeviceName(self):
        """The sound card, as given"""
        return self._deviceName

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
        """The card's own buffer: audio given to it is heard this much later (a timedelta)"""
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
        """How many times the card ran out of samples (the program could not keep up)"""
        return self._state()[1]

    @property
    def Volume(self):
        """The card's own playback volume, 0 to 100 % (its first playback volume
        control, as amixer's %). The card keeps it until it is unplugged or the board restarts."""
        self._h()
        percent = native.out_int()
        native.soundcard_get_volume(self._deviceName.encode(), 0, native.ref(percent))
        return percent.value

    @Volume.setter
    def Volume(self, percent):
        self._h()
        native.soundcard_set_volume(self._deviceName.encode(), 0, int(percent))

    def Start(self):
        """Starts playing: queued audio, then silence while nothing is queued. Positions count from here."""
        native.saiplayback_start(self._h())

    def Stop(self):
        """Stops playing at once and empties the queue"""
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
        """Drops the queued audio that has not reached the card (at most Latency more is heard)"""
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
        """Written audio not heard yet (in the queue and the card's buffer), a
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
        """Stops and closes the card's playback"""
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


class SoundRecording:
    """Records live audio from a sound card, such as a USB one: 16-bit
    samples, read as they come (SoundDevice records whole files).

    Samples are interleaved (channel 0, channel 1, channel 0, ...).
    """

    def __init__(self, deviceName, sampleRate=48000, channels=2, latency=None):
        """Opens the sound card for recording.

        deviceName: "hw:1" (the DeviceName of its UsbHostController event) or
            another ALSA name
        sampleRate: frames per second; what the card does not give itself is converted
        channels: 1 or 2
        latency: the card's buffer (default 100 ms): Read must keep up with it
        """
        self._handle = None
        if deviceName is None:
            raise ArgumentException("deviceName is None")
        handle = native.out_handle()
        actual = native.out_double()
        native.soundrecording_create(deviceName.encode(), sampleRate, channels, _seconds(latency, 0.1),
                                     native.ref(handle), native.ref(actual))
        self._handle = handle.value
        self._deviceName = deviceName
        self._sampleRate = sampleRate
        self._channels = channels
        self._latency = datetime.timedelta(seconds=actual.value)

    def _h(self):
        if self._handle is None:
            raise native.disposed("SoundRecording")
        return self._handle

    def _state(self):
        running, overruns = native.out_int(), native.out_int()
        native.sairecording_state(self._h(), native.ref(running), native.ref(overruns))
        return running.value != 0, overruns.value

    @property
    def DeviceName(self):
        """The sound card, as given"""
        return self._deviceName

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
        """The card's buffer: Read must be called at least this often (a timedelta)"""
        return self._latency

    @property
    def IsRunning(self):
        """True from Start to Stop"""
        return self._state()[0]

    @property
    def Overruns(self):
        """How many times samples were lost because Read was not called soon enough"""
        return self._state()[1]

    @property
    def Volume(self):
        """The card's own recording volume (the microphone's gain), 0 to 100 % (its
        first recording volume control, as amixer's %). The card keeps it until it
        is unplugged or the board restarts."""
        self._h()
        percent = native.out_int()
        native.soundcard_get_volume(self._deviceName.encode(), 1, native.ref(percent))
        return percent.value

    @Volume.setter
    def Volume(self, percent):
        self._h()
        native.soundcard_set_volume(self._deviceName.encode(), 1, int(percent))

    def Start(self):
        """Starts recording"""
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
        a second (the card was unplugged)."""
        view = memoryview(buffer)
        if view.itemsize not in (1, 2):
            raise ArgumentException("Give a buffer of 16-bit samples: array('h') or a bytearray")
        pointer, size = native.writable(buffer)
        if size % 2 != 0:
            raise ArgumentException("16-bit samples: an even number of bytes")
        native.sairecording_read(self._h(), pointer, size // 2)
        return len(view)

    def Dispose(self):
        """Stops and closes the card's recording"""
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
