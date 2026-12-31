# DOOM on the Recon

The game, as a module of the Recon's display firmware: MODULES > DOOM, after FREEDRIVER. It is in no
image unless it is asked for:

```
cd unified && pio run -e recon_doom      # recon, the one that ships, never has it
```

## The game file

`doom1.wad`, the free shareware DOOM, on the Recon's microSD card in a folder named `doom`:
`/doom/doom1.wad`. `doom.wad` (the whole game) and `doom2.wad` work too, and go first where they are
there. The file is not in this repository and not in the firmware. Saved games lie beside it, in a
folder of the file's own name (`/doom/doom1/`).

The game that was left is the first line of LOAD GAME. Begin another one and it moves to the first of
DOOM's six places that is empty.

The controls are at the top of [`app_doom.cpp`](../recon_shell/src/app_doom.cpp), and in the game: the
screen before each opening has them in a few words, READ THIS! in DOOM's menu shows them any time. DOOM's
codes are in OPTIONS > CHEATS, how light the picture is in OPTIONS > LIGHT, the level map's keys come up at
a tap on the map.

## What it sounds and feels like

The sounds are the game file's own recordings, the music its own songs, played by a synth of ours made like
the sound cards' chip DOOM was written for, all of it out of the Recon's beeper: a pin that is only on or
off, switched 100,000 times a second (`doom_tune.h`). SETTINGS > BUZZER turns it off. What the Recon has to
say comes first: its own sounds have the beeper to themselves, and the game goes on at 7 percent until they
are over. What each event is to the motor and to the two lights, and from how far off, is one table in
`doom_feel.c`; SETTINGS > VIBRATE and LED count there too. `doom fx NAME` on the console plays any one.

## Against each other

Two to four Recons play DEATHMATCH or CO-OP: the two last lines of NEW GAME. Whoever has that page up is found by the
others within a second, the first one there says what is played and has START. They need the same game file, the same
version of this and the same fleet key (MESH > SECURITY); who does not fit is told of on the page, with the reason.

The C5 carries it, on channel 11 by the pipe TALK has to it (`../recon_shell/src/app_doom_air.h`): as long as the page is
up or a match is on it does not scan. The phone's Bluetooth link and the mesh are the display chip's, and go on. Every
packet is sealed under a key made from the fleet's (`mesh.h`, `meshDoomKey`).

The whole game runs on each of them, the same on all; what goes over the air is the players' moves alone, 5 bytes a tic
(`doom_net.h` has how). So whatever touches the game in a match must be the same on every Recon: it goes by the moves,
the seats and the rules, never by what is one Recon's own. Anything changed that can alter a tic, or a packet, raises
`DOOM_NET_VERSION`: only the same version plays together. `doom` and `doom air` on the console say how a match goes.
`tools/doom_match_bench.py <port> <port>` plays one by itself, with two Recons on USB, and says what came of it.

## What is in this folder

| File | What it is |
|---|---|
| `PureDOOM.h` | The engine, another's code, untouched: [PureDOOM](https://github.com/Daivuk/PureDOOM) by Daivuk, made from id Software's DOOM source. Commit `355cfbd16fac119718879239336ee2ea408886bd`, SHA-256 `ec16ce721436bf3fa4c338320afedd56a93c0b563a94ebf283718503c71ca780` |
| `LICENSE` | PureDOOM's license text, as it ships it |
| `doom_port.c`, `.h` | Ours: the engine's start, its tics, its picture on the 320 x 147 over the Recon's own bar, its menus, saving. The one file that builds `PureDOOM.h`, so it reaches all of it |
| `doom_fast.c` | Ours: the few functions of the engine's that are replaced, and why |
| `doom_ctl.c`, `.h` | Ours: the tilt, the two buttons and the glass as DOOM's controls |
| `doom_feel.c`, `.h` | Ours: what each event is to the motor and the two lights, by how near and how hard |
| `doom_snd.c`, `.h` | Ours: eight recordings at a time and the music, mixed |
| `doom_mus.c`, `.h`, `doom_opl.c`, `.h` | Ours: DOOM's songs read, and the synth that plays them, written from what is known of the chip |
| `doom_tune.c`, `.h` | Ours: all of it made fit for the beeper, and whose the beeper is |
| `doom_net.c`, `.h` | Ours: two to four games kept in step over a radio that loses, doubles and delays |
| `doom_meet.c`, `.h` | Ours: how Recons find each other for a match, and all begin it at once |
| `doom_window.c`, `.h`, `.ld` | Ours: the memory behind the engine's variables, PSRAM that is mapped in only while DOOM is open |

Outside it: the module (`../recon_shell/src/app_doom.cpp`, its sound in `app_doom_sound.cpp`, its
radio in `app_doom_air.cpp`), the logo
(`../recon_shell/src/icon_doom.h`, made by `../../tools/doom_logo.py`), the build's extra step
(`../../tools/doom_build.py`), a way to put the game file on the card over USB (`../../tools/doom_put.py`)
and the tests (`../../test/host/doom/run.sh`). Everything of it is inside `#if RB_DOOM`.

A newer PureDOOM: put its header here and run the tests (the game's own demos are compared with what
PureDOOM does by itself). `doom_window.ld` finds the engine's variables their memory, and stops the link if
one would be left without.

## License

`PureDOOM.h` is under the GNU General Public License, and so is any firmware image it is linked into. Such
an image may be given to somebody else only together with the whole source of that firmware, under a GPL
that fits every part of it. Until that source is public, an image with DOOM in it goes to nobody:
`recon_doom` is never the default, and `app/tool/check_release.py` refuses to build such an image into the
app.

Which version of the GPL is not settled by PureDOOM's own words:

- Its `LICENSE` is the text of version 2. Nowhere does it say "or any later version", and nowhere that only
  version 2 will do. The comment at the top of `PureDOOM.h` and its README still carry id Software's first
  license of 1997 (not for commercial use).
- id Software's own repository says "Licensed under the GNU General Public License 2.0", again without "or
  later". Its second release of the source, in 1999, is widely taken as "version 2 or later": Chocolate Doom,
  made from the same source, says so in its files.
- The rest of this firmware is GPL version 3, and parts of it (ESP-IDF, NimBLE) are under the Apache License
  2.0, which fits version 3 and not version 2.

So the whole image has to be GPL version 3, which holds if DOOM's code is "version 2 or later" and does
not if it is version 2 alone. To be settled with PureDOOM's author, or a lawyer, before an image with DOOM
in it leaves this bench. This is a reading of the texts, not legal advice.

DOOM and its logo are trademarks of id Software. The license is for the code: it gives no right to use the
name or the logo on something that is sold. The game file is not under the GPL at all: the shareware one is
id's free sample, the full games are sold.

`icon_doom.h`, the tile's logo, and `tools/doom_logo.py`, which makes it, are drawn after id's own logo, so the
GPL gives no right to it either: both stay out when this source is published.
