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
    /// itself.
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
    public sealed class InFieldUpdate {
        private const string Installer = "/usr/sbin/endpoint-update";

        private string? firmware;
        private string? application;
        private bool loaded;

        /// <summary>Creates the update. Throws <see cref="NotImplementedException"/> on a board without in-field update.</summary>
        public InFieldUpdate() {
            if (!File.Exists(Installer)) {
                throw new NotImplementedException("In-field update is not implemented on this board.");
            }
        }

        /// <summary>Accept a package older than what the board runs (false: such a package is refused)</summary>
        public bool AllowOlderVersion { get; set; }

        /// <summary>
        /// Reads the whole package from <paramref name="stream"/> and checks it:
        /// for this board, enough space, signed by GHI Electronics (firmware),
        /// made with the project key when the board holds one (application),
        /// newer than what the board runs, not damaged.
        /// </summary>
        /// <param name="stream">The package, read once from start to end</param>
        /// <param name="progress">Called with the bytes read and the package size, or null</param>
        /// <exception cref="InFieldUpdateException">The package was refused; <see cref="InFieldUpdateException.Reason"/> says why.</exception>
        public void Load(Stream stream, Action<long, long>? progress = null) {
            ArgumentNullException.ThrowIfNull(stream);
            this.loaded = false;
            this.firmware = null;
            this.application = null;

            var start = new ProcessStartInfo(Installer) {
                RedirectStandardInput = true,
                RedirectStandardOutput = true,
                UseShellExecute = false,
            };
            start.ArgumentList.Add("load");
            if (this.AllowOlderVersion) {
                start.ArgumentList.Add("--allow-older");
            }

            using var installer = Process.Start(start) ?? throw new InFieldUpdateException("internal", "The update could not start.");
            JsonObject? result = null;
            var reader = Task.Run(() => {
                string? line;
                while ((line = installer.StandardOutput.ReadLine()) != null) {
                    if (JsonNode.Parse(line) is not JsonObject message) {
                        continue;
                    }
                    if (message["progress"] is { } done) {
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
                throw new InFieldUpdateException((string?)result["error"] ?? "internal",
                                                 (string?)result["message"] ?? "The update could not be applied.");
            }
            Thread.Sleep(Timeout.Infinite);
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
        /// this board's project key), older-version, firmware-too-old (the
        /// application needs newer firmware), wrong-base (a changed-files
        /// package for another installed version), corrupted, or internal.
        /// </summary>
        public string Reason { get; }
    }
}
