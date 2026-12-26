# CLAUDE.md

BeatTogether brings the PC mod BeatTogether to Beat Saber on PS4 (CUSA12878, patch 2.04): online multiplayer through
a community server instead of Beat Games' official one (on PC, so that players with custom maps can play together, and
across platforms). GoldHEN plugin `beattogether.prx` (OpenOrbis C, the same setup as the other mods here). Siggi created
this repo on 2026-12-25.

## Start here

- **`PLAN.md`** has the steps, their status, Siggi's decisions and the findings. Write new decisions there.
- **Code:** `src/config.*` (the config `/data/beatsaber/beattogether.json`), `src/server.c` (server and login hooks;
  installed only when a server is selected), `src/server_menu.c` (choosing the server in the game), `src/players.c` (more than five players), `src/https.c`
  (certificates of `https://` servers), `src/main.c` (starts
  the IL2CPP bridge), `src/log.c` (`/data/beatsaber/beattogether.log`, read it over FTP).
- **Build and test:** `docker/build.sh SHARED=../Shared` → `bin/beattogether.prx`; host test `tests/host/run.sh`; own server
  `tools/server/run.sh <LAN address of the PC>` (stop it after testing: `docker stop bt-server`); simulated players for it: `tools/test-bots`.

## Background

- **The game's server settings** are in `NetworkConfigSO`: `_maxPartySize` 0x18, `_multiplayerStatusUrl` 0x38,
  `_quickPlaySetupUrl` 0x40, `_graphUrl` 0x48, `_graphAppId` 0x50, `_forceGameLift` 0x58, `_serviceEnvironment` 0x5C.
  Connections go through `GameLiftConnectionManager`.
- **IL2CPP here has no null checks:** a null reference crashes the game instead of throwing.
- **Never let it touch official PSN features.** Nothing in this mod may upload scores or data to PSN or to Beat Games'
  official servers on behalf of custom content.
- **Scores from community servers never go to PSN**, built-in songs included (Siggi, 2026-12-25). Don't get in the way of
  other plugins that submit scores to their own service: let the game's score handling run, and drop the score only
  where it enters the PSN upload queue.

## Where things are

- PS4 game files: use only `../GameDump/CUSA12878-patch0/` (the `app0` files are the v1.00 base game). IL2CPP dump:
  `../Analysis/CUSA12878-2.04/il2cpp/redux/cs/il2cpp.cs` (RVAs); `il2cpp.json` has generic instances. File offset =
  VA + 0x4000 in `Media/Modules/Il2cppUserAssemblies.prx`. `../CustomMaps/tools/disasm.js <VA range>` disassembles.
- Decompiled PC sources: `../Analysis/PC-1.40.6/` (vanilla), `../Analysis/PC-1.40.8-mods/`.
- PC game: `D:\Software\SteamLibrary\steamapps\common\Beat Saber`; older versions in `D:\Software\BSManager\BSInstances\`.

## The other mods

- **CustomMaps** (`../CustomMaps`, submodule `external/CustomMaps`) loads custom levels. Use its API through
  `external/CustomMaps/src/custommaps.h` (prx exports found with `custommaps_find`; a mod menu button with
  `custommaps_add_menu_button`). Its `json.c` is compiled in from the submodule. CustomMaps is unreleased, so its
  API can change without fallbacks: ask the CustomMaps session or Siggi for new interfaces, then move the submodule.
- Chroma, EnvironmentPorter, BeatSaverDownloader, Cinema and FPFCMode (a first-person testing aid) are separate
  plugins in `../<name>` with their own sessions.

## Rules

- **No game files in git.**
- Python is not installed on this machine. Write helper scripts in Node (or PowerShell).
- In Git Bash, prefix `docker` commands with `MSYS_NO_PATHCONV=1`, or bind-mount paths get mangled.
- **The shared bridge:** the IL2CPP bridge, the detour and the Dockerfile live in the shared repo
  `goldhen-il2cpp-bridge` (submodule `external/goldhen-il2cpp-bridge`, working copy `../Shared`; see its README.md).
  Edit and commit in `../Shared`, then move the submodule (`git submodule update --remote`) and commit that here.
  Keep it free of project-specific code, and run its host test (`tests/host/run.sh`) after changing `hook.c`.
- **The plugin must not depend on FPFCMode.** It should load and stay harmless without CustomMaps too.
- **Commits:** commit when a step of the plan is complete, with a message naming the step, then push (Siggi: push
  after commits). Push `../Shared` first if the submodule moved.
- **Testing on the console** (PS4 MCP tools; the shared rules in `../CLAUDE.md` cover the PS4 lock, the queue and
  crashes): add `/data/GoldHEN/plugins/beattogether.prx` to `/data/GoldHEN/plugins.ini` only while testing it until it
  is known to work. `fpfc.ini` is `enabled = auto` (Siggi's choice): set `on` for a test and put `auto` back. Quit test
  levels once checked; don't play them to the end.
- Custom scores must never be uploaded to PSN.
