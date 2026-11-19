# Kingpin (1999) recompilation project
There are two branches: one is Vanilla (no QoL patches or anything - imagine original game source code release with a caveat) and the other is Patched (various improvements lifted from Yamagi and KP community patch + some extras).
This is the QoL-Patched branch.

Both projects can be built using VS 2022/2026.
Recompiled clients can play multiplayer with retail clients, though this was not extensively tested.

## How this was done
Opus 5 was given retail Kingpin binaries, [original Quake 2 source code](https://github.com/id-software/quake-2), some preliminarily reverse engineered .idb files and structs/code pieces.
Then, it was given a task to reverse engineer the game and port the changes from the original game into Q2 source code.
Note that recompiling Kingpin to match the retail binary as close as possible was not the goal here.

### The changes
The patched branch has the following changes:
- Lifted patches from Monkey_Harris' community patch with some bug fixes.
- Changes ported from Yamagi Q2:
  - Players are no longer turned around when a rotating mover is blocked.
  - Effects are cleared before a renderer restart.
  - Bad sound names from a server are no longer fatal.
  - The client checks the area data length it receives.
  - `cl_loadpaused` keeps single player paused while a level loads.
  - Bounded Q_strlcpy / Q_strlcat / Q_strncpyz replace the unsafe string calls throughout the engine.
- Port additions:
  - `sv_noclipspeed` cvar (default 3) - controls noclip speed (duh)
  - `snd_gibsplash` cvar (default 0) - gibs play the splash sound on every bounce (can be toggled via settings)
  - FoV can be modified via Visuals menu
  - `kp_exhandler` cvar - exception handler (off by default)
  - `listmaps` command
  - `cl_predict_fix` cvar (default 0) - prop and mover prediction, only in singleplayer
  - On quit, the network port stays open for 2.5 seconds so a retail listen server doesn’t drop everyone
