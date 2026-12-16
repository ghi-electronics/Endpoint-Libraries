using System.Device.Gpio;
using System.Device.Gpio.Drivers;
using GHIElectronics.Endpoint.Core;
using GHIElectronics.Endpoint.Core.Internal;

namespace GHIElectronics.Endpoint.Update {
    // The update's indicator LED (InFieldUpdate.IndicatorPin): toggles at most
    // every 100 ms, and only when the installer reported progress, so a stuck
    // update stops blinking; after 10 s without progress the LED goes on. The
    // pin is opened on any board through its GPIO numbering, and reserved so
    // no other library takes it meanwhile.
    internal sealed class UpdateIndicator : IDisposable {
        private const string Owner = "InFieldUpdate indicator";

        private readonly int pin;
        private readonly int line;
        private readonly PinValue on;
        private readonly PinValue off;
        private readonly GpioController controller;
        private readonly object gate = new();
        private long activity;
        private bool running;
        private Thread? thread;

        public UpdateIndicator(int pin, PinValue onValue) {
            this.pin = pin;
            this.on = onValue;
            this.off = onValue == PinValue.High ? PinValue.Low : PinValue.High;
            PinReservations.Reserve(Owner, pin);  // throws when the pin is in use
            try {
                var board = BoardSupport.Current;
                this.line = board.GpioLineId(pin);
                this.controller = new GpioController(new LibGpiodDriver(board.GpioChipId(pin)));
                this.controller.OpenPin(this.line, PinMode.Output, this.off);
            }
            catch {
                this.controller?.Dispose();
                PinReservations.Release(pin);
                throw;
            }
        }

        public void Start() {
            this.Stop();
            lock (this.gate) {
                this.running = true;
            }
            this.thread = new Thread(this.Run) { IsBackground = true, Name = "InFieldUpdate indicator" };
            this.thread.Start();
        }

        // Called for every progress report of the installer
        public void Activity() => Interlocked.Increment(ref this.activity);

        public void Stop() {
            lock (this.gate) {
                this.running = false;
                Monitor.PulseAll(this.gate);
            }
            this.thread?.Join();
            this.thread = null;
        }

        public void Set(bool lit) => this.controller.Write(this.line, lit ? this.on : this.off);

        private void Run() {
            long seen = Interlocked.Read(ref this.activity);
            var changed = Environment.TickCount64;
            bool lit = false;
            lock (this.gate) {
                while (this.running) {
                    Monitor.Wait(this.gate, 100);
                    if (!this.running) {
                        break;
                    }
                    long now = Interlocked.Read(ref this.activity);
                    if (now != seen) {
                        seen = now;
                        changed = Environment.TickCount64;
                        lit = !lit;
                        this.Set(lit);
                    }
                    else if (!lit && Environment.TickCount64 - changed > 10000) {
                        lit = true;
                        this.Set(true);
                    }
                }
            }
        }

        public void Dispose() {
            this.Stop();
            this.controller.Dispose();
            PinReservations.Release(this.pin);
        }
    }
}
