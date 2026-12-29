// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later
using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Security.Cryptography;
using System.Text;
using System.Threading;
using System.Threading.Tasks;

/// The package can't be used. The message is for the player.
class SetupException : Exception { public SetupException(string message) : base(message) { } }

/// One of the player's own game packages. Never written to. Each thread needs its own.
class Package : IDisposable {
    const int Sector = 0x1000;
    public class Entry { public string Path; public long Size, Start; }

    readonly FileStream file;
    readonly long offset;
    readonly int headerSectors;
    readonly ICryptoTransform dataKey, tweakKey;
    long imageStart, tableBlock = -1;
    int blockSize;
    long[] map;
    byte[] block;
    public readonly string ContentId;
    public List<Entry> Files;

    public Package(string path, List<Entry> known = null) {
        file = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read, 1 << 16);
        byte[] head = Raw(0, 0x1000);
        if (Big32(head, 0) != 0x7f434e54) throw new SetupException("This is not a PS4 package: " + Path.GetFileName(path));
        ContentId = Encoding.ASCII.GetString(head, 0x40, 36);
        offset = (long)Big64(head, 0x410);

        // Packages made from an own disc or console use a blank passcode.
        byte[] id = new byte[48]; Array.Copy(head, 0x40, id, 0, 36);
        byte[] key;
        using (var sha = SHA256.Create())
            key = sha.ComputeHash(sha.ComputeHash(new byte[] { 0, 0, 0, 1 }).Concat(sha.ComputeHash(id)).Concat(Enumerable.Repeat((byte)'0', 32)).ToArray());
        byte[] super = Raw(offset, 0x5a0), signed = (byte[])super.Clone();
        Array.Clear(signed, 0x380, 32);
        byte[] seed = super.Skip(0x370).Take(16).ToArray();
        if (!new[] { false, true }.Any(newer => {
            byte[] k = newer ? Hmac(key, seed) : key;
            if (!Hmac(Hmac(k, new byte[] { 2, 0, 0, 0 }.Concat(seed).ToArray()), signed).SequenceEqual(super.Skip(0x380).Take(32))) return false;
            key = Hmac(k, new byte[] { 1, 0, 0, 0 }.Concat(seed).ToArray()); return true;
        })) throw new SetupException("This package is encrypted for a console and can't be opened: " + Path.GetFileName(path));
        tweakKey = Aes(key, 0, true); dataKey = Aes(key, 16, false);
        int outerBlock = BitConverter.ToInt32(super, 0x20);
        headerSectors = outerBlock / Sector;

        var image = List(Outer).FirstOrDefault(f => f.Path == "pfs_image.dat");
        if (image == null) throw new SetupException("This package has no game files: " + Path.GetFileName(path));
        imageStart = image.Start;
        byte[] h = Outer(imageStart, 0x30);
        if (Encoding.ASCII.GetString(h, 0, 4) != "PFSC") throw new SetupException("This kind of package isn't supported: " + Path.GetFileName(path));
        blockSize = (int)BitConverter.ToInt64(h, 0x10);
        long table = BitConverter.ToInt64(h, 0x18), size = BitConverter.ToInt64(h, 0x28);
        byte[] raw = Outer(imageStart + table, (int)((size + blockSize - 1) / blockSize + 1) * 8);
        map = new long[raw.Length / 8]; Buffer.BlockCopy(raw, 0, map, 0, raw.Length);
        Files = known ?? List(Read);
    }

    public void Dispose() { file.Dispose(); dataKey.Dispose(); tweakKey.Dispose(); }

    static uint Big32(byte[] b, int o) { return (uint)(b[o] << 24 | b[o + 1] << 16 | b[o + 2] << 8 | b[o + 3]); }
    static ulong Big64(byte[] b, int o) { return (ulong)Big32(b, o) << 32 | Big32(b, o + 4); }
    static byte[] Hmac(byte[] key, byte[] data) { using (var h = new HMACSHA256(key)) return h.ComputeHash(data); }

    static ICryptoTransform Aes(byte[] keys, int at, bool encrypt) {
        using (var aes = new AesCryptoServiceProvider { Mode = CipherMode.ECB, Padding = PaddingMode.None, KeySize = 128, Key = keys.Skip(at).Take(16).ToArray() })
            return encrypt ? aes.CreateEncryptor() : aes.CreateDecryptor();
    }

    byte[] Raw(long position, int length) {
        byte[] data = new byte[length]; file.Position = position;
        for (int n = 0, got; n < length; n += got) if ((got = file.Read(data, n, length - n)) == 0) break;
        return data;
    }

    /// Reads from the encrypted container (AES-128-XTS).
    byte[] Outer(long position, int length) {
        long first = position / Sector, end = (position + length + Sector - 1) / Sector;
        byte[] data = Raw(offset + first * Sector, (int)(end - first) * Sector);
        ulong[] tweaks = new ulong[data.Length / 8];
        byte[] iv = new byte[(int)(end - first) * 16];
        for (long s = first; s < end; s++) BitConverter.GetBytes((ulong)s).CopyTo(iv, (int)(s - first) * 16);
        tweakKey.TransformBlock(iv, 0, iv.Length, iv, 0);
        ulong[] words = new ulong[data.Length / 8]; Buffer.BlockCopy(data, 0, words, 0, data.Length);
        for (long s = first; s < end; s++) {
            int n = (int)(s - first);
            ulong lo = BitConverter.ToUInt64(iv, n * 16), hi = BitConverter.ToUInt64(iv, n * 16 + 8);
            for (int i = n * Sector / 8, last = i + Sector / 8; i < last; i += 2) {
                tweaks[i] = lo; tweaks[i + 1] = hi; words[i] ^= lo; words[i + 1] ^= hi;
                ulong carry = hi >> 63; hi = hi << 1 | lo >> 63; lo = lo << 1 ^ carry * 0x87;
            }
        }
        byte[] plain = new byte[data.Length]; Buffer.BlockCopy(words, 0, plain, 0, plain.Length);
        dataKey.TransformBlock(plain, 0, plain.Length, plain, 0);
        Buffer.BlockCopy(plain, 0, words, 0, plain.Length);
        for (int i = 0; i < words.Length; i++) words[i] ^= tweaks[i];
        Buffer.BlockCopy(words, 0, plain, 0, plain.Length);
        // The header isn't encrypted.
        if (first < headerSectors) Array.Copy(data, plain, (int)Math.Min(headerSectors - first, end - first) * Sector);
        byte[] result = new byte[length]; Array.Copy(plain, (int)(position - first * Sector), result, 0, length); return result;
    }

    byte[] Block(long index) {
        if (index == tableBlock) return block;
        int stored = (int)(map[index + 1] - map[index]);
        byte[] result = new byte[blockSize];
        if (stored == blockSize) result = Outer(imageStart + map[index], stored);
        else if (stored < blockSize) {
            byte[] packed = Outer(imageStart + map[index], stored);
            using (var inflate = new DeflateStream(new MemoryStream(packed, 2, stored - 2), CompressionMode.Decompress))
                for (int n = 0, got; n < blockSize; n += got) if ((got = inflate.Read(result, n, blockSize - n)) == 0) break;
        }
        tableBlock = index; return block = result;
    }

    /// Reads from the image with the game's files.
    public byte[] Read(long position, int length) {
        byte[] result = new byte[length];
        for (int n = 0; n < length;) {
            int at = (int)((position + n) % blockSize), count = Math.Min(length - n, blockSize - at);
            Array.Copy(Block((position + n) / blockSize), at, result, n, count); n += count;
        }
        return result;
    }

    static List<Entry> List(Func<long, int, byte[]> read) {
        byte[] h = read(0, 0x60);
        int mode = BitConverter.ToInt16(h, 0x1c), size = BitConverter.ToInt32(h, 0x20);
        if (BitConverter.ToInt32(h, 8) != 20130315 || (mode & 2) != 0) throw new SetupException("The file table of the package can't be read.");
        bool isSigned = (mode & 1) != 0; int nodeSize = isSigned ? 0x2c8 : 0xa8, perBlock = size / nodeSize;
        Func<int, byte[]> node = n => read((1L + n / perBlock) * size + n % perBlock * nodeSize, nodeSize);
        Func<byte[], long> start = b => (long)BitConverter.ToInt32(b, 0x64 + (isSigned ? 32 : 0)) * size;
        var result = new List<Entry>();
        Action<int, string, bool> walk = null;
        walk = (n, prefix, top) => {
            byte[] dir = node(n);
            for (int k = 0; k < BitConverter.ToInt32(dir, 0x60); k++) {
                byte[] b = read(start(dir) + (long)k * size, size);
                for (int p = 0, step; p + 16 <= b.Length && (step = BitConverter.ToInt32(b, p + 12)) > 0; p += step) {
                    int type = BitConverter.ToInt32(b, p + 4), child = BitConverter.ToInt32(b, p);
                    if (type != 2 && type != 3) continue;
                    string name = Encoding.UTF8.GetString(b, p + 16, BitConverter.ToInt32(b, p + 8));
                    if (top) { if (name == "uroot") walk(child, "", false); }
                    else if (type == 3) walk(child, prefix + name + "/", false);
                    else { byte[] f = node(child); result.Add(new Entry { Path = prefix + name, Size = BitConverter.ToInt64(f, 8), Start = start(f) }); }
                }
            }
        };
        walk((int)BitConverter.ToInt64(h, 0x48), "", true);
        return result;
    }

    /// The pictures and descriptions that are outside of the image.
    public IEnumerable<KeyValuePair<string, byte[]>> Extras() {
        byte[] h = Raw(0, 0x20); int count = (int)Big32(h, 0x10);
        byte[] table = Raw(Big32(h, 0x18), count * 32), names = null;
        for (int i = 0; i < count; i++) if (Big32(table, i * 32) == 0x200) names = Raw(Big32(table, i * 32 + 16), (int)Big32(table, i * 32 + 20));
        for (int i = 0; names != null && i < count; i++) {
            int at = (int)Big32(table, i * 32 + 4);
            if (Big32(table, i * 32) < 0x400 || at == 0 || Big32(table, i * 32 + 8) >> 31 != 0) continue;
            string name = Encoding.UTF8.GetString(names, at, Array.IndexOf(names, (byte)0, at) - at);
            yield return new KeyValuePair<string, byte[]>("sce_sys/" + name, Raw(Big32(table, i * 32 + 16), (int)Big32(table, i * 32 + 20)));
        }
    }

    public string Info(string key) {
        byte[] sfo = Extras().Where(e => e.Key == "sce_sys/param.sfo").Select(e => e.Value).FirstOrDefault();
        if (sfo == null) return "";
        int keys = BitConverter.ToInt32(sfo, 8), values = BitConverter.ToInt32(sfo, 12), count = BitConverter.ToInt32(sfo, 16);
        for (int i = 20; i < 20 + count * 16; i += 16) {
            int k = keys + BitConverter.ToUInt16(sfo, i);
            if (Encoding.ASCII.GetString(sfo, k, Array.IndexOf(sfo, (byte)0, k) - k) == key)
                return Encoding.UTF8.GetString(sfo, values + BitConverter.ToInt32(sfo, i + 12), BitConverter.ToInt32(sfo, i + 4)).TrimEnd('\0');
        }
        return "";
    }
}

/// Unpacks the player's packages into the "game" folder.
class Setup {
    class Job { public int Source; public Package.Entry Entry; public string Target; }
    const int Chunk = 1 << 20;

    /// progress gets the finished part, 0 to 1.
    public static void Run(string basePkg, string updatePkg, string target, Action<double, string> progress, CancellationToken stop) {
        string[] sources = { basePkg, updatePkg };
        var packages = new List<Package>();
        try {
            foreach (string source in sources) packages.Add(new Package(source));
            if (packages.Any(p => p.Info("TITLE").IndexOf("deformers", StringComparison.OrdinalIgnoreCase) < 0))
                throw new SetupException("These packages are not from Deformers.");
            if (packages[0].Info("TITLE_ID") != packages[1].Info("TITLE_ID"))
                throw new SetupException("The game and the update belong to different regions and don't fit together.");
            if (packages[0].Info("CATEGORY") == "gp" && packages[1].Info("CATEGORY") == "gd") { packages.Reverse(); Array.Reverse(sources); }
            if (packages[0].Info("CATEGORY") != "gd" || packages[1].Info("CATEGORY") != "gp")
                throw new SetupException("One package has to be the game and the other its update.");
            if (packages[1].Info("APP_VER") != "01.05") throw new SetupException("The port needs update 1.05, this is " + packages[1].Info("APP_VER") + ".");

            // Work in a separate folder, so that a game folder always is complete.
            string root = Path.GetFullPath(target), work = root + ".unpacking";
            if (Directory.Exists(root)) throw new SetupException("There already is a \"game\" folder.");
            var jobs = new Dictionary<string, Job>(StringComparer.OrdinalIgnoreCase);
            for (int i = 0; i < 2; i++) foreach (var e in packages[i].Files) {
                string path = Path.GetFullPath(Path.Combine(work, e.Path));
                if (!path.StartsWith(work + Path.DirectorySeparatorChar)) throw new SetupException("The package contains an unsafe file name.");
                jobs[path] = new Job { Source = i, Entry = e, Target = path };
            }
            long total = jobs.Values.Sum(j => j.Entry.Size), done = 0;
            long free = new DriveInfo(Path.GetPathRoot(root)).AvailableFreeSpace;
            if (free < total + (1L << 30) && !Directory.Exists(work))
                throw new SetupException(string.Format("{0:0.0} GB of free space are needed here, there are {1:0.0} GB.", (total >> 20) / 1024.0 + 1, (free >> 20) / 1024.0));
            foreach (string folder in jobs.Keys.Select(Path.GetDirectoryName).Distinct()) Directory.CreateDirectory(folder);

            var lists = packages.Select(p => p.Files).ToArray();
            int workers = Math.Max(1, Math.Min(6, Environment.ProcessorCount / 2));
            var options = new ParallelOptions { MaxDegreeOfParallelism = workers, CancellationToken = stop };
            var ordered = jobs.Values.OrderByDescending(j => j.Entry.Size).ToList();
            Parallel.ForEach(System.Collections.Concurrent.Partitioner.Create(ordered, true), options,
                () => sources.Select((s, i) => new Package(s, lists[i])).ToArray(),
                (job, state, own) => {
                    Unpack(own[job.Source], job, stop, n => progress(Interlocked.Add(ref done, n) / (2.0 * total), "Unpacking"));
                    return own;
                },
                own => { foreach (var p in own) p.Dispose(); });

            foreach (var package in packages) foreach (var extra in package.Extras()) {
                string path = Path.GetFullPath(Path.Combine(work, extra.Key));
                if (!path.StartsWith(work + Path.DirectorySeparatorChar)) throw new SetupException("The package contains an unsafe file name.");
                Directory.CreateDirectory(Path.GetDirectoryName(path)); File.WriteAllBytes(path, extra.Value);
            }
            HideDisplayPage(work);
            stop.ThrowIfCancellationRequested();
            Directory.Move(work, root);
        } finally { foreach (var p in packages) p.Dispose(); }
    }

    /// Writes a file, then unpacks it a second time to compare. Both together find errors of the drive and the memory.
    static void Unpack(Package package, Job job, CancellationToken stop, Action<long> count) {
        long size = job.Entry.Size;
        for (int attempt = 0; ; attempt++) {
            using (var output = new FileStream(job.Target, FileMode.Create, FileAccess.Write, FileShare.None, 1 << 16))
                for (long p = 0; p < size; p += Chunk) {
                    stop.ThrowIfCancellationRequested();
                    byte[] data = package.Read(job.Entry.Start + p, (int)Math.Min(Chunk, size - p));
                    output.Write(data, 0, data.Length); if (attempt == 0) count(data.Length);
                }
            bool same = true;
            using (var input = new FileStream(job.Target, FileMode.Open, FileAccess.Read, FileShare.Read, 1 << 16))
                for (long p = 0; p < size; p += Chunk) {
                    stop.ThrowIfCancellationRequested();
                    byte[] data = package.Read(job.Entry.Start + p, (int)Math.Min(Chunk, size - p)), written = new byte[data.Length];
                    for (int n = 0, got; n < written.Length; n += got) if ((got = input.Read(written, n, written.Length - n)) == 0) break;
                    same &= data.SequenceEqual(written); if (attempt == 0) count(data.Length);
                }
            if (same) return;
            if (attempt == 2) throw new SetupException("A file keeps changing while it is written: " + job.Entry.Path + ". The memory or the drive of this PC may have a problem.");
        }
    }

    /// The display options are in the launcher, the page in the game doesn't know this PC.
    static void HideDisplayPage(string root) {
        string path = Path.Combine(root, "sourcedb", "game", "squirrel", "fulcrum", "ui", "pages", "options.nut");
        if (!File.Exists(path)) return;
        string text = File.ReadAllText(path, Encoding.GetEncoding(28591));
        text = text.Replace("    display.inputs = true", "    display.active = false\n    display.inputs = false")
                   .Replace("audio.offset = ::math.add_(display.offset,", "audio.offset = ::math.add_(gameplay.offset,");
        File.WriteAllText(path, text, Encoding.GetEncoding(28591));
    }
}
