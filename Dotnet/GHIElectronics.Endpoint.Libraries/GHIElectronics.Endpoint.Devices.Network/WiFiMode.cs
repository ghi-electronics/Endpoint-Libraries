namespace GHIElectronics.Endpoint.Devices.Network {
    /// <summary>Whether the WiFi joins a network or makes its own.</summary>
    public enum WiFiMode {
        /// <summary>Joins an existing network.</summary>
        Client = 0,
        /// <summary>
        /// The board makes its own network (access point) and gives an
        /// address to each device that joins it.
        /// </summary>
        AccessPoint = 1,
    }
}
