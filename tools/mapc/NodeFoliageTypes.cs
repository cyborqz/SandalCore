// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
using System.Text;
using CUE4Parse.UE4.Assets;
using CUE4Parse.UE4.Assets.Exports;
using CUE4Parse.UE4.Objects.UObject;
using CUE4Parse.UE4.Objects.Core.Misc;

namespace Mapc;

/// <summary>
/// The trees, plants and stones of the towns' layouts (Nodes, "Node stages": the towns' trees): which FoliageType assets the node asset definitions list, and what each says about the
/// component the client makes for it.  A node asset definition's ContainedAssets names its foliage by FoliageType asset (an object path such as
/// /Game/ENV/.../FT_Riverlands_OakMedium_01.FT_Riverlands_OakMedium_01), and the design data holds nothing more about it: which component class the client builds for a FoliageType
/// (only IntrepidGatherableFISMC makes a gatherable one: the others are drawn and cannot be cut) and which GatheringFoliageData it stands for are properties of the FoliageType asset.
///
/// `mapc node-foliage-types` reads the FoliageType assets from the game's containers (no map: seconds) and writes dist/content/node_foliage_types.tsv, one line per asset, in
/// asset path order:
///   asset_path  component_class  dde_name  dde_id
/// `asset_path` is the object path as the definitions name it; `component_class` the asset's ComponentClass ("" when it keeps the engine's default component); `dde_name` its
/// DDERecordName, the name of the GatheringFoliageData (the join key: the id is a GatheringFoliageData for some assets, a GatheringFoliageState for the Oaks and empty for the Ashes, so
/// the name decides); `dde_id` its DDERecordId (0 when empty).  contentc reads the file by its `--foliage-types` flag (default: beside its output) and keeps the rows its definitions
/// name in foliage_type_asset.
///
/// The assets are found by name: a FoliageType of the layouts' is called FT_* or *FoliageType and lies under ENV (the game's art folders), and each such package is read and kept
/// when its export is a FoliageType_InstancedStaticMesh.  `--keys FILE` checks that this misses none: it classifies exactly the object paths in FILE (one per line: every key of the
/// definitions' ContainedAssets) by their export and says which FoliageTypes the name rule does not find.
/// </summary>
public static class NodeFoliageTypes
{
    public const string FileName = "node_foliage_types.tsv";
    public const string Header = "asset_path\tcomponent_class\tdde_name\tdde_id";
    public const string ExportClass = "FoliageType_InstancedStaticMesh";
    const string ContentRoot = "AOC/Content/";
    const string FoliageRoot = "AOC/Content/ENV/";

    public sealed class Row
    {
        public string AssetPath = "";
        public string ComponentClass = "";
        public string DdeName = "";
        public long DdeId;
    }

    /// <summary>The object path the definitions use for a container path: "AOC/Content/ENV/A/B.uasset" is "/Game/ENV/A/B.B".</summary>
    public static string ObjectPathOf(string containerPath)
    {
        string rel = containerPath.Substring(ContentRoot.Length, containerPath.Length - ContentRoot.Length - ".uasset".Length);
        string name = rel.Substring(rel.LastIndexOf('/') + 1);
        return "/Game/" + rel + "." + name;
    }

    /// <summary>The container path of an object path ("/Game/ENV/A/B.B" is "AOC/Content/ENV/A/B.uasset"), "" for one that names no asset of the game.</summary>
    public static string ContainerPathOf(string objectPath)
    {
        if (!objectPath.StartsWith("/Game/", StringComparison.Ordinal)) return "";
        int dot = objectPath.LastIndexOf('.');
        if (dot < 0) return "";
        return ContentRoot + objectPath.Substring("/Game/".Length, dot - "/Game/".Length) + ".uasset";
    }

    /// <summary>Whether the name says FoliageType: FT_* or *FoliageType.</summary>
    public static bool LooksLikeFoliageType(string containerPath)
    {
        string file = Path.GetFileNameWithoutExtension(containerPath);
        return file.StartsWith("FT_", StringComparison.Ordinal) || file.EndsWith("FoliageType", StringComparison.Ordinal);
    }

    /// <summary>The packages the name rule picks, in path order.</summary>
    public static IEnumerable<string> Candidates(Game g) =>
        g.Provider.Files.Keys.Where(k => k.StartsWith(FoliageRoot, StringComparison.OrdinalIgnoreCase) && k.EndsWith(".uasset", StringComparison.OrdinalIgnoreCase) && LooksLikeFoliageType(k))
            .OrderBy(k => k, StringComparer.Ordinal);

    /// <summary>What one package says when its export is a FoliageType: null for any other asset.</summary>
    public static Row? Read(UObject export, string containerPath)
    {
        if (export.ExportType != ExportClass) return null;
        var row = new Row { AssetPath = ObjectPathOf(containerPath) };
        if (export.TryGetValue(out FPackageIndex cls, "ComponentClass") && cls != null && !cls.IsNull)
        {
            try { row.ComponentClass = cls.ResolvedObject?.Name.Text ?? cls.Name ?? ""; } catch { row.ComponentClass = ""; }
        }
        try { row.DdeName = export.GetOrDefault<FName>("DDERecordName").Text ?? ""; } catch { row.DdeName = ""; }
        if (row.DdeName == "None") row.DdeName = "";
        row.DdeId = export.GetOrDefault("DDERecordId", 0L);
        return row;
    }

    /// <summary>Reads the packages: the FoliageTypes among them, in the order given.</summary>
    public static List<Row> Collect(Game g, IEnumerable<string> paths, out int read, out int others, out int unreadable)
    {
        var rows = new List<Row>();
        read = 0; others = 0; unreadable = 0;
        foreach (var path in paths)
        {
            read++;
            IPackage? pkg;
            try { pkg = g.Provider.LoadPackage(path); } catch { pkg = null; }
            if (pkg == null) { unreadable++; continue; }
            Row? found = null;
            try
            {
                foreach (var e in pkg.GetExports())
                {
                    found = Read(e, path);
                    if (found != null) break;
                }
            }
            catch { unreadable++; continue; }
            if (found == null) others++; else rows.Add(found);
        }
        return rows;
    }

    public static string ToTsv(IEnumerable<Row> rows)
    {
        var sb = new StringBuilder();
        sb.Append(Header).Append('\n');
        foreach (var r in rows.OrderBy(r => r.AssetPath, StringComparer.Ordinal))
            sb.Append(r.AssetPath).Append('\t').Append(r.ComponentClass).Append('\t').Append(r.DdeName).Append('\t').Append(r.DdeId.ToString(System.Globalization.CultureInfo.InvariantCulture)).Append('\n');
        return sb.ToString();
    }

    /// <summary>`--keys FILE`: classifies exactly the object paths in the file by their export and returns the FoliageTypes the name rule does not find (those are the misses).</summary>
    public static int VerifyKeys(Game g, string keysFile, Action<string> log)
    {
        var keys = File.ReadAllLines(keysFile).Where(l => l.Length > 0).Distinct(StringComparer.Ordinal).ToList();
        var byClass = new SortedDictionary<string, int>(StringComparer.Ordinal);
        var missed = new List<string>();
        int foliage = 0, wrongName = 0, missing = 0;
        foreach (var key in keys)
        {
            string path = ContainerPathOf(key);
            if (path.Length == 0 || !g.Provider.Files.ContainsKey(path)) { missing++; continue; }
            IPackage? pkg;
            try { pkg = g.Provider.LoadPackage(path); } catch { missing++; continue; }
            if (pkg == null) { missing++; continue; }
            string cls = "";
            try
            {
                foreach (var e in pkg.GetExports()) { if (e.Name == Path.GetFileNameWithoutExtension(path)) { cls = e.ExportType; break; } }
            }
            catch { cls = "(unreadable)"; }
            byClass[cls] = byClass.TryGetValue(cls, out int n) ? n + 1 : 1;
            if (cls == ExportClass)
            {
                foliage++;
                if (!LooksLikeFoliageType(path)) { wrongName++; missed.Add(key); }
            }
        }
        log($"node-foliage-types: {keys.Count} keys, {missing} not found as packages of the game");
        foreach (var kv in byClass) log($"  {kv.Value,6}  {(kv.Key.Length == 0 ? "(no main export)" : kv.Key)}");
        log($"node-foliage-types: {foliage} FoliageTypes among the keys, {wrongName} that the name rule (FT_* or *FoliageType) does not find");
        foreach (var m in missed) log("  missed " + m);
        return wrongName == 0 ? 0 : 1;
    }
}
