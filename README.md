# FM1Player: FM-1 firmwares as an LV2 instrument for Zynthian

One LV2 instrument that plays FM-1 firmware **cores** (`*.fm1core`, the loadable modules of
[FM1VST](https://github.com/Quixotic7/FM1VST)) on Zynthian (Raspberry Pi 4, aarch64, Debian trixie) or any LV2 host, with a
Zynthian widget that shows the firmware's own 240 x 240 screen. Pick the firmware with the **Firmware** port.

Nine firmwares are supported: ChoralRoot, CoralFlower, Felucca, FMini, GR!MM, Echofield, Mutable Dreams, Vector37 and
ZEN-1 (FM1VST has recipes for about 30 more). All nine have been tested on a Zynthian.
Licence: GPL-3.0-only (`fm1core.h` is FM1VST's, GPL-3.0-only). See LICENSE and NOTICE.
For the Zynthian developers: ZYNTHIAN-DEVELOPERS.md.

FM1VST itself is a macOS plugin (JUCE). Its firmware cores are plain C behind a small C ABI, so this plugin loads
them directly and drives the device clock the way FM1VST's engine does (`engine/device.cpp`), with no JUCE.

## Files

| file | what |
|---|---|
| `fm1player_lv2.c` | the plugin: device clock on a worker thread, audio ring, MIDI / knob / button queue, screen to shared memory, per-core flash persistence, live firmware switching |
| `fm1core.h` | FM1VST's core ABI (ABI 5 and 6 are loaded) |
| `build.sh` | builds the firmwares you choose and the plugin bundle (runs the two scripts below, then `make bundle`) |
| `build_cores.sh` | builds ChoralRoot, CoralFlower, Felucca, FMini and GR!MM on Linux from FM1VST's recipes into `cores/` |
| `build_extra_cores.sh`, `webcore/`, `zen1core/` | build Echofield, Mutable Dreams, Vector37 and ZEN-1 from their own repositories (small adapters over their emulators / firmware apps) |
| `gen_ttl.py`, `manifest.ttl`, `fm1player.map` | the LV2 bundle description (the .ttl lists the cores found in `cores/`) |
| `widget/zynthian_widget_fm1player.py`, `widget/manifest.ttl` | the Zynthian widget (the whole control-view canvas, like the Zen-1 widget) and its widget manifest |
| `test/harness.c`, `test/test_widget.py` | host tests |

## Copy the package to the Zynthian and unpack it

On your computer, in the folder that holds `fm1player-zynthian.tar.gz` (replace `zynthian.local` with your Zynthian's
host name or IP address if it differs):

    scp fm1player-zynthian.tar.gz root@zynthian.local:/root/

Then log in to the Zynthian and unpack it in the root user's home directory:

    ssh root@zynthian.local
    cd /root
    tar xzf fm1player-zynthian.tar.gz
    cd fm1player

## Build and install on the Zynthian

Run these in the SSH session, in `/root/fm1player`.

1. Install what the build needs:

        apt update
        apt install -y build-essential cmake git lv2-dev python3-pil python3-fonttools

2. Build the firmwares and the plugin bundle (`build/fm1player.lv2`). The first build downloads each firmware from its
   own repository at a pinned commit (a few hundred MB) and runs their generators: allow some minutes on a Pi 4.
   Choose which firmwares to include; the **Firmware** port lists exactly the ones built:

        sh build.sh                       # all nine
        sh build.sh zen1 grimm felucca    # or only the ones you name
        sh build.sh --list                # the names: choralroot coralflower felucca fmini grimm
                                          #            echofield mutabledreams vector37 zen1

3. Install the plugin:

        cp -r build/fm1player.lv2 /zynthian/zynthian-plugins/lv2/

4. Install the widget. Where it goes depends on the Zynthian version.

   **Tomita**: copy the `widget/` directory (containing `zynthian_widget_fm1player.py` and `manifest.ttl`) into `/zynthian/zynthian-plugins/lv2/`:

        cp -r widget /zynthian/zynthian-plugins/lv2/

   *(Note: If you extract the pre-built release archive `fm1player-aarch64.lv2.tar.gz` directly into `/zynthian/zynthian-plugins/lv2/`, `widget/` is already unpacked there automatically—no extra copy step is needed.)*

   **Vangelis**: the widget file goes in the user widgets directory:

        mkdir -p /zynthian/zynthian-ui/zyngui/widgets_user
        cp widget/zynthian_widget_fm1player.py /zynthian/zynthian-ui/zyngui/widgets_user/

5. Enable the plugin in Webconf -> Engines, restart the UI, and add "FM1Player" as an instrument in a chain.

To change the set of firmwares later, run `sh build.sh` again with the names you want (it replaces what was built before),
then repeat step 3 (the plugin bundle only; the widget does not change). The Firmware port's list is made from
`cores/` when the bundle is built; the cores are listed in alphabetical order, so adding or removing one can shift the
numbers of the others in saved snapshots.

Cores are looked for in `$FM1_CORES`, then `<bundle>/cores`, then `~/.fm1player/cores`.

## Playing it

- **Firmware**: which core runs. Changing it saves the old core's flash and powers the new one on (a second or two of silence).
- **Notes as keys**: off (default): MIDI goes to the firmware's own MIDI input, as on the unit over USB (its NOTES IN setting
  decides what notes do). On: notes 53..79 (F3..G5) press the panel's 27 keys with their velocity.
- **Level**: the MASTER pot. **Select, Knob 1..4, Algorithm, Presets**: the panel's endless knobs as ports 0..127
  (default 64); each *change* of a port turns the knob that many detents (up = clockwise). A port at its end stops:
  turn it back.
- **Btn FX .. OCT+**: the 14 buttons; a 0 -> 1 change presses the button for 60 ms of device time.
- Sounds and settings the firmware saves live in `~/.fm1player/<core>/flash.bin` (`$FM1_DATA` to move them).

## Limits

- One instance per process (cores keep their state in C globals). Zynthian runs each chain's plugin in its own process, so
  several chains work, each with its own firmware.
- Zynthian's controllers are the fixed ports above; FM1VST's per-firmware parameter maps (named, absolute values) are not exposed.
- A firmware may legitimately show an empty screen (ChoralRoot's chord view with nothing held is black).
- The audio ring keeps about 35 ms ahead, on top of the host's period.
- The firmware's MIDI output (what the unit sends to a computer) is not forwarded.
- The FM-1's LED lights are not shown (the widget shows the screen only).
- Echofield and Mutable Dreams run their fm1-base browser emulator natively, Vector37 its FM-1 panel simulation (its author
  calls the FM-1 mode experimental) and ZEN-1 its firmware app behind a small platform layer. For Echofield and Mutable
  Dreams a saved item larger than 3840 bytes is not kept, and Mutable Dreams' Bluetooth is not available.
