"""Chip-neutral CAN controller dispatcher. Mirrors .NET's
GHIElectronics.Endpoint.Core.CanController: dispatches through
BoardSupport.Current, which the active Pins.* package registered at import.
"""

from GHIElectronics.Endpoint.Core._board_support import BoardSupport


class CanController:
    """Chip-neutral entry point for CAN-bus setup. Call once before using
    the CAN device package: it muxes the TX/RX pins and brings the canN
    network interface up at the chosen bitrate.

    Frames are sent and received with python-can, the common Python CAN
    library (where .NET uses Iot.Device.SocketCan and C++ uses CanRaw):

        import can
        CanController.Initialize(EPDomino24.Can.Can1, 500_000)
        bus = can.interface.Bus(channel=EPDomino24.Can.Can1, interface="socketcan")
        bus.send(can.Message(arbitration_id=0x123, data=[1, 2, 3], is_extended_id=False))
        print(bus.recv(timeout=1.0))
    """

    @staticmethod
    def Initialize(port, bitrate=500_000):
        """Muxes the CAN pins and configures the bitrate."""
        BoardSupport.Current().CanInitialize(port, bitrate)

    @staticmethod
    def UnInitialize(port):
        """Takes the interface down and releases its pins."""
        BoardSupport.Current().CanUnInitialize(port)
