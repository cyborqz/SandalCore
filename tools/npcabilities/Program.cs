// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
using System.Text;
using Mapc;
using NpcAbilities;

// npcabilities read [--dir CONTAINERFOLDER]... [--anim-end-dir CONTAINERFOLDER]... [--senses-dir CONTAINERFOLDER]... [--out-dir DIR] [--paks DIR] [--usmap FILE] [--check]
//   Reads the creature Blueprints and the animation montages under the given container folders (for example AOC/Content/DesignAssets/Population/NPC/Beast/Rabid)
//   and writes DIR/npc_abilities.tsv, DIR/npc_montages.tsv and DIR/npc_moves.tsv.  With --senses-dir it also reads what every creature Blueprint under those folders notices and how far it
//   follows (the intelligence component's settings) and writes DIR/npc_senses.tsv and DIR/npc_aggro_curves.tsv.
//   --anim-end-dir names the folders whose montages export the time of their animation end notify (the montage table's anim_end column).
//   With --check it writes nothing and exits 1 when DIR's files differ from a fresh read.
//   `npcabilities selftest` checks the rule that gives a fire notify its projectile key (FireKeys.cs) on made-up notifies and reads no game file; it exits 1 when a check fails.
string paks = Game.DefaultPaks, usmap = Game.DefaultUsmap, outDir = Path.Combine("dist", "content");
bool check = false, any = false;
string cmd = "help";
var dirs = new List<string>();
var animEndDirs = new List<string>();
var sensesDirs = new List<string>();
try
{
    for (int i = 0; i < args.Length; i++)
    {
        string a = args[i];
        string Val() => i + 1 < args.Length ? args[++i] : throw new ArgumentException(a + " needs a value");
        switch (a)
        {
            case "--paks": paks = Val(); break;
            case "--usmap": usmap = Val(); break;
            case "--out-dir": outDir = Val(); break;
            case "--dir": dirs.Add(Val()); break;
            case "--anim-end-dir": animEndDirs.Add(Val()); break;
            case "--senses-dir": sensesDirs.Add(Val()); break;
            case "--check": check = true; break;
            default:
                if (a.StartsWith("--")) throw new ArgumentException("unknown option " + a);
                if (cmd == "help") cmd = a; else throw new ArgumentException("unexpected argument " + a);
                break;
        }
    }
    if (cmd == "looks" || cmd == "selftest") { any = true; }
    else if (cmd != "read" || dirs.Count == 0) throw new ArgumentException("usage: npcabilities read --dir CONTAINERFOLDER [--dir ...] [--anim-end-dir CONTAINERFOLDER ...] [--senses-dir CONTAINERFOLDER ...] [--out-dir DIR] [--paks DIR] [--usmap FILE] [--check]\n       npcabilities looks [--out-dir DIR] [--paks DIR] [--usmap FILE] [--check]\n       npcabilities selftest");
    any = true;
}
catch (ArgumentException ex)
{
    Console.Error.WriteLine(ex.Message);
    return 2;
}

if (cmd == "selftest")
{
    // the rule that gives a fire notify its projectile key, on made-up notifies (no game files are read)
    var failures = FireKeys.SelfTest();
    failures.AddRange(Reader.ConditionsSelfTest());
    foreach (var failure in failures) Console.Error.WriteLine("selftest FAIL: " + failure);
    Console.WriteLine(failures.Count == 0 ? "npcabilities selftest: ok (the key of a fire notify: from the spawn notify, from its own, from neither, two spawned with each selection order, a fire that makes its own projectile; the angle check, its inverse and the inverse from the target's front)" : $"npcabilities selftest: {failures.Count} failed");
    return failures.Count == 0 ? 0 : 1;
}
var game = new Game(paks, usmap);
if (cmd == "looks")
{
    string looksText = Looks.Collect(game, out int lookPackages, out int lookFailed, out int lookRows, out string treesText, out int treeRows, out string displayText, out int displayRows, out string levelsText, out int levelRows);
    if (lookFailed > 0) { Console.Error.WriteLine($"{lookFailed} of {lookPackages} packages could not be read"); return 1; }
    Console.WriteLine($"npcabilities looks: {lookPackages} packages, {lookRows} Blueprints with a look, {treeRows} Blueprints with a state tree, {displayRows} Blueprints read for their display name, {levelRows} Blueprints read for their level");
    var lookFiles = new (string Name, string Text)[] { (Looks.File, looksText), (Looks.TreesFile, treesText), (Looks.DisplayFile, displayText), (Looks.LevelsFile, levelsText) };
    if (check)
    {
        int different = 0;
        foreach (var (name, text) in lookFiles)
        {
            var path = Path.Combine(outDir, name);
            bool same = File.Exists(path) && File.ReadAllText(path, Encoding.UTF8) == text;
            Console.WriteLine($"{name}: {(same ? "same" : "DIFFERENT")}");
            if (!same) different++;
        }
        return different == 0 ? 0 : 1;
    }
    Directory.CreateDirectory(outDir);
    foreach (var (name, text) in lookFiles)
    {
        var path = Path.Combine(outDir, name);
        var tmp = path + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try { File.WriteAllText(tmp, text, new UTF8Encoding(false)); File.Move(tmp, path, true); }
        finally { if (File.Exists(tmp)) File.Delete(tmp); }
        Console.WriteLine($"wrote {path}");
    }
    return 0;
}
Reader.Collect(game, dirs, animEndDirs, out var abilities, out var montages, out var moves, out int packages, out int failed);
if (failed > 0) { Console.Error.WriteLine($"{failed} of {packages} packages could not be read"); return 1; }
string abilitiesText = Reader.AbilitiesTsv(abilities), montagesText = Reader.MontagesTsv(montages), movesText = Reader.MovesTsv(moves);
Console.WriteLine($"npcabilities: {packages} packages, {abilities.Count} ability tasks of {abilities.Select(a => a.Archetype).Distinct().Count()} Blueprints, {montages.Count} montages, {moves.Count} movement tasks of {moves.Select(m => m.Archetype).Distinct().Count()} Blueprints");
var fileList = new List<(string Name, string Text)> { (Reader.AbilitiesFile, abilitiesText), (Reader.MontagesFile, montagesText), (Reader.MovesFile, movesText) };
if (sensesDirs.Count > 0)
{
    Reader.CollectSenses(game, sensesDirs, out var senses, out var aggroCurves, out int sensePackages, out int senseFailed);
    if (senseFailed > 0) { Console.Error.WriteLine($"{senseFailed} of {sensePackages} creature Blueprints could not be read for their senses"); return 1; }
    Console.WriteLine($"npcabilities: {senses.Count} creature Blueprints' senses, {aggroCurves.Count} aggro curves");
    fileList.Add((Reader.SensesFile, Reader.SensesTsv(senses)));
    fileList.Add((Reader.AggroCurvesFile, Reader.AggroCurvesTsv(aggroCurves)));
}
var files = fileList.ToArray();
if (check)
{
    int different = 0;
    foreach (var (name, text) in files)
    {
        var path = Path.Combine(outDir, name);
        bool same = File.Exists(path) && File.ReadAllText(path, Encoding.UTF8) == text;
        Console.WriteLine($"{name}: {(same ? "same" : "DIFFERENT")}");
        if (!same) different++;
    }
    return different == 0 ? 0 : 1;
}
Directory.CreateDirectory(outDir);
foreach (var (name, text) in files)
{
    var path = Path.Combine(outDir, name);
    var tmp = path + "." + Guid.NewGuid().ToString("N") + ".tmp";
    try { File.WriteAllText(tmp, text, new UTF8Encoding(false)); File.Move(tmp, path, true); }
    finally { if (File.Exists(tmp)) File.Delete(tmp); }
    Console.WriteLine($"wrote {path}");
}
return any ? 0 : 2;
