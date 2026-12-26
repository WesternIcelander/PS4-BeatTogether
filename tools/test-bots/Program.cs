// Simulated players for testing big lobbies on our own server (tools/server/run.sh, login checks off). They join by code,
// accept any song, move a little and finish each level after a while with different scores.
//
//   dotnet run --project tools/test-bots -- <api url> <lobby code> [players = 7] [seconds per level = 40]
//
// Never use this on somebody else's server.

using System.Net.Http.Json;
using System.Text.Json;
using BeatTogether.DedicatedServer.Messaging.Abstractions;
using BeatTogether.DedicatedServer.Messaging.Enums;
using BeatTogether.DedicatedServer.Messaging.Models;
using BeatTogether.DedicatedServer.Messaging.Packets;
using BeatTogether.DedicatedServer.Messaging.Packets.MultiplayerSession;
using BeatTogether.DedicatedServer.Messaging.Packets.MultiplayerSession.GameplayRpc;
using BeatTogether.DedicatedServer.Messaging.Packets.MultiplayerSession.MenuRpc;
using BeatTogether.DedicatedServer.Messaging.Registries;
using BeatTogether.DedicatedServer.Messaging.Util;
using BeatTogether.Extensions;
using BeatTogether.DedicatedServer.Ignorance.ENet;

if (args.Length < 2)
{
    Console.Error.WriteLine("usage: test-bots <api url> <lobby code> [players] [seconds per level]");
    return 1;
}
var api = new Uri(args[0]);
if (!System.Net.IPAddress.TryParse(api.Host, out var address) || !IsPrivate(address))
{
    Console.Error.WriteLine("only for a server on the home network, given by its address");
    return 1;
}
int count = args.Length > 2 ? int.Parse(args[2]) : 7, seconds = args.Length > 3 ? int.Parse(args[3]) : 40;
bool stop = false;
Console.CancelKeyPress += (_, e) => { e.Cancel = true; stop = true; };

Library.Initialize();
using var http = new HttpClient();
var bots = new List<Bot>();
for (int i = 1; i <= count && !stop; i++)
{
    bots.Add(await Bot.Join(http, api, args[1], i, seconds));
    // The others have to stay connected while the next one joins.
    for (int j = 0; j < 20; j++)
        bots.ForEach(b => b.Update());
}
Console.WriteLine($"{bots.Count} bots");
while (!stop && bots.Any(b => b.Alive))
    bots.ForEach(b => b.Update());
bots.ForEach(b => b.Leave());
Library.Deinitialize();
return 0;

static bool IsPrivate(System.Net.IPAddress a)
{
    byte[] b = a.GetAddressBytes();
    return b.Length == 4 && (b[0] is 10 or 127 || (b[0] == 172 && b[1] is >= 16 and < 32) || (b[0] == 192 && b[1] == 168));
}

sealed class Bot
{
    private static readonly PacketRegistry Registry = new();

    private readonly Host _host = new();
    private readonly string _id, _name;
    private readonly int _number, _seconds;
    private Peer _peer;
    private string _session = "";
    private bool _joined;
    private long _offset; // server time - own time
    private long _levelStart = -1, _nextPose, _nextScore;
    private byte _pose, _score;

    public bool Alive { get; private set; } = true;

    private Bot(int number, int seconds) => (_number, _seconds, _id, _name) = (number, seconds, $"bot{number}", $"Bot {number}");

    public static async Task<Bot> Join(HttpClient http, Uri api, string code, int number, int seconds)
    {
        var bot = new Bot(number, seconds);
        var response = await http.PostAsJsonAsync(new Uri(api, "/beat_saber_get_multiplayer_instance"), new
        {
            version = "1.40.8", service_environment = 0, single_use_auth_token = "bot", user_id = bot._id, auth_user_id = bot._id,
            platform = 0, private_game_code = code, private_game_secret = "", ticket_id = "", placement_id = "",
            beatmap_level_selection_mask = new { },
            gameplay_server_configuration = new { max_player_count = 5 },
            gamelift_region_latencies = new { },
        });
        string text = await response.Content.ReadAsStringAsync();
        JsonElement json = JsonDocument.Parse(text).RootElement;
        if (!json.TryGetProperty("player_session_info", out var info) || info.GetProperty("port").GetInt32() <= 0)
            throw new InvalidOperationException($"{bot._name} can't join: {text}");
        bot._session = info.GetProperty("player_session_id").GetString()!;
        var target = new Address { Port = (ushort)info.GetProperty("port").GetInt32() };
        target.SetIP(info.GetProperty("dns_name").GetString()!.Split(':')[0]);
        bot._host.Create(1, 2);
        bot._peer = bot._host.Connect(target, 2);
        return bot;
    }

    private static long Now => Environment.TickCount64;
    private long ServerTime => Now + _offset;

    public void Update()
    {
        while (Alive && (_host.CheckEvents(out Event e) > 0 || _host.Service(1, out e) > 0))
        {
            switch (e.Type)
            {
                case EventType.Connect:
                    var writer = new SpanBuffer(stackalloc byte[512]);
                    writer.WriteString("IgnCon");
                    new ConnectionRequestData { UserId = _id, UserName = _name, PlayerSessionId = _session }.WriteTo(ref writer);
                    SendRaw(writer.Data.ToArray(), true);
                    break;
                case EventType.Receive:
                    byte[] data = new byte[e.Packet.Length];
                    e.Packet.CopyTo(data);
                    e.Packet.Dispose();
                    Receive(data);
                    break;
                case EventType.Disconnect:
                case EventType.Timeout:
                    Console.WriteLine($"{_name}: disconnected ({e.Type})");
                    Alive = false;
                    break;
            }
        }
        Play();
    }

    public void Leave()
    {
        if (Alive)
            _peer.DisconnectNow(0);
        _host.Dispose();
        Alive = false;
    }

    private void Receive(byte[] data)
    {
        var reader = new SpanBuffer(data);
        if (!reader.TryReadRoutingHeader(out var header) || header.SenderId != 0)
            return; // other players
        while (reader.RemainingSize > 0)
        {
            int size = (int)reader.ReadVarUInt();
            var body = new SpanBuffer(reader.ReadBytes(size).ToArray());
            IPacketRegistry registry = Registry;
            INetSerializable? packet = null;
            while (body.RemainingSize > 0 && registry is not MultiplayerCorePacketRegistry)
            {
                byte id = body.ReadUInt8();
                if (registry.TryCreatePacket(id, out packet))
                    break;
                if (!registry.TryGetSubPacketRegistry(id, out var sub))
                    break;
                registry = sub;
            }
            // The server only writes these two; its classes can't read them.
            if (packet is null or SetPlayersPermissionConfigurationPacket or SetGameplaySceneSyncFinishedPacket)
                continue;
            try { packet.ReadFrom(ref body); }
            catch (Exception e) { Console.WriteLine($"{_name}: {packet.GetType().Name}: {e.Message}"); continue; }
            Handle(packet);
        }
    }

    private void Handle(INetSerializable packet)
    {
        switch (packet)
        {
            case SyncTimePacket time:
                _offset = time.SyncTime - Now;
                if (!_joined)
                {
                    _joined = true;
                    Send(new PlayerIdentityPacket
                    {
                        PlayerState = State(false), Random = new ByteArray { Data = new byte[32] },
                        PublicEncryptionKey = new ByteArray { Data = new byte[256] },
                    });
                    Lobby();
                    Console.WriteLine($"{_name}: joined");
                }
                break;
            case PingPacket ping:
                Send(new PongPacket { PingTime = ping.PingTime });
                break;
            case GetIsInLobbyPacket:
                Send(new SetIsInLobbyPacket { SyncTime = ServerTime, IsInLobby = true });
                break;
            case GetIsReadyPacket:
                Send(new SetIsReadyPacket { SyncTime = ServerTime, IsReady = true });
                break;
            case GetIsEntitledToLevelPacket level:
                Send(new SetIsEntitledToLevelPacket { SyncTime = ServerTime, LevelId = level.LevelId, Entitlement = EntitlementStatus.Ok });
                break;
            case GetGameplaySceneReadyPacket:
                Send(new PlayerStatePacket { PlayerState = State(true) });
                Send(new SetGameplaySceneReadyPacket
                {
                    SyncTime = ServerTime,
                    PlayerSpecificSettings = new PlayerSpecificSettings { UserId = _id, UserName = _name, PlayerHeight = 1.8f },
                });
                break;
            case GetGameplaySongReadyPacket:
                Send(new SetGameplaySongReadyPacket { SyncTime = ServerTime });
                break;
            case SetSongStartTimePacket start:
                _levelStart = start.StartTime;
                if (_number == 1)
                    Console.WriteLine($"level starts in {start.StartTime - ServerTime} ms");
                break;
            case ReturnToMenuPacket:
                if (_number == 1)
                    Console.WriteLine("back to the lobby");
                Lobby();
                break;
            case KickPlayerPacket kick:
                Console.WriteLine($"{_name}: kicked ({kick.DisconnectedReason})");
                break;
        }
    }

    private void Lobby()
    {
        _levelStart = -1;
        Send(new PlayerStatePacket { PlayerState = State(false) });
        Send(new SetIsInLobbyPacket { SyncTime = ServerTime, IsInLobby = true });
        Send(new SetIsReadyPacket { SyncTime = ServerTime, IsReady = true });
    }

    private static PlayerStateHash State(bool level)
    {
        var state = new PlayerStateHash();
        foreach (string s in level
                     ? new[] { "player", "wants_to_play_next_level", "in_gameplay", "is_active", "was_active_at_level_start" }
                     : new[] { "player", "wants_to_play_next_level", "in_menu" })
            state.WriteToBitMask(s);
        return state;
    }

    private void Play()
    {
        if (!_joined || !Alive)
            return;
        if (Now >= _nextPose)
        {
            _nextPose = Now + 100;
            double t = Now / 400.0 + _number;
            int swing = (int)(300 * Math.Sin(t));
            Send(new NodePoseSyncStatePacket
            {
                SyncStateId = _pose++, Time = ServerTime,
                State = new NodePoseSyncState
                {
                    Head = At(0, 1700, 0), LeftController = At(-300, 1200 + swing, 400), RightController = At(300, 1200 - swing, 400),
                },
            }, false);
        }
        if (_levelStart < 0 || ServerTime < _levelStart)
            return;
        long played = ServerTime - _levelStart;
        // Low: the game turns scores the song doesn't allow into 0.
        int score = (int)(played * (10 + _number) / 30);
        if (Now >= _nextScore)
        {
            _nextScore = Now + 500;
            Send(new ScoreSyncStatePacket
            {
                SyncStateId = _score++, Time = ServerTime,
                State = new StandardScoreSyncState { ModifiedScore = score, RawScore = score, ImmediateMaxPossibleScore = score * 2, Combo = 10, Multiplier = 8 },
            }, false);
        }
        if (played < _seconds * 1000L + _number * 200)
            return;
        _levelStart = -1;
        Send(new LevelFinishedPacket
        {
            SyncTime = ServerTime,
            Results = new MultiplayerLevelCompletionResults
            {
                PlayerLevelEndState = MultiplayerPlayerLevelEndState.SongFinished,
                PlayerLevelEndReason = MultiplayerPlayerLevelEndReason.Cleared,
                LevelCompletionResults = new LevelCompletionResults
                {
                    ModifiedScore = score, MultipliedScore = score, Rank = Rank.A, LevelEndStateType = LevelEndStateType.Cleared,
                    Energy = 1, GoodCutsCount = 100 + _number, MaxCombo = 50, EndSongTime = played / 1000f, TotalCutScore = score,
                },
            },
        });
    }

    private static BeatTogether.DedicatedServer.Messaging.Models.Pose At(int x, int y, int z) =>
        new() { Position = new Vector3 { x = x, y = y, z = z } };

    private void Send(INetSerializable packet, bool reliable = true)
    {
        var body = new SpanBuffer(stackalloc byte[1024]);
        if (!Registry.TryGetPacketIds(packet.GetType(), out var ids))
            throw new InvalidOperationException($"no id for {packet.GetType().Name}");
        foreach (byte id in ids)
            body.WriteUInt8(id);
        packet.WriteTo(ref body);
        var writer = new SpanBuffer(stackalloc byte[1100]);
        writer.WriteRoutingHeader(0, 127); // to everyone, the server included
        writer.WriteVarUInt((uint)body.Size);
        writer.WriteBytes(body.Data);
        SendRaw(writer.Data.ToArray(), reliable);
    }

    private void SendRaw(byte[] data, bool reliable)
    {
        var packet = default(Packet);
        packet.Create(data, reliable ? PacketFlags.Reliable : PacketFlags.None);
        _peer.Send((byte)(reliable ? 0 : 1), ref packet);
    }
}
