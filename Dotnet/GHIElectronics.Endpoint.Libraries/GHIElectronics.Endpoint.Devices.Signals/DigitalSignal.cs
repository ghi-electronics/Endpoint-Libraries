using System.Device.Gpio;
using System.Runtime.InteropServices;
using GHIElectronics.Endpoint.Core.Internal;

namespace GHIElectronics.Endpoint.Devices.Signals {
    /// <summary>How a signal ended, for <see cref="DigitalSignal.Generated"/></summary>
    public sealed class DigitalSignalGeneratedEventArgs : EventArgs {
        internal DigitalSignalGeneratedEventArgs(PinValue endValue, bool aborted, int played) {
            this.EndValue = endValue;
            this.Aborted = aborted;
            this.Played = played;
        }

        /// <summary>The level the pin holds now</summary>
        public PinValue EndValue { get; }

        /// <summary>True if <see cref="DigitalSignal.Abort"/> (or Dispose) stopped the signal</summary>
        public bool Aborted { get; }

        /// <summary>How many durations completed</summary>
        public int Played { get; }
    }

    /// <summary>What a capture measured, for <see cref="DigitalSignal.Captured"/></summary>
    public sealed class DigitalSignalCapturedEventArgs : EventArgs {
        internal DigitalSignalCapturedEventArgs(long[] durations, PinValue initialValue, bool aborted, bool overrun) {
            this.Durations = durations;
            this.InitialValue = initialValue;
            this.Aborted = aborted;
            this.Overrun = overrun;
        }

        /// <summary>
        /// The time between each edge and the next, in nanoseconds: as many as asked, or fewer if the
        /// timeout came first
        /// </summary>
        public IReadOnlyList<long> Durations { get; }

        /// <summary>The level during the first duration (High after a rising edge)</summary>
        public PinValue InitialValue { get; }

        /// <summary>True if <see cref="DigitalSignal.Abort"/> (or Dispose) stopped the capture</summary>
        public bool Aborted { get; }

        /// <summary>True if edges came too close together and some were lost</summary>
        public bool Overrun { get; }
    }

    /// <summary>
    /// Plays a list of durations on a pin with exact timing, or measures the durations between the
    /// pin's edges.
    /// </summary>
    /// <remarks>
    /// <para>
    /// <see cref="Generate"/>: the pin starts at the given level and changes level at
    /// the end of every duration, then keeps the level the signal ended at.
    /// <see cref="Capture(int, PinEventTypes, TimeSpan)"/>: the pin is an input and the
    /// time of each edge is recorded. The board's coprocessor does both, so the timing
    /// does not depend on what the program or Linux does meanwhile. Durations are in
    /// nanoseconds, to <see cref="Resolution"/>.
    /// </para>
    /// <para>
    /// Until the first Generate the pin is not driven. Dispose gives the pin back as
    /// the <see cref="GpioPin"/> it was. EPM815: PA5, PH10, PB9 and PE5. The same class
    /// as Python's and C++'s DigitalSignal.
    /// </para>
    /// </remarks>
    /// <example>
    /// <code>
    /// var gpio = new GpioController(new EPM815.Gpio.Driver());
    /// using var signal = new DigitalSignal(gpio.OpenPin(EPM815.Gpio.Pin.PA5));
    /// signal.Generated += (s, e) => Console.WriteLine($"{e.EndValue} {e.Aborted} {e.Played}");
    /// signal.Generate(new long[] { 1000, 2000, 1000, 2000 }, PinValue.High);   // returns at once
    /// signal.WaitForFinished(TimeSpan.FromSeconds(1));
    ///
    /// signal.Captured += (s, e) => Console.WriteLine($"{e.Durations.Count} durations, first {e.InitialValue}");
    /// signal.Capture(100, PinEventTypes.Rising, TimeSpan.FromSeconds(1));
    /// </code>
    /// </example>
    public sealed unsafe class DigitalSignal : IDisposable {
        private readonly GCHandle self;
        private nint handle;

        /// <summary>Takes the pin for signals.</summary>
        /// <param name="pin">A pin from <see cref="GpioController.OpenPin(int)"/>: EPM815 PA5, PH10, PB9 or PE5</param>
        public DigitalSignal(GpioPin pin) {
            ArgumentNullException.ThrowIfNull(pin);
            this.PinNumber = pin.PinNumber;
            Libendpoint.Check(Libendpoint.DigitalSignalCreate(this.PinNumber, out this.handle));
            this.self = GCHandle.Alloc(this);
            try {
                Libendpoint.Check(Libendpoint.DigitalSignalInfo(this.handle, out var resolution, out var minimum, out _,
                                                                out var capacity));
                this.Resolution = resolution;
                this.MinimumDuration = (long)minimum;
                this.Capacity = (int)capacity;
                Libendpoint.Check(Libendpoint.DigitalSignalCaptureCapacity(this.handle, out var captureCapacity));
                this.CaptureCapacity = (int)captureCapacity;
                Libendpoint.Check(Libendpoint.DigitalSignalSetFinished(this.handle, &Finished, GCHandle.ToIntPtr(this.self)));
                Libendpoint.Check(Libendpoint.DigitalSignalSetCaptured(this.handle, &CaptureEnded, GCHandle.ToIntPtr(this.self)));
            }
            catch {
                Libendpoint.DigitalSignalDispose(this.handle);
                this.handle = 0;
                this.self.Free();
                throw;
            }
        }

        /// <summary>The pin's number</summary>
        public int PinNumber { get; }

        /// <summary>The timer's step in nanoseconds (about 4.8 on EPM815): durations are rounded to it</summary>
        public double Resolution { get; }

        /// <summary>The shortest duration, in nanoseconds</summary>
        public long MinimumDuration { get; }

        /// <summary>The most durations one <see cref="Generate"/> takes</summary>
        public int Capacity { get; }

        /// <summary>The most durations one Capture records</summary>
        public int CaptureCapacity { get; }

        /// <summary>True while a signal plays or a capture records</summary>
        public bool IsBusy {
            get {
                Libendpoint.Check(Libendpoint.DigitalSignalIsBusy(this.Handle(), out var busy));
                return busy != 0;
            }
        }

        /// <summary>The signal ended (or was aborted). Raised on the library's thread.</summary>
        public event EventHandler<DigitalSignalGeneratedEventArgs>? Generated;

        /// <summary>Starts playing the durations and returns at once.</summary>
        /// <param name="durations">Nanoseconds, each at least <see cref="MinimumDuration"/>; at most <see cref="Capacity"/> of them</param>
        /// <param name="startValue">The level during the first duration</param>
        public void Generate(ReadOnlySpan<long> durations, PinValue startValue) {
            var values = new ulong[durations.Length];
            for (var i = 0; i < durations.Length; i++) {
                if (durations[i] <= 0) {
                    throw new ArgumentOutOfRangeException(nameof(durations), "Durations must be positive");
                }
                values[i] = (ulong)durations[i];
            }
            fixed (ulong* p = values) {
                Libendpoint.Check(Libendpoint.DigitalSignalGenerate(this.Handle(), p, values.Length,
                                                                    startValue == PinValue.High ? 1 : 0));
            }
        }

        /// <summary>The capture ended (or was aborted). Raised on the library's thread.</summary>
        public event EventHandler<DigitalSignalCapturedEventArgs>? Captured;

        /// <summary>
        /// Starts measuring and returns at once: from the first edge of the kind given, records
        /// <paramref name="count"/> durations, or fewer if <paramref name="timeout"/> passes first.
        /// </summary>
        /// <remarks>
        /// The pin stops being driven. Durations are measured to <see cref="Resolution"/> with timeouts
        /// up to about 20 s; longer timeouts make the steps coarser.
        /// </remarks>
        /// <param name="count">Durations to record, at most <see cref="CaptureCapacity"/></param>
        /// <param name="edge">Rising, Falling, or both for either</param>
        /// <param name="timeout">How long the capture may take in all</param>
        public void Capture(int count, PinEventTypes edge, TimeSpan timeout) {
            ArgumentOutOfRangeException.ThrowIfNegativeOrZero(count);
            var kind = (int)edge & 3;
            if (kind == 0) {
                throw new ArgumentException("The edge must be Rising, Falling, or both", nameof(edge));
            }
            if (timeout <= TimeSpan.Zero) {
                throw new ArgumentOutOfRangeException(nameof(timeout), "The timeout must be longer than 0");
            }
            Libendpoint.Check(Libendpoint.DigitalSignalCapture(this.Handle(), count, kind, (ulong)timeout.Ticks * 100));
        }

        /// <summary>Starts measuring from the first edge of either kind; see <see cref="Capture(int, PinEventTypes, TimeSpan)"/></summary>
        public void Capture(int count, TimeSpan timeout) => this.Capture(count, PinEventTypes.Rising | PinEventTypes.Falling, timeout);

        /// <summary>Waits until the signal or capture ends.</summary>
        /// <returns>False if it still runs after <paramref name="timeout"/></returns>
        public bool WaitForFinished(TimeSpan timeout) {
            var ms = timeout == Timeout.InfiniteTimeSpan ? -1 : (int)Math.Clamp(timeout.TotalMilliseconds, 0, int.MaxValue);
            Libendpoint.Check(Libendpoint.DigitalSignalWait(this.Handle(), ms, out var finished));
            return finished != 0;
        }

        /// <summary>Stops the signal (the pin keeps its level) or the capture. Nothing happens if idle.</summary>
        public void Abort() => Libendpoint.Check(Libendpoint.DigitalSignalAbort(this.Handle()));

        /// <summary>Stops a signal or capture that runs and gives the pin back</summary>
        public void Dispose() {
            var old = Interlocked.Exchange(ref this.handle, 0);
            if (old != 0) {
                Libendpoint.DigitalSignalDispose(old);
                this.self.Free();
            }
        }

        private nint Handle() => this.handle != 0 ? this.handle : throw new ObjectDisposedException(nameof(DigitalSignal));

        [UnmanagedCallersOnly]
        private static void CaptureEnded(nint context, int count, int startHigh, int aborted, int overrun) {
            try {
                if (GCHandle.FromIntPtr(context).Target is DigitalSignal signal) {
                    var values = new ulong[Math.Max(count, 0)];
                    int have;
                    fixed (ulong* p = values) {
                        Libendpoint.Check(Libendpoint.DigitalSignalCaptureResult(signal.Handle(), p, values.Length, out have,
                                                                                 out _, out _, out _));
                    }
                    var durations = new long[Math.Min(values.Length, have)];
                    for (var i = 0; i < durations.Length; i++) {
                        durations[i] = (long)values[i];
                    }
                    signal.Captured?.Invoke(signal, new DigitalSignalCapturedEventArgs(durations, startHigh != 0 ? PinValue.High : PinValue.Low,
                                                                                       aborted != 0, overrun != 0));
                }
            }
            catch (Exception e) {
                Console.Error.WriteLine($"Unhandled exception in Captured: {e}");
            }
        }

        // From the library's thread. A handler's exception must not stop the
        // events (it cannot go back into the library): it is printed.
        [UnmanagedCallersOnly]
        private static void Finished(nint context, int endHigh, int aborted, uint played) {
            try {
                if (GCHandle.FromIntPtr(context).Target is DigitalSignal signal) {
                    signal.Generated?.Invoke(signal, new DigitalSignalGeneratedEventArgs(endHigh != 0 ? PinValue.High : PinValue.Low,
                                                                                         aborted != 0, (int)played));
                }
            }
            catch (Exception e) {
                Console.Error.WriteLine($"Unhandled exception in Generated: {e}");
            }
        }
    }
}
