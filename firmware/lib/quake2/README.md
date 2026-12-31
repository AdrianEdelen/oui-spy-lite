# Quake 2 on the Recon

The free demo, three levels, as a third game beside DOOM and Wolfenstein 3D: MODULES > GAMES. It is in no image unless it
is asked for:

```
cd unified && pio run -e recon_games     # all three; recon, the one that ships, has none
```

## The game file

The demo's `pak0.pak` (49,951,322 bytes) on the Recon's microSD card in a folder named `quake2`. It is not in this repository
and not in the firmware. Quickest with the card in a card reader. Over USB, some minutes:

```
python3 tools/doom_put.py <pak0.pak> [port]
```

Saved games lie beside it. The full game's file is refused: its levels do not fit.

## How it fits

- `q2/` is id Software's engine, its software renderer, server and game, by way of an ESP32-S3 port, cut down: what never
  changes is read where it lies in the flash, numbers in place of pointers, smaller tables. `q2_plat.h` is what it finds in
  place of a computer.
- `quake_shelf.c`: models, skins and walls lie in the flash's spare slot, where updates land. The first start lays them
  there; they stay until an update uses the slot. While the game is open no update is taken (`otaSlotTake`, `mesh_ota.h`).
- `quake_window.*`: its own variables, over a megabyte, have memory behind them only while it is open (`lib/doom/doom_window.h`).
- The rest, 2.6 to 3.3 MB of the outside memory, is its arena. All of it is given back on the way out.
- `quake_port.c`: the run. `quake_vid.c`, `quake_snd.c`, `quake_files.c`, `quake_net.c`: picture, sound, card, link.
  `quake_feel.c`: motor and lights. `quake_match.c`: DEATHMATCH and CO-OP for two to four Recons over DOOM's link.
- `quake_names.c`: what the three levels use, made by a script from the demo's file.

While it is open everything else goes on: detections, the phone, the mesh, notices.

## License

Quake 2's source is (C) 1997-2001 Id Software, Inc., under the GPL, version 2 or later (`LICENSE`). An image with it in may
only be handed out with its whole source. The name and the logo are id Software's.
