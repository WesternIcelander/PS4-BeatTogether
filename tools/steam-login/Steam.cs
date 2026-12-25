using System.Runtime.InteropServices;
using Microsoft.Win32;

namespace BeatTogether.SteamLogin;

/// The few Steamworks calls the tool needs, from the steam_api64.dll of the installed game (nothing of Valve's is
/// shipped). Use from one thread only.
internal sealed unsafe class Steam : IDisposable
{
    private const string AppId = "620980"; // Beat Saber
    private const string Dll = "steam_api64";
    private const int TicketCallback = 168; // GetTicketForWebApiResponse_t
    private const int ResultOk = 1;

    [StructLayout(LayoutKind.Sequential, Pack = 8)]
    private struct CallbackMsg
    {
        public int User;
        public int Callback;
        public byte* Param;
        public int ParamSize;
    }

    [DllImport(Dll)] private static extern int SteamAPI_InitFlat(byte* error1024);
    [DllImport(Dll)] private static extern void SteamAPI_Shutdown();
    [DllImport(Dll)] private static extern void SteamAPI_ManualDispatch_Init();
    [DllImport(Dll)] private static extern void SteamAPI_ManualDispatch_RunFrame(int pipe);
    [DllImport(Dll)] [return: MarshalAs(UnmanagedType.I1)]
    private static extern bool SteamAPI_ManualDispatch_GetNextCallback(int pipe, out CallbackMsg msg);
    [DllImport(Dll)] private static extern void SteamAPI_ManualDispatch_FreeLastCallback(int pipe);
    [DllImport(Dll)] private static extern int SteamAPI_GetHSteamPipe();
    [DllImport(Dll)] private static extern IntPtr SteamAPI_SteamUser_v023();
    [DllImport(Dll)] private static extern ulong SteamAPI_ISteamUser_GetSteamID(IntPtr user);
    [DllImport(Dll)] [return: MarshalAs(UnmanagedType.I1)]
    private static extern bool SteamAPI_ISteamUser_BLoggedOn(IntPtr user);
    [DllImport(Dll)] private static extern uint SteamAPI_ISteamUser_GetAuthTicketForWebApi(IntPtr user, byte* identity);

    private readonly IntPtr _user;
    private readonly int _pipe;

    public ulong SteamId { get; }

    public Steam(string gameFolder)
    {
        string dll = Path.Combine(gameFolder, "Beat Saber_Data", "Plugins", "x86_64", "steam_api64.dll");
        if (!File.Exists(dll))
            throw new InvalidOperationException($"{dll} is missing: is this the Steam version of Beat Saber?");
        NativeLibrary.SetDllImportResolver(typeof(Steam).Assembly,
            (name, _, _) => name == Dll ? NativeLibrary.Load(dll) : IntPtr.Zero);

        Environment.SetEnvironmentVariable("SteamAppId", AppId);
        Environment.SetEnvironmentVariable("SteamGameId", AppId);
        byte* error = stackalloc byte[1024];
        error[0] = 0;
        int rc = SteamAPI_InitFlat(error);
        if (rc != 0)
            throw new InvalidOperationException(
                $"Steam said no: {Marshal.PtrToStringUTF8((IntPtr)error)} Start Steam and sign in to the account that owns Beat Saber.");
        SteamAPI_ManualDispatch_Init();
        _pipe = SteamAPI_GetHSteamPipe();
        _user = SteamAPI_SteamUser_v023();
        SteamId = SteamAPI_ISteamUser_GetSteamID(_user);
    }

    /// A new ticket as hex, the way the PC game asks for it. Throws with a reason if Steam gives none.
    public string GetTicket(TimeSpan timeout)
    {
        Pump(0, out _); // nothing older may be taken for the answer
        if (!SteamAPI_ISteamUser_BLoggedOn(_user))
            throw new InvalidOperationException("Steam is offline");
        uint handle = SteamAPI_ISteamUser_GetAuthTicketForWebApi(_user, null);
        if (handle == 0)
            throw new InvalidOperationException("Steam didn't start a ticket request");
        long end = Environment.TickCount64 + (long)timeout.TotalMilliseconds;
        while (Environment.TickCount64 < end)
        {
            if (Pump(handle, out string? ticket))
                return ticket!;
            Thread.Sleep(10);
        }
        throw new InvalidOperationException("Steam didn't answer in time");
    }

    /// Keeps Steam's callback queue short; call now and then.
    public void Idle() => Pump(0, out _);

    private bool Pump(uint handle, out string? ticket)
    {
        ticket = null;
        int failure = 0;
        SteamAPI_ManualDispatch_RunFrame(_pipe);
        while (SteamAPI_ManualDispatch_GetNextCallback(_pipe, out CallbackMsg msg))
        {
            // { uint32 handle; EResult result; int size; uint8 ticket[2560]; }
            if (handle != 0 && msg.Callback == TicketCallback && msg.ParamSize >= 12 && *(uint*)msg.Param == handle)
            {
                int result = *(int*)(msg.Param + 4), size = *(int*)(msg.Param + 8);
                if (result == ResultOk && size > 0 && size <= msg.ParamSize - 12)
                    ticket = Convert.ToHexString(new ReadOnlySpan<byte>(msg.Param + 12, size));
                else
                    failure = result == ResultOk ? -1 : result;
            }
            SteamAPI_ManualDispatch_FreeLastCallback(_pipe);
        }
        if (failure != 0)
            throw new InvalidOperationException($"Steam refused the ticket (EResult {failure})");
        return ticket != null;
    }

    public void Dispose() => SteamAPI_Shutdown();

    /// The game's folder from Steam's library list, or null.
    public static string? FindGame()
    {
        if (Registry.GetValue(@"HKEY_CURRENT_USER\Software\Valve\Steam", "SteamPath", null) is not string steam)
            return null;
        string list = Path.Combine(steam, "steamapps", "libraryfolders.vdf");
        var libraries = new List<string> { steam };
        if (File.Exists(list))
            foreach (string line in File.ReadLines(list))
            {
                string[] parts = line.Split('"');
                if (parts.Length >= 5 && parts[1] == "path")
                    libraries.Add(parts[3].Replace(@"\\", @"\"));
            }
        return libraries.Select(l => Path.Combine(l, "steamapps", "common", "Beat Saber")).FirstOrDefault(Directory.Exists);
    }
}
