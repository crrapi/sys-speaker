# sys-speaker

Keeps your Switch playing through its own speakers while its docked.

Normally when you dock the switch all audio goes over HDMI and there's no setting to change that, which sucks if your monitor/TV has no speakers (or bad ones). This is a small Atmosphere sysmodule that moves the output back to the console speakers everytime you dock. it comes with a little app so you can turn it off or change the volume without rebooting.

![app](docs/screenshots/1-docked.png)

## Install

Grab the zip from [releases](https://github.com/crrapi/sys-speaker/releases) and extract it to the root of your SD card, then reboot. dock the console and audio should move to the speakers after about 2 seconds.

The app shows up in the homebrew menu as sys-speaker.

## The app

d-pad to move around, A to toggle, left/right changes volume and the dock delay, X restarts the module and + quits.

- turning off "speakers while docked" while your docked sends audio straight back to the TV, no reboot needed
- Volume gets set each time you dock (0-15). go all the way down to "keep" if you don't want it touching your volume
- dock delay is how long it waits after docking. The system needs ~2s to do its own switch to hdmi, so if the audio flickers bump it up a bit
- The event log writes to `/config/sys-speaker/log.txt` and the app shows the last few lines

You can also edit the config by hand, the module re-reads it every couple seconds:

```ini
; /config/sys-speaker/config.ini
enabled=1
volume=15       ; 0-15, or keep
settle_ms=2000
log=0
```

## How it works

Once a second it checks if the console is docked (apm reports boost mode when docked). When you dock, it waits for the system to finish switching to HDMI and then uses audctl to make the speakers the default output again. sometimes the system grabs it back after sleep, so it checks for that too and moves it back. Headphones, usb and bluetooth audio get left alone.

Since it starts at boot it never aborts. if a service it needs is missing it just logs it and sits idle.

## Building

You need devkitPro with switch-dev and deko3d.

```sh
make        # sysmodule + app
make dist   # sd card zip in out/
```

If you run sys-ftpd on the console, `tools/ftp-install.sh <switch ip>:5000` copies a build over without pulling the sd card. `make preview` draws the app on your computer, thats how the screenshots were made.

## Notes

Made on 20.4.0 with Atmosphere 1.12. A Switch Lite has no dock so it just wont do anything there.

The idea came from paulocode's [switch_internal_speakers_nro](https://github.com/paulocode/switch_internal_speakers_nro), which switches the output once from the homebrew menu. I wanted it to stick, so i made this.

MIT licensed.
