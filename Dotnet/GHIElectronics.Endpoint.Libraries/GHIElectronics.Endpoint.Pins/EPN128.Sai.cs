namespace GHIElectronics.Endpoint.Pins {
    public static partial class EPN128 {
        /// <summary>
        /// SAI (I2S/TDM audio): the same API as <see cref="EPM815.Sai"/>.
        /// Not supported on EPN128 yet: every call throws <see cref="PlatformNotSupportedException"/>.
        /// </summary>
        public static class Sai {
            private const string Reason = "SAI (I2S) is not supported on EPN128 (MA35D0 Chili Pro) yet.";

            /// <summary>Not supported on EPN128 yet</summary>
            public static void Initialize(string port) => throw new PlatformNotSupportedException(Reason);

            /// <summary>Nothing to give back: <see cref="Initialize"/> never succeeds on EPN128</summary>
            public static void UnInitialize(string port) { }

            /// <summary>Not supported on EPN128 yet</summary>
            public static string GetPlaybackDeviceName(string port) => throw new PlatformNotSupportedException(Reason);

            /// <summary>Not supported on EPN128 yet</summary>
            public static string GetRecordingDeviceName(string port) => throw new PlatformNotSupportedException(Reason);

            /// <summary>Not supported on EPN128 yet</summary>
            public static void SetVolume(string port, int percent) => throw new PlatformNotSupportedException(Reason);

            /// <summary>Not supported on EPN128 yet</summary>
            public static int GetVolume(string port) => throw new PlatformNotSupportedException(Reason);

            /// <summary>Not supported on EPN128 yet</summary>
            public static void SetMicrophoneGainDb(string port, double decibels) => throw new PlatformNotSupportedException(Reason);
        }
    }
}
