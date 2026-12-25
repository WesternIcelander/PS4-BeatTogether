# PLAN: BeatTogether

## Goal

Online multiplayer on PS4 through a community (BeatTogether) server, as the PC mod BeatTogether does.

## Status (2026-12-25)

| Part | Status |
|---|---|
| Repository | ✅ Submodules (bridge, CustomMaps), CLAUDE.md, PS4 lock hook, plugin skeleton that builds |
| Recon | ✅ From source and the dump (below) |
| Plan | ✅ Order agreed with Siggi (2026-12-25) |
| Step 1: lobby on our own server | ✅ On the console: create a lobby, start a built-in song, fail it, results, back to the lobby, leave, open Online again. One player only |
| Step 2: Steam login | ⬜ Next, on our own server |

## Steps

Order agreed with Siggi (2026-12-25):

1. **Join a lobby on our own server** (BeatTogether.UnifiedServer on the PC, `AuthenticateClients: false`) with
   built-in songs: server settings, PSN / PS Plus checks skipped, own login identity.
2. **Steam login**, on our own server only (see Decisions):
   1. PC tool: gets a Steam ticket and hands it to the paired PS4 only.
   2. Plugin: with the tool set in the config, logs in as that Steam player (platform 3) with a new ticket per login.
      Test with login checks off.
   3. Test with login checks on (`AuthenticateClients: true`). Our server then sends the ticket and SteamID to BeatSaver
      (`https://api.beatsaver.com/users/verify`): ask Siggi before the first time. The server also lets players in when
      that request fails, so only "Authentication success" in its log counts.
   4. The public BeatTogether server: only after the BeatTogether team's okay.
3. **Custom songs everyone already has:** custom levels in the lobby's song selection, "modded" player state,
   entitlement answers.
4. **Song info packets and automatic downloads** (MultiplayerCore's packets, message type 100; BeatSaverDownloader's API).
5. **Lobbies over 5 players, server picker UI.**

## Decisions (Siggi)

- 2026-12-25: The mod skips the PSN and PS Plus checks when a community server is selected.
- 2026-12-25: The public BeatTogether server doesn't support PS4, although its software knows the platform. To join it
  we may need to log in as a Steam client, with a tool on a PC that has the Steam version and forwards Steam
  authentication tokens "or something like that".
- 2026-12-25: Siggi asked in the BeatTogether Discord whether a PS4 port may pretend to be a Steam client and relay
  Steam tokens from a PC. No answer yet.
- 2026-12-25: Build the Steam login anyway and try it on our private server. Don't connect to the BeatTogether team's
  server before they have given their okay.
- 2026-12-25: Without the Steam login, the player has a persistent ID kept in the config file (made up once, not the
  PSN account id). The player name comes from the same file (proposed, Siggi hasn't objected).
- 2026-12-25: Scores from community servers aren't submitted to PSN. Don't prevent other plugins from submitting scores
  to their own service (none exist yet).

## Step 1: how it works (tested on the console 2026-12-25)

- Config: `/data/beatsaber/beattogether.json` (`src/config.h`), made with a random `playerId` if missing. Empty `apiUrl`: no
  hooks at all. Hooks: `src/server.c`.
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
- Untested: whether a ticket fetched by the tool passes BeatSaver's check, and when the PS4 game creates the token
  provider without a PSN login.
