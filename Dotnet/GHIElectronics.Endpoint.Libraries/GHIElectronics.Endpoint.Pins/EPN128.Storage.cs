namespace GHIElectronics.Endpoint.Pins {
    public static partial class EPN128 {
        /// <summary>
        /// SD cards and USB drives on EPN128. Use with the
        /// <c>GHIElectronics.Endpoint.Devices.Storage</c> package.
        /// </summary>
        /// <example>
        /// <code>
        /// var usb = StorageController.FromName(EPN128.StorageController.UsbHostMassStorage);
        /// </code>
        /// </example>
        public static class StorageController {
            /// <summary>The SD card slot (mounted on <c>/media/sd/</c>).</summary>
            public const string SdCard = "EPN128.StorageController.SdCard";

            /// <summary>The USB drives (mounted on <c>/media/usb0/</c>, <c>usb1</c>, ...; the first free number).</summary>
            public const string UsbHostMassStorage = "EPN128.StorageController.UsbHostMassStorage";
        }
    }
}
