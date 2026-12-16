namespace GHIElectronics.Endpoint.Devices.Network {
    /// <summary>
    /// Which Ethernet an Ethernet controller uses: the board's own port or a
    /// USB Ethernet adapter. Only one Ethernet works at a time.
    /// </summary>
    public enum EthernetPort {
        /// <summary>The board's own Ethernet port.</summary>
        OnBoard = 0,
        /// <summary>A USB Ethernet adapter.</summary>
        Usb = 1,
    }
}
