"""Chip-neutral SAI (serial audio interface: I2S and TDM) controller
dispatcher. Mirrors .NET's GHIElectronics.Endpoint.Core.SaiController:
dispatches through BoardSupport.Current, which the active Pins.* package
registered at import.

Usage:

    import GHIElectronics.Endpoint.Pins                   # registers the board
    from GHIElectronics.Endpoint.Core import SaiController
    from GHIElectronics.Endpoint.Pins import EPN256

    SaiController.Initialize(EPN256.Sai.I2s0)

The SAI is a normal Linux sound card, so GHIElectronics.Endpoint.Devices.Sound's
SoundDevice plays and records WAV files on it: give it GetPlaybackDeviceName
and GetRecordingDeviceName. For live audio (a stream of samples, with low
latency), use SaiPlayback and SaiRecording from GHIElectronics.Endpoint.Devices.Sai.

The codec on the SAI is a chip of its own: set it up, and set its volume,
with its driver (for example NAU8822Controller on EPN256, ES8311Controller
on EPM815).
"""

from GHIElectronics.Endpoint.Core._board_support import BoardSupport


class SaiController:
    """Entry point for SAI setup. Call once before playing or recording on
    the SAI: it connects the SAI's pins and makes its sound card appear.
    Until then the pins are free."""

    @staticmethod
    def Initialize(port):
        """Connects the SAI's pins and starts its sound card. Only the SAI's
        own pins are claimed."""
        BoardSupport.Current().SaiInitialize(port)

    @staticmethod
    def UnInitialize(port):
        """Gives the SAI's pins back, as they were before Initialize. Stop
        playback and recording on it first."""
        BoardSupport.Current().SaiUnInitialize(port)

    @staticmethod
    def GetPlaybackDeviceName(port):
        """The sound device that plays on the SAI, for SoundConnectionSettings.
        PlaybackDeviceName. It converts any WAV format to what the SAI sends."""
        return BoardSupport.Current().SaiGetPlaybackDeviceName(port)

    @staticmethod
    def GetRecordingDeviceName(port):
        """The sound device that records from the SAI, for
        SoundConnectionSettings.RecordingDeviceName. On an SAI whose recording
        runs on the playback clocks (EPM815's I2S2), recording only gets data
        while something plays: use SaiRecording, which keeps the clocks
        running by itself, or play at the same time."""
        return BoardSupport.Current().SaiGetRecordingDeviceName(port)
