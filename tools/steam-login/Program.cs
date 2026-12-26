// Gives a PS4 with the BeatTogether plugin a Steam login: a ticket of the Steam account that is signed in on this PC.
//
//   steam-login [--listen <address>] [--port 8990] [--ps4 <address>] [--game <Beat Saber folder>]
//
// A ticket lets its holder log in as this account where such tickets are accepted. So a request needs the pairing key
// (made on the first start), --ps4 limits it to one address, and tickets are never written or shown anywhere.
//
// Protocol: POST /ticket with the headers X-Key and X-Steam-Id. 200: the ticket as hex. Otherwise a reason as text.

using System.Net;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Text;
using BeatTogether.SteamLogin;

try
{
    return Run(args);
}
catch (Exception e) when (e is InvalidOperationException or ArgumentException or SocketException or IOException)
{
    Console.Error.WriteLine(e.Message);
    return 1;
}

static int Run(string[] args)
{
    string? game = null;
    IPAddress? listen = null, ps4 = null;
    int port = 8990;
    for (int i = 0; i < args.Length; i += 2)
    {
        string value = i + 1 < args.Length ? args[i + 1] : throw new ArgumentException($"{args[i]} needs a value");
        switch (args[i])
        {
            case "--listen": listen = IPAddress.Parse(value); break;
            case "--ps4": ps4 = IPAddress.Parse(value); break;
            case "--port": port = int.Parse(value); break;
            case "--game": game = value; break;
            default: throw new ArgumentException($"unknown option {args[i]}");
        }
    }
    game ??= Steam.FindGame() ?? throw new ArgumentException("Beat Saber not found: give its folder with --game");
    listen ??= LanAddress();
    byte[] key = Encoding.ASCII.GetBytes(LoadKey());

    using var steam = new Steam(game);
    using var server = new TcpListener(listen, port);
    server.Start(4);

    Console.WriteLine("Steam login for BeatTogether on PS4 is running. Close this window to stop it.");
    Console.WriteLine("Put these lines into /data/beatsaber/beattogether.json (keep the key to yourself), and set \"steamLogin\": true for the servers that need it:");
    Console.WriteLine();
    Console.WriteLine($"  \"steamToolUrl\": \"http://{listen}:{port}\",");
    Console.WriteLine($"  \"steamToolKey\": \"{Encoding.ASCII.GetString(key)}\",");
    Console.WriteLine($"  \"steamId\": \"{steam.SteamId}\",");
    Console.WriteLine();

    bool stop = false;
    Console.CancelKeyPress += (_, e) => { e.Cancel = true; stop = true; };
    while (!stop)
    {
        steam.Idle();
        if (!server.Server.Poll(200_000, SelectMode.SelectRead))
            continue;
        using TcpClient client = server.AcceptTcpClient();
        try
        {
            Serve(client, steam, key, ps4);
        }
        catch (Exception e) when (e is IOException or SocketException)
        {
            Log($"connection lost: {e.Message}");
        }
    }
    return 0;
}

static void Serve(TcpClient client, Steam steam, byte[] key, IPAddress? ps4)
{
    client.ReceiveTimeout = client.SendTimeout = 3000;
    NetworkStream stream = client.GetStream();
    IPAddress from = ((IPEndPoint)client.Client.RemoteEndPoint!).Address;
    var (status, body) = Answer(ReadHead(stream), from, steam, key, ps4);
    Log($"{from}: {(status == "200 OK" ? "ticket sent" : body)}");
    stream.Write(Encoding.UTF8.GetBytes($"HTTP/1.1 {status}\r\nContent-Type: text/plain\r\nCache-Control: no-store\r\n" +
                                        $"Content-Length: {Encoding.UTF8.GetByteCount(body)}\r\nConnection: close\r\n\r\n{body}"));
}

static (string Status, string Body) Answer(string[] head, IPAddress from, Steam steam, byte[] key, IPAddress? ps4)
{
    string Header(string name) => head.Skip(1).Select(l => l.Split(':', 2))
        .FirstOrDefault(p => p.Length == 2 && p[0].Equals(name, StringComparison.OrdinalIgnoreCase))?[1].Trim() ?? "";

    if (ps4 != null && !from.Equals(ps4))
        return ("403 Forbidden", "not the paired PS4");
    if (!CryptographicOperations.FixedTimeEquals(Encoding.UTF8.GetBytes(Header("X-Key")), key))
        return ("403 Forbidden", "wrong steamToolKey");
    if (head[0] != "POST /ticket HTTP/1.1")
        return ("404 Not Found", "unknown request");
    if (Header("X-Steam-Id") != steam.SteamId.ToString())
        return ("409 Conflict", "steamId is not the account signed in to Steam");
    try
    {
        return ("200 OK", steam.GetTicket(TimeSpan.FromSeconds(8)));
    }
    catch (InvalidOperationException e)
    {
        return ("503 Service Unavailable", e.Message);
    }
}

static string[] ReadHead(NetworkStream stream)
{
    var buffer = new byte[4096];
    int n = 0;
    while (n < buffer.Length)
    {
        int got = stream.Read(buffer, n, buffer.Length - n);
        if (got == 0)
            break;
        n += got;
        string text = Encoding.ASCII.GetString(buffer, 0, n);
        int end = text.IndexOf("\r\n\r\n", StringComparison.Ordinal);
        if (end >= 0)
            return text[..end].Split("\r\n");
    }
    throw new IOException("incomplete request");
}

static void Log(string text) => Console.WriteLine($"{DateTime.Now:HH:mm:ss} {text}");

// The address this PC uses towards the network. Connecting a UDP socket sends nothing.
static IPAddress LanAddress()
{
    using var socket = new Socket(AddressFamily.InterNetwork, SocketType.Dgram, ProtocolType.Udp);
    socket.Connect(IPAddress.Parse("192.0.2.1"), 9);
    return ((IPEndPoint)socket.LocalEndPoint!).Address;
}

static string LoadKey()
{
    string folder = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "BeatTogetherSteamLogin");
    string file = Path.Combine(folder, "key.txt");
    if (File.Exists(file) && File.ReadAllText(file).Trim() is { Length: 32 } saved && saved.All(char.IsAsciiHexDigit))
        return saved;
    Directory.CreateDirectory(folder);
    string key = Convert.ToHexStringLower(RandomNumberGenerator.GetBytes(16));
    File.WriteAllText(file, key + "\n");
    return key;
}
