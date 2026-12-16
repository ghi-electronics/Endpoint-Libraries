namespace GHIElectronics.Endpoint.Devices.Network {
    /// <summary>
    /// Settings for a WiFi interface. Inherits IP / DNS / MAC fields from
    /// <see cref="NetworkInterfaceSettings"/> and adds the network name,
    /// password and mode. For an access point (<see cref="WiFiMode.AccessPoint"/>),
    /// <see cref="Ssid"/>, <see cref="Password"/> and <see cref="Security"/>
    /// describe the board's own network, <see cref="NetworkInterfaceSettings.Address"/>
    /// and <see cref="NetworkInterfaceSettings.SubnetMask"/> are the board's
    /// own address (192.168.4.1 and 255.255.255.0 when not set), and the
    /// devices that join get an address from the board.
    /// </summary>
    public class WiFiNetworkInterfaceSettings : NetworkInterfaceSettings {
        /// <summary>The network name to connect to.</summary>
        public string Ssid { get; set; } = string.Empty;

        /// <summary>Plain-text passphrase. Ignored when <see cref="Security"/> is <see cref="WiFiSecurityType.None"/>.</summary>
        public string Password { get; set; } = string.Empty;

        /// <summary>Which WPA variant the access point uses. Default: WPA2.</summary>
        public WiFiSecurityType Security { get; set; } = WiFiSecurityType.Wpa2;

        /// <summary>Join a network, or make one. Default: <see cref="WiFiMode.Client"/>.</summary>
        public WiFiMode Mode { get; set; } = WiFiMode.Client;

        /// <summary>The access point's channel, 1 to 13. Not used by a client. Default: 6.</summary>
        public int Channel { get; set; } = 6;

        /// <summary>How many devices the access point accepts at once, 1 to 64; one more is refused. Not used by a client. Default: 8.</summary>
        public int MaxClients { get; set; } = 8;

        /// <summary>
        /// The access point does not broadcast its name: a device joins only when its user types it.
        /// Not used by a client. Default: false.
        /// </summary>
        public bool IsSsidHidden { get; set; }
    }
}
