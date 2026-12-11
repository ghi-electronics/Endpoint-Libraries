namespace GHIElectronics.Endpoint.Pins {
    public static partial class EPM815 {
        /// <summary>
        /// The pins that can start the board again after <c>Power.Shutdown</c>
        /// (<c>GHIElectronics.Endpoint.Native</c> package, same API as TinyCLR).
        /// OR them together to let any of them wake the board.
        /// </summary>
        /// <example>
        /// <code>
        /// Power.WakeupEdge = WakeupEdge.Falling;
        /// Power.Shutdown(EPM815.WakeupPin.PA0 | EPM815.WakeupPin.PC13, DateTime.MaxValue);
        /// </code>
        /// </example>
        public static class WakeupPin {
            /// <summary>PA0, wakeup input 1.</summary>
            public const int PA0 = 1 << 0;
            /// <summary>PA2, wakeup input 2.</summary>
            public const int PA2 = 1 << 1;
            /// <summary>PC13, wakeup input 3.</summary>
            public const int PC13 = 1 << 2;
            /// <summary>PI8, wakeup input 4.</summary>
            public const int PI8 = 1 << 3;
            /// <summary>PI11, wakeup input 5.</summary>
            public const int PI11 = 1 << 4;
            /// <summary>PC1, wakeup input 6.</summary>
            public const int PC1 = 1 << 5;
        }
    }
}
