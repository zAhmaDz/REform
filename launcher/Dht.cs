// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later
using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Net;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Text;
using System.Threading;
using System.Threading.Tasks;

/// The text format of BitTorrent. Strings are byte arrays, names in dictionaries are Latin-1 text.
static class Bencode {
    static readonly Encoding Latin = Encoding.GetEncoding(28591);

    public static byte[] Write(object value) {
        using (var stream = new MemoryStream()) { Write(stream, value); return stream.ToArray(); }
    }

    static void Write(Stream to, object value) {
        var bytes = value as byte[] ?? (value is string ? Latin.GetBytes((string)value) : null);
        if (bytes != null) { Text(to, bytes.Length + ":"); to.Write(bytes, 0, bytes.Length); return; }
        var map = value as Dictionary<string, object>;
        if (map != null) {
            Text(to, "d");
            foreach (var p in map.OrderBy(p => p.Key, StringComparer.Ordinal)) { Write(to, p.Key); Write(to, p.Value); }
            Text(to, "e"); return;
        }
        Text(to, "i" + Convert.ToInt64(value) + "e");
    }

    static void Text(Stream to, string text) { var b = Latin.GetBytes(text); to.Write(b, 0, b.Length); }

    /// Returns null for anything that isn't a valid dictionary: this comes from strangers.
    public static Dictionary<string, object> Read(byte[] data) {
        int at = 0;
        try { return Read(data, ref at, 0) as Dictionary<string, object>; } catch (InvalidDataException) { return null; }
    }

    static object Read(byte[] d, ref int at, int depth) {
        if (at >= d.Length || depth > 16) throw new InvalidDataException();
        if (d[at] == 'i') { at++; return Number(d, ref at, 'e'); }
        if (d[at] == 'l') {
            var list = new List<object>(); at++;
            while (at < d.Length && d[at] != 'e') list.Add(Read(d, ref at, depth + 1));
            at++; return list;
        }
        if (d[at] == 'd') {
            var map = new Dictionary<string, object>(); at++;
            while (at < d.Length && d[at] != 'e') {
                var key = Read(d, ref at, depth + 1) as byte[];
                if (key == null) throw new InvalidDataException();
                map[Latin.GetString(key)] = Read(d, ref at, depth + 1);
            }
            at++; return map;
        }
        long length = Number(d, ref at, ':');
        if (length < 0 || length > d.Length - at) throw new InvalidDataException();
        var bytes = new byte[length]; Array.Copy(d, at, bytes, 0, (int)length); at += (int)length;
        return bytes;
    }

    static long Number(byte[] d, ref int at, char end) {
        int stop = Array.IndexOf(d, (byte)end, at); long value;
        if (stop < 0 || stop - at > 19 || !long.TryParse(Latin.GetString(d, at, stop - at), out value)) throw new InvalidDataException();
        at = stop + 1; return value;
    }
}

/// A small client for the public address book of BitTorrent (BEP 5). It needs no server of our own:
/// whoever hosts leaves an address under a key, and whoever knows the key can look it up.
class Dht : IDisposable {
    const int Closest = 8, Parallel = 12, MostQueries = 160;

    class Node { public byte[] Id; public IPEndPoint Address; public byte[] Token; public bool Asked, Answered; }

    public class Result { public List<IPEndPoint> Peers = new List<IPEndPoint>(); public int Answers; internal List<object> Tokens = new List<object>(); }

    readonly Socket socket = new Socket(AddressFamily.InterNetwork, SocketType.Dgram, ProtocolType.Udp);
    readonly byte[] id = Random(20);
    readonly ConcurrentDictionary<uint, TaskCompletionSource<Dictionary<string, object>>> waiting = new ConcurrentDictionary<uint, TaskCompletionSource<Dictionary<string, object>>>();
    readonly ConcurrentDictionary<uint, IPEndPoint> asked = new ConcurrentDictionary<uint, IPEndPoint>();
    readonly ConcurrentDictionary<string, Node> known = new ConcurrentDictionary<string, Node>();
    readonly ConcurrentDictionary<string, int> own = new ConcurrentDictionary<string, int>();
    readonly string[] entrances;
    readonly bool local;
    int counter = new System.Random().Next();
    volatile bool closed;

    public Dht(string[] entrances = null) {
        this.entrances = entrances ?? new[] { "router.bittorrent.com:6881", "dht.transmissionbt.com:6881", "router.utorrent.com:6881", "dht.libtorrent.org:25401" };
        local = this.entrances.All(e => e.StartsWith("127."));
        socket.IOControl(-1744830452, new byte[4], null); // an unreachable node must not end the receiving
        socket.Bind(new IPEndPoint(local ? IPAddress.Loopback : IPAddress.Any, 0));
        new Thread(Receive) { IsBackground = true, Name = "DHT" }.Start();
    }

    public void Dispose() { closed = true; socket.Close(); }

    /// The address that others see this computer at, or null.
    public IPAddress PublicAddress {
        get { var best = own.ToArray().OrderByDescending(p => p.Value).FirstOrDefault(); return best.Value >= 3 ? IPAddress.Parse(best.Key) : null; }
    }

    static byte[] Random(int size) { var b = new byte[size]; using (var r = RandomNumberGenerator.Create()) r.GetBytes(b); return b; }

    public static byte[] Key(string text) { using (var sha = SHA1.Create()) return sha.ComputeHash(Encoding.UTF8.GetBytes(text)); }

    void Receive() {
        var buffer = new byte[4096];
        while (!closed) {
            EndPoint from = new IPEndPoint(IPAddress.Any, 0); int size;
            try { size = socket.ReceiveFrom(buffer, ref from); } catch (SocketException) { continue; } catch (ObjectDisposedException) { return; }
            var data = new byte[size]; Array.Copy(buffer, data, size);
            var message = Bencode.Read(data);
            if (message == null) continue;
            var number = Get<byte[]>(message, "t");
            if (number == null || number.Length != 4) continue;
            uint t = BitConverter.ToUInt32(number, 0);
            IPEndPoint to; TaskCompletionSource<Dictionary<string, object>> answer;
            if (!asked.TryGetValue(t, out to) || !to.Equals(from) || !waiting.TryRemove(t, out answer)) continue;
            var ip = Get<byte[]>(message, "ip");
            if (ip != null && ip.Length == 6) own.AddOrUpdate(new IPAddress(ip.Take(4).ToArray()).ToString(), 1, (k, n) => n + 1);
            answer.TrySetResult(Get<Dictionary<string, object>>(message, "r"));
        }
    }

    static T Get<T>(Dictionary<string, object> map, string name) where T : class { object v; return map != null && map.TryGetValue(name, out v) ? v as T : null; }

    async Task<Dictionary<string, object>> Ask(IPEndPoint to, string what, Dictionary<string, object> arguments) {
        uint t = (uint)Interlocked.Increment(ref counter);
        arguments["id"] = id;
        var data = Bencode.Write(new Dictionary<string, object> { { "t", BitConverter.GetBytes(t) }, { "y", "q" }, { "q", what }, { "a", arguments }, { "ro", 1 } });
        var answer = new TaskCompletionSource<Dictionary<string, object>>();
        asked[t] = to; waiting[t] = answer;
        try {
            socket.SendTo(data, to);
            return await Task.WhenAny(answer.Task, Task.Delay(1500)) == answer.Task ? answer.Task.Result : null;
        } catch (SocketException) { return null; } catch (ObjectDisposedException) { return null; }
        finally { TaskCompletionSource<Dictionary<string, object>> gone; IPEndPoint none; waiting.TryRemove(t, out gone); asked.TryRemove(t, out none); }
    }

    static IPEndPoint Address(byte[] data, int at) {
        return new IPEndPoint(new IPAddress(data.Skip(at).Take(4).ToArray()), data[at + 4] << 8 | data[at + 5]);
    }

    /// Whether something can be sent to an address from the internet.
    bool Usable(IPEndPoint a) {
        if (a.Port == 0) return false;
        var b = a.Address.GetAddressBytes();
        if (local) return b[0] == 127;
        return b[0] != 0 && b[0] != 10 && b[0] != 127 && b[0] < 224 && !(b[0] == 172 && b[1] >= 16 && b[1] < 32) && !(b[0] == 192 && b[1] == 168) && !(b[0] == 169 && b[1] == 254) && !(b[0] == 100 && b[1] >= 64 && b[1] < 128);
    }

    static int Compare(byte[] key, byte[] a, byte[] b) {
        for (int i = 0; i < 20; i++) { int d = (a[i] ^ key[i]) - (b[i] ^ key[i]); if (d != 0) return d; }
        return 0;
    }

    async Task<List<IPEndPoint>> Entrances() {
        var result = new List<IPEndPoint>();
        foreach (var entrance in entrances) {
            var parts = entrance.Split(':');
            try { foreach (var a in await Dns.GetHostAddressesAsync(parts[0])) if (a.AddressFamily == AddressFamily.InterNetwork) result.Add(new IPEndPoint(a, int.Parse(parts[1]))); }
            catch (SocketException) { }
        }
        return result;
    }

    /// Finds the addresses that were left under a key.
    public async Task<Result> Find(byte[] key) {
        var result = new Result(); var nodes = new Dictionary<string, Node>(); int queries = 0;
        foreach (var n in known.Values.OrderBy(n => n.Id, Comparer<byte[]>.Create((a, b) => Compare(key, a, b))).Take(24)) nodes[n.Address.ToString()] = new Node { Id = n.Id, Address = n.Address };
        if (nodes.Count < 16) foreach (var a in await Entrances()) nodes[a.ToString()] = new Node { Id = key.Select(b => (byte)~b).ToArray(), Address = a };

        var votes = new Dictionary<IPEndPoint, int>(); var running = new List<Task>(); var sync = new object();
        while (true) {
            Node[] next;
            lock (sync) {
                var sorted = nodes.Values.OrderBy(n => n.Id, Comparer<byte[]>.Create((a, b) => Compare(key, a, b))).Where(n => !n.Asked || n.Answered).ToList();
                // Done once the closest nodes have all been asked.
                next = sorted.Take(Closest).Where(n => !n.Asked).Concat(sorted.Skip(Closest).Where(n => !n.Asked).Take(running.Count == 0 && sorted.Count(n => n.Answered) < Closest ? Parallel : 0)).Take(Math.Max(0, Parallel - running.Count)).ToArray();
                if (queries + next.Length > MostQueries) next = new Node[0];
                foreach (var n in next) n.Asked = true;
            }
            queries += next.Length;
            foreach (var n in next) running.Add(AskNode(n, key, nodes, votes, sync));
            if (running.Count == 0) break;
            running.Remove(await Task.WhenAny(running));
        }
        var closest = nodes.Values.Where(n => n.Answered && n.Token != null).OrderBy(n => n.Id, Comparer<byte[]>.Create((a, b) => Compare(key, a, b))).Take(Closest);
        result.Tokens.AddRange(closest); result.Answers = nodes.Values.Count(n => n.Answered);
        result.Peers = votes.OrderByDescending(v => v.Value).Select(v => v.Key).ToList();
        return result;
    }

    async Task AskNode(Node node, byte[] key, Dictionary<string, Node> nodes, Dictionary<IPEndPoint, int> votes, object sync) {
        var answer = await Ask(node.Address, "get_peers", new Dictionary<string, object> { { "info_hash", key } }).ConfigureAwait(false);
        Node gone;
        if (answer == null) { known.TryRemove(node.Address.ToString(), out gone); return; }
        lock (sync) {
            var nodeId = Get<byte[]>(answer, "id");
            node.Answered = true; node.Token = Get<byte[]>(answer, "token");
            if (nodeId != null && nodeId.Length == 20) { node.Id = nodeId; if (known.Count < 400) known[node.Address.ToString()] = node; }
            foreach (var peer in (Get<List<object>>(answer, "values") ?? new List<object>()).OfType<byte[]>().Where(p => p.Length == 6).Take(50)) {
                var address = Address(peer, 0);
                if (Usable(address)) { int n; votes.TryGetValue(address, out n); votes[address] = n + 1; }
            }
            var more = Get<byte[]>(answer, "nodes") ?? new byte[0];
            for (int i = 0; i + 26 <= Math.Min(more.Length, 26 * 16); i += 26) {
                var address = Address(more, i + 20);
                if (Usable(address) && !nodes.ContainsKey(address.ToString())) nodes[address.ToString()] = new Node { Id = more.Skip(i).Take(20).ToArray(), Address = address };
            }
        }
    }

    /// Leaves the address of this computer with a port under a key. Returns how many nodes keep it.
    public async Task<int> Announce(byte[] key, int port) {
        var found = await Find(key).ConfigureAwait(false);
        var answers = await Task.WhenAll(found.Tokens.Cast<Node>().Select(n => Ask(n.Address, "announce_peer", new Dictionary<string, object> { { "info_hash", key }, { "port", port }, { "token", n.Token } }))).ConfigureAwait(false);
        return answers.Count(a => a != null);
    }
}
