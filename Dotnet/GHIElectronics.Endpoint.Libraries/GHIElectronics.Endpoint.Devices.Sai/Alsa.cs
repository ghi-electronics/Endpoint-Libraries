using System.Runtime.InteropServices;

namespace GHIElectronics.Endpoint.Devices.Sai {
    /// <summary>The ALSA calls (libasound, in the firmware) that SaiPlayback and SaiRecording need</summary>
    internal static unsafe partial class Alsa {
        private const string Library = "libasound.so.2";

        public const int StreamPlayback = 0;
        public const int StreamCapture = 1;
        public const int FormatS16Le = 2;
        public const int AccessReadWriteInterleaved = 3;

        public const int EPIPE = 32;   // underrun (playback) or overrun (recording)
        public const int ESTRPIPE = 86;
        public const int ENOENT = 2;
        public const int ENODEV = 19;
        public const int EBUSY = 16;

        [LibraryImport(Library, EntryPoint = "snd_pcm_open", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int Open(out nint pcm, string name, int stream, int mode);

        [LibraryImport(Library, EntryPoint = "snd_pcm_close")]
        public static partial int Close(nint pcm);

        [LibraryImport(Library, EntryPoint = "snd_pcm_set_params")]
        public static partial int SetParams(nint pcm, int format, int access, uint channels, uint rate, int softResample, uint latencyMicroseconds);

        [LibraryImport(Library, EntryPoint = "snd_pcm_get_params")]
        public static partial int GetParams(nint pcm, out nuint bufferSize, out nuint periodSize);

        [LibraryImport(Library, EntryPoint = "snd_pcm_writei")]
        public static partial nint WriteInterleaved(nint pcm, void* buffer, nuint frames);

        [LibraryImport(Library, EntryPoint = "snd_pcm_readi")]
        public static partial nint ReadInterleaved(nint pcm, void* buffer, nuint frames);

        [LibraryImport(Library, EntryPoint = "snd_pcm_wait")]
        public static partial int Wait(nint pcm, int timeoutMilliseconds);

        [LibraryImport(Library, EntryPoint = "snd_pcm_delay")]
        public static partial int Delay(nint pcm, out nint frames);

        [LibraryImport(Library, EntryPoint = "snd_pcm_recover")]
        public static partial int Recover(nint pcm, int error, int silent);

        [LibraryImport(Library, EntryPoint = "snd_pcm_prepare")]
        public static partial int Prepare(nint pcm);

        [LibraryImport(Library, EntryPoint = "snd_pcm_start")]
        public static partial int Start(nint pcm);

        [LibraryImport(Library, EntryPoint = "snd_pcm_drop")]
        public static partial int Drop(nint pcm);

        [LibraryImport(Library, EntryPoint = "snd_strerror")]
        private static partial nint StrError(int error);

        /// <summary>An IOException "<paramref name="what"/>: ALSA's reason"</summary>
        public static IOException Error(string what, int error) =>
            new($"{what}: {Marshal.PtrToStringUTF8(StrError(error)) ?? $"error {error}"}", error);

        /// <summary>
        /// Opens <paramref name="device"/> for 16-bit interleaved samples.
        /// Explains the usual mistakes (SAI not initialized, device in use).
        /// </summary>
        public static nint OpenPcm(string port, string device, int stream, int sampleRate, int channels, TimeSpan latency) {
            var direction = stream == StreamPlayback ? "playback" : "recording";
            var r = Open(out var pcm, device, stream, 0);
            if (r < 0) {
                if (r == -ENOENT || r == -ENODEV) {
                    throw new InvalidOperationException($"{port} has no sound card: call SaiController.Initialize({port}) first");
                }
                if (r == -EBUSY) {
                    throw new InvalidOperationException($"{port} {direction} is in use by another program (or another Sai{(stream == StreamPlayback ? "Playback" : "Recording")})");
                }
                throw Error($"Cannot open {port} {direction}", r);
            }

            var microseconds = (uint)Math.Clamp(latency.TotalMicroseconds, 1000, 2_000_000);
            r = SetParams(pcm, FormatS16Le, AccessReadWriteInterleaved, (uint)channels, (uint)sampleRate, 1, microseconds);
            if (r < 0) {
                Close(pcm);
                throw Error($"{port} cannot {(stream == StreamPlayback ? "play" : "record")} {channels} channel(s) at {sampleRate} Hz", r);
            }
            return pcm;
        }
    }
}
