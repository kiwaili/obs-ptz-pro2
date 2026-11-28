# PTZ Pro 2 for OBS

OBS Studio dock for a Logitech PTZ Pro 2 (CC2900ep, USB `046D:085F`) plugged into a Mac.

OBS already shows the camera as a Video Capture Device. This plugin does not capture video. It sends pan, tilt, zoom, focus, home, and preset commands on the camera's USB control interface while the picture stays open.

Pan and tilt keep moving while a direction is held and stop when it is released. Zoom is absolute, so the slider sets it directly. Focus can stay on autofocus, or you can step it with Near and Far. Home and presets 1–3 use the same Logitech commands as the remote: a click recalls a preset, and holding the button saves the current position on the camera.

## Install

The [v0.1.0 release](https://github.com/kiwaili/obs-ptz-pro2/releases/tag/v0.1.0) is a prebuilt plugin for OBS Studio 33 on Apple Silicon. It needs macOS 13 or later. An Intel Mac has to build from source instead.

1. Download `obs-ptz-pro2-0.1.0-macos-arm64.zip` and unzip it.
2. If macOS blocks the plugin after download, clear quarantine:

```sh
xattr -dr com.apple.quarantine obs-ptz-pro2.plugin
```

3. Copy `obs-ptz-pro2.plugin` to `~/Library/Application Support/obs-studio/plugins/`.
4. Quit OBS completely and open it again.
5. Turn the dock on from **Docks → PTZ Pro 2**.

Hotkeys are under Settings → Hotkeys, named "PTZ Pro 2: …". Direction hotkeys run while held.

## Build

Xcode command line tools, OBS Studio 33, and a network connection for the first build (OBS headers and matching Qt headers):

```sh
make
make install
```

`make install` copies the plugin to `~/Library/Application Support/obs-studio/plugins/`. Quit OBS completely and open it again, then turn the dock on from **Docks → PTZ Pro 2**.

## Command line

`make` also builds `build/ptzctl`, which talks to the same camera without OBS:

```sh
./build/ptzctl list
./build/ptzctl status
./build/ptzctl move left --ms 400
./build/ptzctl zoom 200
./build/ptzctl home
./build/ptzctl preset 1
./build/ptzctl save 1
```

`status` only reads the camera. `move` runs for `--ms` milliseconds (default 400) and then stops.
