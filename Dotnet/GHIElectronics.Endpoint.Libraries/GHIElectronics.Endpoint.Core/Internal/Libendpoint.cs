using System.Runtime.InteropServices;

namespace GHIElectronics.Endpoint.Core.Internal {
    /// <summary>
    /// libendpoint, the board's library that .NET, Python and C++ share for the
    /// features with real logic (storage, USB host, live sound). It comes in this package
    /// (runtimes/linux-arm/native). Every function returns 0, or the kind of
    /// error: <see cref="Check"/> throws the matching .NET exception.
    /// </summary>
    internal static unsafe partial class Libendpoint {
        private const string Library = "libendpoint";

        [LibraryImport(Library, EntryPoint = "endpoint_last_error")]
        private static partial byte* LastError();

        public static void Check(int result) {
            if (result == 0) {
                return;
            }
            var message = Marshal.PtrToStringUTF8((nint)LastError()) ?? "";
            throw result switch {
                1 => new ArgumentException(message),
                2 => new ArgumentOutOfRangeException(null, message),
                3 => new InvalidOperationException(message),
                5 => new NotSupportedException(message),
                6 => new ObjectDisposedException(null, message),
                7 => new NotImplementedException(message),
                8 => new TimeoutException(message),
                _ => new IOException(message),
            };
        }

        // SD cards and USB drives: the callback (context, hdc, status, volume label) runs on the library's storage thread

        // One named control of a sound card's mixer, in % of its range or in dB
        [LibraryImport(Library, EntryPoint = "endpoint_mixer_get_percent", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int MixerGetPercent(string card, string control, int capture, out int percent);

        [LibraryImport(Library, EntryPoint = "endpoint_mixer_set_percent", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int MixerSetPercent(string card, string control, int capture, int percent);

        [LibraryImport(Library, EntryPoint = "endpoint_mixer_set_decibels", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int MixerSetDecibels(string card, string control, int capture, double decibels);

        // Live audio on any sound card (SoundPlayback, SoundRecording): created by name, then the
        // same calls as the native SaiPlayback / SaiRecording (one engine for .NET, Python and C++)
        [LibraryImport(Library, EntryPoint = "endpoint_soundplayback_create", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int SoundPlaybackCreate(string device, int sampleRate, int channels, double queueSeconds, double latencySeconds,
                                                      out nint playback, out double actualLatency);

        [LibraryImport(Library, EntryPoint = "endpoint_saiplayback_dispose")]
        public static partial int SoundPlaybackDispose(nint playback);

        [LibraryImport(Library, EntryPoint = "endpoint_saiplayback_start")]
        public static partial int SoundPlaybackStart(nint playback);

        [LibraryImport(Library, EntryPoint = "endpoint_saiplayback_stop")]
        public static partial int SoundPlaybackStop(nint playback);

        [LibraryImport(Library, EntryPoint = "endpoint_saiplayback_write")]
        public static partial int SoundPlaybackWrite(nint playback, short* samples, int count, out long position);

        [LibraryImport(Library, EntryPoint = "endpoint_saiplayback_clear")]
        public static partial int SoundPlaybackClear(nint playback);

        [LibraryImport(Library, EntryPoint = "endpoint_saiplayback_position")]
        public static partial int SoundPlaybackPosition(nint playback, out long position);

        [LibraryImport(Library, EntryPoint = "endpoint_saiplayback_end_position")]
        public static partial int SoundPlaybackEndPosition(nint playback, out long position);

        [LibraryImport(Library, EntryPoint = "endpoint_saiplayback_pending")]
        public static partial int SoundPlaybackPending(nint playback, out double seconds);

        [LibraryImport(Library, EntryPoint = "endpoint_saiplayback_wait_until_played")]
        public static partial int SoundPlaybackWaitUntilPlayed(nint playback, double timeoutSeconds, out int played);

        [LibraryImport(Library, EntryPoint = "endpoint_saiplayback_state")]
        public static partial int SoundPlaybackState(nint playback, out int running, out int underruns);

        [LibraryImport(Library, EntryPoint = "endpoint_soundrecording_create", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int SoundRecordingCreate(string device, int sampleRate, int channels, double latencySeconds,
                                                       out nint recording, out double actualLatency);

        [LibraryImport(Library, EntryPoint = "endpoint_sairecording_dispose")]
        public static partial int SoundRecordingDispose(nint recording);

        [LibraryImport(Library, EntryPoint = "endpoint_sairecording_start")]
        public static partial int SoundRecordingStart(nint recording);

        [LibraryImport(Library, EntryPoint = "endpoint_sairecording_stop")]
        public static partial int SoundRecordingStop(nint recording);

        [LibraryImport(Library, EntryPoint = "endpoint_sairecording_read")]
        public static partial int SoundRecordingRead(nint recording, short* samples, int count);

        [LibraryImport(Library, EntryPoint = "endpoint_sairecording_state")]
        public static partial int SoundRecordingState(nint recording, out int running, out int overruns);

        // A sound card's own volume in % (SoundPlayback.Volume, SoundRecording.Volume); capture 1 = recording
        [LibraryImport(Library, EntryPoint = "endpoint_soundcard_get_volume", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int SoundCardGetVolume(string device, int capture, out int percent);

        [LibraryImport(Library, EntryPoint = "endpoint_soundcard_set_volume", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int SoundCardSetVolume(string device, int capture, int percent);

        [LibraryImport(Library, EntryPoint = "endpoint_storage_create", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int StorageCreate(string name, delegate* unmanaged<nint, nint, int, byte*, void> callback,
                                                nint context, out nint controller);

        [LibraryImport(Library, EntryPoint = "endpoint_storage_dispose")]
        public static partial int StorageDispose(nint controller);

        [LibraryImport(Library, EntryPoint = "endpoint_storage_enable")]
        public static partial int StorageEnable(nint controller);

        [LibraryImport(Library, EntryPoint = "endpoint_storage_disable")]
        public static partial int StorageDisable(nint controller);

        [LibraryImport(Library, EntryPoint = "endpoint_storage_mount")]
        public static partial int StorageMount(nint hdc, byte* name, int nameSize);

        [LibraryImport(Library, EntryPoint = "endpoint_storage_flush")]
        public static partial int StorageFlush(nint hdc);

        [LibraryImport(Library, EntryPoint = "endpoint_storage_unmount")]
        public static partial int StorageUnmount(nint hdc);

        // USB host: the callback (context, status, device id, type, vendor id, product id, device name,
        // manufacturer, product, serial number) runs on the library's USB thread

        [LibraryImport(Library, EntryPoint = "endpoint_usbhost_create")]
        public static partial int UsbHostCreate(delegate* unmanaged<nint, int, uint, int, int, int, byte*, byte*, byte*, byte*, void> callback,
                                                nint context, out nint controller);

        [LibraryImport(Library, EntryPoint = "endpoint_usbhost_dispose")]
        public static partial int UsbHostDispose(nint controller);

        [LibraryImport(Library, EntryPoint = "endpoint_usbhost_enable")]
        public static partial int UsbHostEnable(nint controller);

        [LibraryImport(Library, EntryPoint = "endpoint_usbhost_disable")]
        public static partial int UsbHostDisable(nint controller);

        // USB keyboards, mice and joysticks: the callback (context, event, a, b, c, d, e) runs on the device's own thread

        [LibraryImport(Library, EntryPoint = "endpoint_input_open", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int InputOpen(string deviceName, int type, delegate* unmanaged<nint, int, int, int, int, int, int, void> callback,
                                            nint context, out nint device);

        [LibraryImport(Library, EntryPoint = "endpoint_input_close")]
        public static partial int InputClose(nint device);

        [LibraryImport(Library, EntryPoint = "endpoint_input_info")]
        public static partial int InputInfo(nint device, out int vendorId, out int productId, out int connected, out int capabilities);

        [LibraryImport(Library, EntryPoint = "endpoint_input_key_state")]
        public static partial int InputKeyState(nint device, int key, out int state);

        [LibraryImport(Library, EntryPoint = "endpoint_input_mouse_state")]
        public static partial int InputMouseState(nint device, out int x, out int y, out int wheel, out int buttons);

        [LibraryImport(Library, EntryPoint = "endpoint_input_joystick_state")]
        public static partial int InputJoystickState(nint device, int cursor, out int x, out int y, out int hat, out uint buttons);

        [LibraryImport(Library, EntryPoint = "endpoint_input_set_cursor_bounds")]
        public static partial int InputSetCursorBounds(nint device, int cursor, int minX, int maxX, int minY, int maxY);

        [LibraryImport(Library, EntryPoint = "endpoint_input_set_cursor_position")]
        public static partial int InputSetCursorPosition(nint device, int x, int y);

        [LibraryImport(Library, EntryPoint = "endpoint_input_set_scale")]
        public static partial int InputSetScale(nint device, double scale);

        // A program's own USB devices (RawDevice, HidDevice): the callback (context) runs once, on the
        // device's own thread, when it is unplugged

        [LibraryImport(Library, EntryPoint = "endpoint_usbraw_open", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int UsbRawOpen(string deviceName, delegate* unmanaged<nint, void> unplugged, nint context, out nint device);

        [LibraryImport(Library, EntryPoint = "endpoint_usbraw_close")]
        public static partial int UsbRawClose(nint device);

        [LibraryImport(Library, EntryPoint = "endpoint_usbraw_info")]
        public static partial int UsbRawInfo(nint device, out int vendorId, out int productId, out int connected);

        [LibraryImport(Library, EntryPoint = "endpoint_usbraw_control")]
        public static partial int UsbRawControl(nint device, int requestType, int request, int value, int index, byte* data, int length,
                                                int timeoutMs, out int transferred);

        [LibraryImport(Library, EntryPoint = "endpoint_usbraw_transfer")]
        public static partial int UsbRawTransfer(nint device, int endpoint, byte* data, int length, int timeoutMs, out int transferred);

        [LibraryImport(Library, EntryPoint = "endpoint_hid_open", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int HidOpen(string deviceName, delegate* unmanaged<nint, void> unplugged, nint context, out nint device);

        [LibraryImport(Library, EntryPoint = "endpoint_hid_close")]
        public static partial int HidClose(nint device);

        [LibraryImport(Library, EntryPoint = "endpoint_hid_info")]
        public static partial int HidInfo(nint device, out int vendorId, out int productId, out int connected, byte* name, int nameSize);

        [LibraryImport(Library, EntryPoint = "endpoint_hid_report_descriptor")]
        public static partial int HidReportDescriptor(nint device, byte* buffer, int size, out int length);

        [LibraryImport(Library, EntryPoint = "endpoint_hid_write")]
        public static partial int HidWrite(nint device, byte* data, int length, out int written);

        [LibraryImport(Library, EntryPoint = "endpoint_hid_read")]
        public static partial int HidRead(nint device, byte* buffer, int size, int timeoutMs, out int length);

        [LibraryImport(Library, EntryPoint = "endpoint_hid_get_feature")]
        public static partial int HidGetFeature(nint device, byte* buffer, int size, out int length);

        [LibraryImport(Library, EntryPoint = "endpoint_hid_send_feature")]
        public static partial int HidSendFeature(nint device, byte* data, int length);

        [LibraryImport(Library, EntryPoint = "endpoint_printer_open", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int PrinterOpen(string deviceName, delegate* unmanaged<nint, void> unplugged, nint context, out nint device);

        [LibraryImport(Library, EntryPoint = "endpoint_printer_close")]
        public static partial int PrinterClose(nint device);

        [LibraryImport(Library, EntryPoint = "endpoint_printer_info")]
        public static partial int PrinterInfo(nint device, out int vendorId, out int productId, out int connected);

        [LibraryImport(Library, EntryPoint = "endpoint_printer_device_id")]
        public static partial int PrinterDeviceId(nint device, byte* text, int size);

        [LibraryImport(Library, EntryPoint = "endpoint_printer_status")]
        public static partial int PrinterStatus(nint device, out int status);

        [LibraryImport(Library, EntryPoint = "endpoint_printer_write")]
        public static partial int PrinterWrite(nint device, byte* data, int length, int timeoutMs, out int written);

        [LibraryImport(Library, EntryPoint = "endpoint_printer_read")]
        public static partial int PrinterRead(nint device, byte* buffer, int size, int timeoutMs, out int length);

        // MP3 decoding, for PlayMp3 (GHIElectronics.Endpoint.Devices.Sound)

        [LibraryImport(Library, EntryPoint = "endpoint_mp3_open", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int Mp3Open(string? path, byte* data, int length, out nint decoder, out int sampleRate, out int channels, out long samples);

        [LibraryImport(Library, EntryPoint = "endpoint_mp3_read")]
        public static partial int Mp3Read(nint decoder, short* samples, int count, out int got);

        [LibraryImport(Library, EntryPoint = "endpoint_mp3_close")]
        public static partial int Mp3Close(nint decoder);

        // DCMI (DcmiController, GHIElectronics.Endpoint.Devices.Camera): frame (context, data, length, width, height,
        // pixelFormat) runs on the camera interface's own thread
        [LibraryImport(Library, EntryPoint = "endpoint_dcmi_find_device", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int DcmiFindDevice(string driver, byte* buffer, int size);

        [LibraryImport(Library, EntryPoint = "endpoint_dcmi_open", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int DcmiOpen(string deviceName, delegate* unmanaged<nint, byte*, int, int, int, int, void> frame,
                                           nint context, out nint dcmi);

        [LibraryImport(Library, EntryPoint = "endpoint_dcmi_close")]
        public static partial int DcmiClose(nint dcmi);

        [LibraryImport(Library, EntryPoint = "endpoint_dcmi_set_bus")]
        public static partial int DcmiSetBus(nint dcmi, int hsyncHigh, int vsyncHigh, int pclkRising, int embedded, int dataWidth);

        [LibraryImport(Library, EntryPoint = "endpoint_dcmi_set_clock")]
        public static partial int DcmiSetClock(nint dcmi, int hz, out int actual);

        [LibraryImport(Library, EntryPoint = "endpoint_dcmi_get_clock")]
        public static partial int DcmiGetClock(nint dcmi, out int hz);

        [LibraryImport(Library, EntryPoint = "endpoint_dcmi_set_format")]
        public static partial int DcmiSetFormat(nint dcmi, int width, int height, int pixelFormat);

        [LibraryImport(Library, EntryPoint = "endpoint_dcmi_get_format")]
        public static partial int DcmiGetFormat(nint dcmi, out int width, out int height, out int pixelFormat, out int frameSize);

        [LibraryImport(Library, EntryPoint = "endpoint_dcmi_set_output")]
        public static partial int DcmiSetOutput(nint dcmi, int output, int jpegQuality);

        [LibraryImport(Library, EntryPoint = "endpoint_dcmi_capture")]
        public static partial int DcmiCapture(nint dcmi, byte* buffer, int size, int timeoutMs, out int length);

        [LibraryImport(Library, EntryPoint = "endpoint_dcmi_start_streaming")]
        public static partial int DcmiStartStreaming(nint dcmi);

        [LibraryImport(Library, EntryPoint = "endpoint_dcmi_stop_streaming")]
        public static partial int DcmiStopStreaming(nint dcmi);

        // Webcams (Webcam, GHIElectronics.Endpoint.Devices.Camera): frame (context, jpeg, length, width, height) and
        // unplugged (context) run on the camera's own threads

        [LibraryImport(Library, EntryPoint = "endpoint_camera_open", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int CameraOpen(string deviceName, delegate* unmanaged<nint, byte*, int, int, int, void> frame,
                                             delegate* unmanaged<nint, void> unplugged, nint context, out nint camera);

        [LibraryImport(Library, EntryPoint = "endpoint_camera_close")]
        public static partial int CameraClose(nint camera);

        [LibraryImport(Library, EntryPoint = "endpoint_camera_info")]
        public static partial int CameraInfo(nint camera, byte* name, int nameSize, out int connected, out int formats);

        [LibraryImport(Library, EntryPoint = "endpoint_camera_format")]
        public static partial int CameraFormat(nint camera, int index, out int width, out int height, out int pixelFormat, out int maxFrameRate);

        [LibraryImport(Library, EntryPoint = "endpoint_camera_get_resolution")]
        public static partial int CameraGetResolution(nint camera, out int width, out int height, out int pixelFormat, out int frameRate);

        [LibraryImport(Library, EntryPoint = "endpoint_camera_set_resolution")]
        public static partial int CameraSetResolution(nint camera, int width, int height, int frameRate, int pixelFormat);

        [LibraryImport(Library, EntryPoint = "endpoint_camera_get_quality")]
        public static partial int CameraGetQuality(nint camera, out int quality);

        [LibraryImport(Library, EntryPoint = "endpoint_camera_set_quality")]
        public static partial int CameraSetQuality(nint camera, int quality);

        [LibraryImport(Library, EntryPoint = "endpoint_camera_capture")]
        public static partial int CameraCapture(nint camera, int timeoutMs, out byte* jpeg, out int length);

        [LibraryImport(Library, EntryPoint = "endpoint_camera_free")]
        public static partial int CameraFree(byte* jpeg);

        [LibraryImport(Library, EntryPoint = "endpoint_camera_start_streaming")]
        public static partial int CameraStartStreaming(nint camera);

        [LibraryImport(Library, EntryPoint = "endpoint_camera_stop_streaming")]
        public static partial int CameraStopStreaming(nint camera);

        [LibraryImport(Library, EntryPoint = "endpoint_camera_get_control")]
        public static partial int CameraGetControl(nint camera, int control, out int supported, out int minimum, out int maximum,
                                                   out int step, out int defaultValue, out int value);

        [LibraryImport(Library, EntryPoint = "endpoint_camera_set_control")]
        public static partial int CameraSetControl(nint camera, int control, int value);

        // NetworkController. type is 0=Ethernet, 1=WiFi.
        // NetworkEnableJson applies the program's settings (one network.json
        // section as JSON text) synchronously in the caller's process: ip
        // link up, udhcpc, wpa_supplicant, etc. Errors come back through the
        // normal return code / endpoint_last_error.

        [LibraryImport(Library, EntryPoint = "endpoint_network_get_interface_name")]
        public static partial int NetworkGetInterfaceName(int type, byte* buffer, int size);

        [LibraryImport(Library, EntryPoint = "endpoint_network_enable")]
        public static partial int NetworkEnable(int type);

        [LibraryImport(Library, EntryPoint = "endpoint_network_enable_json", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int NetworkEnableJson(int type, string sectionJson);

        // The board's WiFi access point: its devices as JSON (see CApi.h)
        [LibraryImport(Library, EntryPoint = "endpoint_network_ap_supported")]
        public static partial int NetworkApSupported(out int supported);

        [LibraryImport(Library, EntryPoint = "endpoint_network_ap_clients")]
        public static partial int NetworkApClients(byte* json, int size, out int needed);

        [LibraryImport(Library, EntryPoint = "endpoint_network_ap_disconnect_client", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int NetworkApDisconnectClient(string macAddress);

        [LibraryImport(Library, EntryPoint = "endpoint_network_ap_watch")]
        public static partial int NetworkApWatch(delegate* unmanaged<nint, int, byte*, void> callback, nint context, out nint watcher);

        [LibraryImport(Library, EntryPoint = "endpoint_network_ap_unwatch")]
        public static partial int NetworkApUnwatch(nint watcher);

        [LibraryImport(Library, EntryPoint = "endpoint_network_disable")]
        public static partial int NetworkDisable(int type);

        [LibraryImport(Library, EntryPoint = "endpoint_network_is_enabled")]
        public static partial int NetworkIsEnabled(int type, out int result);

        [LibraryImport(Library, EntryPoint = "endpoint_network_is_connected")]
        public static partial int NetworkIsConnected(int type, out int result);

        // DisplayController. One built-in display per board (type none or
        // parallel). DisplayEnableJson applies the program's settings (a
        // whole display.json as JSON text) synchronously in the caller's
        // process (panel driver + backlight).

        [LibraryImport(Library, EntryPoint = "endpoint_display_enable")]
        public static partial int DisplayEnable();

        [LibraryImport(Library, EntryPoint = "endpoint_display_enable_json", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int DisplayEnableJson(string configJson);

        [LibraryImport(Library, EntryPoint = "endpoint_display_disable")]
        public static partial int DisplayDisable();

        [LibraryImport(Library, EntryPoint = "endpoint_display_is_enabled")]
        public static partial int DisplayIsEnabled(out int result);

        // Touchscreens. Callback runs on the device's own thread:
        //   (context, eventType 0=Pressed/1=Released/2=Moved, pointCount, ids, xs, ys)

        [LibraryImport(Library, EntryPoint = "endpoint_touch_find_default")]
        public static partial int TouchFindDefault(byte* buffer, int size);

        [LibraryImport(Library, EntryPoint = "endpoint_touch_open", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int TouchOpen(string deviceName,
                                            delegate* unmanaged<nint, int, int, int*, int*, int*, void> callback,
                                            nint context, out nint device);

        [LibraryImport(Library, EntryPoint = "endpoint_touch_close")]
        public static partial int TouchClose(nint device);

        [LibraryImport(Library, EntryPoint = "endpoint_touch_info")]
        public static partial int TouchInfo(nint device, out int vendorId, out int productId,
                                            out int connected, out int width, out int height);

        // UI (LVGL under the hood). Lifecycle, then shared widget ops, then
        // per-widget-type functions. Events pass a function pointer + context;
        // the context is owned by the caller for the subscription's lifetime.

        [LibraryImport(Library, EntryPoint = "endpoint_ui_initialize")]
        public static partial int UiInitialize();

        [LibraryImport(Library, EntryPoint = "endpoint_ui_run")]
        public static partial int UiRun();

        [LibraryImport(Library, EntryPoint = "endpoint_ui_stop")]
        public static partial int UiStop();

        [LibraryImport(Library, EntryPoint = "endpoint_ui_touch_attach")]
        public static partial int UiTouchAttach();

        [LibraryImport(Library, EntryPoint = "endpoint_ui_touch_feed")]
        public static partial int UiTouchFeed(int x, int y, int pressed);

        public unsafe delegate void UiTimerCallback(nint context);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_timer_create")]
        public static partial int UiTimerCreate(uint periodMs,
                                                 nint callback, nint context,
                                                 out nint outTimer);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_timer_set_period")]
        public static partial int UiTimerSetPeriod(nint timer, uint periodMs);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_timer_delete")]
        public static partial int UiTimerDelete(nint timer);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_widget_destroy")]
        public static partial int UiWidgetDestroy(nint widget);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_widget_set_pos")]
        public static partial int UiWidgetSetPos(nint widget, int x, int y);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_widget_set_x")]
        public static partial int UiWidgetSetX(nint widget, int x);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_widget_set_y")]
        public static partial int UiWidgetSetY(nint widget, int y);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_widget_get_pos")]
        public static partial int UiWidgetGetPos(nint widget, out int x, out int y);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_widget_set_size")]
        public static partial int UiWidgetSetSize(nint widget, int width, int height);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_widget_set_width")]
        public static partial int UiWidgetSetWidth(nint widget, int width);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_widget_set_height")]
        public static partial int UiWidgetSetHeight(nint widget, int height);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_widget_get_size")]
        public static partial int UiWidgetGetSize(nint widget, out int width, out int height);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_widget_set_visible")]
        public static partial int UiWidgetSetVisible(nint widget, int visible);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_widget_get_visible")]
        public static partial int UiWidgetGetVisible(nint widget, out int visible);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_widget_set_bg_color")]
        public static partial int UiWidgetSetBgColor(nint widget, uint rgb);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_widget_set_bg_gradient")]
        public static partial int UiWidgetSetBgGradient(nint widget, uint rgbStart, uint rgbEnd, int direction);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_widget_set_bg_image")]
        public static partial int UiWidgetSetBgImage(nint widget, byte* data, int dataLen, int width, int height);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_subscribe_clicked")]
        public static partial int UiSubscribeClicked(nint widget, delegate* unmanaged<nint, void> cb, nint context);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_subscribe_value_changed")]
        public static partial int UiSubscribeValueChanged(nint widget, delegate* unmanaged<nint, void> cb, nint context);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_screen_create")]
        public static partial int UiScreenCreate(out nint screen);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_screen_load")]
        public static partial int UiScreenLoad(nint screen);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_screen_active")]
        public static partial int UiScreenActive(out nint screen);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_container_create")]
        public static partial int UiContainerCreate(nint parent, out nint container);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_border_create")]
        public static partial int UiBorderCreate(nint parent, out nint border);
        [LibraryImport(Library, EntryPoint = "endpoint_ui_border_set_thickness")]
        public static partial int UiBorderSetThickness(nint border, int px);
        [LibraryImport(Library, EntryPoint = "endpoint_ui_border_set_brush")]
        public static partial int UiBorderSetBrush(nint border, uint rgb);
        [LibraryImport(Library, EntryPoint = "endpoint_ui_border_set_corner_radius")]
        public static partial int UiBorderSetCornerRadius(nint border, int px);
        [LibraryImport(Library, EntryPoint = "endpoint_ui_border_set_padding")]
        public static partial int UiBorderSetPadding(nint border, int px);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_stackpanel_create")]
        public static partial int UiStackPanelCreate(nint parent, out nint panel);
        [LibraryImport(Library, EntryPoint = "endpoint_ui_stackpanel_set_orientation")]
        public static partial int UiStackPanelSetOrientation(nint panel, int orientation);
        [LibraryImport(Library, EntryPoint = "endpoint_ui_stackpanel_set_spacing")]
        public static partial int UiStackPanelSetSpacing(nint panel, int px);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_widget_set_margin")]
        public static partial int UiWidgetSetMargin(nint widget, int left, int top, int right, int bottom);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_grid_create")]
        public static partial int UiGridCreate(nint parent, out nint grid);
        [LibraryImport(Library, EntryPoint = "endpoint_ui_grid_set_definitions")]
        public static partial int UiGridSetDefinitions(nint panel, int* cols, int colCount, int* rows, int rowCount);
        [LibraryImport(Library, EntryPoint = "endpoint_ui_grid_set_cell")]
        public static partial int UiGridSetCell(nint child, int column, int columnSpan, int row, int rowSpan);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_dockpanel_create")]
        public static partial int UiDockPanelCreate(nint parent, out nint panel);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_menu_create")]
        public static partial int UiMenuCreate(nint parent, out nint menu);
        [LibraryImport(Library, EntryPoint = "endpoint_ui_menu_set_background")]
        public static partial int UiMenuSetBackground(nint menu, uint rgb);
        [LibraryImport(Library, EntryPoint = "endpoint_ui_menuitem_create", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int UiMenuItemCreate(nint parent, string header, int itemWidth, out nint item);
        [LibraryImport(Library, EntryPoint = "endpoint_ui_menuitem_create_dropdown", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int UiMenuItemCreateDropdown(nint parent, string header, string joined, int itemWidth, out nint item);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_calendar_create")]
        public static partial int UiCalendarCreate(nint parent, out nint cal);
        [LibraryImport(Library, EntryPoint = "endpoint_ui_calendar_set_showed_date")]
        public static partial int UiCalendarSetShowedDate(nint cal, int year, int month);
        [LibraryImport(Library, EntryPoint = "endpoint_ui_calendar_set_today")]
        public static partial int UiCalendarSetToday(nint cal, int year, int month, int day);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_datagrid_create")]
        public static partial int UiDataGridCreate(nint parent, out nint grid);
        [LibraryImport(Library, EntryPoint = "endpoint_ui_datagrid_set_size")]
        public static partial int UiDataGridSetSize(nint grid, int cols, int rows);
        [LibraryImport(Library, EntryPoint = "endpoint_ui_datagrid_set_cell", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int UiDataGridSetCell(nint grid, int row, int col, string text);
        [LibraryImport(Library, EntryPoint = "endpoint_ui_datagrid_set_column_width")]
        public static partial int UiDataGridSetColumnWidth(nint grid, int col, int px);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_treeview_create")]
        public static partial int UiTreeViewCreate(nint parent, out nint tree);
        [LibraryImport(Library, EntryPoint = "endpoint_ui_treeview_add_node", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int UiTreeViewAddNode(nint tree, int depth, int isExpanded, int hasChildren, string header, out nint node);
        [LibraryImport(Library, EntryPoint = "endpoint_ui_treeview_clear")]
        public static partial int UiTreeViewClear(nint tree);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_chart_create")]
        public static partial int UiChartCreate(nint parent, out nint chart);
        [LibraryImport(Library, EntryPoint = "endpoint_ui_chart_set_mode")]
        public static partial int UiChartSetMode(nint chart, int mode);
        [LibraryImport(Library, EntryPoint = "endpoint_ui_chart_set_colors")]
        public static partial int UiChartSetColors(nint chart, uint pointColor, uint areaColor, uint labelColor);
        [LibraryImport(Library, EntryPoint = "endpoint_ui_chart_set_division")]
        public static partial int UiChartSetDivision(nint chart, int yDivisions);
        [LibraryImport(Library, EntryPoint = "endpoint_ui_chart_set_points")]
        public static partial int UiChartSetPoints(nint chart, int* values, int count);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_gauge_create")]
        public static partial int UiGaugeCreate(nint parent, int width, int height, out nint gauge);
        [LibraryImport(Library, EntryPoint = "endpoint_ui_gauge_set_range")]
        public static partial int UiGaugeSetRange(nint gauge, int min, int max);
        [LibraryImport(Library, EntryPoint = "endpoint_ui_gauge_set_value")]
        public static partial int UiGaugeSetValue(nint gauge, int value);
        [LibraryImport(Library, EntryPoint = "endpoint_ui_gauge_set_sweep")]
        public static partial int UiGaugeSetSweep(nint gauge, int degrees);
        [LibraryImport(Library, EntryPoint = "endpoint_ui_gauge_set_needle_shape")]
        public static partial int UiGaugeSetNeedleShape(nint gauge, int centerY1000, int length1000);
        [LibraryImport(Library, EntryPoint = "endpoint_ui_gauge_show_scale")]
        public static partial int UiGaugeShowScale(nint gauge, int visible);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_button_create")]
        public static partial int UiButtonCreate(nint parent, out nint button);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_button_set_text", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int UiButtonSetText(nint button, string text);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_button_set_bg_color")]
        public static partial int UiButtonSetBgColor(nint button, uint rgb);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_button_set_text_color")]
        public static partial int UiButtonSetTextColor(nint button, uint rgb);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_button_set_font_size")]
        public static partial int UiButtonSetFontSize(nint button, int size);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_label_create")]
        public static partial int UiLabelCreate(nint parent, out nint label);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_label_set_text", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int UiLabelSetText(nint label, string text);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_label_set_color")]
        public static partial int UiLabelSetColor(nint label, uint rgb);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_label_set_font_size")]
        public static partial int UiLabelSetFontSize(nint label, int size);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_label_set_text_align")]
        public static partial int UiLabelSetTextAlign(nint label, int align);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_image_create")]
        public static partial int UiImageCreate(nint parent, out nint image);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_image_set_source")]
        public static partial int UiImageSetSource(nint image, byte* rgb565Pixels, int byteCount, int width, int height);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_textbox_create")]
        public static partial int UiTextBoxCreate(nint parent, out nint textbox);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_textbox_set_text", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int UiTextBoxSetText(nint textbox, string text);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_textbox_get_text")]
        public static partial int UiTextBoxGetText(nint textbox, byte* outBuf, int outSize);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_textbox_set_placeholder", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int UiTextBoxSetPlaceholder(nint textbox, string placeholder);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_slider_create")]
        public static partial int UiSliderCreate(nint parent, out nint slider);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_slider_set_range")]
        public static partial int UiSliderSetRange(nint slider, int min, int max);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_slider_set_value")]
        public static partial int UiSliderSetValue(nint slider, int value);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_slider_get_value")]
        public static partial int UiSliderGetValue(nint slider, out int value);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_checkbox_create")]
        public static partial int UiCheckBoxCreate(nint parent, out nint checkbox);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_checkbox_set_text", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int UiCheckBoxSetText(nint checkbox, string text);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_checkbox_set_checked")]
        public static partial int UiCheckBoxSetChecked(nint checkbox, int checked_);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_checkbox_get_checked")]
        public static partial int UiCheckBoxGetChecked(nint checkbox, out int checked_);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_keyboard_create")]
        public static partial int UiKeyboardCreate(nint parent, out nint keyboard);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_keyboard_set_textbox")]
        public static partial int UiKeyboardSetTextBox(nint keyboard, nint textbox);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_switch_create")]
        public static partial int UiSwitchCreate(nint parent, out nint sw);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_switch_set_checked")]
        public static partial int UiSwitchSetChecked(nint sw, int checked_);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_switch_get_checked")]
        public static partial int UiSwitchGetChecked(nint sw, out int checked_);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_progressbar_create")]
        public static partial int UiProgressBarCreate(nint parent, out nint bar);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_progressbar_set_range")]
        public static partial int UiProgressBarSetRange(nint bar, int min, int max);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_progressbar_set_value")]
        public static partial int UiProgressBarSetValue(nint bar, int value);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_progressbar_get_value")]
        public static partial int UiProgressBarGetValue(nint bar, out int value);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_dropdown_create")]
        public static partial int UiDropdownCreate(nint parent, out nint dd);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_dropdown_set_options", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int UiDropdownSetOptions(nint dd, string nlSeparated);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_dropdown_set_selected")]
        public static partial int UiDropdownSetSelected(nint dd, int index);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_dropdown_get_selected")]
        public static partial int UiDropdownGetSelected(nint dd, out int index);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_radiobutton_create")]
        public static partial int UiRadioButtonCreate(nint parent, out nint rb);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_radiobutton_set_text", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int UiRadioButtonSetText(nint rb, string text);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_radiobutton_set_checked")]
        public static partial int UiRadioButtonSetChecked(nint rb, int checked_);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_radiobutton_get_checked")]
        public static partial int UiRadioButtonGetChecked(nint rb, out int checked_);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_messagebox_create")]
        public static partial int UiMessageBoxCreate(nint parent, out nint mb);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_messagebox_set_title", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int UiMessageBoxSetTitle(nint mb, string title);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_messagebox_set_body", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int UiMessageBoxSetBody(nint mb, string body);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_messagebox_add_button", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int UiMessageBoxAddButton(nint mb, string text, out nint outButton);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_messagebox_hide")]
        public static partial int UiMessageBoxHide(nint mb);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_listbox_create")]
        public static partial int UiListBoxCreate(nint parent, out nint lb);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_listbox_add_item", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int UiListBoxAddItem(nint lb, string text, out nint outItem);

        [LibraryImport(Library, EntryPoint = "endpoint_ui_listbox_clear")]
        public static partial int UiListBoxClear(nint lb);

        // Signals: the coprocessor's timers. The callback comes on the library's
        // thread: (context, end high, aborted, durations played)
        [LibraryImport(Library, EntryPoint = "endpoint_digitalsignal_create")]
        public static partial int DigitalSignalCreate(int pin, out nint handle);

        [LibraryImport(Library, EntryPoint = "endpoint_digitalsignal_dispose")]
        public static partial int DigitalSignalDispose(nint handle);

        [LibraryImport(Library, EntryPoint = "endpoint_digitalsignal_info")]
        public static partial int DigitalSignalInfo(nint handle, out double resolutionNs, out ulong minimumNs,
                                                    out ulong maxFastNs, out uint capacity);

        [LibraryImport(Library, EntryPoint = "endpoint_digitalsignal_generate")]
        public static partial int DigitalSignalGenerate(nint handle, ulong* durationsNs, int count, int startHigh);

        [LibraryImport(Library, EntryPoint = "endpoint_digitalsignal_abort")]
        public static partial int DigitalSignalAbort(nint handle);

        [LibraryImport(Library, EntryPoint = "endpoint_digitalsignal_is_busy")]
        public static partial int DigitalSignalIsBusy(nint handle, out int busy);

        [LibraryImport(Library, EntryPoint = "endpoint_digitalsignal_wait")]
        public static partial int DigitalSignalWait(nint handle, int timeoutMs, out int finished);

        [LibraryImport(Library, EntryPoint = "endpoint_digitalsignal_capture")]
        public static partial int DigitalSignalCapture(nint handle, int count, int edge, ulong timeoutNs);

        [LibraryImport(Library, EntryPoint = "endpoint_digitalsignal_capture_capacity")]
        public static partial int DigitalSignalCaptureCapacity(nint handle, out uint capacity);

        [LibraryImport(Library, EntryPoint = "endpoint_digitalsignal_capture_result")]
        public static partial int DigitalSignalCaptureResult(nint handle, ulong* durationsNs, int capacity, out int count,
                                                             out int startHigh, out int aborted, out int overrun);

        [LibraryImport(Library, EntryPoint = "endpoint_digitalsignal_set_captured")]
        public static partial int DigitalSignalSetCaptured(nint handle, delegate* unmanaged<nint, int, int, int, int, void> callback,
                                                           nint context);

        [LibraryImport(Library, EntryPoint = "endpoint_digitalsignal_set_finished")]
        public static partial int DigitalSignalSetFinished(nint handle, delegate* unmanaged<nint, int, int, uint, void> callback,
                                                           nint context);

        // Power (GHIElectronics.Endpoint.Native): wakeupTimeMs is milliseconds since 1970-01-01 UTC, or -1 for none
        [LibraryImport(Library, EntryPoint = "endpoint_power_sleep")]
        public static partial int PowerSleep(long wakeupTimeMs);

        [LibraryImport(Library, EntryPoint = "endpoint_power_shutdown")]
        public static partial int PowerShutdown(int wakeupPins, int wakeupEdge, long wakeupTimeMs);

        [LibraryImport(Library, EntryPoint = "endpoint_power_reset")]
        public static partial int PowerReset();

        [LibraryImport(Library, EntryPoint = "endpoint_power_get_reset_source")]
        public static partial int PowerGetResetSource(out int source);
    }
}
