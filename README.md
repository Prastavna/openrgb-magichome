# OpenRGB Magic Home Plugin

Adds Zengge / Magic Home Wi-Fi LED controllers to OpenRGB as a virtual device.

These are the controllers sold under the Magic Home, MagicHome Pro, Flux LED and
SurpLife apps. They listen on TCP port 5577 and use fixed 3 byte and 7 byte
packets. OpenRGB has no driver for them, so the device never appears in the
device list without this plugin.

<p align="center">
  <img src="docs/screenshot.png" alt="Magic Home RGB device page in OpenRGB" width="900">
</p>

## Requirements

- OpenRGB 1.1 or newer, plugin API version 5
- Linux
- The controller on the same LAN as the computer
- For Flatpak installs: matching `org.kde.Sdk` runtime to build against

## Build

The plugin must be built against the same Qt major and minor version that
OpenRGB uses. For the Flatpak package that is the Qt version in
`org.kde.Platform`. Build inside the matching SDK:

```
flatpak install flathub org.kde.Sdk//6.10
flatpak run --command=bash --filesystem="$PWD" org.kde.Sdk//6.10 -lc \
  'cd "$1" && cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && ninja -C build' \
  _ "$PWD"
```

For a distribution package of OpenRGB, install its Qt development package and
the PulseAudio development package, then run the same CMake commands on the
host.

## Install

Copy the module into the OpenRGB user plugin directory:

```
mkdir -p ~/.var/app/org.openrgb.OpenRGB/config/OpenRGB/plugins
cp build/OpenRGBMagicHomePlugin.so ~/.var/app/org.openrgb.OpenRGB/config/OpenRGB/plugins/
```

For a distribution package the directory is `~/.config/OpenRGB/plugins`.

Restart OpenRGB. The device appears as `Magic Home RGB`.

## Configuration

On first start the plugin writes `magichome.json` into the OpenRGB
configuration directory:

```json
{
    "host": "192.168.0.12",
    "port": 5577,
    "color_order": "GRB",
    "selftest": false
}
```

Change `host` if the router gives the controller another address. Give the
controller a DHCP reservation to keep the address stable.

The plugin sends colour packets to this address without authentication. Use a
controller on your own network. A malformed configuration file is kept next to
the original with a `.bad` suffix, and the plugin starts from the defaults.

`color_order` is the channel order of the controller wiring. Use `RGB` for the
standard Zengge firmware. Many cheap units drive the first data byte to the
green channel; for those use `GRB`. If red shows as green, or green as red,
swap the first two letters.

Set `"selftest": true` to run a one-shot diagnostic on the next start. After
three seconds the plugin pushes a fixed colour through the same code path the
user interface uses, writes the result to the OpenRGB log, and clears the flag.

## Audio reactivity

The bulb can follow sound: pitch sets the hue, volume sets the brightness.
The controls sit at the bottom of the **Magic Home RGB** device page, or can be
set in the configuration file:
```json
"audio": {
    "enabled": true,
    "source": "system",
    "gain": 1.0
}
```

`source` is `system` for the default output monitor, or `mic` for the
microphone. `gain` is the sensitivity, 0.1 to 5.0. The slider in the device
page changes it live.

Audio is captured locally and is never recorded or stored. The plugin sends
only the derived colour to the controller, in cleartext on the LAN, like every
other colour command.

The Flatpak build needs access to the audio server. Grant it once:

```
flatpak override --user --socket=pulseaudio org.openrgb.OpenRGB
```

Without the socket the plugin logs `audio reactivity unavailable` and leaves
the device under normal OpenRGB control.

While audio reactivity is active it owns the light, so colours chosen in the
device tab are ignored until it is switched off.

## Verify

1. Start OpenRGB. `Magic Home RGB` appears in the device list.
2. Select it, choose a colour in Direct mode. The bulb follows.
3. OpenRGB log, file `OpenRGB_*.log` in the configuration directory, contains
   `Magic Home: registered virtual device`.

## Troubleshooting

| Symptom | Cause |
|---|---|
| Device missing from the list | Plugin file not in `plugins`, or the Qt version differs from the OpenRGB build. Check the log for `does not have a MetaData field` or an undefined symbol. |
| Colour does not change | Wrong `host`, or the controller is powered off. Test with `nc -z <host> 5577`; the port must be open. |
| Colour changes then stops | Controls accept one TCP client at a time. Close phone apps that hold a session. |
| Colour is slightly off | The controller scales values by its own brightness setting. |

## Limits

- One RGB channel. Effects produce a single colour, not gradients.
- The update rate is about 25 frames per second.
- Colour precision is limited by the controller firmware, which scales values
  by its own brightness setting.
- The Brightness slider scales the output in software. Speed and Dir stay
  disabled because a single-colour bulb has no hardware effects to drive.

## Licence

GPL-2.0-or-later. The headers in `third_party/openrgb` are from OpenRGB and
keep their original licence.
