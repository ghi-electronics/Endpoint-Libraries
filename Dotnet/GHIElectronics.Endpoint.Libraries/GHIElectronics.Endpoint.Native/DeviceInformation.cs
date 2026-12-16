using System.Runtime.InteropServices;
using System.Text.Json;
using GHIElectronics.Endpoint.Core;

namespace GHIElectronics.Endpoint.Native {

    /// <summary>Board identity, firmware version, and boot/auto-run configuration helpers.</summary>
    public static class DeviceInformation {

        /// <summary>Firmware version, for example <c>0.5.5.4</c>. Empty if the firmware did not stamp one.</summary>
        public static string Version => OsRelease("VERSION_ID");

        /// <summary>Date the firmware was built, as <c>yyyy-MM-dd</c>. Empty if the firmware did not stamp one.</summary>
        public static string Build => OsRelease("BUILD_ID");

        // The same file and keys endpoint-agent reports through "endpoint-cli info",
        // so every board and every language answers with one string.
        private static string OsRelease(string key) {
            foreach (var line in File.ReadLines("/etc/os-release")) {
                if (!line.StartsWith(key + "=")) continue;

                var value = line.Substring(key.Length + 1);
                return value.Length >= 2 && value[0] == '"' ? value.Substring(1, value.Length - 2) : value;
            }

            return "";
        }

        // endpoint-agent reads this at boot and starts whatever it names. Writing it
        // is all "endpoint-cli autostart" does, so a program can set itself to run at
        // boot without a board script and the same way on every board.
        private const string AutoRunFile = "/data/config/autostart.json";

        /// <summary>
        /// Makes the given program start at boot. Replaces any program already set.
        /// </summary>
        /// <param name="path">Full path to the program on the board, for example <c>/data/apps/my-app/my-app</c>. It runs in its own folder.</param>
        public static void EnableAutoRun(string path) {
            Directory.CreateDirectory(Path.GetDirectoryName(AutoRunFile));
            var folder = Path.GetDirectoryName(path) ?? "/";
            var temp = AutoRunFile + ".tmp";
            using (var file = new FileStream(temp, FileMode.Create, FileAccess.Write)) {
                var text = System.Text.Encoding.UTF8.GetBytes(
                    $"{{\"path\":\"{JsonEncodedText.Encode(path)}\",\"args\":[],\"env\":{{}},\"cwd\":\"{JsonEncodedText.Encode(folder)}\"}}");
                file.Write(text, 0, text.Length);
                file.Flush(true);   // on the card now: a reset right after keeps it
            }
            File.Move(temp, AutoRunFile, true);
            Sync();
        }

        /// <summary>Stops any program from starting at boot.</summary>
        public static void DisableAutoRun() {
            File.Delete(AutoRunFile);
            Sync();   // on the card now: a reset right after keeps it
        }

        [DllImport("libc", EntryPoint = "sync")]
        private static extern void Sync();

        /// <summary>The program set to start at boot, or <c>null</c> if there is none.</summary>
        public static string AutoRun {
            get {
                if (!File.Exists(AutoRunFile)) return null;

                using var settings = JsonDocument.Parse(File.ReadAllText(AutoRunFile));
                return settings.RootElement.TryGetProperty("path", out var path) ? path.GetString() : null;
            }
        }

        /// <summary>
        /// Returns <c>true</c> when the board booted from a removable SD card,
        /// <c>false</c> when it booted from the on-board eMMC.
        /// </summary>
        /// <remarks>
        /// Asks the card itself rather than the bootloader configuration, which is
        /// a different file on every board. Same answer as "endpoint-cli info".
        /// </remarks>
        public static bool SdBoot() {
            // The card holding the board's storage: "/dev/mmcblk1p6 /storage ext4 ..." ->
            // mmcblk1p6 -> the disk mmcblk1. The root itself is a system image file
            // (/dev/loop0) on firmware with in-field update, so it says nothing.
            var mounts = File.ReadLines("/proc/mounts").Select(line => line.Split(' ')).ToList();
            var root = mounts.FirstOrDefault(fields => fields.Length > 1 && fields[1] == "/storage")
                       ?? mounts.FirstOrDefault(fields => fields.Length > 1 && fields[1] == "/");
            if (root == null || !root[0].StartsWith("/dev/")) return false;

            var partition = root[0].Substring("/dev/".Length);
            var disk = Directory.EnumerateDirectories("/sys/block")
                .Select(Path.GetFileName)
                .FirstOrDefault(name => partition == name || Directory.Exists($"/sys/block/{name}/{partition}"));
            if (disk == null) return false;

            var type = $"/sys/block/{disk}/device/type";
            return File.Exists(type) && File.ReadAllText(type).TrimEnd().StartsWith("SD");
        }
    }
}
