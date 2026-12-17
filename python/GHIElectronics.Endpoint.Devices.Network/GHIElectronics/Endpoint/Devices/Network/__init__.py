"""Network on Endpoint, by type (Ethernet, WiFi) instead of system
identifiers (eth0, wlan0) that change with plug order.

Settings live in the program: GetInterfaceSettings starts from the saved
settings (/config/network.json), SetInterfaceSettings changes them for this
program only, Enable applies them, and Save keeps them for the next start.
Without Save, the board starts again with the saved settings. Ethernet and
WiFi work at the same time. Status (addresses, link state, DNS, speed) is the
standard Python surface (``socket``, ``ipaddress``).

    from GHIElectronics.Endpoint.Devices.Network import NetworkType, NetworkController

    eth = NetworkController.FromType(NetworkType.Ethernet)
    s = eth.GetInterfaceSettings()
    s.IsDhcpEnabled = False
    s.Address = "192.168.0.101"
    s.SubnetMask = "255.255.255.0"
    eth.SetInterfaceSettings(s)
    eth.Enable()          # this program uses 192.168.0.101
    eth.Save()            # optional: the board starts with it too
"""

import copy
import ctypes
import datetime
import json
import os
import tempfile
import threading
from enum import IntEnum

from GHIElectronics.Endpoint.Core._errors import InvalidOperationException
from GHIElectronics.Endpoint.Core._event import Event
from GHIElectronics.Endpoint.Core._native import NetworkClientCallback, native


_CONFIG_PATH = "/config/network.json"
_SECTION_KEYS = {}  # populated after NetworkType is defined


class NetworkType(IntEnum):
    """What a network interface is, as the user sees it in network.json."""

    Ethernet = 0
    Wifi = 1


_SECTION_KEYS[NetworkType.Ethernet] = "ethernet"
_SECTION_KEYS[NetworkType.Wifi] = "wifi"


class WiFiSecurityType(IntEnum):
    """How a WiFi network authenticates clients."""

    None_ = 0
    Wpa = 1
    Wpa2 = 2
    Wpa3 = 3


class EthernetPort(IntEnum):
    """Which Ethernet an Ethernet controller uses: the board's own port or a
    USB Ethernet adapter. Only one Ethernet works at a time."""

    OnBoard = 0    # the board's own Ethernet port
    Usb = 1        # a USB Ethernet adapter


class WiFiMode(IntEnum):
    """Whether the WiFi joins a network (Client) or makes its own
    (AccessPoint)."""

    Client = 0
    AccessPoint = 1


class NetworkInterfaceSettings:
    """Settings for a network interface. Read with
    :meth:`NetworkController.GetInterfaceSettings` and change with
    :meth:`NetworkController.SetInterfaceSettings`. Ethernet returns
    :class:`EthernetNetworkInterfaceSettings` and WiFi
    :class:`WiFiNetworkInterfaceSettings`."""

    def __init__(self):
        self.IsDhcpEnabled = True
        self.Address = None            # str "192.168.1.100" or None
        self.SubnetMask = None         # str "255.255.255.0" or None
        self.GatewayAddress = None     # str "192.168.1.1" or None
        self.DnsAddresses = None       # list[str] or None
        self.MacAddress = None         # str "aa:bb:cc:dd:ee:ff" or None


class EthernetNetworkInterfaceSettings(NetworkInterfaceSettings):
    """Settings for an Ethernet interface. Adds which Ethernet to use."""

    def __init__(self):
        super().__init__()
        self.Port = EthernetPort.OnBoard


class WiFiNetworkInterfaceSettings(NetworkInterfaceSettings):
    """Settings for a WiFi interface. Adds the network name, password,
    security and mode on top of the common fields. For an access point,
    Ssid, Password and Security are the board's own network, Address and
    SubnetMask its own address (192.168.4.1 and 255.255.255.0 when None),
    and the devices that join get an address from the board."""

    def __init__(self):
        super().__init__()
        self.Ssid = ""
        self.Password = ""
        self.Security = WiFiSecurityType.Wpa2
        self.Mode = WiFiMode.Client
        self.Channel = 6               # access point only, 1 to 13
        self.MaxClients = 8            # access point only: the devices it accepts at once, 1 to 64
        self.IsSsidHidden = False      # access point only: the network name is not broadcast


# This program's settings, one network.json section per type: the saved
# settings until SetInterfaceSettings changes them.
_current = {}
_current_lock = threading.RLock()


def _current_section(type_):
    with _current_lock:
        if type_ not in _current:
            section = _load_config().get(_SECTION_KEYS[type_])
            _current[type_] = copy.deepcopy(section) if isinstance(section, dict) else {}
        return _current[type_]


class WiFiClient:
    """A device connected to the board's WiFi access point."""

    def __init__(self, macAddress, address, hostName, signalStrength, connectedTime):
        self.MacAddress = macAddress          # "9e:6d:ac:bc:19:ba" (phones often use a random one per network)
        self.Address = address                # "192.168.4.100", or None while the device has none
        self.HostName = hostName              # the name the device gave when it asked for an address, or None
        self.SignalStrength = signalStrength  # dBm, for example -40 (closer to 0 is stronger); 0 when the WiFi chip does not report it
        self.ConnectedTime = connectedTime    # datetime.timedelta

    def __repr__(self):
        return f"WiFiClient({self.MacAddress}, {self.Address}, {self.HostName}, {self.SignalStrength} dBm)"


class WiFiClientEventArgs:
    """Event data for NetworkController.ClientConnected and ClientDisconnected"""

    def __init__(self, client):
        self.Client = client


def _client_from(data):
    return WiFiClient(data.get("macAddress") or "", data.get("address"), data.get("hostName"),
                      int(data.get("signalStrength") or 0),
                      datetime.timedelta(seconds=int(data.get("connectedSeconds") or 0)))


class _WatchedEvent(Event):
    """An event that tells its controller when handlers come and go: the
    library listens for access point devices only while someone listens."""

    def __init__(self, changed):
        super().__init__()
        self._changed = changed

    def __iadd__(self, handler):
        super().__iadd__(handler)
        self._changed()
        return self

    def __isub__(self, handler):
        super().__isub__(handler)
        self._changed()
        return self


class NetworkController:
    """One of the board's network interfaces, by type (Ethernet, WiFi).
    :meth:`FromType` always returns a controller - the controller
    represents the type, not a specific interface. Hardware does not have
    to be present yet; call :meth:`SetInterfaceSettings` to configure,
    then :meth:`Enable`, which loads any USB driver needed and brings
    the matching interface up. Use :attr:`IsPresent` to check if hardware
    is currently present."""

    def __init__(self, type_):
        self.Type = type_
        self._client_connected = _WatchedEvent(self._update_watch)
        self._client_disconnected = _WatchedEvent(self._update_watch)
        self._watcher = None
        self._watch_callback = None
        self._section = _SECTION_KEYS[type_]

    @staticmethod
    def FromType(type_):
        """The controller for the given type. Always non-null."""
        return NetworkController(type_)

    @property
    def Name(self):
        """System identifier (eth0, wlan0, ...), or empty string if no
        interface of this type is currently present. Read again on
        every access."""
        return NetworkController.GetName(self.Type)

    @property
    def IsPresent(self):
        """True if an interface of this type currently exists on the board.
        WiFi stays False until :meth:`Enable` is called at least once
        (that is what loads the WiFi driver)."""
        return len(self.Name) > 0

    @staticmethod
    def GetName(type_):
        """The system identifier (eth0, wlan0, ...) for the first interface
        of the given type, or an empty string if none is present."""
        buffer = ctypes.create_string_buffer(32)
        native.network_get_interface_name(int(type_), buffer, len(buffer))
        return buffer.value.decode("ascii")

    @property
    def IsEnabled(self):
        """True if the interface is administratively up."""
        result = ctypes.c_int()
        native.network_is_enabled(int(self.Type), native.ref(result))
        return result.value != 0

    @property
    def IsConnected(self):
        """Ready to use: the link is up (Ethernet: a cable is plugged in;
        WiFi: joined to the network, or the access point is on) and the
        interface has an IPv4 address. It does not tell whether the Internet
        can be reached."""
        result = ctypes.c_int()
        native.network_is_connected(int(self.Type), native.ref(result))
        return result.value != 0

    def Enable(self):
        """Applies this program's settings (see :meth:`SetInterfaceSettings`)
        to this interface synchronously. Does not save them."""
        with _current_lock:
            text = json.dumps(_current_section(self.Type))
        native.network_enable_json(int(self.Type), text.encode())

    def Disable(self):
        """Stops DHCP and brings the interface down. Runtime only; does
        not touch the JSON."""
        native.network_disable(int(self.Type))

    def GetInterfaceSettings(self):
        """This program's settings for this type: the saved settings
        (``/config/network.json``) until :meth:`SetInterfaceSettings`
        changes them. Changes to the returned object do nothing until passed
        back to :meth:`SetInterfaceSettings`."""
        with _current_lock:
            section = copy.deepcopy(_current_section(self.Type))

        if self.Type == NetworkType.Wifi:
            s = WiFiNetworkInterfaceSettings()
            s.Ssid = section.get("ssid") or ""
            s.Password = section.get("password") or ""
            s.Security = _parse_security(section.get("security"))
            s.Mode = WiFiMode.AccessPoint if section.get("mode") == "accessPoint" else WiFiMode.Client
            channel = section.get("channel")
            s.Channel = channel if isinstance(channel, int) else 6
            max_clients = section.get("maxClients")
            s.MaxClients = max_clients if isinstance(max_clients, int) else 8
            s.IsSsidHidden = section.get("hidden") is True
        else:
            s = EthernetNetworkInterfaceSettings()
            s.Port = EthernetPort.Usb if section.get("port") == "usb" else EthernetPort.OnBoard

        s.IsDhcpEnabled = bool(section.get("dhcp", True))
        static = section.get("static") or {}
        s.Address = static.get("ip") or None
        s.SubnetMask = static.get("mask") or None
        s.GatewayAddress = static.get("gateway") or None
        dns = static.get("dns") or []
        s.DnsAddresses = list(dns) if dns else None
        s.MacAddress = section.get("mac") or None
        return s

    def SetInterfaceSettings(self, settings):
        """Changes this program's settings for this type. Nothing is applied
        until :meth:`Enable`, and nothing is saved until :meth:`Save`:
        without Save, the board starts again with the saved settings."""
        if settings is None:
            raise ValueError("settings must not be None")

        with _current_lock:
            section = copy.deepcopy(_current_section(self.Type))

        section["dhcp"] = bool(settings.IsDhcpEnabled)
        section["mac"] = settings.MacAddress
        section["static"] = {
            "ip": settings.Address,
            "mask": settings.SubnetMask,
            "gateway": settings.GatewayAddress,
            "dns": list(settings.DnsAddresses) if settings.DnsAddresses else [],
        }

        if isinstance(settings, WiFiNetworkInterfaceSettings):
            section["ssid"] = settings.Ssid
            section["password"] = settings.Password
            section["security"] = settings.Security.name.lower().rstrip("_")
            section["mode"] = "accessPoint" if settings.Mode == WiFiMode.AccessPoint else "client"
            section["channel"] = int(settings.Channel)
            section["maxClients"] = int(settings.MaxClients)
            section["hidden"] = bool(settings.IsSsidHidden)
        if isinstance(settings, EthernetNetworkInterfaceSettings):
            section["port"] = "usb" if settings.Port == EthernetPort.Usb else "onBoard"

        with _current_lock:
            _current[self.Type] = section

    # ---- The board's access point (WiFi, Mode = AccessPoint) ----

    def _require_wifi(self):
        if self.Type != NetworkType.Wifi:
            raise InvalidOperationException("Only the WiFi controller has an access point.")

    @property
    def IsAccessPointSupported(self):
        """Whether the WiFi adapter can make an access point: not every USB
        WiFi adapter can. False when none is plugged in."""
        self._require_wifi()
        supported = native.out_int()
        native.network_ap_supported(native.ref(supported))
        return bool(supported.value)

    def GetConnectedClients(self):
        """The devices connected to the access point now (a list of
        WiFiClient); empty when it is not running."""
        self._require_wifi()
        size = 4096
        while True:
            buffer = ctypes.create_string_buffer(size)
            needed = native.out_int()
            native.network_ap_clients(buffer, size, native.ref(needed))
            if needed.value <= size:
                break
            size = needed.value
        return [_client_from(item) for item in json.loads(buffer.value.decode() or "[]")]

    def DisconnectClient(self, macAddress):
        """Pushes a device off the access point; it may connect again.
        macAddress: "aa:bb:cc:dd:ee:ff"."""
        self._require_wifi()
        native.network_ap_disconnect_client(str(macAddress).encode())

    @property
    def ClientConnected(self):
        """A device connected: handler(sender, e) with e.Client, raised once the
        device has an address from the board (or 10 s after it connected
        without asking for one), on the library's thread. Add with +=."""
        self._require_wifi()
        return self._client_connected

    @ClientConnected.setter
    def ClientConnected(self, value):
        if value is not self._client_connected:
            raise TypeError("Use += and -= to add and remove an event handler")

    @property
    def ClientDisconnected(self):
        """A device left the access point (or it stopped): handler(sender, e)
        with e.Client, on the library's thread. Add with +=."""
        self._require_wifi()
        return self._client_disconnected

    @ClientDisconnected.setter
    def ClientDisconnected(self, value):
        if value is not self._client_disconnected:
            raise TypeError("Use += and -= to add and remove an event handler")

    def _update_watch(self):
        wanted = len(self._client_connected) > 0 or len(self._client_disconnected) > 0
        if wanted and self._watcher is None:
            def changed(context, connected, client_json):
                e = WiFiClientEventArgs(_client_from(json.loads(client_json.decode())))
                (self._client_connected if connected else self._client_disconnected)(self, e)
            self._watch_callback = NetworkClientCallback(changed)  # kept: the library calls it
            handle = native.out_handle()
            native.network_ap_watch(self._watch_callback, None, native.ref(handle))
            self._watcher = handle
        elif not wanted and self._watcher is not None:
            native.network_ap_unwatch(self._watcher)
            self._watcher = None
            self._watch_callback = None

    def Save(self):
        """Saves this program's settings for this type to
        ``/config/network.json``, so the board starts with them (when this
        type is enabled at boot) and later programs read them."""
        config = _load_config()
        saved = config.get(self._section)
        if not isinstance(saved, dict):
            saved = {}
        with _current_lock:
            saved.update(copy.deepcopy(_current_section(self.Type)))
        config[self._section] = saved
        _save_config(config)


# ---------------------------------------------------------------------------

def _load_config():
    if not os.path.exists(_CONFIG_PATH):
        return {"version": 1}
    try:
        with open(_CONFIG_PATH, "r") as f:
            data = json.load(f)
            return data if isinstance(data, dict) else {"version": 1}
    except (OSError, json.JSONDecodeError):
        return {"version": 1}


def _save_config(config):
    # Atomic write: temp file in same dir then rename
    directory = os.path.dirname(_CONFIG_PATH) or "."
    fd, tmp = tempfile.mkstemp(prefix=".network", suffix=".json.tmp", dir=directory)
    try:
        with os.fdopen(fd, "w") as f:
            json.dump(config, f, indent=2)
        os.replace(tmp, _CONFIG_PATH)
    except Exception:
        try: os.unlink(tmp)
        except OSError: pass
        raise


def _parse_security(value):
    if value is None:
        return WiFiSecurityType.Wpa2
    v = value.lower()
    if v in ("none", "open"):
        return WiFiSecurityType.None_
    if v == "wpa":
        return WiFiSecurityType.Wpa
    if v == "wpa3":
        return WiFiSecurityType.Wpa3
    return WiFiSecurityType.Wpa2
