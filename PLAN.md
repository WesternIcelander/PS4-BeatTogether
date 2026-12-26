# PLAN: BeatTogether

## Goal

Online multiplayer on PS4 through a community (BeatTogether) server, as the PC mod BeatTogether does.

## Status (2026-12-26)

| Part | Status |
|---|---|
| Repository | ✅ Submodules (bridge, CustomMaps), CLAUDE.md, PS4 lock hook, plugin skeleton that builds |
| Recon | ✅ From source and the dump (below) |
| Plan | ✅ Order agreed with Siggi (2026-12-25) |
| Step 1: lobby on our own server | ✅ On the console: create a lobby, start a built-in song, fail it, results, back to the lobby, leave, open Online again. One player only |
| Step 2: Steam login | ✅ Our own server with login checks on, and the public BeatTogether server: the PS4 created a lobby there and left (one player) |
| Step 3: custom songs everyone has | ✅ On our own server, one player: play a custom song, an unplayable one is refused. With a PC (1.40.8) in the lobby: both played a custom song (2026-12-25) |
| Step 4a: song info | ✅ On our own server with a PC: names of missing songs shown. Songs picked on the PS4 are selected since 2026-12-26 (found by Cinema; checked alone in a lobby up to Start) |
| Step 4b: automatic downloads | ✅ On our own server with a PC as host: the picked song was downloaded and reported as ready in 3.3 s. With a simulated host: a song downloaded in 1.8 s and then played; a song BeatSaver doesn't have (404) was only watched (2026-12-26) |
| Step 5a: server picker | ✅ On the console: our own server and the public one, both directions, with the right login for each; the choice survives a restart |
| Step 5b: lobbies over 5 players | ✅ On the console with simulated players on our own server: levels with 3, 8 and 20 players, two in a row in the lobby of 20; players leaving and joining during a level. Seen on a flat screen only, sound not checked |

## Steps

Order agreed with Siggi (2026-12-25):

1. **Join a lobby on our own server** (BeatTogether.UnifiedServer on the PC, `AuthenticateClients: false`) with
   built-in songs: server settings, PSN / PS Plus checks skipped, own login identity.
2. **Steam login**, on our own server only (see Decisions):
   1. PC tool: gets a Steam ticket and hands it to the paired PS4 only.
   2. Plugin: with the tool set in the config, logs in as that Steam player (platform 3) with a new ticket per login.
      Test with login checks off.
   3. Test with login checks on (`AuthenticateClients: true`). Our server then sends the ticket and SteamID to BeatSaver
      (`https://api.beatsaver.com/users/verify`): Siggi allowed that (2026-12-25). The server also lets players in when
      that request fails, so only "Authentication success" in its log counts.
   4. Test on the public BeatTogether server, once the PS4 has passed 2 and 3 on ours (Siggi's go-ahead, 2026-12-25).
3. **Custom songs everyone already has:** custom levels in the lobby's song selection, "modded" player state,
   entitlement answers.
4. **Songs not everyone has:**
   1. Song info packets (MultiplayerCore's packets, message type 100).
   2. Automatic downloads (BeatSaverDownloader's API); a song that can't be downloaded or played is only watched.
5. **Server picker UI, lobbies over 5 players.**
   1. Server picker: done (2026-12-26).
   2. Lobbies over 5 players: done (2026-12-26).
6. **`https://` community servers** (Siggi, 2026-12-25: PS4 5.05 lacks the Let's Encrypt roots): done (2026-12-26), not tried on 5.05.

## Decisions (Siggi)

- 2026-12-25: The mod skips the PSN and PS Plus checks when a community server is selected.
- 2026-12-25: The public BeatTogether server doesn't support PS4, although its software knows the platform. To join it
  we may need to log in as a Steam client, with a tool on a PC that has the Steam version and forwards Steam
  authentication tokens "or something like that".
- 2026-12-25: Siggi asked in the BeatTogether Discord whether a PS4 port may pretend to be a Steam client and relay
  Steam tokens from a PC. No answer yet.
- 2026-12-25: Build the Steam login anyway and try it on our private server. Don't connect to the BeatTogether team's
  server before they have given their okay.
- 2026-12-25: Answer in their Discord (kevman95): "I don't think we would ban you for attempting anything though?", no
  promise about platform bans by others (Steam "probably wouldn't care", Sony "Ehh"). Siggi: probably okay, so we can test on the
  public server (after the PS4 has passed on ours), and Siggi may show it to them once something works.
- 2026-12-25: Without the Steam login, the player has a persistent ID kept in the config file (made up once, not the
  PSN account id). The player name comes from the same file (proposed, Siggi hasn't objected).
- 2026-12-25: Scores from community servers aren't submitted to PSN. Don't prevent other plugins from submitting scores
  to their own service (none exist yet).

## Step 1: how it works (tested on the console 2026-12-25)

- Config: `/data/beatsaber/beattogether.json` (`src/config.h`), made with a random `playerId` if missing. No selected
  server: no hooks at all. Hooks: `src/server.c`.
- Test server: `tools/server/run.sh <LAN address of the PC>` (Docker, UnifiedServer 1.1.0, logins not checked). Stop it
  after testing: `docker stop bt-server`.
- **Server settings go in at `MainSystemInit.InstallBindings`.** `Init`, which Quest hooks, is inlined on PS4 and never
  called. The game runs it twice during startup.
- **The PSN check does more than check:** `CheckPsMultiplayerAvailabilityAsync` also provides the flow's first view and
  waits for the transition. Returning a finished task without that crashes in `PresentFlowCoordinator` (null
  `_providedMainViewController`). The hook provides the view and returns `_transitionFinishedTaskSource`'s task.
- This IL2CPP build has no null checks: a null reference is a SIGSEGV, not an exception.
- **Startup crash on the thread `Sony Np`** (2 of 6 launches with the plugin, before the guard):
  `Sony.NP.Main.CallOnAsyncEvent` with no subscriber. `PS4NpAsyncRequestScheduler` subscribes in `Initialize` and leaves in
  `Dispose`; a PSN state notification in between crashes. The plugin now drops such a notification (seen working once).
  Unknown whether it also happens without the plugin or whether the plugin shifts the timing.
- **Scores:** `HandleLobbyGameStateControllerLevelFinished` marks an online result; `LeaderboardScoreUploader.AddScore` drops
  the score while it runs. Tested: the first hook runs and the results show after a failed level. Not tested: the drop
  itself, which only happens for a cleared level.
- Not tested: a second player, joining by code, Quick Play, finishing a song.

## Recon findings (2026-12-25)

Sources: github.com/BeatTogether, Goobwabber/MultiplayerCore, EnderdracheLP/MultiplayerCore.Quest; PC 1.40.6/1.40.8
decompiled; the PS4 dump. The mods are MIT: keep their notices when porting code.

- PC BeatTogether is only a server picker. MultiplayerCore does the work. The Quest ports are native C++ and hook the
  same IL2CPP code: the best reference. They define new C# classes, which our bridge can't do.
- The PS4 game is version `1.40.100`, network protocol 9 (as PC 1.40.8). The master server's default config groups
  1.40.0 to 1.47.0; the live config is unknown.
- Server settings: write the fields of `NetworkConfigSO` (`_maxPartySize` 0x18, `_multiplayerStatusUrl` 0x38,
  `_quickPlaySetupUrl` 0x40, `_graphUrl` 0x48, `_forceGameLift` 0x58), as Quest does; `IgnoranceClient.Start`: `UseSsl`
  off. Public server: API `http://master.beattogether.systems:8989`, status `http://master.beattogether.systems/status`.
- PSN gates: `MultiplayerModeSelectionFlowCoordinator.CheckPsMultiplayerAvailabilityAsync` / `CheckPsPremiumAvailabilityAsync`.
- Login: `PS4PlatformUserModel.GetUserAuthToken` asks PSN for a real auth code. It and the PSN account id must never
  go to a community server (plain HTTP).

### Steam login

- PC sends platform 3 (Steam), the SteamID64 and a hex ticket from `SteamUser.GetAuthTicketForWebApi(null)`
  (`SteamPlatformUserModel`). The master server passes ticket and SteamID to BeatSaver's `/users/verify`.
- Plugin side: `PlatformAuthenticationTokenProvider` holds platform, user id, name and hashed id
  (`"Steam#" + SteamID`, hashed; the server computes the same). Set them there rather than in `GetUserInfo`, so the
  rest of the game (leaderboards) keeps its PSN user. `GetUserAuthToken` returns the tool's ticket.
- The server checks a ticket only when it opens a session. Get a new one per login (Valve: session tickets are for
  one use; how long a Web API ticket lives isn't documented).
- Tool: needs Steam running, signed in to an account that owns the game; app id 620980; `steam_api64.dll` from the
  installed game (don't ship it). Steam will probably show the account as playing Beat Saber.
- A ticket is a credential: hand it only to the paired PS4, never log it, send it only to the selected community
  server, never to Beat Games' servers.
- The same Steam account can't be in one lobby twice (the server refuses the second player).
- Tool: `dotnet build tools/steam-login` → `build/steam-login/bin/steam-login.exe` (`--ps4 <address>` limits it to the PS4). It
  prints the config lines. Its log never shows tickets.
- Checked from the PC (2026-12-25) with `AUTH=true tools/server/run.sh`: a real ticket passes BeatSaver's check, a damaged
  one is rejected. The server checks only platforms in `AuthedClients` (empty by default).
- On the console (2026-12-25): login with checks off and on, a second login in the same session gets a new ticket. With the
  tool unreachable, the game shows its connection error after 12 s.
- Public server (2026-12-25): `http://master.beattogether.systems:8989`, status `http://master.beattogether.systems/status`
  (port 80, so `statusUrl` must be set). The PS4 created a lobby there and left.
- The test console's DNS refused every lookup at first (`sceNetResolverStartNtoa`: 0x8041013d; the game then shows
  "Multiplayer Unavailable (MUR-1)"). After Siggi fixed the DNS, the server is reached by name, lobby included.
- Windows asks once whether `steam-login.exe` may be reached from the network. If that was refused or closed,
  `tools/steam-login/allow-firewall.ps1` fixes it.

## Step 3: custom songs in lobbies (`src/songs.c`)

- `custommaps_can_play` (CustomMaps API 4) decides whether a difficulty can be played: maps with notes off the grid crash the
  PS4, and CustomMaps' own check only runs in Solo. A missing required mod counts as not playable, as on PC. With an older
  CustomMaps, no custom song counts as playable.
- For a new pick the server asks "can you play this level?" before it names the difficulty. So the difficulty comes from the
  players' suggestions, and the exact one is checked again when the level loads.
- A song that can't be played here: the console only watches. A song it doesn't have: it watches with a built-in stand-in
  (`GameplayCoreSceneSetupData` reads the level without a null check); real song info comes with step 4.
- For custom songs the console doesn't have, the unmodified game would ask PSN's store. The hook answers instead.
- Checked on the console (2026-12-25, one player, own server): Custom Levels tab in the lobby, picking a song, server gets
  the answer, a song that isn't playable starts as watching only, results, back to the lobby. "Art Of The Devil" played,
  failed, results, back to the lobby. Mope Mope Expert+ (notes off the grid) was refused: Start stays off.
- Not checked yet: the stand-in, a second player, whether PC players see the "modded" state.

## Step 4a: song info (`src/song_info.c`, `src/mp_beatmap.c`)

- The game skips unknown session message types, so `NetworkPacketSerializer.Deserialize` is hooked and type 100 read
  before that. MultiplayerCore sends `MpBeatmapPacket` before the game's own suggestion, so the name is known in time.
- Our picks: the packet is appended to the game's reliable queue right before the suggestion, and again when a player
  asks for it. For another player's song we pass on what that player said about it (not tested on the console).
- For a level it doesn't know, the game leaves the previous song in the "next level" display (found by Siggi with a PC
  in the lobby). `LevelBar.Setup(BeatmapKey)` is inlined, so `BeatmapSelectionView.SetBeatmap` is hooked.
- **The server ignores a suggestion whose packet doesn't list its difficulty** (`LobbyManager.PlayerMapCheck`), and we sent
  empty lists, so a custom song picked on the PS4 never got `SetSelectedBeatmap` and Start stayed off. The lists now come
  from the song's `Info.dat`. If the difficulty isn't known, no packet is sent: the server accepts that.
- Missing: covers of songs this console doesn't have (default cover).

## Step 4b: automatic downloads (`src/download.c`)

- When the lobby picks a custom song that isn't in the library, BeatSaverDownloader (its existing API:
  `beatsaverdownloader_request_url` with `https://r2cdn.beatsaver.com/<hash>.zip` and the hash) installs that exact
  version. Suggestions alone don't start a download. Without that plugin nothing is downloaded.
- Until then the answer is "not owned", so the host can't start early (MultiplayerCore on PC says "not downloaded" and
  downloads when the level starts). Once CustomMaps has loaded the song and `custommaps_can_play` agrees, the plugin
  sends "ok" unasked. The server accepts that at any time and updates the Start button.
- The song display shows the progress or why there is no download behind the artist, then the real cover.
- A difficulty that others say requires Noodle or Mapping Extensions isn't downloaded.

## Step 5a: server picker (`src/server_menu.c`)

- The config has a list `servers` (up to 8) and `selected` (`src/config.h`). A file with a single server still works and is
  rewritten as a list when the config is next saved. `steamLogin` is per server, so our own server can use the PS4
  player while the public one uses the Steam account.
- The Online menu's "Game Browser" button becomes "Server: <name>" when the config has another usable server. Pressing it
  goes to the next usable one and saves that. When a server is unavailable the menu doesn't open, so the game's error
  dialog gets a second button, "Use <name>".
- A change sets `NetworkConfigSO`, drops the cached status and quick play answers (`_request`, 0x20 in both models) and the
  cached login (`_authenticationTokenProviderTask`, 0xB0 in `GameLiftNetworkPlayerModel`), then reopens the menu like the PC
  mod does: `DidDeactivate`, `DidActivate`, `ReplaceTopViewController` with the "joining" view.
- Tested on the console (2026-12-26): the game doesn't show the Game Browser button itself, and the label has room. Public
  server: lobby created with a new Steam ticket; back on our own: lobby created without one. With our server stopped the
  dialog offered "Use BeatTogether", which worked.
- A server that doesn't answer at all (the PC drops the connection) keeps "Checking Server Status" up for about a minute
  before the dialog comes. That is the game's own timeout. "Cancel" works during that time.

## Step 5b: lobbies over 5 players (`src/players.c`)

- `maxPlayers` per server (default 20, like BeatTogether on PC) is the most "Create Server" offers. The game's own limit of 5
  is compiled into the form, so the chosen number is put back after the form is read.
- The game's animations have tracks for 4 other players, and IL2CPP on PS4 has no array bounds checks. The hooks that keep
  bigger levels from reading past those arrays work in any lobby, not only in ones made on the PS4.
  - Intro: everyone appears, in even batches on muted copies of the timeline.
  - Outro: 4 others are animated and 5 stand on the pyramid. The rest stay on their platforms, with name and score.
    The results table lists everyone.
- Lobby: the circle grows with the lobby and the screens in the middle grow with it (MultiplayerCore's radii).
- With an even number of players the game leaves one spot empty. PC mods close that gap; here the function is inlined
  everywhere, so it stays.
- The game itself turns another player's score into 0 when it is higher than the song allows (`HandleRpcLevelFinished`).
- **Simulated players:** `tools/test-bots` (needs a clone of BeatTogether.DedicatedServer, see the .csproj). Only for our own server.
- Checked with simulated players (2026-12-26): three of nine left during a level and two joined; the late ones played the next one.
  Quick Play on our own server up to a level. Our server stopped during a level: "Server was shut down", back to the menu.
  "Cancel" during the server status check, then Online again.
- Not tested: real players in a lobby over 5, the PS4 itself joining while a level is running.
- After only watching a song the PS4 lacks, the results named the stand-in ("Beat Saber", Easy). Fixed 2026-12-26: they show the real song.
- During the test with 20 players all of GoldHEN's services (FTP, klog) stopped at 03:22:58 while the game went on. Cause unknown; it
  was the moment the log was being fetched over FTP about once a second. Don't poll the log over FTP.

## Step 6: `https://` servers (`src/https.c`)

- The game's server requests use .NET `HttpClient` with Unity's TLS. When `UnityTlsProvider.ValidateCertificate` refuses the
  certificate of the selected server, the hook runs the same check again with the bundled roots as `TrustAnchors`. Name, dates and
  signatures are still checked. Other hosts, and servers with `http://`, aren't affected.
- The roots (`src/roots.h`) are BeatSaverDownloader's: ISRG X1/X2 (Let's Encrypt), GTS R1/R4, GlobalSign.
- **9.00 needs them too:** without them the game refused the Let's Encrypt certificate of `api.beatsaver.com` (2026-12-26).
  So a server whose certificate comes from another CA may be refused on every firmware; then its root has to be added.
- The game doesn't accept a certificate that names an IP address only as subjectAltName. Servers with a domain name aren't affected.
- Checked on 9.00 with our server behind an https proxy and a throwaway root in a test build: status, login, joining a lobby and a
  level work. Expired, wrong name and unknown root are refused with the game's connection error. With the normal build, the bundled
  roots confirm `api.beatsaver.com`.
- Not tested: PS4 5.05.
