using System.Device.Gpio;
using System.Diagnostics;
using System.Text.Json.Nodes;

namespace GHIElectronics.Endpoint.Update {
    /// <summary>
    /// Installs an update package (.epu) from any stream: a network download, a
    /// USB drive, an SD card. The package can hold the firmware from GHI
    /// Electronics, the application, or both; endpoint-cli makes application
    /// packages ("endpoint-cli pack app"). Same API as TinyCLR.
    /// </summary>
    /// <remarks>
    /// <see cref="Load"/> reads and checks the whole package; nothing on the
    /// board changes until <see cref="FlashAndReset"/>. After the restart the
    /// new version must keep running for 30 seconds (and the application, if
    /// it starts at boot) or the board goes back to the previous version by
    /// itself. The application can end that wait early with <see cref="Confirm"/>.
    /// <see cref="IndicatorPin"/> shows a board's update without a screen: the
    /// LED blinks while <see cref="Load"/> makes progress, goes on when the
    /// update fails or is stuck for 10 seconds, and is off otherwise (also during
    /// <see cref="FlashAndReset"/> and after the restart).
    /// </remarks>
    /// <example>
    /// <code>
    /// using var http = new HttpClient();
    /// using var stream = await http.GetStreamAsync("https://example.com/MyProduct-1.2.0.epu");
    /// var update = new InFieldUpdate();
    /// update.Load(stream);
    /// Console.WriteLine($"Installing {update.VerifyApplication()}");
    /// update.FlashAndReset();
    /// </code>
    /// </example>
    public sealed class InFieldUpdate : IDisposable {
        private const string Installer = "/usr/sbin/endpoint-update";

        private string? firmware;
        private string? application;
        private bool loaded;
        private UpdateIndicator? indicator;

        /// <summary>Creates the update. Throws <see cref="NotImplementedException"/> on a board without in-field update.</summary>
        public InFieldUpdate() {
            if (!File.Exists(Installer)) {
                throw new NotImplementedException("In-field update is not implemented on this board.");
            }
        }

        /// <summary>
        /// A pin with an LED that shows the update (null: no LED, the default):
        /// it blinks while <see cref="Load"/> makes progress, goes on when the
        /// update fails or is stuck for 10 seconds, and is off otherwise. The pin
        /// must be free: <see cref="Load"/> throws when it is in use. The
        /// application must not use it during the update.
        /// </summary>
        /// <example><c>update.IndicatorPin = EPDomino24.Gpio.Led;</c></example>
        public int? IndicatorPin { get; set; }

        /// <summary>The pin's value that lights the LED (default: <see cref="PinValue.High"/>)</summary>
        public PinValue IndicatorActiveState { get; set; } = PinValue.High;

        /// <summary>
        /// Reads the whole package from <paramref name="stream"/> and checks it:
        /// for this board, enough space, signed by GHI Electronics (firmware),
        /// made with the project key when the board holds one (application),
        /// not damaged. Any version installs: newer, the same, or older than what the board runs.
        /// </summary>
        /// <param name="stream">The package, read once from start to end</param>
        /// <param name="progress">Called with the bytes read and the package size, or null</param>
        /// <exception cref="InFieldUpdateException">The package was refused; <see cref="InFieldUpdateException.Reason"/> says why.</exception>
        public void Load(Stream stream, Action<long, long>? progress = null) {
            ArgumentNullException.ThrowIfNull(stream);
            this.loaded = false;
            this.firmware = null;
            this.application = null;
            this.indicator?.Dispose();  // a previous failure's LED
            this.indicator = null;
            if (this.IndicatorPin is int pin) {
                this.indicator = new UpdateIndicator(pin, this.IndicatorActiveState);
                this.indicator.Start();
            }
            try {
                this.LoadPackage(stream, progress);
                this.EndIndicator(true);
            }
            catch {
                this.EndIndicator(false);
                throw;
            }
        }

        // The load ended: off and released when it succeeded, on when it failed
        private void EndIndicator(bool ok) {
            if (this.indicator == null) {
                return;
            }
            this.indicator.Stop();
            this.indicator.Set(!ok);
            if (ok) {
                this.indicator.Dispose();
                this.indicator = null;
            }
        }

        private void LoadPackage(Stream stream, Action<long, long>? progress) {

            var start = new ProcessStartInfo(Installer) {
                RedirectStandardInput = true,
                RedirectStandardOutput = true,
                UseShellExecute = false,
            };
            start.ArgumentList.Add("load");
            start.ArgumentList.Add("--allow-older");   // any version installs: newer, the same, or older

            using var installer = Process.Start(start) ?? throw new InFieldUpdateException("internal", "The update could not start.");
            JsonObject? result = null;
            var reader = Task.Run(() => {
                string? line;
                while ((line = installer.StandardOutput.ReadLine()) != null) {
                    if (JsonNode.Parse(line) is not JsonObject message) {
                        continue;
                    }
                    if (message["progress"] is { } done) {
                        this.indicator?.Activity();
                        progress?.Invoke((long)done, (long?)message["total"] ?? 0);
                    }
                    else if (message["ok"] is not null) {
                        result = message;
                    }
                }
            });

            try {
                // Stops early when the board refuses the package: it reads no further
                var input = installer.StandardInput.BaseStream;
                var buffer = new byte[65536];
                int n;
                while (!reader.IsCompleted && (n = stream.Read(buffer, 0, buffer.Length)) > 0) {
                    input.Write(buffer, 0, n);
                }
                input.Flush();
            }
            catch (IOException) when (reader.Wait(TimeSpan.FromSeconds(10)) || reader.IsCompleted) {
                // The installer stopped reading: its result says why
            }
            finally {
                try {
                    installer.StandardInput.Close();
                }
                catch (IOException) {
                }
            }
            reader.Wait();
            installer.WaitForExit();

            if (result == null) {
                throw new InFieldUpdateException("internal", "The update ended without a result.");
            }
            if (!(bool)result["ok"]!) {
                throw new InFieldUpdateException((string?)result["error"] ?? "internal",
                                                 (string?)result["message"] ?? "The package was refused.");
            }
            this.firmware = (string?)result["firmware"];
            this.application = (string?)result["application"]?["version"];
            this.loaded = true;
        }

        /// <summary>The firmware version that <see cref="Load"/> loaded, or null when the package holds no firmware</summary>
        public string? VerifyFirmware() => this.firmware;

        /// <summary>The application version that <see cref="Load"/> loaded, or null when the package holds no application</summary>
        public string? VerifyApplication() => this.application;

        /// <summary>
        /// After an update, tells the board that the new version works: the
        /// board keeps it now instead of after its 30-second check. Call it once
        /// the application has checked what matters to it (network, sensors...);
        /// if it never does, the board keeps the old rule.
        /// </summary>
        /// <returns>False when no update waits to be confirmed, so it is safe to call at every start.</returns>
        public static bool Confirm() {
            if (!File.Exists(Installer)) {
                return false;
            }
            var start = new ProcessStartInfo(Installer) { RedirectStandardOutput = true, UseShellExecute = false };
            start.ArgumentList.Add("confirm");
            using var installer = Process.Start(start);
            if (installer == null) {
                return false;
            }
            var output = installer.StandardOutput.ReadToEnd();
            installer.WaitForExit();
            var result = output.Length > 0 ? JsonNode.Parse(output) as JsonObject : null;
            return result?["waiting"] is { } waiting && (bool)waiting;
        }

        /// <summary>
        /// Switches to what <see cref="Load"/> loaded and restarts the board.
        /// Does not return.
        /// </summary>
        /// <exception cref="InvalidOperationException">Nothing was loaded.</exception>
        public void FlashAndReset() {
            if (!this.loaded) {
                throw new InvalidOperationException("Load a package first.");
            }
            var start = new ProcessStartInfo(Installer) { RedirectStandardOutput = true, UseShellExecute = false };
            start.ArgumentList.Add("apply");
            using var installer = Process.Start(start) ?? throw new InFieldUpdateException("internal", "The update could not start.");
            var output = installer.StandardOutput.ReadToEnd();
            installer.WaitForExit();
            // Only a failure comes back with a result: on success the board is
            // already restarting, and this program is stopped with it
            var result = output.Length > 0 ? JsonNode.Parse(output) as JsonObject : null;
            if (result != null && result["ok"] is { } ok && !(bool)ok) {
                this.ShowFailure();
                throw new InFieldUpdateException((string?)result["error"] ?? "internal",
                                                 (string?)result["message"] ?? "The update could not be applied.");
            }
            Thread.Sleep(Timeout.Infinite);
        }

        // FlashAndReset failed: the LED goes on (and stays on until Dispose)
        private void ShowFailure() {
            if (this.IndicatorPin is not int pin) {
                return;
            }
            try {
                this.indicator ??= new UpdateIndicator(pin, this.IndicatorActiveState);
                this.indicator.Set(true);
            }
            catch (Exception) {
                // The LED cannot show it (pin taken meanwhile): the update's own error matters more
            }
        }

        /// <summary>Releases the indicator pin</summary>
        public void Dispose() {
            this.indicator?.Dispose();
            this.indicator = null;
        }
    }

    /// <summary>
    /// The board refused an update package or could not install it.
    /// </summary>
    public sealed class InFieldUpdateException : Exception {
        internal InFieldUpdateException(string reason, string message) : base(message) => this.Reason = reason;

        /// <summary>
        /// Why: wrong-board, not-enough-space, invalid-signature (firmware not
        /// signed by GHI Electronics), wrong-key (application not made with
        /// this board's project key), firmware-too-old (the
        /// application needs newer firmware), wrong-base (a changed-files
        /// package for another installed version), corrupted, or internal.
        /// </summary>
        public string Reason { get; }
    }
}
