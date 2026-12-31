// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later
using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Net;
using System.Reflection;
using System.Security.Cryptography;
using System.Text.RegularExpressions;
using System.Threading;
using System.Web.Script.Serialization;

// The version of the port. A release on GitHub has the same number as its tag, like v1.2.0.
[assembly: AssemblyTitle("REform launcher")]
[assembly: AssemblyVersion("1.3.0.0")]

class UpdateException : Exception { public UpdateException(string message, Exception cause = null) : base(message, cause) { } }

/// Replaces the port by a newer release from GitHub. The folders "game" and "user" are never touched.
class Updater {
    public class Release { public Version Version; public string Tag, File, Hash; public long Size; }

    public const string Page = "https://github.com/zAhmaDz/REform/releases";
    const string Package = "REform-windows-x64.zip", Launcher = "DeformersLauncher.exe", Game = "Deformers.exe";
    static readonly string[] Private = { "game", "user", "update" };

    public static readonly Version Current = Short(Assembly.GetExecutingAssembly().GetName().Version);

    readonly string root, self, work, fresh, old, journal, api, files;

    /// Another source only works on this PC, for testing.
    public Updater(string root, string self, string source = null) {
        this.root = Path.GetFullPath(root); this.self = Path.GetFileName(self); work = Path.Combine(this.root, "update");
        fresh = Path.Combine(work, "new"); old = Path.Combine(work, "old"); journal = Path.Combine(work, "installing.txt");
        bool test = source != null && Regex.IsMatch(source, "^http://127\\.0\\.0\\.1:[0-9]+$");
        api = test ? source + "/latest" : "https://api.github.com/repos/zAhmaDz/REform/releases/latest";
        files = test ? source + "/" : Page + "/download/";
    }

    static Version Short(Version v) { return new Version(v.Major, v.Minor, Math.Max(v.Build, 0)); }

    public static string Name(Version v) { return v.Build > 0 ? v.ToString(3) : v.ToString(2); }

    static HttpWebRequest Ask(string address) {
        ServicePointManager.SecurityProtocol |= SecurityProtocolType.Tls12;
        var request = (HttpWebRequest)WebRequest.Create(address);
        request.UserAgent = "REform-launcher"; request.Timeout = 15000; request.ReadWriteTimeout = 30000; return request;
    }

    // ---- Looking for a release ----

    /// The newest release, or null when this is the newest.
    public Release Check() {
        string text;
        try { using (var reply = Ask(api).GetResponse()) using (var reader = new StreamReader(reply.GetResponseStream())) text = reader.ReadToEnd(); }
        catch (WebException e) { throw new UpdateException("GitHub could not be reached. Try again later.", e); }
        catch (IOException e) { throw new UpdateException("GitHub could not be reached. Try again later.", e); }
        try {
            var data = (Dictionary<string, object>)new JavaScriptSerializer().DeserializeObject(text);
            string tag = (string)data["tag_name"];
            if (!Regex.IsMatch(tag, "^v[0-9]{1,5}(\\.[0-9]{1,5}){1,2}$")) throw new InvalidDataException(tag);
            var version = Short(new Version(tag.Substring(1)));
            if (version <= Current) return null;
            var file = ((object[])data["assets"]).Cast<Dictionary<string, object>>().First(a => (string)a["name"] == Package);
            string hash = (string)file["digest"], address = (string)file["browser_download_url"];
            if (!Regex.IsMatch(hash, "^sha256:[0-9a-f]{64}$") || address != files + tag + "/" + Package) throw new InvalidDataException(address);
            return new Release { Version = version, Tag = tag, File = address, Hash = hash.Substring(7), Size = Convert.ToInt64(file["size"]) };
        } catch (Exception e) {
            if (!(e is InvalidDataException || e is ArgumentException || e is InvalidCastException || e is InvalidOperationException || e is KeyNotFoundException || e is NullReferenceException || e is FormatException)) throw;
            throw new UpdateException("The newest release can't be installed from here. Get it from the GitHub page.", e);
        }
    }

    // ---- Getting it ----

    /// Downloads, checks and unpacks a release next to the port. Nothing of the port changes yet.
    public void Download(Release release, Action<double> progress, CancellationToken stop) {
        try {
            Remove(work); Directory.CreateDirectory(fresh);
            string zip = Path.Combine(work, Package);
            using (var sha = SHA256.Create()) {
                using (var reply = Ask(release.File).GetResponse()) using (var from = reply.GetResponseStream()) using (var to = File.Create(zip)) using (stop.Register(reply.Close)) {
                    var part = new byte[1 << 17]; long done = 0; int n;
                    while ((n = from.Read(part, 0, part.Length)) > 0) {
                        stop.ThrowIfCancellationRequested();
                        if ((done += n) > release.Size) break;
                        to.Write(part, 0, n); sha.TransformBlock(part, 0, n, null, 0); progress(0.95 * done / release.Size);
                    }
                    stop.ThrowIfCancellationRequested();
                    if (done != release.Size) throw new UpdateException("The download was not complete. Try again.");
                }
                sha.TransformFinalBlock(new byte[0], 0, 0);
                if (BitConverter.ToString(sha.Hash).Replace("-", "").ToLowerInvariant() != release.Hash) throw new UpdateException("The download is damaged. Try again.");
            }
            Unpack(zip, stop); File.Delete(zip); progress(1);
        } catch (Exception e) {
            Remove(work);
            if (stop.IsCancellationRequested) throw new OperationCanceledException(stop);
            if (e is WebException) throw new UpdateException("The download stopped. Check your internet and try again.", e);
            if (e is InvalidDataException) throw new UpdateException("The download is damaged. Try again.", e);
            if (e is IOException) throw new UpdateException(e.InnerException is System.Net.Sockets.SocketException || e.InnerException is WebException ? "The download stopped. Check your internet and try again." : "The update could not be saved: " + e.Message, e);
            if (e is UnauthorizedAccessException) throw new UpdateException("Windows doesn't allow changes in this folder. Move the port to another folder, like Documents.", e);
            throw;
        }
    }

    void Unpack(string zip, CancellationToken stop) {
        using (var archive = ZipFile.OpenRead(zip))
            foreach (var entry in archive.Entries.Where(e => !e.FullName.EndsWith("/"))) {
                stop.ThrowIfCancellationRequested();
                var way = entry.FullName.Split('/');
                // Everything is in the folder REform of the zip, and only the port's own files are allowed.
                if (way.Length < 2 || way[0] != "REform" || way.Any(p => p.Trim(' ', '.') == "" || p.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0) || Private.Contains(way[1].TrimEnd(' ', '.'), StringComparer.OrdinalIgnoreCase))
                    throw new InvalidDataException(entry.FullName);
                string path = Path.Combine(fresh, Path.Combine(way.Skip(1).ToArray()));
                Directory.CreateDirectory(Path.GetDirectoryName(path));
                using (var from = entry.Open()) using (var to = new FileStream(path, FileMode.CreateNew)) { from.CopyTo(to); to.Flush(true); }
            }
        if (!File.Exists(Path.Combine(fresh, Launcher)) || !File.Exists(Path.Combine(fresh, Game))) throw new InvalidDataException("no program");
    }

    // ---- Installing it ----

    /// Swaps the files. When it can't finish, everything goes back to how it was.
    public void Install(Action<string> step = null) {
        // The launcher comes last: when it is new, all the others are too.
        var names = Directory.GetFiles(fresh, "*", SearchOption.AllDirectories).Select(f => f.Substring(fresh.Length + 1)).OrderBy(f => f == Launcher).ToArray();
        try {
            foreach (var name in names.Where(n => n != Launcher && File.Exists(Path.Combine(root, n))))
                try { using (new FileStream(Path.Combine(root, name), FileMode.Open, FileAccess.ReadWrite, FileShare.None)) { } }
                catch (IOException e) { throw new UpdateException(name + " is in use. Close the game and try again.", e); }
            Directory.CreateDirectory(old);
            // A plus is for files that are new in this release.
            using (var to = new FileStream(journal, FileMode.Create)) using (var writer = new StreamWriter(to)) {
                foreach (var name in names) writer.WriteLine((File.Exists(Path.Combine(root, Target(name))) ? "=" : "+") + name);
                writer.Flush(); to.Flush(true);
            }
            foreach (var name in names) {
                string now = Path.Combine(root, Target(name)), before = Path.Combine(old, name);
                Directory.CreateDirectory(Path.GetDirectoryName(now)); Directory.CreateDirectory(Path.GetDirectoryName(before));
                if (step != null) step(name);
                // One step for Windows, so that there is a launcher at any moment.
                if (File.Exists(now)) Try(() => File.Replace(Path.Combine(fresh, name), now, before, true)); else Try(() => File.Move(Path.Combine(fresh, name), now));
            }
            File.Delete(journal);
        } catch (Exception e) {
            if (!(e is IOException || e is UnauthorizedAccessException || e is UpdateException)) throw;
            try { Recover(); } catch (Exception x) { if (!(x is IOException || x is UnauthorizedAccessException)) throw; throw new UpdateException("The update was interrupted. Close the game and start the launcher again, it puts the old version back.", x); }
            if (e is UpdateException) throw;
            throw new UpdateException("The update could not be installed, the old version is back. " + e.Message, e);
        }
    }

    /// The launcher may have another name here.
    string Target(string name) { return name == Launcher ? self : name; }

    /// Virus scanners hold new files for a moment.
    static void Try(Action action) {
        for (int i = 0; ; i++)
            try { action(); return; }
            catch (Exception e) { if (i == 9 || !(e is IOException || e is UnauthorizedAccessException)) throw; Thread.Sleep(200); }
    }

    /// Puts the old files back if an update was interrupted, for example by a power cut. Returns true if it did.
    public bool Recover() {
        if (!File.Exists(journal)) return false;
        bool complete = File.Exists(Path.Combine(old, Launcher));
        if (!complete)
            foreach (var line in File.ReadAllLines(journal).Where(l => l.Length > 1)) {
                string name = line.Substring(1), now = Path.Combine(root, Target(name)), before = Path.Combine(old, name);
                if (File.Exists(before)) Try(() => { if (File.Exists(now)) File.Replace(before, now, null, true); else File.Move(before, now); });
                else if (line[0] == '+' && File.Exists(now)) Try(() => File.Delete(now));
            }
        File.Delete(journal); return !complete;
    }

    /// Removes what an update left behind. The old launcher can still be closing.
    public void Clean() {
        for (int i = 0; i < 20 && Directory.Exists(work) && !File.Exists(journal); i++) { if (Remove(work)) return; Thread.Sleep(500); }
    }

    static bool Remove(string folder) {
        try { if (Directory.Exists(folder)) Directory.Delete(folder, true); return true; }
        catch (IOException) { return false; } catch (UnauthorizedAccessException) { return false; }
    }
}
