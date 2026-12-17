#nullable enable
using System.Net;
using System.Net.NetworkInformation;

namespace GHIElectronics.Endpoint.Devices.Network {
    /// <summary>A device connected to the board's WiFi access point.</summary>
    public sealed class WiFiClient {
        /// <summary>Makes a client (for tests and other implementations).</summary>
        public WiFiClient(PhysicalAddress macAddress, IPAddress? address, string? hostName, int signalStrength, TimeSpan connectedTime) {
            this.MacAddress = macAddress;
            this.Address = address;
            this.HostName = hostName;
            this.SignalStrength = signalStrength;
            this.ConnectedTime = connectedTime;
        }

        /// <summary>The device's MAC address. Phones often use a random one per network.</summary>
        public PhysicalAddress MacAddress { get; }

        /// <summary>The address the board gave the device, or null while it has none.</summary>
        public IPAddress? Address { get; }

        /// <summary>The name the device gave when it asked for an address (for example "Dat-iPhone"), or null.</summary>
        public string? HostName { get; }

        /// <summary>The device's signal at the board, in dBm (for example -40; closer to 0 is stronger). 0 when the board's WiFi chip does not report it.</summary>
        public int SignalStrength { get; }

        /// <summary>How long the device has been connected.</summary>
        public TimeSpan ConnectedTime { get; }

        /// <inheritdoc/>
        public override string ToString() => $"{this.MacAddress} {this.Address} {this.HostName}".Trim();
    }

    /// <summary>Event data for <see cref="NetworkController.ClientConnected"/> and <see cref="NetworkController.ClientDisconnected"/>.</summary>
    public sealed class WiFiClientEventArgs : EventArgs {
        /// <summary>Makes the event data.</summary>
        public WiFiClientEventArgs(WiFiClient client) => this.Client = client;

        /// <summary>The device that connected or left.</summary>
        public WiFiClient Client { get; }
    }

    /// <summary>Handler for <see cref="NetworkController.ClientConnected"/> and <see cref="NetworkController.ClientDisconnected"/>, on the library's thread.</summary>
    public delegate void WiFiClientEventHandler(NetworkController sender, WiFiClientEventArgs e);
}
