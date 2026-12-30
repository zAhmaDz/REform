// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Net;
using System.Net.NetworkInformation;
using System.Net.Sockets;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;
using System.Web.Script.Serialization;

class Friend {
    public string Name;
    /// Where the lobby of this friend is, or null if there is none.
    public IPEndPoint Home, Internet;
    public bool Hosting { get { return Home != null || Internet != null; } }
    /// Uses the same internet connection, but can't be reached from here.
    public bool BehindRouter;
    /// Home was found around the router of this home, where broadcasts don't get.
    public bool Outer;
    /// As the game expects it: address/address in the same home.
    public string Address { get { return Home == null ? Internet.ToString() : (Internet ?? Home) + "/" + Home.Address; } }
}

/// Finds the lobbies of friends without a server: by calling out in the home network, and with the
/// address book of BitTorrent for friends elsewhere. Only the name is needed, like Blobby#1234, so the
/// address of a host can be found by everybody who knows the name. Nothing is left there while not hosting.
class Online : IDisposable {
    public const int GamePort = 47017, CallPort = 47019;
    const int PeriodSeconds = 120;

    public string Tag;
    public bool Enabled;
    public readonly List<Friend> Friends = new List<Friend>();
    /// Text for the player about the search and the lobby.
    public string Problem;
    public int Guests;
    public bool Hosting { get { return hosting != null; } }
    public bool Announced;
    public event Action Changed = () => { };

    readonly string file, guestFile;
    readonly Func<string> player;
    readonly string[] entrances;
    readonly int gamePort;
    Dht dht;
    CancellationTokenSource hosting, searching, joining;

    public Online(string folder, Func<string> player) {
        this.player = player;
        file = Path.Combine(folder, "friends.json"); guestFile = Path.Combine(folder, "guests.txt");
        // For tests with a private address book on this computer.
        string test = Environment.GetEnvironmentVariable("DEFORMERS_ADDRESS_BOOK");
        if (!string.IsNullOrEmpty(test)) entrances = test.Split(',');
        string port = Environment.GetEnvironmentVariable("DEFORMERS_TEST_PORT");
        gamePort = string.IsNullOrEmpty(port) ? GamePort : int.Parse(port);
        Load();
    }

    public void Dispose() { StopHosting(); StopSearch(); StopJoining(); if (dht != null) dht.Dispose(); }

    public string Me { get { return player() + "#" + Tag; } }

    void Load() {
        try {
            var data = new JavaScriptSerializer().DeserializeObject(File.ReadAllText(file)) as Dictionary<string, object>;
            object v;
            if (data != null && data.TryGetValue("tag", out v) && Regex.IsMatch(Convert.ToString(v), "^[0-9]{4}$")) Tag = Convert.ToString(v);
            if (data != null && data.TryGetValue("online", out v) && v is bool) Enabled = (bool)v;
            if (data != null && data.TryGetValue("friends", out v) && v is object[])
                foreach (var name in ((object[])v).OfType<string>().Where(IsName)) Friends.Add(new Friend { Name = name });
        } catch (IOException) { } catch (ArgumentException) { } catch (InvalidOperationException) { }
        if (Tag != null) return;
        var random = new byte[4]; using (var r = System.Security.Cryptography.RandomNumberGenerator.Create()) r.GetBytes(random);
        Tag = (BitConverter.ToUInt32(random, 0) % 10000).ToString("0000");
    }

    public void Save() {
        Directory.CreateDirectory(Path.GetDirectoryName(file));
        File.WriteAllText(file, new JavaScriptSerializer().Serialize(new Dictionary<string, object> { { "tag", Tag }, { "online", Enabled }, { "friends", Friends.Select(f => f.Name).ToArray() } }));
    }

    public static bool IsName(string text) { return text != null && Regex.IsMatch(text, "^[A-Za-z0-9_-]{1,16}#[0-9]{4}$"); }

    /// Returns what is wrong with the name, or null.
    public string Add(string name) {
        name = name.Trim();
        if (!IsName(name)) return "Names look like Blobby#1234. Your friend sees theirs on this page.";
        if (Same(name, Me)) return "That's you!";
        if (Friends.Any(f => Same(f.Name, name))) return name + " is already on your list.";
        Friends.Add(new Friend { Name = name }); Save(); Changed();
        if (searching != null) { StopSearch(); StartSearch(); }
        return null;
    }

    public void Remove(Friend friend) { Friends.Remove(friend); Save(); Changed(); }

    static bool Same(string a, string b) { return string.Equals(a, b, StringComparison.OrdinalIgnoreCase); }

    // ---- Address book ----

    /// The keys change every few minutes, because the address book keeps old addresses for a while.
    static byte[] Key(string what, string name, int period) {
        long now = (long)(DateTime.UtcNow - new DateTime(1970, 1, 1)).TotalSeconds / PeriodSeconds + period;
        return Dht.Key("deformers-port/1/" + what + "/" + name.ToLowerInvariant() + "/" + now);
    }

    Dht Book() { if (dht == null) dht = new Dht(entrances); return dht; }

    /// Strangers leave all kinds of addresses under every key. Those of the game have its port.
    async Task<List<IPEndPoint>> Look(string what, string name) {
        var book = Book();
        var found = await Task.WhenAll(new[] { 0, -1 }.Select(p => Task.Run(() => book.Find(Key(what, name, p)))));
        if (found.All(f => f.Answers == 0)) throw new IOException();
        return found.SelectMany(f => f.Peers).Where(p => entrances != null || p.Port == gamePort).Distinct().Take(16).ToList();
    }

    // ---- Hosting ----

    public void StartHosting() {
        StopHosting(); hosting = new CancellationTokenSource(); Guests = 0; Announced = false; Problem = null;
        try { File.Delete(guestFile); } catch (IOException) { }
        new Thread(AnswerCalls) { IsBackground = true, Name = "Calls" }.Start(hosting.Token);
        Announce(hosting.Token); FindGuests(hosting.Token); Changed();
    }

    public void StopHosting() {
        if (hosting == null) return;
        hosting.Cancel(); hosting = null; Announced = false; Problem = null;
        try { File.Delete(guestFile); } catch (IOException) { }
        Changed();
    }

    async void Announce(CancellationToken stop) {
        var book = Book();
        while (!stop.IsCancellationRequested) {
            int kept = await Task.Run(() => book.Announce(Key("host", Me, 0), gamePort));
            if (stop.IsCancellationRequested) return;
            Announced = kept > 0; Problem = kept > 0 ? null : "Friends on the internet can't find you: the address book doesn't answer.";
            Changed();
            await Task.Delay(kept > 0 ? 40000 : 10000);
        }
    }

    /// The game greets everybody on this list, so that the router lets their answers in.
    async void FindGuests(CancellationToken stop) {
        while (!stop.IsCancellationRequested) {
            try {
                var guests = await Look("join", Me);
                if (stop.IsCancellationRequested) return;
                Directory.CreateDirectory(Path.GetDirectoryName(guestFile));
                File.WriteAllLines(guestFile, guests.Select(g => g.ToString()));
                if (guests.Count != Guests) { Guests = guests.Count; Changed(); }
            } catch (IOException) { }
            await Task.Delay(5000);
        }
    }

    void AnswerCalls(object token) {
        var stop = (CancellationToken)token; string me = Me;
        using (var socket = new Socket(AddressFamily.InterNetwork, SocketType.Dgram, ProtocolType.Udp)) {
            try {
                socket.SetSocketOption(SocketOptionLevel.Socket, SocketOptionName.ReuseAddress, true);
                socket.IOControl(-1744830452, new byte[4], null); socket.ReceiveTimeout = 500;
                socket.Bind(new IPEndPoint(IPAddress.Any, CallPort));
            } catch (SocketException) { return; }
            var buffer = new byte[256]; var answer = Encoding.ASCII.GetBytes("deformers here " + me + " " + gamePort);
            while (!stop.IsCancellationRequested) {
                EndPoint from = new IPEndPoint(IPAddress.Any, 0);
                try {
                    int size = socket.ReceiveFrom(buffer, ref from);
                    if (Same(Encoding.ASCII.GetString(buffer, 0, size), "deformers where " + me)) socket.SendTo(answer, from);
                } catch (SocketException) { }
            }
        }
    }

    // ---- Friends ----

    public void StartSearch() {
        if (searching != null || !Enabled) return;
        searching = new CancellationTokenSource(); Search(searching.Token);
    }

    public void StopSearch() { if (searching != null) { searching.Cancel(); searching = null; } }

    async void Search(CancellationToken stop) {
        while (!stop.IsCancellationRequested) {
            var friends = Friends.ToArray();
            if (friends.Length > 0) {
                var home = await Task.Run(() => CallHome(friends.Select(f => f.Name).ToArray()));
                if (stop.IsCancellationRequested) return;
                foreach (var f in friends) { IPEndPoint at; if (home.TryGetValue(f.Name.ToLowerInvariant(), out at)) { f.Home = at; f.Outer = false; } else if (!f.Outer) f.Home = null; }
                Changed();
                bool works = false;
                await Task.WhenAll(friends.Select(async f => {
                    try { var found = await Look("host", f.Name); f.Internet = found.FirstOrDefault(); works = true; } catch (IOException) { f.Internet = null; }
                }));
                if (stop.IsCancellationRequested) return;
                // Few routers let a call to their own address back in, so these have to be found at home.
                var near = friends.Where(f => (f.Home == null || f.Outer) && f.Internet != null && f.Internet.Address.Equals(Book().PublicAddress)).ToArray();
                foreach (var f in friends.Where(f => f.Outer && !near.Contains(f))) { f.Outer = false; f.Home = null; }
                if (near.Length > 0) {
                    home = await Task.Run(() => CallHome(near.Select(f => f.Name).ToArray(), OuterNetworks()));
                    if (stop.IsCancellationRequested) return;
                    foreach (var f in near) { IPEndPoint at; f.Home = home.TryGetValue(f.Name.ToLowerInvariant(), out at) ? at : null; f.Outer = f.Home != null; }
                }
                foreach (var f in friends) f.BehindRouter = near.Contains(f) && f.Home == null;
                if (!Hosting) Problem = works ? null : "Can't look for friends on the internet right now. Friends in your home still show up.";
                Changed();
            }
            await Task.Delay(friends.Any(f => f.Hosting) ? 20000 : 12000);
        }
    }

    static IEnumerable<IPAddress> Neighbours() {
        yield return IPAddress.Broadcast; yield return IPAddress.Loopback;
        foreach (var card in NetworkInterface.GetAllNetworkInterfaces().Where(c => c.OperationalStatus == OperationalStatus.Up))
            foreach (var a in card.GetIPProperties().UnicastAddresses.Where(a => a.Address.AddressFamily == AddressFamily.InterNetwork && !IPAddress.IsLoopback(a.Address))) {
                var ip = a.Address.GetAddressBytes(); var mask = a.IPv4Mask.GetAddressBytes();
                yield return new IPAddress(ip.Select((b, i) => (byte)(b | ~mask[i])).ToArray());
            }
    }

    /// A second router at home hides the network around it from broadcasts, so everybody there is called
    /// one by one. Only for home networks: the ones further out belong to the internet provider.
    static IPAddress[] OuterNetworks() {
        var own = Neighbours().Select(a => a.ToString()).ToArray(); var result = new List<IPAddress>();
        using (var ping = new Ping())
            for (int hop = 1; hop <= 3; hop++) {
                byte[] at;
                try { var reply = ping.Send("1.1.1.1", 700, new byte[8], new PingOptions(hop, true)); if (reply.Status != IPStatus.TtlExpired || reply.Address == null) break; at = reply.Address.GetAddressBytes(); }
                catch (PingException) { break; }
                if (at[0] != 192 || at[1] != 168) break;
                if (own.Contains("192.168." + at[2] + ".255")) continue;
                for (int i = 1; i < 255; i++) result.Add(new IPAddress(new byte[] { 192, 168, at[2], (byte)i }));
            }
        return result.ToArray();
    }

    static Dictionary<string, IPEndPoint> CallHome(string[] names, IPAddress[] others = null) {
        var found = new Dictionary<string, IPEndPoint>();
        using (var socket = new Socket(AddressFamily.InterNetwork, SocketType.Dgram, ProtocolType.Udp)) {
            socket.EnableBroadcast = true; socket.ReceiveTimeout = 200;
            socket.IOControl(-1744830452, new byte[4], null);
            socket.Bind(new IPEndPoint(IPAddress.Any, 0));
            var to = others ?? Neighbours().Distinct().ToArray(); int calls = 0;
            // Twice, as the first call to a computer can get lost while the router looks for it.
            for (int round = 0; round < (others == null ? 1 : 2); round++) foreach (var name in names) foreach (var address in to)
                try { if (++calls % 32 == 0) Thread.Sleep(10); socket.SendTo(Encoding.ASCII.GetBytes("deformers where " + name), new IPEndPoint(address, CallPort)); } catch (SocketException) { }
            var buffer = new byte[256]; var end = DateTime.UtcNow.AddSeconds(1);
            while (DateTime.UtcNow < end) {
                EndPoint from = new IPEndPoint(IPAddress.Any, 0);
                try {
                    int size = socket.ReceiveFrom(buffer, ref from);
                    var m = Regex.Match(Encoding.ASCII.GetString(buffer, 0, size), "^deformers here ([A-Za-z0-9_-]{1,16}#[0-9]{4}) ([0-9]{1,5})$");
                    int port; string name = m.Groups[1].Value.ToLowerInvariant();
                    if (!m.Success || !int.TryParse(m.Groups[2].Value, out port) || port < 1 || port > 65535 || !names.Any(n => Same(n, name))) continue;
                    var at = new IPEndPoint(((IPEndPoint)from).Address, port); IPEndPoint old;
                    if (!found.TryGetValue(name, out old) || IPAddress.IsLoopback(old.Address)) found[name] = at;
                } catch (SocketException) { }
            }
        }
        return found;
    }

    /// Tells the host where this computer is, until the game has had enough time to get in.
    public async void Knock(Friend friend) {
        StopJoining(); var stop = (joining = new CancellationTokenSource()).Token;
        if (friend.Internet == null) return;
        var book = Book();
        for (int i = 0; i < 8 && !stop.IsCancellationRequested; i++) {
            await Task.Run(() => book.Announce(Key("join", friend.Name, 0), gamePort));
            await Task.Delay(20000);
        }
    }

    public void StopJoining() { if (joining != null) { joining.Cancel(); joining = null; } }

    /// Reads an address typed by hand, with or without port. Returns null if it isn't one.
    public static string Address(string text) {
        var m = Regex.Match(text.Trim(), "^([0-9]{1,3}(?:\\.[0-9]{1,3}){3})(?::([0-9]{1,5}))?$"); IPAddress ip; int port = GamePort;
        if (!m.Success || !IPAddress.TryParse(m.Groups[1].Value, out ip) || (m.Groups[2].Success && (!int.TryParse(m.Groups[2].Value, out port) || port < 1 || port > 65535))) return null;
        return ip + ":" + port;
    }

    /// Addresses of this computer that a friend can type in: home networks and services like Tailscale.
    public static string[] HomeAddresses() {
        return NetworkInterface.GetAllNetworkInterfaces().Where(c => c.OperationalStatus == OperationalStatus.Up && c.NetworkInterfaceType != NetworkInterfaceType.Loopback)
            .OrderByDescending(c => c.GetIPProperties().GatewayAddresses.Count).SelectMany(c => c.GetIPProperties().UnicastAddresses)
            .Where(a => a.Address.AddressFamily == AddressFamily.InterNetwork && !a.Address.ToString().StartsWith("169.254.")).Select(a => a.Address.ToString()).Distinct().ToArray();
    }
}
