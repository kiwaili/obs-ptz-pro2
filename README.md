# PTZ Pro 2 for OBS

OBS Studio dock for a Logitech PTZ Pro 2 (CC2900ep, USB `046D:085F`) plugged into a Mac.

OBS already shows the camera as a Video Capture Device. This plugin does not capture video. It sends pan, tilt, zoom, focus, home, and preset commands on the camera's USB control interface while the picture stays open.

Pan and tilt keep moving while a direction is held and stop when it is released. Zoom is absolute, so the slider sets it directly. Home and presets 1–3 use the same Logitech commands as the remote: a click recalls a preset, and holding the button saves the current position on the camera.

## Build

Xcode command line tools, OBS Studio 33, and a network connection for the first build (OBS headers and matching Qt headers):

```sh
make
make install
```

`make install` copies the plugin to `~/Library/Application Support/obs-studio/plugins/`. Quit OBS completely and open it again, then turn the dock on from **Docks → PTZ Pro 2**.

Hotkeys are under Settings → Hotkeys, named "PTZ Pro 2: …". Direction hotkeys run while held.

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
