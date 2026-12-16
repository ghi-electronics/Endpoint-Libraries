namespace GHIElectronics.Endpoint.Devices.Network {
    /// <summary>
    /// Settings for an Ethernet interface. Inherits IP / DNS / MAC fields
    /// from <see cref="NetworkInterfaceSettings"/> and adds which Ethernet
    /// to use.
    /// </summary>
    public class EthernetNetworkInterfaceSettings : NetworkInterfaceSettings {
        /// <summary>The on-board port or a USB Ethernet adapter. Default: <see cref="EthernetPort.OnBoard"/>.</summary>
        public EthernetPort Port { get; set; } = EthernetPort.OnBoard;
    }
}
