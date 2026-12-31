# Wolfenstein 3D on the Recon

The game, as a second one beside DOOM: MODULES > GAMES. It is in no image unless it is asked for:

```
cd unified && pio run -e recon_games     # DOOM and this one; recon, the one that ships, has neither
```

## The game files

The free first episode (version 1.4): `AUDIOHED`, `AUDIOT`, `GAMEMAPS`, `MAPHEAD`, `VGADICT`, `VGAGRAPH`, `VGAHEAD` and
`VSWAP`, all `.WL1`, on the Recon's microSD card in a folder named `wolf3d`. They are not in this repository and not in the
firmware. Over USB, the card left where it is:

```
python3 tools/doom_put.py <folder with the eight files> [port]
```

Saved games lie beside them. The game that was left is the first line of Load Game.

## What is in here

- `wolf_sim.c`, `wolf_cast.c`, `wolf_tables.c`: the game's own rules, step for step as the original's (its four recorded
  demos end where they ended in 1992, `wolf_demo_test.c`), 70 steps a second of its clock, no floats.
- `wolf_view.c`, `wolf_gfx.h`: the picture, 320x147 over the Recon's bottom bar.
- `wolf_data.c`: the files on the card. `wolf_snd.c`: its sounds and its music, through DOOM's synth and mixer (`lib/doom`).
- `wolf_port.c`, `wolf_menu.c`, `wolf_page.c`: the run of it, its menus, its pages. The Recon's side of it is DOOM's
  (`doom_host_t`, `recon_shell/src/app_doom.cpp`): tilt, buttons, motor, lights, beeper, notices.
- `wolf_match.c`: DEATHMATCH and CO-OP for two to four Recons, which the original never had, over DOOM's link between
  Recons (`doom_net`, `doom_meet`). All of them work out the same steps from everybody's hands. `WOLF_NET_VERSION` in
  `wolf_int.h` goes up with every change that alters a step.

While it is open everything else goes on: detections, the phone, the mesh, notices.

## License

Made after Wolfenstein 3D's own source as Wolf4SDL carries it on, under the GPL, version 2 or later (`LICENSE`). An image
with it in may only be handed out with its whole source. The name and the logo are id Software's. The game files show the
symbols the original has; some countries do not allow that.
