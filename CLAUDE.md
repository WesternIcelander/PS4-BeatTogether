# CLAUDE.md

BeatTogether brings the PC mod BeatTogether to Beat Saber on PS4 (CUSA12878, patch 2.04): online multiplayer through
a community server instead of Beat Games' official one (on PC, so that players with custom maps can play together, and
across platforms). GoldHEN plugin `beattogether.prx` (OpenOrbis C, the same setup as the other mods here). Siggi created
this repo on 2026-12-25.

## Start here

- **`PLAN.md` has no plan yet.** Read the background below, do the recon it lists, then agree a plan with Siggi
  before building. Write his decisions into `PLAN.md`.
- **The skeleton builds and loads:** `src/main.c` starts the IL2CPP bridge and reports CustomMaps' API version;
  `src/log.c` writes `/data/beatsaber/beattogether.log` (read it over FTP). Build: `docker/build.sh SHARED=../Shared`
  → `bin/beattogether.prx`. It hasn't been run on the console yet.

## Background (checked 2026-12-25, not tested)

- **The game's server settings:** `INetworkConfig` has `masterServerEndPoint` (DnsEndPoint), `multiplayerStatusUrl`,
  `quickPlaySetupUrl`, `graphUrl`. The PS4 game has both `NetworkConfigSO` (the official settings) and
  `CustomNetworkConfig` (line ~79160 of il2cpp.cs: `_multiplayerStatusUrl` 0x38, `_quickPlaySetupUrl` 0x40,
  `_graphUrl` 0x48, `_graphAppId` 0x50, `_forceGameLift` 0x58, `_serviceEnvironment` 0x5C), the class PC BeatTogether
  uses to point the game at its server. Connections go through `GameLiftConnectionManager`.
- **Open questions** for the recon:
  - **Login:** on PS4 the game signs in through PSN (`PS4PlatformUserModel`, `PlatformAuthenticationTokenProvider`).
    What does it send to the server, and does a BeatTogether server accept a PS4 platform?
  - **Protocol version:** the PS4 game is 1.x of late 2024/2025 (Unity 2022.3.33f1, ~PC 1.40). Which BeatTogether
    server versions speak its protocol? Is there a public server for it?
  - **Custom levels:** do other players need the same map, and how does the game identify a custom level in a lobby
    (`custom_level_<HASH>`; CustomMaps can map an id to its folder with `custommaps_level_folder`)?
  - The PC mod's source (github.com/BeatTogether) isn't in `../Analysis`.
- **Never let it touch official PSN features.** Nothing in this mod may upload scores or data to PSN or to Beat Games'
  official servers on behalf of custom content.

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
