// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later
using System;
using System.Collections;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using System.Web.Script.Serialization;

class Item { public string Kind, Key, Name, Rarity; public override string ToString() { return Name; } }

/// The six blobs of a player, in the file that the game saves when leaving its Workshop.
class Outfits {
    static readonly string[] Defaults = { "alienforms/alien_blob_form", "animalforms/animal_shark_form", "animalforms/animal_pug_form", "monsterforms/monster_bucky_form", "monsterforms/monster_pokey_form", "foodforms/food_burger_form" };
    static readonly Dictionary<string, string> Effects = new Dictionary<string, string> { { "taunt", "fx_cust_up" }, { "tag", "fx_cust_down" }, { "emote", "fx_cust_left" }, { "emote2", "fx_cust_right" } };

    public static List<Item> Items;
    readonly string file;
    readonly Dictionary<string, object> data;
    readonly List<Dictionary<string, object>> blobs = new List<Dictionary<string, object>>();

    public static void LoadItems(Stream list) {
        using (var reader = new StreamReader(list)) Items = reader.ReadToEnd().Split('\n').Select(l => l.Split('|')).Where(p => p.Length >= 4)
            .Select(p => new Item { Kind = p[0], Key = p[1], Name = p[2], Rarity = p[3] }).ToList();
    }

    public Outfits(string folder, int player) {
        file = Path.Combine(folder, player == 0 ? "profile.json" : "profile" + (player + 1) + ".json");
        try { data = new JavaScriptSerializer().DeserializeObject(File.ReadAllText(file)) as Dictionary<string, object>; }
        catch (IOException) { } catch (ArgumentException) { } catch (InvalidOperationException) { }
        if (data == null) data = new Dictionary<string, object>();
        object saved; data.TryGetValue("loadout", out saved);
        foreach (var blob in (saved as object[] ?? new object[0]).OfType<Dictionary<string, object>>().Take(6)) blobs.Add(blob);
        while (blobs.Count < 6) blobs.Add(Blob(Defaults[blobs.Count]));
    }

    static Dictionary<string, object> Blob(string form) { return new Dictionary<string, object> { { "derived_from", form.Split('/') } }; }

    static Dictionary<string, object> Part(Dictionary<string, object> of, string name, bool create = false) {
        object v; var part = of.TryGetValue(name, out v) ? v as Dictionary<string, object> : null;
        if (part == null) { part = new Dictionary<string, object>(); if (create) of[name] = part; }
        return part;
    }

    static List<string> Worn(Dictionary<string, object> blob) {
        object v; Part(Part(blob, "resource"), "attachments").TryGetValue("tumbling", out v);
        return v is IEnumerable && !(v is string) ? ((IEnumerable)v).OfType<string>().ToList() : new List<string>();
    }

    /// Kinds: form, face, head, back, taunt, tag, emote (left) and emote2 (right). Returns "" for nothing.
    public string Get(int slot, string kind) {
        var blob = blobs[slot]; object v;
        if (kind == "form") return blob.TryGetValue("derived_from", out v) && v is IEnumerable ? string.Join("/", ((IEnumerable)v).OfType<string>()) : "";
        if (Effects.ContainsKey(kind)) return Part(blob, "player_event_parms").TryGetValue(Effects[kind], out v) ? Convert.ToString(v) : "";
        return Worn(blob).FirstOrDefault(k => k.StartsWith("sty_" + kind)) ?? "";
    }

    public void Set(int slot, string kind, string key) {
        var blob = blobs[slot];
        if (kind == "form") { blob["derived_from"] = key.Split('/'); return; }
        if (Effects.ContainsKey(kind)) {
            var effects = Part(blob, "player_event_parms", true);
            if (key == "") effects.Remove(Effects[kind]); else effects[Effects[kind]] = key;
            if (effects.Count == 0) blob.Remove("player_event_parms");
            return;
        }
        var worn = Worn(blob).Where(k => !k.StartsWith("sty_" + kind)).ToList();
        if (key != "") worn.Add(key);
        if (worn.Count > 0) Part(Part(blob, "resource", true), "attachments", true)["tumbling"] = worn.ToArray();
        else if (blob.ContainsKey("resource")) { Part(Part(blob, "resource"), "attachments").Remove("tumbling"); blob.Remove("resource"); }
    }

    public Item Form(int slot) { string key = Get(slot, "form"); return Items.FirstOrDefault(i => i.Kind == "form" && i.Key == key); }

    public void Shuffle(int slot, Random random) {
        foreach (var kind in new[] { "form", "face", "head", "back", "taunt", "tag", "emote", "emote2" }) {
            var choices = Items.Where(i => i.Kind == (kind == "emote2" ? "emote" : kind)).ToList();
            bool nothing = (kind == "face" || kind == "back") && random.Next(3) == 0;
            Set(slot, kind, nothing ? "" : choices[random.Next(choices.Count)].Key);
        }
    }

    public void Save() {
        data["loadout"] = blobs.ToArray();
        Directory.CreateDirectory(Path.GetDirectoryName(file));
        File.WriteAllText(file + ".new", new JavaScriptSerializer().Serialize(data), new UTF8Encoding(false));
        if (File.Exists(file)) File.Replace(file + ".new", file, null); else File.Move(file + ".new", file);
    }
}
