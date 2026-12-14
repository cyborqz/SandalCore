// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
using System.Globalization;
using System.Text;
using System.Text.RegularExpressions;
using CUE4Parse.UE4.Assets;
using CUE4Parse.UE4.Assets.Exports;
using CUE4Parse.UE4.Assets.Exports.Animation;
using CUE4Parse.UE4.Assets.Exports.Animation.ACL;
using CUE4Parse.UE4.Assets.Objects;
using CUE4Parse.UE4.Objects.Core.Math;
using CUE4Parse.UE4.Readers;
using CUE4Parse.UE4.Objects.StateTree;
using CUE4Parse.UE4.Objects.StructUtils;
using CUE4Parse.UE4.Objects.UObject;
using CUE4Parse.Utils;
using Mapc;

namespace NpcAbilities;

/// <summary>
/// What a creature does when it attacks, read from the game's containers: which abilities a creature Blueprint uses and, for every animation montage
/// beside it, how long the montage plays and when its hit notifies land.
///
/// A creature Blueprint does not list its abilities itself: its StateTree does.  Every "use ability" task of the tree names one ability record, with the
/// time the creature waits before it uses that ability again, and sits in a state that the creature enters only when the state's conditions hold.  A
/// Blueprint that sets no tree of its own plays its parent's.  `npc_abilities.tsv` has one line per (Blueprint, task):
///   archetype  ability  task  cooldown  stop_movement  order  min_distance  max_distance  max_angle  gates  unknown  fight  conds  why  starts  rotate  arrival  next  rotate_target  rotate_if
/// `archetype` is the Blueprint's default object as npc_motion.tsv names it, `ability` the ability record's guid, `cooldown` seconds and `stop_movement`
/// whether the creature stands still while the ability plays.  `order` is the task's state in the tree (the creature tries the states in this order and
/// uses the first whose conditions hold).  The conditions of the states above the task, from the root down: `min_distance` the target must be farther than
/// that, `max_distance` and `max_angle` it must be nearer and within that angle of the creature's facing (-1: none), `gates` the cooldown names that must
/// be over (';'), and `unknown` 1 when a condition is of a kind this tool does not say: the task then has conditions the table does not say, and `why` names them.
/// `fight` is 1 for a task in the state the creature fights in (a task of its idle or opening states is not an attack of the fight).  `conds` is every other
/// condition, said as atoms (see Conditions.cs): one group per state, ';'-free, groups joined by '|'.  A task below a state the designers switched off (a debug or
/// retired branch) is left out; `why` is "off" for a task a tree parameter switches off.  `starts` are the cooldowns the creature starts when it takes the task, besides its own
/// (`cooldown` under the name `task`): the tasks of the states above it may start cooldowns of their own ("name=seconds", joined by ';').  `rotate` is "speed:duration" of the
/// "Rotate To" task (turn towards the target) that runs with the ability, in its state, in a state above it or in the child state the tree enters with it: the creature keeps turning to its target at
/// `speed` degrees a second (-1: the task names none, the creature's own rate) for `duration` seconds (0: until the ability is over); empty when no such task runs with the ability.  The child state is
/// the first, in the tree's order, whose enter conditions hold: a state with no condition, or one that only asks whether the creature the ability is cast on is not the creature itself (the healer's
/// "Rotate To Target" next to its "No Rotation").  A child the tree only reaches later, when a walk state before it is done, is not one it enters with the ability.  The turn counts for the Rotate To types
/// that turn the creature towards an actor (RotateToTarget and RotateToTargetRestrictive: the game turns both the same way); RotateToLocation turns towards a place the tree computes, which this table does not say,
/// so such a task is left out.  `rotate_target` is "" when the turn is towards the creature's target of the fight, and "cast" when it is towards the creature the ability is cast on (the creature the Use
/// Ability task's own target expression names: a heal's "Heal Target"); `rotate_if` is "not_self" when the creature turns only while that creature is not the creature itself (it enters "No Rotation" otherwise).
/// `arrival` is how near its target the creature's approach brings it: the arrival distance of the move-to-target task in a state directly below the Combat state (-1: the tree has none; the same on
/// every line of a Blueprint's fight).  A timer of the tree that holds a charge once its seconds have passed since it was emptied (the accumulator tasks: a global cooldown, a special attack's) is said
/// as a cooldown named "acc.<identifier>": the task's `gates` hold it, and `starts` has it as "acc.<identifier>=seconds" (or "=low~high" when the tree rolls the seconds anew each time) for the
/// task whose completion empties it.  `next` (the last column) is the sequence: the abilities of the later fight tasks of the same tree that wait on a cooldown this task starts (a tree's own
/// readying: a cooldown started by at most three of its tasks and waited on by at most four), which the creature plays one after the other.  A few abilities the world cannot play yet are left out
/// whatever their conditions say (`Waiting`), with a `why` that names what they wait for; a hold for a hit notify is lifted by targeting.py once the ability's montage has a hit window of one of
/// the ability's hit keys, or the ability enters a montage with such hit notifies when its root motion is obstructed.  targeting.py also appends the last column of this table, `branches`.
///
/// The settings a tree takes from its parameters (the distance of a bite, whether the creature may pounce) are read from the Blueprint's reference to the tree and the
/// tree's own defaults (Params.cs).
///
/// The montages are the animation assets of the Blueprint's folder.  `npc_montages.tsv` has one line per montage:
///   montage  guid  package  package_guid  length  rate_scale  sections  hits  root_motion  root_unreadable  anim_end  fires  hit_windows  snapshots  dashes
/// `anim_end` is the time of the montage's "animation end" notify in seconds at a play rate of 1 (the animation is over there and the rest of the montage is its blend out; an ability's task
/// is done at that notify, and the cooldowns it starts run from there), empty for a montage of a folder that `--anim-end-dir` does not list.  `fires` is "time:key" separated by ';' for every
/// notify that launches a projectile (the time in seconds at a play rate of 1; `key` picks the ability's projectile record, 0 when the notify names none), in time order.  `hit_windows` is
/// "start:end:key" separated by ';' for every hit-window notify state (AoCAnimNotifyState_AbilityHit), in time order: while the state is open its tick lands the hit of the ability's hit that
/// the key names, once on each target; "start:end:key:interval" when the state allows several hits (bEnableMultipleHits): it lands the hit on a target again every `interval` seconds the target
/// stays in reach (HitIntervalInSeconds; 0.001 when the state names none: every tick).  `snapshots` is the time of every notify that stores the place of the cast's target (AoCAnimNotify_TargetSnapshot: the
/// game keeps the target's position at that moment with the cast, and a hit volume whose origin is that place is swept there), in seconds at a play rate of 1, ';' between them, in time order.  `dashes` is "start:end:speed:arrive:type:constant_time:look_at" separated by ';' for every velocity-to-location notify state of a montage the world plays the dash of (`DashMontages`; empty for all others), in time order: from `start` to `end` (seconds at a play rate of 1) the game
/// drives the creature to a place instead of letting the montage's root motion move it, at `speed` cm/s, or (`constant_time` is 1) covering whatever way is left in the state's remaining time; it stops within
/// `arrive` cm of the place and faces it when `look_at` is 1.  `type` is how the place is found: absolute, relative, relative_target (the cast's target) or relative_clicked; empty for a montage with none.  A dash the world plays the way the game's own movement does (the Ocular's blinks) carries
/// four more fields, "...:look_at:x:y:z:contact": the state's offset from the cast's target (cm ahead of it, to its right and up, in the target's own frame: the place is the target's place plus the offset turned by the
/// target's facing) and a 1 that says the creature stops where its body meets that place's body (its own radius and the target's) and goes through the bodies in its way, `arrive` only saying when it counts as there.
/// `montage` is the asset's object path as an ability record names it ("/Game/.../Name.Name"), `length` the montage's length in seconds at a play rate of 1
/// (the time a montage runs is length / rate_scale / the play rate), `sections` "name:start:next" separated by ';' and `hits` "time:key" separated by
/// ';' for every hit notify of the montage, in time order.  `key` picks the hit record of the ability the notify fires (the ability's hits are keyed the
/// same way); a montage with one hit and no key uses key 0.  `root_motion` is how far the montage carries the creature (the animation's root bone
/// moves, and the creature moves with it): "time:x:y:z" separated by ';', centimetres from where the creature stood when the montage began, x ahead and y
/// to the right of where it faces, in montage seconds at a play rate of 1 (the root bone of the animations the first slot track plays, segment after segment); empty for a montage that
/// stays in place.  `root_unreadable` is 1 for a montage whose
/// animation moves the creature in a form this tool cannot read: its `root_motion` is empty then, and it does not mean "stays in place".  `guid` and `package_guid` are the ids
/// the network layer gives the montage object and its package: a static object's id is the 64-bit CityHash of "Class ObjectPath" with the lowest bit set.
///
/// Both files are written in sorted order with round-trip floats, so a second read of the same game files is byte for byte the same.
/// </summary>
public static partial class Reader
{
    public const string AbilitiesFile = "npc_abilities.tsv";
    public const string MontagesFile = "npc_montages.tsv";
    public const string AbilitiesHeader = "archetype\tability\ttask\tcooldown\tstop_movement\torder\tmin_distance\tmax_distance\tmax_angle\tgates\tunknown\tfight\tconds\twhy\tstarts\trotate\tarrival\tnext\trotate_target\trotate_if\tforms\tleash\tspawn_forms";
    public const string MontagesHeader = "montage\tguid\tpackage\tpackage_guid\tlength\trate_scale\tsections\thits\troot_motion\troot_unreadable\tanim_end\tfires\thit_windows\tsnapshots\tdashes";

    public sealed class AbilityRow
    {
        public string Archetype = "", Task = "", Gates = "", Conds = "", Why = "", Starts = "", Rotate = "", RotateTarget = "", RotateIf = "", Forms = "", Leash = "", SpawnForms = "";
        public long Ability;
        public float Cooldown;
        public bool StopMovement, Unknown, Fight;
        public int Order;
        public float MinDistance = -1f, MaxDistance = -1f, MaxAngle = -1f;
        public float Arrival = -1f;
        public List<long> Next = new();          // the later tasks this one readies (a cooldown it starts, which they wait on): the sequence
        public List<string> Waits = new();       // the cooldowns this task waits on (kept while the rows are made; not written)
    }

    public sealed class MontageRow
    {
        public string Montage = "", Package = "";
        public ulong Guid, PackageGuid;
        public float Length, RateScale = 1f;
        public float AnimEnd = -1f;   // the time of the montage's "animation end" notify (seconds at a play rate of 1), -1 when the montage has none or its folder does not export it
        public bool RootUnreadable;
        public List<(string Name, float Start, string Next)> Sections = new();
        public List<(float Time, int Key)> Hits = new();
        public List<(float Time, int Key)> Fires = new();   // the notifies that launch a projectile: when, and the key of the ability's projectile record
        public List<(float Start, float End, int Key, float Interval)> Windows = new();   // the hit-window notify states: when they open and close, the key of the ability's hit they land, and the seconds between two hits on one target (0: one hit)
        public List<(float Time, float X, float Y, float Z)> RootMotion = new();
        public List<float> Snapshots = new();   // the notifies that store the place of the cast's target (AoCAnimNotify_TargetSnapshot): when, in seconds at a play rate of 1
        /// <summary>The velocity-to-location notify states: the creature is driven to a place from `Start` to `End` (seconds at a play rate of 1) at `Speed` cm/s (when not `Constant`), stopping within `Arrive` cm.
        /// `X`, `Y` and `Z` are the state's `Location` (the offset from the cast's target, in the target's own frame) and `Contact` says the creature moves the way the game's own movement does (see `DashMontages`).</summary>
        public List<(float Start, float End, float Speed, float Arrive, string Type, bool Constant, bool LookAt, float X, float Y, float Z, bool Contact)> Dashes = new();
    }

    /// <summary>The id the network layer gives a static object: CityHash64 of "Class ObjectPath" (UTF-8), lowest bit set.</summary>
    public static ulong StaticId(string className, string path) => CityHash.CityHash64(Encoding.UTF8.GetBytes(className + " " + path)) | 1UL;

    static string PackagePathOf(string containerPath) => "/Game/" + containerPath.Substring("AOC/Content/".Length, containerPath.Length - "AOC/Content/".Length - ".uasset".Length);

    /// <summary>The container path of a package named "/Game/...".</summary>
    static string ContainerPathOf(string packageName) => "AOC/Content/" + packageName.Substring("/Game/".Length) + ".uasset";

    /// <summary>The class chain of a Blueprint's default object, nearest first, with each parent's default object.</summary>
    static List<UObject> CdoChain(UObject cdo)
    {
        var list = new List<UObject>();
        UObject? o = cdo;
        for (int i = 0; o != null && i < 12; i++)
        {
            list.Add(o);
            o = o.Template?.Object?.Value;
        }
        return list;
    }

    static string ClassName(UObject cdo) => cdo.Name.StartsWith("Default__", StringComparison.Ordinal) ? cdo.Name.Substring(9) : cdo.Name;

    static IEnumerable<FStructFallback> StructsOf(UObject o, string name)
    {
        var prop = o.Properties.FirstOrDefault(x => x.Name.Text == name);
        if (prop?.Tag?.GenericValue is UScriptArray arr)
            foreach (var item in arr.Properties)
                if (item.GenericValue is FScriptStruct ss && ss.StructType is FStructFallback sf) yield return sf;
    }

    static long GuidOf(FStructFallback st)
    {
        if (st.TryGetValue(out long gl, "Guid")) return gl;
        if (st.TryGetValue(out ulong gu, "Guid")) return (long)gu;
        return 0;
    }

    /// <summary>The state tree a Blueprint plays: its own StateTreeComponent's reference, else the nearest parent's; with the package that holds that reference.</summary>
    static IPackage? StateTreeOf(Game g, List<UObject> chain, out string referencePackage)
    {
        referencePackage = "";
        foreach (var c in chain)
        {
            if (c.Owner is not IPackage pkg) continue;
            foreach (var e in pkg.GetExports())
            {
                if (e.ExportType != "StateTreeComponent") continue;
                if (!e.TryGetValue(out FStructFallback tree, "StateTreeRef") || tree == null) continue;
                if (!tree.TryGetValue(out FPackageIndex idx, "StateTree") || idx == null || idx.IsNull) continue;
                var target = idx.ResolvedObject;
                var pkgName = target?.Package?.Name;
                if (string.IsNullOrEmpty(pkgName)) continue;
                try
                {
                    var loaded = g.Provider.LoadPackage(pkgName);
                    referencePackage = pkg.Name;
                    return loaded;
                }
                catch { }
            }
        }
        return null;
    }

    // ---- what a state tree has tasks for -------------------------------------------------------------------------------------------------------

    /// <summary>The state tree a Blueprint plays (its asset's name) and whether it has a task that wanders and a task that patrols.</summary>
    public sealed record TreeKind(string Tree, bool Wander, bool Patrol);

    /// <summary>
    /// What the state tree a Blueprint plays can do: its asset's name, and whether the tree (or a tree one of its states plays) has a wander task and a patrol task.  Null when the
    /// Blueprint plays no tree or the tree cannot be read.  `cache` is kept by the tree's package.
    /// </summary>
    public static TreeKind? TreeKindOf(Game g, UObject cdo, Dictionary<string, TreeKind?> cache)
    {
        var tree = StateTreeOf(g, CdoChain(cdo), out _);
        if (tree == null) return null;
        if (cache.TryGetValue(tree.Name, out var hit)) return hit;
        TreeKind? kind = null;
        try
        {
            var found = TreeTasks(g, tree, new HashSet<string>(), 0);
            if (found != null) kind = new TreeKind(tree.Name.Substring(tree.Name.LastIndexOf('/') + 1), found.Value.Wander, found.Value.Patrol);
        }
        catch { }
        cache[tree.Name] = kind;
        return kind;
    }

    static (bool Wander, bool Patrol)? TreeTasks(Game g, IPackage tree, HashSet<string> seen, int depth)
    {
        if (depth > 4 || !seen.Add(tree.Name)) return (false, false);
        var treeObject = tree.GetExports().FirstOrDefault(x => x.ExportType == "StateTree");
        if (treeObject == null) return null;
        bool wander = false, patrol = false;
        foreach (var node in Container(treeObject.Properties, "Nodes"))
        {
            var task = ClassOf(node, "TaskClass");
            if (task.Length == 0) continue;
            if (task.Contains("Wander", StringComparison.OrdinalIgnoreCase)) wander = true;
            if (task.Contains("Patrol", StringComparison.OrdinalIgnoreCase)) patrol = true;
        }
        // a state may play another tree (a linked asset): its tasks count too
        foreach (var state in StructsOf(treeObject, "States"))
        {
            if (!state.TryGetValue(out FPackageIndex linked, "LinkedAsset") || linked == null || linked.IsNull) continue;
            var name = linked.ResolvedObject?.Package?.Name;
            if (string.IsNullOrEmpty(name)) continue;
            IPackage? other;
            try { other = g.Provider.LoadPackage(name); } catch { return null; }
            if (other == null) return null;
            var sub = TreeTasks(g, other, seen, depth + 1);
            if (sub == null) return null;
            wander |= sub.Value.Wander;
            patrol |= sub.Value.Patrol;
        }
        return (wander, patrol);
    }

    /// <summary>
    /// The package whose state tree reference holds the parameters a Blueprint runs with: the nearest one on the class chain that sets a bag of its own (a Blueprint that only
    /// changes a few parameters keeps the tree its parent names, and the bag is the one it saved).
    /// </summary>
    static string ParametersPackageOf(List<UObject> chain)
    {
        foreach (var c in chain)
        {
            if (c.Owner is not IPackage pkg) continue;
            foreach (var e in pkg.GetExports())
            {
                if (e.ExportType != "StateTreeComponent") continue;
                if (!e.TryGetValue(out FStructFallback reference, "StateTreeRef") || reference == null) continue;
                if (reference.Properties.Any(p => p.Name.Text == "Parameters")) return pkg.Name;
            }
        }
        return "";
    }

    // ---- root motion -----------------------------------------------------------------------------------------------------------------------------

    static IEnumerable<FStructFallback> StructsIn(FStructFallback owner, string name)
    {
        var prop = owner.Properties.FirstOrDefault(x => x.Name.Text == name);
        if (prop?.Tag?.GenericValue is UScriptArray arr)
            foreach (var item in arr.Properties)
                if (item.GenericValue is FScriptStruct ss && ss.StructType is FStructFallback sf) yield return sf;
    }

    /// <summary>The translation keys of the animation's root bone (seconds, cm); null when the animation does not move its root or cannot be read (`why` says which of the two).</summary>
    static List<(float Time, FVector Pos)>? RootTranslation(UAnimSequence seq, out string why)
    {
        why = "";
        if (!(seq.TryGetValue(out bool enabled, "bEnableRootMotion") && enabled)) return null;
        if (seq.CompressedDataStructure is FACLCompressedAnimData acl) return AclRootTranslation(seq, acl, out why);
        if (seq.CompressedDataStructure is FUECompressedAnimData lerp && lerp.KeyEncodingFormat == AnimationKeyFormat.AKF_VariableKeyLerp) return KeyLerpRootTranslation(seq, lerp, out why);
        if (seq.CompressedDataStructure is not FUECompressedAnimData cd || cd.KeyEncodingFormat != AnimationKeyFormat.AKF_PerTrackCompression) { why = "the animation is stored in a form this tool does not read"; return null; }
        int track = -1;
        var map = seq.CompressedTrackToSkeletonMapTable;
        for (int i = 0; i < map.Length; i++) if (map[i].BoneTreeIndex == 0) { track = i; break; }
        if (track < 0 || track * 2 >= cd.CompressedTrackOffsets.Length) { why = "no root bone track"; return null; }
        int offset = cd.CompressedTrackOffsets[track * 2];
        if (offset < 0) return null;   // the root bone keeps its pose: no motion
        var ar = new FByteArchive("animation", cd.CompressedByteStream);
        ar.Position = offset;
        uint packed = ar.Read<uint>();
        var format = (AnimationCompressionFormat)(packed >> 28);
        int mask = (int)((packed >> 24) & 0xF), count = (int)(packed & 0xFFFFFF);
        bool timed = (mask & 8) != 0;
        var mins = FVector.ZeroVector; var ranges = FVector.ZeroVector;
        if (format == AnimationCompressionFormat.ACF_IntervalFixed32NoW)
        {
            if ((mask & 1) != 0) { mins.X = ar.Read<float>(); ranges.X = ar.Read<float>(); }
            if ((mask & 2) != 0) { mins.Y = ar.Read<float>(); ranges.Y = ar.Read<float>(); }
            if ((mask & 4) != 0) { mins.Z = ar.Read<float>(); ranges.Z = ar.Read<float>(); }
        }
        var keys = new FVector[count];
        for (int k = 0; k < count; k++)
        {
            switch (format)
            {
                case AnimationCompressionFormat.ACF_None:
                case AnimationCompressionFormat.ACF_Float96NoW:
                    keys[k] = (mask & 7) != 0 ? new FVector((mask & 1) != 0 ? ar.Read<float>() : 0, (mask & 2) != 0 ? ar.Read<float>() : 0, (mask & 4) != 0 ? ar.Read<float>() : 0) : ar.Read<FVector>();
                    break;
                case AnimationCompressionFormat.ACF_IntervalFixed32NoW:
                    keys[k] = ar.ReadVectorIntervalFixed32(mins, ranges);
                    break;
                case AnimationCompressionFormat.ACF_Fixed48NoW:
                    keys[k] = new FVector((mask & 1) != 0 ? AnimationCompressionUtils.DecodeFixed48_PerTrackComponent(ar.Read<ushort>(), 7) : 0,
                                          (mask & 2) != 0 ? AnimationCompressionUtils.DecodeFixed48_PerTrackComponent(ar.Read<ushort>(), 7) : 0,
                                          (mask & 4) != 0 ? AnimationCompressionUtils.DecodeFixed48_PerTrackComponent(ar.Read<ushort>(), 7) : 0);
                    break;
                case AnimationCompressionFormat.ACF_Identity:
                    keys[k] = FVector.ZeroVector;
                    break;
                default:
                    why = "translation keys in format " + format;
                    return null;
            }
        }
        ar.Position = (ar.Position + 3) & ~3L;
        var frames = new int[count];
        if (timed && count > 1)
        {
            for (int k = 0; k < count; k++) frames[k] = seq.NumFrames < 256 ? ar.Read<byte>() : ar.Read<ushort>();
        }
        else
        {
            for (int k = 0; k < count; k++) frames[k] = k;
        }
        double perFrame = seq.NumFrames > 1 ? seq.SequenceLength / (double)(seq.NumFrames - 1) : 0;
        var list = new List<(float, FVector)>(count);
        for (int k = 0; k < count; k++) list.Add(((float)(frames[k] * perFrame), keys[k]));
        return list;
    }

    /// <summary>The root bone's translation of an animation stored with the Animation Compression Library (Acl.cs): one key for every sample of the stream, at the stream's own rate.</summary>
    static List<(float Time, FVector Pos)>? AclRootTranslation(UAnimSequence seq, FACLCompressedAnimData acl, out string why)
    {
        why = "";
        int track = -1;
        var map = seq.CompressedTrackToSkeletonMapTable;
        for (int i = 0; i < map.Length; i++) if (map[i].BoneTreeIndex == 0) { track = i; break; }
        if (track < 0) { why = "no root bone track"; return null; }
        var samples = Acl.ReadTranslation(acl.CompressedByteStream, track, out float rate, out why);
        if (samples == null) return null;   // (the root keeps its pose when `why` is empty)
        var list = new List<(float, FVector)>(samples.Length);
        for (int k = 0; k < samples.Length; k++) list.Add((k / rate, new FVector(samples[k].X, samples[k].Y, samples[k].Z)));
        return list;
    }

    /// <summary>
    /// The root bone's translation keys of an animation stored as variable key lerp (an older form of the engine): four numbers a track say where its translation keys are, how many
    /// there are, and the same for its rotation keys; the keys are raw floats here, followed by the frame each belongs to (a byte, or two when the animation has 256 frames or more).
    /// Other key formats are not read.
    /// </summary>
    static List<(float Time, FVector Pos)>? KeyLerpRootTranslation(UAnimSequence seq, FUECompressedAnimData cd, out string why)
    {
        why = "";
        int track = -1;
        var map = seq.CompressedTrackToSkeletonMapTable;
        for (int i = 0; i < map.Length; i++) if (map[i].BoneTreeIndex == 0) { track = i; break; }
        if (track < 0 || track * 4 + 3 >= cd.CompressedTrackOffsets.Length) { why = "no root bone track"; return null; }
        int offset = cd.CompressedTrackOffsets[track * 4], count = cd.CompressedTrackOffsets[track * 4 + 1];
        if (offset < 0 || count <= 1) return null;   // the root keeps its pose, or has the one key of a constant: no motion
        if (cd.TranslationCompressionFormat != AnimationCompressionFormat.ACF_None && cd.TranslationCompressionFormat != AnimationCompressionFormat.ACF_Float96NoW) { why = "translation keys in format " + cd.TranslationCompressionFormat; return null; }
        var ar = new FByteArchive("animation", cd.CompressedByteStream);
        ar.Position = offset;
        var keys = new FVector[count];
        for (int k = 0; k < count; k++) keys[k] = new FVector(ar.Read<float>(), ar.Read<float>(), ar.Read<float>());
        ar.Position = (ar.Position + 3) & ~3L;
        double perFrame = seq.NumFrames > 1 ? seq.SequenceLength / (double)(seq.NumFrames - 1) : 0;
        var list = new List<(float, FVector)>(count);
        for (int k = 0; k < count; k++) list.Add(((float)((seq.NumFrames < 256 ? ar.Read<byte>() : ar.Read<ushort>()) * perFrame), keys[k]));
        return list;
    }

    static FVector Interpolate(List<(float Time, FVector Pos)> keys, float time)
    {
        if (time <= keys[0].Time) return keys[0].Pos;
        for (int i = 1; i < keys.Count; i++)
        {
            if (time > keys[i].Time) continue;
            float span = keys[i].Time - keys[i - 1].Time;
            float f = span > 0 ? (time - keys[i - 1].Time) / span : 1f;
            return keys[i - 1].Pos + (keys[i].Pos - keys[i - 1].Pos) * f;
        }
        return keys[^1].Pos;
    }

    /// <summary>
    /// How far a montage moves the creature: the root bone's translation of the animations its first slot track plays, segment after segment, from where the creature stood
    /// when the montage began, in montage time.  A segment travels the animation's root translation between its first and its last animation time (the other way round when its
    /// play rate is negative), and the next segment goes on from where the creature then stands, as the engine adds the root motion of the segments up; a segment whose
    /// animation keeps the root in place adds nothing.  `unreadable` is set when the montage moves the creature in a way this reads wrong or not at all (an animation stored in a
    /// form it does not know, a looping or composite segment, a further slot track that moves the root): the result is empty then and does not mean that the montage stays in place.
    /// </summary>
    static List<(float Time, float X, float Y, float Z)> ReadRootMotion(UObject montage, string name, out bool unreadable)
    {
        unreadable = false;
        var result = new List<(float, float, float, float)>();
        var travelled = FVector.ZeroVector;   // how far the creature has gone from where it began, when the next segment begins
        bool moved = false;                   // an earlier segment has moved it
        bool firstSlot = true;
        foreach (var slot in StructsOf(montage, "SlotAnimTracks"))
        {
            if (!slot.TryGetValue(out FStructFallback track, "AnimTrack") || track == null) continue;
            bool carries = firstSlot;   // the engine takes a montage's root motion from its first slot track only
            firstSlot = false;
            foreach (var seg in StructsIn(track, "AnimSegments"))
            {
                if (!seg.TryGetValue(out FPackageIndex reference, "AnimReference") || reference == null || reference.IsNull) continue;
                var resolved = Lv.Resolve(reference);
                if (!carries)
                {
                    // a further slot track: nothing of it is read, but one that moves the root would leave a travel missing
                    if (resolved is UAnimSequence further && further.TryGetValue(out bool furtherMoves, "bEnableRootMotion") && furtherMoves) unreadable = true;
                    else if (resolved != null && resolved is not UAnimSequence) unreadable = true;
                    continue;
                }
                float start = seg.TryGetValue(out float s, "AnimStartTime") ? s : 0f, end = seg.TryGetValue(out float en, "AnimEndTime") ? en : 0f;
                float signedRate = seg.TryGetValue(out float r, "AnimPlayRate") && r != 0f ? r : 1f;
                float rate = Math.Abs(signedRate);
                float begins = seg.TryGetValue(out float sp, "StartPos") ? sp : 0f;   // where the segment begins in the montage
                int loops = IntOf(seg, "LoopingCount", 1);
                if (resolved is not UAnimSequence sequence)
                {
                    if (resolved != null) unreadable = true;   // (an animation of another kind)
                    continue;
                }
                if (loops != 1)
                {
                    if (sequence.TryGetValue(out bool loopMoves, "bEnableRootMotion") && loopMoves) unreadable = true;
                    continue;
                }
                var keys = RootTranslation(sequence, out string why);
                if (keys == null || keys.Count == 0)
                {
                    if (why.Length > 0)
                    {
                        Console.Error.WriteLine($"root motion of {name}: {why}");
                        unreadable = true;
                    }
                    continue;
                }
                if (!(end > start)) continue;
                // the animation times the segment plays, in the order it plays them: the keys between its first and its last time
                var times = new List<float> { start };
                foreach (var k in keys) if (k.Time > start && k.Time < end) times.Add(k.Time);
                times.Add(end);
                if (signedRate < 0f) times.Reverse();
                float from = times[0];
                var origin = Interpolate(keys, from);
                var samples = new List<(float Time, FVector Pos)>();
                foreach (float at in times)
                {
                    var d = Interpolate(keys, at) - origin;
                    float elapsed = signedRate < 0f ? (from - at) / rate : (at - from) / rate;
                    samples.Add((begins + elapsed, d));
                }
                float most = samples.Max(x => Math.Max(Math.Abs(x.Pos.X), Math.Max(Math.Abs(x.Pos.Y), Math.Abs(x.Pos.Z))));
                if (most < 1f) continue;
                foreach (var (time, d) in samples)
                {
                    var p = moved ? travelled + d : d;
                    if (result.Count > 0)
                    {
                        var last = result[^1];
                        if (time < last.Item1) { unreadable = true; break; }   // (segments that overlap in the montage)
                        if (time == last.Item1 && p.X == last.Item2 && p.Y == last.Item3 && p.Z == last.Item4) continue;   // (where the segment before ended)
                    }
                    result.Add((time, p.X, p.Y, p.Z));
                }
                travelled = moved ? travelled + samples[^1].Pos : samples[^1].Pos;
                moved = true;
            }
        }
        if (unreadable) return new List<(float, float, float, float)>();
        return result;
    }

    // ---- the state tree --------------------------------------------------------------------------------------------------------------------------

    static FStructFallback[] Container(List<FPropertyTag> props, string name)
    {
        var prop = props.FirstOrDefault(x => x.Name.Text == name);
        if (prop?.Tag?.GenericValue is not FScriptStruct ss) return Array.Empty<FStructFallback>();
        if (ss.StructType is FInstancedStructContainer c) return c.Structs ?? Array.Empty<FStructFallback>();
        return Array.Empty<FStructFallback>();
    }

    static FStructFallback[] InstanceStructs(UObject tree, string name)
    {
        var prop = tree.Properties.FirstOrDefault(x => x.Name.Text == name);
        if (prop?.Tag?.GenericValue is not FScriptStruct ss || ss.StructType is not FStateTreeInstanceData data || data.Data == null) return Array.Empty<FStructFallback>();
        return Container(data.Data.Properties, "InstanceStructs");
    }

    static int IntOf(FStructFallback? s, string name, int fallback = -1)
    {
        if (s == null) return fallback;
        if (s.TryGetValue(out int i, name)) return i;
        if (s.TryGetValue(out ushort u, name)) return u;
        if (s.TryGetValue(out byte by, name)) return by;
        if (s.TryGetValue(out short sh, name)) return sh;
        if (s.TryGetValue(out uint ui, name)) return (int)ui;
        if (s.TryGetValue(out sbyte sb, name)) return sb;
        return fallback;
    }

    static string ClassOf(FStructFallback node, string property) => node.TryGetValue(out FPackageIndex idx, property) && idx != null && !idx.IsNull ? idx.Name : "";

    /// <summary>The object a node's template index points at in the tree's instance data (null for a node that keeps its settings in plain structs).</summary>
    static UObject? InstanceOf(FStructFallback node, FStructFallback[] instances)
    {
        if (!node.TryGetValue(out FStructFallback at, "InstanceTemplateIndex")) return null;
        int i = IntOf(at, "Value");
        if (i < 0 || i >= instances.Length || instances[i] == null) return null;
        return instances[i].TryGetValue(out FPackageIndex obj, "InstanceObject") && obj != null && !obj.IsNull ? Lv.Resolve(obj) : null;
    }

    static string NameOf(UObject o, string property) => o.TryGetValue(out FName n, property) ? n.Text : o.TryGetValue(out string s, property) ? s : "";

    /// <summary>A task's cooldown in seconds: the value of the tree parameter it is bound to when it is bound to one that has a value, else its own setting (0 when it has none).</summary>
    static float CooldownOf(TreeInfo info, FStructFallback node, UObject task, Dictionary<string, object> prm)
    {
        if (BindingsOf(info, node).TryGetValue("Cooldown", out var source) && source.Kind == "Parameter" && prm.TryGetValue(source.Path, out var value) && NumberOf(value) is { } seconds) return (float)seconds;
        return task.TryGetValue(out float own, "Cooldown") ? own : 0f;
    }

    /// <summary>
    /// The montages whose dash the world plays: the ones the four raids use (Raven Raid 6064628816510976000, Hawk Raid 6064633651089309761, Stone Hawk Raid 6064633651095208002, Greenbill Tukana Raid
    /// 6064633485974241339) and the four blinks of the Ocular (Close 6064631370196451529, Far A 6064631363908143595, Far B 6064631370196254920, Far C 6064631370195992775).  The game's other dashes are played
    /// in later slices, one creature family at a time; every other montage keeps an empty `dashes` cell.  The value says how the world plays the dash: `true` is the way the game's own movement does (the
    /// Ocular's: the creature goes to the target's place plus the state's offset in the target's frame, stops where its body meets that place's body, and the bodies in its way do not stop it; the cell
    /// carries the offset and a 1 for it), `false` is the raids' older rule (it goes to within `arrive` of the target, and the bodies in its way stop it; the cell has no more than seven fields).
    /// </summary>
    static readonly Dictionary<string, bool> DashMontages = new(StringComparer.Ordinal)
    {
        ["/Game/DesignAssets/Population/NPC/Beast/Bird/Raven/AbilityMontages/Raven_Atck_Corvid_Raid_Montage.Raven_Atck_Corvid_Raid_Montage"] = false,
        ["/Game/DesignAssets/Population/NPC/Beast/Bird/Raven/GreenbillTukana/AbilityMontages/GreenbillTukana_TukanosRaid.GreenbillTukana_TukanosRaid"] = false,
        ["/Game/DesignAssets/Population/NPC/Monster/Aberration/Beholder/Ocular/AbilityMontages/Ocular_Blink_Close.Ocular_Blink_Close"] = true,
        ["/Game/DesignAssets/Population/NPC/Monster/Aberration/Beholder/Ocular/AbilityMontages/Ocular_Blink_FarA.Ocular_Blink_FarA"] = true,
        ["/Game/DesignAssets/Population/NPC/Monster/Aberration/Beholder/Ocular/AbilityMontages/Ocular_Blink_FarB.Ocular_Blink_FarB"] = true,
        ["/Game/DesignAssets/Population/NPC/Monster/Aberration/Beholder/Ocular/AbilityMontages/Ocular_Blink_FarC.Ocular_Blink_FarC"] = true,
    };

    /// <summary>
    /// Abilities the world cannot play yet.  A creature's tree skips them, as it skips a task with a condition the table cannot say, instead of landing them as hits nothing shows; the text says what
    /// each one waits for.  (The fire mage's three moves, its Flame Burst, Flame Throw and Flame Ring, are played now and no longer wait; the mushrooms' Launch is a montage with no hit notify, which would land as a hit nothing shows once the tree's clock lets the creature use it; the raven's retreat, a flap back along the ground followed by an orbit, is played now and no longer waits.  The Skeletons' Rib Toss and the Fire Skeletons' Searing Rib Toss, throws whose montage makes the projectile with a spawn notify and lets it go with a fire notify that names no key of its own, are played now and no longer wait: the fire takes the key of the projectile that waits (FireKeys.cs).  An alert move, a cast that only shows, is played with nothing done: the ones whose whole point is a change the world cannot
    /// make wait as well: a change of form, a spawn, a picked-up prop.  The Ocular's four blinks, a dash to a place at the target's side, are played now and no longer wait (a blink row the tree holds behind a condition the tables cannot say stays held with that condition's own reason).  The Skin Walker's Revitalization, a heal that the tick hit of its own effect carries, is played now and no longer waits; so do the Hoarder's opening and closing and the Animated Armor's return to normal mode, the changes of form that only set what the clients see and swap an effect: the Sklarisha's transform, a spawn, still waits.  The Frost Spiders' Spawn Spiderlings, a hit on the spider itself whose effect brings two creatures into the world (its SpawnNPCsIds), is played now and no longer waits (the rare Ysshokk's tree has it on; the common Frost Spider's tree switches it off): the world brings the creatures (CombatWorld, combat/combat_summons.inc); the other summons wait as before.)
    /// </summary>
    static readonly Dictionary<long, string> Waiting = new()
    {
        [6064631913484518364] = "waits for a hit notify in its montage (Mycellette Launch)",
        [6064630045035528536] = "waits for a hit notify in its montage (Mycellion Kid Launch)",
        [6064629664340312070] = "waits for a hit notify in its montage (Goblin Headbutt)",
        [6064629665039909073] = "waits for a hit notify in its montage (Goblin Stationary Headbutt)",
        [6064629143937482752] = "waits for creatures that pick up props (Cyclops Shaman Tree Pickup)",
        [6064631081206547392] = "waits for creatures that slip away (Skeleton Reaper Shadowslip)",
        [6064632699434172492] = "waits for a hit notify in its montage (Minotaur Berserker Rage Strike)",
        [6064633497420103691] = "waits for a hit notify in its montage (Coal Golem Coal Breath)",
        [6064633763405692941] = "waits for a hit notify in its montage (Warbeast Earthshaking Low)",
        [6064632138952998940] = "waits for a hit notify in its montage (Bandit Musician Sinister Lullaby)",
        // the fight moves whose whole point is a change the world cannot make and that are no show: a potion's or a self-buff's stat change, a shift, a form change, a raise, a
        // phase change, a storm, a spawn (the world holds them rather than playing their montage with nothing done)
        [6064634291469090816] = "waits for a creature's own stat buff (Ancient Foot Soldier Foresight)",
        [6064634372139778051] = "waits for creatures that spawn others (Ancient Lord Reinforce)",
        [6064631629762658910] = "waits for a potion's stat change (Bandit Aerialist Celerity Potion)",
        [6064629285876072618] = "waits for a potion's stat change (Bandit Physical Potion)",
        [6064633259488051201] = "waits for a potion's stat change (Bandit Pirate Archer Grog)",
        [6064633225601286146] = "waits for creatures that raise the dead (Birdperson Raise From Dead)",
        [6064633181838114851] = "waits for a creature that shifts (Birdperson Shift Left)",
        [6064633181861183524] = "waits for a creature that shifts (Birdperson Shift Right)",
        [6064633334669901824] = "waits for creatures that spawn others (BogBrute MudSummon)",
        [6064633589426749440] = "waits for a creature's own ability effects (ClayDunzenkell Fortify)",
        [6064633174318645252] = "waits for a creature's own ability effects (Crab Retract)",
        [6064630054967312384] = "waits for creatures that dash (Crocodile Dash)",
        [6064632626846370784] = "waits for a creature's own ability effects (Dunir Tank Fortify)",
        [6064632626856791010] = "waits for a creature's own ability effects (Dunir Tank Scorch)",
        [6064631522220965889] = "waits for a creature's state (Elder Dragon Flame Absorption)",
        [6064630989763117060] = "waits for creatures that call a storm (Elder Dragon Ice Storm)",
        [6064631885199835137] = "waits for a creature's phase change (Elder Dragon Phase Transition Roar)",
        [6064633259732369441] = "waits for a creature's own effect (Flangler Blinding Lure)",
        [6064633493570125825] = "waits for creatures that spawn others (Ooze Magma Spawn Oozling)",
        [6064633690077265924] = "waits for a creature's own stat buff (Pitchfire Raider Blood Pitch)",
        [6064633136201925582] = "waits for creatures that change form (Sklarisha Nymph Transform Bury)",
        [6064634177167294464] = "waits for a creature that shifts (Withered Combatant Shift Forward)",
    };

    /// <summary>The Hoarder's abilities that open and close the chest: the ones its Recovery states play (the other states that play them, its opening and its closing on a broken leash, are played).</summary>
    static readonly HashSet<long> RecoveryForms = new() { 6064628782404599808, 6064628782410760193, 6064628782444380162, 6064628894441930752 };

    /// <summary>How near its target a creature's approach brings it: the arrival distance of the move-to-target task of a state directly below the Combat state on `path`; -1 when there is none.</summary>
    static float ArrivalOf(TreeInfo info, List<int> path)
    {
        int combat = path.FindIndex(p => string.Equals(TextOf(info.States[p], "Name"), "Combat", StringComparison.OrdinalIgnoreCase));
        if (combat < 0) return -1f;
        int combatState = path[combat];
        for (int si = 0; si < info.States.Length; si++)
        {
            if (!(info.States[si].TryGetValue(out FStructFallback par, "Parent") && IntOf(par, "Index") == combatState)) continue;
            if (info.States[si].TryGetValue(out bool stateEnabled, "bEnabled") && !stateEnabled) continue;
            int tb = IntOf(info.States[si], "TasksBegin", 0), tn = IntOf(info.States[si], "TasksNum", 0);
            for (int k = tb; k < tb + tn && k < info.Nodes.Length; k++)
            {
                if (info.Nodes[k] == null || ClassOf(info.Nodes[k], "TaskClass") != "AoCSTT_MoveToTarget") continue;
                if (info.Nodes[k].TryGetValue(out bool taskEnabled, "bTaskEnabled") && !taskEnabled) continue;
                var task = InstanceOf(info.Nodes[k], info.Defaults);
                if (task != null && NumberOf(task.Properties.FirstOrDefault(p => p.Name.Text == "ArrivalDistance")?.Tag?.GenericValue) is { } distance && distance > 0) return (float)distance;
            }
        }
        return -1f;
    }

    // ---- the turn that runs with an ability ---------------------------------------------------------------------------------------------------

    /// <summary>A Rotate To task that turns the creature towards an actor: degrees a second (-1: the creature's own rate), seconds (0: until the ability is over), and whom it turns to ("": the creature's
    /// target of the fight, "cast": the creature the ability is cast on).</summary>
    sealed record Turn(float Speed, float Duration, string Target);

    /// <summary>The turn the tree gives an ability in one case; `Known` is false when what the tree does there is not something this tool says.</summary>
    readonly record struct TurnPick(bool Known, Turn? Turn);

    /// <summary>
    /// Whether a Rotate To task is a turn towards an actor.  The game turns the creature towards its target actor's place for RotateToTarget and for RotateToTargetRestrictive alike (`restrictive`: the
    /// second kind counts too); RotateToLocation turns towards a place the task's location expression gives, and None turns nothing: those are left out.  A task that sets no type is read as the plain
    /// turn, as it always was.
    /// </summary>
    static bool TurnsToActor(UObject task, bool restrictive)
    {
        string type = EnumOf(task, "RotationType");
        return type.Length == 0 || type == "RotateToTarget" || (restrictive && type == "RotateToTargetRestrictive");
    }

    /// <summary>
    /// Whom a Rotate To task turns the creature towards: "" for the creature's target of the fight (the task's target is the tree's primary target), "cast" for the creature the ability is cast on (the task names
    /// the blackboard variable the Use Ability task's own target reads, or takes the Use Ability task's own target when that is not the primary target).  Null when the tree names it in another way.
    /// </summary>
    static string? TurnTarget(TreeInfo info, FStructFallback rotateNode, UObject task, FStructFallback useNode, int abilityState)
    {
        string expression = (ExpressionOf(task, "TargetExpression") ?? "").Trim();
        string useVariable = ReadBlackboard(info, useNode);
        if (expression.Length > 0)
        {
            var named = BlackboardTarget.Match(expression);
            return named.Success && useVariable.Length > 0 && named.Groups[1].Value == useVariable ? "cast" : null;
        }
        if (!BindingsOf(info, rotateNode).TryGetValue("StoredTarget", out var bound)) return null;
        if (IsPrimaryTarget(bound)) return "";
        if (bound.Kind == "Task" && bound.Class == "AoCSTT_UseAbility" && bound.Path == "StoredTarget" && bound.State == abilityState)
        {
            if (BindingsOf(info, useNode).TryGetValue("StoredTarget", out var own) && IsPrimaryTarget(own)) return "";
            return useVariable.Length > 0 ? "cast" : null;
        }
        return null;
    }

    /// <summary>
    /// The deepest Rotate To task (a turn towards an actor) of the given states, which are listed from the root down: the one that runs last turns the creature last, so it names the turning.  `strict` is for
    /// the states below the ability's: a task whose target is not said leaves the turn unknown, where a task in or above the ability's state keeps counting as a turn towards the creature's target of the fight.
    /// </summary>
    static TurnPick TurnIn(TreeInfo info, IEnumerable<int> states, int use, int abilityState, bool strict, bool restrictive)
    {
        Turn? turn = null;
        foreach (int s in states)
        {
            int tb = IntOf(info.States[s], "TasksBegin", 0), tn = IntOf(info.States[s], "TasksNum", 0);
            for (int j = tb; j < tb + tn && j < info.Nodes.Length; j++)
            {
                var node = info.Nodes[j];
                if (j == use || node == null || !string.Equals(ClassOf(node, "TaskClass"), "AocSTT_RotateTo", StringComparison.OrdinalIgnoreCase)) continue;
                if (node.TryGetValue(out bool enabled, "bTaskEnabled") && !enabled) continue;
                var task = InstanceOf(node, info.Defaults);
                if (task == null || !TurnsToActor(task, restrictive)) continue;
                string? target = TurnTarget(info, node, task, info.Nodes[use], abilityState);
                if (target == null)
                {
                    if (strict) return new TurnPick(false, null);
                    target = "";
                }
                turn = new Turn(task.TryGetValue(out float speed, "RotationSpeed") ? speed : -1f, task.TryGetValue(out float duration, "RotationDuration") ? duration : 0f, target);
            }
        }
        return new TurnPick(true, turn);
    }

    /// <summary>The expression a condition of class AoCSTC_EvaluateExpression tests (its ExpressionToEvaluate); null when it has none.</summary>
    static string? ConditionExpression(TreeInfo info, FStructFallback node)
    {
        InstanceData(node, info.Shared, out var obj, out _);
        var holder = obj?.Properties.FirstOrDefault(x => x.Name.Text == "ExpressionToEvaluate")?.Tag?.GenericValue is FScriptStruct es ? es.StructType as FStructFallback : null;
        return holder != null && holder.TryGetValue(out string expression, "Expression") ? expression : null;
    }

    /// <summary>The enter condition of a turn that the trees put on it: the creature a blackboard variable names is not the creature itself ("GetBlackboardGuid(GetSource(),"Heal Target") != GetSource()").</summary>
    static readonly Regex NotSelfCondition = new(@"^\s*GetBlackboardGuid\(\s*GetSource\(\)\s*,\s*""([^""]*)""\s*\)\s*!=\s*GetSource\(\)\s*;?\s*$", RegexOptions.CultureInvariant);

    /// <summary>
    /// Whether a state's enter conditions hold, with the creature the ability is cast on being the creature itself (`selfCast`) or not: 1 they hold, 0 they do not, -1 not said.  The conditions
    /// the table says are "forced true or false" and the one that asks whether the variable the Use Ability task's target reads is not the creature itself; any other condition, an `Or` or a bracket is not said.
    /// </summary>
    static int EnterHolds(TreeInfo info, int state, string useVariable, bool selfCast)
    {
        int begin = IntOf(info.States[state], "EnterConditionsBegin", 0), count = IntOf(info.States[state], "EnterConditionsNum", 0);
        bool anyFalse = false, anyUnknown = false;
        for (int c = begin; c < begin + count && c < info.Nodes.Length; c++)
        {
            var node = info.Nodes[c];
            if (node == null || (c > begin && TextOf(node, "Operand") != "And") || IntOf(node, "DeltaIndent", 0) != 0) return -1;
            string mode = TextOf(node, "EvaluationMode");
            if (mode == "ForcedTrue") continue;
            if (mode == "ForcedFalse") { anyFalse = true; continue; }
            var asked = ClassOf(node, "ConditionClass") == "AoCSTC_EvaluateExpression" && useVariable.Length > 0 && ConditionExpression(info, node) is { } text ? NotSelfCondition.Match(text) : null;
            if (asked == null || !asked.Success || asked.Groups[1].Value != useVariable) anyUnknown = true;
            else if (selfCast) anyFalse = true;
        }
        return anyFalse ? 0 : anyUnknown ? -1 : 1;
    }

    /// <summary>
    /// The turn that the child states below `state` add, when the tree enters `state`: the tree enters the first child, in its order, whose enter conditions hold (a state's children are tried in order), and
    /// the Rotate To task of that child (or of the one it enters in turn) turns the creature.  Where a condition is not said, every child it could leave to is possible, up to the first that holds for sure,
    /// and the turn counts when it is the same in each of them.  A child the tree reaches only later, by a transition when a state before it is done, is not entered with the ability and is not looked at.
    /// </summary>
    static TurnPick ChildTurn(TreeInfo info, int state, int use, int abilityState, string useVariable, bool selfCast, int depth)
    {
        var children = new List<int>();
        for (int c = IntOf(info.States[state], "ChildrenBegin", 0); c < IntOf(info.States[state], "ChildrenEnd", 0) && c < info.States.Length; c++)
        {
            if (!(info.States[c].TryGetValue(out FStructFallback parent, "Parent") && IntOf(parent, "Index") == state)) continue;
            if (info.States[c].TryGetValue(out bool enabled, "bEnabled") && !enabled) continue;   // (a state the designers switched off is never entered)
            children.Add(c);
        }
        if (children.Count == 0) return new TurnPick(true, null);
        string selection = TextOf(info.States[state], "SelectionBehavior");
        if (selection == "TryEnterState") return new TurnPick(true, null);
        if (selection.Length > 0 && selection != "TrySelectChildrenInOrder") return new TurnPick(false, null);   // (a random or scored choice among the children)
        if (depth > 6) return new TurnPick(false, null);
        var possible = new List<int>();
        foreach (int c in children)
        {
            int holds = EnterHolds(info, c, useVariable, selfCast);
            if (holds == 0) continue;
            possible.Add(c);
            if (holds == 1) break;
        }
        Turn? result = null;
        bool first = true;
        foreach (int c in possible)
        {
            if (TextOf(info.States[c], "Type") != "State") return new TurnPick(false, null);   // (a linked asset or a subtree plays tasks this tool does not read here)
            var own = TurnIn(info, new[] { c }, use, abilityState, strict: true, restrictive: true);
            if (!own.Known) return own;
            var below = ChildTurn(info, c, use, abilityState, useVariable, selfCast, depth + 1);
            if (!below.Known) return below;
            Turn? turn = below.Turn ?? own.Turn;
            if (first) result = turn;
            else if (!Equals(result, turn)) return new TurnPick(false, null);
            first = false;
        }
        return new TurnPick(true, result);
    }

    /// <summary>
    /// Sets the row's turn: the Rotate To task that runs with the use-ability task `use` of state `si`, in its state, in a state above it or in the child the tree enters with it (the deepest one
    /// names the turning).  The turn of the child may depend on whether the creature the ability is cast on is the creature itself; it then counts as "not_self" when the creature that is its own
    /// target has no turn of its own to keep.  A turn the tree decides in a way this tool does not say leaves the row with the turn of its own state and the states above it, as before.
    /// </summary>
    static void SetTurn(TreeInfo info, List<int> path, int si, int use, AbilityRow row)
    {
        // (a state whose way down has a plain turn keeps it, as the table has always said it: the turns that run together are not merged, so a restrictive one beside it adds nothing)
        Turn? above = TurnIn(info, path, use, si, strict: false, restrictive: false).Turn ?? TurnIn(info, path, use, si, strict: false, restrictive: true).Turn, turn = above;
        string variable = ReadBlackboard(info, info.Nodes[use]);
        var other = ChildTurn(info, si, use, si, variable, selfCast: false, 0);
        var itself = ChildTurn(info, si, use, si, variable, selfCast: true, 0);
        if (other.Known && itself.Known)
        {
            Turn? whenOther = other.Turn ?? above, whenSelf = itself.Turn ?? above;
            if (Equals(whenOther, whenSelf)) turn = whenOther;
            else if (whenSelf == null && whenOther != null)
            {
                turn = whenOther;
                row.RotateIf = "not_self";
            }
        }
        if (turn == null) return;
        row.Rotate = F(turn.Speed) + ":" + F(turn.Duration);
        row.RotateTarget = turn.Target;
    }

    /// <summary>
    /// The use-ability tasks of a state tree with the conditions of the states they sit in (the state's own and every parent's, as the creature checks them on the way down).
    /// `prm` holds the values of the tree's parameters for the creature the rows are made for.
    /// </summary>
    public static List<AbilityRow> UseAbilityRows(UObject tree, Dictionary<string, object> prm)
    {
        var rows = new List<AbilityRow>();
        var info = LoadTree(tree);
        var states = info.States;
        var nodes = info.Nodes;
        var taskData = info.Defaults;
        // the changes of form the world plays are the Hoarder's and the Animated Armor Blaster's (see FormTrees); every other tree keeps its form tasks to itself
        bool formTree = FormTrees.Contains(tree.Name);
        string spawnForms = formTree ? SpawnFormsOf(info) : "";
        for (int si = 0; si < states.Length; si++)
        {
            int tasksBegin = IntOf(states[si], "TasksBegin", 0), tasksNum = IntOf(states[si], "TasksNum", 0);
            for (int k = tasksBegin; k < tasksBegin + tasksNum && k < nodes.Length; k++)
            {
                if (nodes[k] == null || ClassOf(nodes[k], "TaskClass") != "AoCSTT_UseAbility") continue;
                if (nodes[k].TryGetValue(out bool taskEnabled, "bTaskEnabled") && !taskEnabled) continue;
                var t = InstanceOf(nodes[k], taskData);
                if (t == null || !t.TryGetValue(out FStructFallback id, "AbilityId") || id == null || GuidOf(id) == 0) continue;
                var row = new AbilityRow { Ability = GuidOf(id), Order = si, Task = NameOf(t, "TaskIdentifier") };
                // (a cooldown the tree binds to one of its parameters is that parameter's value for this creature)
                row.Cooldown = CooldownOf(info, nodes[k], t, prm);
                row.StopMovement = t.TryGetValue(out bool sm, "bShouldStopMovement") && sm;
                // the state and every state above it, from the root down
                var path = new List<int>();
                for (int p = si, guard = 0; p >= 0 && p < states.Length && guard < 64; guard++)
                {
                    path.Insert(0, p);
                    p = states[p].TryGetValue(out FStructFallback par, "Parent") ? IntOf(par, "Index") : -1;
                }
                // a state the designers switched off is never entered, nor is anything below it
                if (path.Any(ps => states[ps].TryGetValue(out bool enabled, "bEnabled") && !enabled)) continue;
                row.Fight = InFight(info, path);
                // the cooldowns that the tasks of these states start when the creature takes the task
                var starts = new List<string>();
                foreach (int ps in path)
                {
                    int tb = IntOf(states[ps], "TasksBegin", 0), tn = IntOf(states[ps], "TasksNum", 0);
                    for (int j = tb; j < tb + tn && j < nodes.Length; j++)
                    {
                        if (j == k || nodes[j] == null) continue;
                        if (nodes[j].TryGetValue(out bool otherEnabled, "bTaskEnabled") && !otherEnabled) continue;
                        var other = InstanceOf(nodes[j], taskData);
                        if (other == null) continue;
                        string identifier = NameOf(other, "TaskIdentifier");
                        float seconds = CooldownOf(info, nodes[j], other, prm);
                        if (identifier.Length > 0 && seconds > 0f && identifier != row.Task && !identifier.Contains(';') && !identifier.Contains('=')) starts.Add(identifier + "=" + F(seconds));
                    }
                }
                // the timers of the tree that the task's completion empties (a state on its way down moves on, when it is done, to a state that consumes their charge): they run as cooldowns from there
                if (row.Fight)
                {
                    foreach (var (accumulator, low, high) in ConsumedAfter(info, path))
                    {
                        string entry = "acc." + accumulator + "=" + (low == high ? Num(low) : Num(low) + "~" + Num(high));
                        if (!starts.Contains(entry)) starts.Add(entry);
                    }
                    row.Arrival = ArrivalOf(info, path);
                }
                row.Starts = string.Join(";", starts.Distinct());
                SetTurn(info, path, si, k, row);
                var why = new SortedSet<string>(StringComparer.Ordinal);
                PathConditions(info, path, prm, row, why, out bool off);
                if (Waiting.TryGetValue(row.Ability, out var waits))
                {
                    row.Unknown = true;
                    why.Add(waits);
                }
                // the changes of form the tree makes with the ability, and the place of an ability the tree plays on a broken leash
                row.Forms = formTree ? FormsOf(info, path, si) : "";
                row.Leash = row.Forms.Length > 0 ? LeashOf(info, path) : "";
                row.SpawnForms = spawnForms;
                // The Hoarder's closing up in the middle of a fight (its Recovery states) is a run of states the tree chains by a wait and by its health: it closes, waits five seconds or until it has mended, opens and
                // backs away.  The tables say no such run, so its closes and opens stay held: a close that nothing opens again would leave a chest shut while it fights.
                if (RecoveryForms.Contains(row.Ability) && path.Any(ps => string.Equals(TextOf(states[ps], "Name"), "Recovery", StringComparison.OrdinalIgnoreCase)))
                {
                    row.Unknown = true;
                    why.Add("waits for creatures that close up to recover and open again (Hoarder Recovery)");
                }
                // a utility-score selector's winner is the task's target when the task reads the selector's blackboard; the atom says which (the reader's own Get BBCharacter
                // task of that name feeding the Use Ability's StoredTarget)
                if (row.Conds.Contains("pick(", StringComparison.Ordinal)) row.Conds = FixPickUses(row.Conds, ReadBlackboard(info, nodes[k]));
                row.Why = row.Unknown ? string.Join(",", why) : off ? "off" : "";
                rows.Add(row);
            }
        }
        LinkStateGroups(rows);
        LinkSequences(rows);
        return rows;
    }

    /// <summary>
    /// Whether a task waits on a cooldown: by its own name, a gate, or a condition that asks for it (<c>cd(x)</c>).
    /// </summary>
    static bool WaitsOn(AbilityRow t, string name) {
        if (t.Task.Length > 0 && t.Task == name) return true;
        foreach (string gate in t.Gates.Split(';'))
            if (gate == name) return true;
        return t.Waits.Contains(name);
    }

    /// <summary>
    /// The state after a state that plays the same task without a timer: the tree enters it next, and its timer is the move's (the goblin shamans' Rally and the aura after it, the
    /// Withered Shambler's fallback Maw).  The untimed task starts that timer too, so the pair plays in the tree's order and the timer holds both back afterwards; the timed task's
    /// ability is the untimed one's next move (never the same move: a chain to itself would play it twice).  A pair the rows already link (the untimed task starts a cooldown the timed one waits on) is left as it is.
    /// </summary>
    static void LinkStateGroups(List<AbilityRow> rows) {
        for (int i = 0; i < rows.Count; i++) {
            AbilityRow a = rows[i];
            if (!a.Fight || a.Unknown || a.Why == "off" || a.Task.Length == 0 || a.Cooldown > 0f) continue;
            for (int j = 0; j < rows.Count; j++) {
                AbilityRow b = rows[j];
                if (j == i || !b.Fight || b.Why == "off" || b.Task != a.Task || !(b.Cooldown > 0f)) continue;
                if (!WaitsOn(a, b.Task)) continue;
                bool linked = false;
                foreach (string entry in a.Starts.Split(';')) {
                    int eq = entry.IndexOf('=');
                    string name = eq > 0 ? entry.Substring(0, eq) : entry;
                    if (name.Length > 0 && WaitsOn(b, name)) linked = true;
                }
                if (linked) continue;
                string own = b.Task + "=" + F(b.Cooldown);
                a.Starts = a.Starts.Length == 0 ? own : a.Starts + ";" + own;
                if (!b.Unknown && b.Order > a.Order && b.Ability != a.Ability && !a.Next.Contains(b.Ability)) a.Next.Add(b.Ability);
                break;
            }
        }
    }

    /// <summary>
    /// The sequences of a tree: a task A that starts a cooldown X, and a later fight task B of the same tree that waits on X (its task is X, its gates hold X, or its conditions wait on
    /// <c>cd(X)</c>).  A cooldown a large part of the tree starts or waits on is a shared gate (a global attack cooldown), not a sequence's readying, so only a cooldown started by at most
    /// three fight tasks of the tree and waited on by at most four is kept (a task the tree switches off does not count).  A's `next` is the ability of every such B in tree order; the world
    /// plays the first whose own conditions hold, and a held one (unknown) is not played.
    /// </summary>
    static void LinkSequences(List<AbilityRow> rows)
    {
        var starts = new Dictionary<string, HashSet<int>>(StringComparer.Ordinal);
        var waits = new Dictionary<string, HashSet<int>>(StringComparer.Ordinal);
        var own = new List<List<string>>(rows.Count);
        var waiting = new List<List<string>>(rows.Count);
        for (int i = 0; i < rows.Count; i++)
        {
            var s = new List<string>();
            foreach (var entry in rows[i].Starts.Split(';'))
            {
                int eq = entry.IndexOf('=');
                string name = eq > 0 ? entry.Substring(0, eq) : entry;
                if (name.Length > 0) s.Add(name);
            }
            if (rows[i].Task.Length > 0 && rows[i].Cooldown > 0) s.Add(rows[i].Task);
            var w = new List<string>(rows[i].Waits);
            foreach (var gate in rows[i].Gates.Split(';')) if (gate.Length > 0) w.Add(gate);
            if (rows[i].Task.Length > 0) w.Add(rows[i].Task);
            own.Add(s);
            waiting.Add(w);
            if (!rows[i].Fight || (!rows[i].Unknown && rows[i].Why == "off")) continue;   // (the sequences are the fight's, and a task the tree switches off neither readies nor waits)
            foreach (string name in s.Distinct())
            {
                if (!starts.TryGetValue(name, out var set)) starts[name] = set = new HashSet<int>();
                set.Add(i);
            }
            foreach (string name in w.Distinct())
            {
                if (!waits.TryGetValue(name, out var set)) waits[name] = set = new HashSet<int>();
                set.Add(i);
            }
        }
        for (int i = 0; i < rows.Count; i++)
        {
            if (!rows[i].Fight || (!rows[i].Unknown && rows[i].Why == "off")) continue;
            foreach (string name in own[i].Distinct())
            {
                if (!starts.TryGetValue(name, out var started) || !waits.TryGetValue(name, out var waited)) continue;
                if (started.Count > 3 || waited.Count > 4) continue;
                for (int j = 0; j < rows.Count; j++)
                {
                    if (j == i || !rows[j].Fight || (!rows[j].Unknown && rows[j].Why == "off") || rows[j].Ability == rows[i].Ability || rows[j].Order <= rows[i].Order) continue;
                    if (!waiting[j].Contains(name)) continue;
                    if (!rows[i].Next.Contains(rows[j].Ability)) rows[i].Next.Add(rows[j].Ability);
                }
            }
        }
    }

    /// <summary>
    /// A velocity-to-location notify state's settings: how it finds its place ("absolute", "relative", "relative_target" or "relative_clicked": the enum's name without its prefix; a property the asset does not
    /// save is at its default, which for the type is "absolute"), whether it covers the way in the state's own time (`constant`) instead of at `speed`, how near the place it counts as there (`ArrivedDist`: the game's
    /// movement only flags the arrival with it, and with the state's `MinArrivedDist`, which no movement code reads, so that one is not carried), whether it faces it, and the offset of its `Location`.
    /// </summary>
    static (float Start, float End, float Speed, float Arrive, string Type, bool Constant, bool LookAt, float X, float Y, float Z, bool Contact) DashOf(UObject state, float start, float end)
    {
        string type = "absolute";
        float speed = 0f, arrive = 0f, x = 0f, y = 0f, z = 0f;
        bool constant = false, look = false;
        if (state.TryGetValue(out FStructFallback info, "OverrideVelocityInfo") && info != null)
        {
            string name = info.TryGetValue(out FName n, "LocationType") ? n.Text : info.TryGetValue(out string s, "LocationType") ? s : "";
            int at = name.LastIndexOf("::", StringComparison.Ordinal);
            if (at >= 0) name = name.Substring(at + 2);
            if (name.StartsWith("VEL_", StringComparison.Ordinal)) name = name.Substring(4);
            if (name.Length > 0) type = ToSnake(name);
            if (info.TryGetValue(out float sp, "Speed")) speed = sp;
            if (info.TryGetValue(out float ar, "ArrivedDist")) arrive = ar;
            if (info.TryGetValue(out bool c, "bConstantTimeToLocation")) constant = c;
            if (info.TryGetValue(out bool l, "bForceLookAt")) look = l;
            // the state's Location: for a dash to the cast's target the offset from the target's place, turned by the target's own facing (x ahead of the target, y to its right, z up); a state that saves none is at the target's place
            if (info.TryGetValue(out FVector place, "Location")) { x = (float)place.X; y = (float)place.Y; z = (float)place.Z; }
        }
        return (start, end, speed, arrive, type, constant, look, x, y, z, false);
    }

    static string ToSnake(string name)
    {
        var sb = new StringBuilder();
        for (int i = 0; i < name.Length; i++)
        {
            if (char.IsUpper(name[i]) && i > 0) sb.Append('_');
            sb.Append(char.ToLowerInvariant(name[i]));
        }
        return sb.ToString();
    }

    static void ReadMontage(UObject e, string containerPath, List<MontageRow> rows, bool exportAnimEnd)
    {
        var pkgPath = PackagePathOf(containerPath);
        var r = new MontageRow { Package = pkgPath };
        r.Montage = pkgPath + "." + e.Name;
        r.Guid = StaticId("AnimMontage", r.Montage);
        r.PackageGuid = StaticId("Package", pkgPath);
        if (e.TryGetValue(out float len, "SequenceLength")) r.Length = len;
        if (e.TryGetValue(out float rate, "RateScale") && rate != 0f) r.RateScale = rate;
        foreach (var s in StructsOf(e, "CompositeSections"))
        {
            string name = s.TryGetValue(out FName n, "SectionName") ? n.Text : "";
            string next = s.TryGetValue(out FName nx, "NextSectionName") ? nx.Text : "None";
            float start = s.TryGetValue(out float lv, "LinkValue") ? lv : 0f;
            r.Sections.Add((name, start, next));
        }
        var projectileNotifies = new List<FireKeys.Notify>();   // the spawn and fire notifies of the montage in its own order (the key of a fire is worked out from them below)
        foreach (var nt in StructsOf(e, "Notifies"))
        {
            // an event holds a point notify in its `Notify` or a notify state in its `NotifyStateClass`, never both
            FPackageIndex idx = null;
            bool isState = false;
            if (nt.TryGetValue(out FPackageIndex pointIdx, "Notify") && pointIdx != null && !pointIdx.IsNull) idx = pointIdx;
            else if (nt.TryGetValue(out FPackageIndex stateIdx, "NotifyStateClass") && stateIdx != null && !stateIdx.IsNull)
            {
                idx = stateIdx;
                isState = true;
            }
            if (idx == null) continue;
            var obj = Lv.Resolve(idx);
            if (obj == null) continue;
            float time = nt.TryGetValue(out float lv, "LinkValue") ? lv : 0f;
            if (nt.TryGetValue(out float off, "TriggerTimeOffset")) time += off;
            if (isState)
            {
                // a dash: the state drives the creature to a place for `Duration` seconds (its velocity is overridden, the montage's own root motion no longer moves it)
                if (obj.ExportType == "AoCAnimNotifyState_VelocityToLocation")
                {
                    float dashLen = nt.TryGetValue(out float dashDuration, "Duration") ? Math.Max(0f, dashDuration) : 0f;
                    r.Dashes.Add(DashOf(obj, time, time + dashLen));
                    continue;
                }
                // a hit window: the state is open from here for `Duration` seconds and its tick lands the hit of `AbilityHitKey` (a 64-bit property, and a property at its default is not saved: none is key 0)
                if (obj.ExportType != "AoCAnimNotifyState_AbilityHit") continue;
                long windowKey = obj.TryGetValue(out long key64, "AbilityHitKey") ? key64 : obj.TryGetValue(out int key32, "AbilityHitKey") ? key32 : 0;
                if (windowKey < 0 || windowKey > 1000) continue;   // (a key no ability hit carries: the table would not read)
                float closes = time + (nt.TryGetValue(out float duration, "Duration") ? Math.Max(0f, duration) : 0f);
                float repeat = 0f;
                if (obj.TryGetValue(out bool several, "bEnableMultipleHits") && several)
                {
                    repeat = obj.TryGetValue(out float every, "HitIntervalInSeconds") && every > 0f ? every : 0.001f;
                }
                r.Windows.Add((time, closes, (int)windowKey, repeat));
                continue;
            }
            if (obj.ExportType == "AoCAnimNotify_AnimEnd")
            {
                // the montage's animation is over here (the rest is the blend out): the ability's task is done at this notify
                if (exportAnimEnd && (r.AnimEnd < 0f || time < r.AnimEnd)) r.AnimEnd = time;
                continue;
            }
            if (obj.ExportType == "AoCAnimNotify_TargetSnapshot")
            {
                // the cast stores its target's place here (a creature's cast has no other way to name one)
                r.Snapshots.Add(time);
                continue;
            }
            if (obj.ExportType == "AoCAnimNotify_SpawnProjectile")
            {
                // a projectile is made here and waits for a fire notify: `ProjectileKey` picks the ability's projectile record (a property at its default is not saved: no key is 0)
                projectileNotifies.Add(new FireKeys.Notify(true, time, obj.TryGetValue(out int spawnKey, "ProjectileKey") ? spawnKey : 0));
                continue;
            }
            if (obj.ExportType == "AoCAnimNotify_FireProjectile")
            {
                // a projectile leaves here.  The flag `bFireExistingProjectile` is true unless the montage saves it false, and a fire that fires an existing projectile lets go one a spawn notify made
                // (the oldest, or the newest by `SelectionOrder`); only a fire that makes its own projectile reads its own `ProjectileKey` (see FireKeys.cs)
                bool existing = !obj.TryGetValue(out bool fireExisting, "bFireExistingProjectile") || fireExisting;
                string order = obj.Properties.FirstOrDefault(x => x.Name.Text == "SelectionOrder")?.Tag?.GenericValue?.ToString() ?? "";   // (an enum: "EProjectileSelectionOrder::Newest"; Oldest is the default and is not saved)
                projectileNotifies.Add(new FireKeys.Notify(false, time, obj.TryGetValue(out int pk, "ProjectileKey") ? pk : 0, existing, order.EndsWith("Newest", StringComparison.Ordinal)));
                continue;
            }
            if (obj.ExportType != "AoCAnimNotify_AbilityHit") continue;
            int key = obj.TryGetValue(out int hk, "HitKey") ? hk : 0;
            r.Hits.Add((time, key));
        }
        r.Fires.AddRange(FireKeys.Resolve(projectileNotifies));
        r.Hits.Sort((a, b) => a.Time != b.Time ? a.Time.CompareTo(b.Time) : a.Key.CompareTo(b.Key));
        r.Fires.Sort((a, b) => a.Time != b.Time ? a.Time.CompareTo(b.Time) : a.Key.CompareTo(b.Key));
        r.Windows.Sort((a, b) => a.Start != b.Start ? a.Start.CompareTo(b.Start) : a.Key.CompareTo(b.Key));
        r.Snapshots.Sort();
        r.Dashes.Sort((a, b) => a.Start.CompareTo(b.Start));
        if (!DashMontages.TryGetValue(r.Montage, out bool contact)) r.Dashes.Clear();
        else if (contact)
        {
            for (int i = 0; i < r.Dashes.Count; i++)
            {
                var d = r.Dashes[i];
                d.Contact = true;
                r.Dashes[i] = d;
            }
        }
        r.RootMotion =ReadRootMotion(e, r.Montage, out bool unreadable);
        r.RootUnreadable = unreadable;
        rows.Add(r);
    }

    /// <summary>Reads every package under the container folders: the creature Blueprints (their state trees' ability tasks) and the montages.</summary>
    public static void Collect(Game g, IEnumerable<string> folders, IEnumerable<string> animEndFolders, out List<AbilityRow> abilities, out List<MontageRow> montages, out List<MoveRow> moves, out int packages, out int failed)
    {
        abilities = new List<AbilityRow>();
        montages = new List<MontageRow>();
        moves = new List<MoveRow>();
        packages = 0; failed = 0;
        var dirs = folders.Select(f => f.Replace('\\', '/').TrimEnd('/') + "/").ToList();
        var endDirs = animEndFolders.Select(f => f.Replace('\\', '/').TrimEnd('/') + "/").ToList();
        var paths = g.Provider.Files.Keys.Where(k => k.EndsWith(".uasset", StringComparison.OrdinalIgnoreCase) && dirs.Any(d => k.StartsWith(d, StringComparison.OrdinalIgnoreCase)))
                                          .OrderBy(k => k, StringComparer.Ordinal).ToList();
        var treeCache = new Dictionary<string, List<AbilityRow>>();
        var moveCache = new Dictionary<string, List<MoveRow>>();
        var bags = new Dictionary<string, Parameters.Bag?>();
        Parameters.Bag? BagOf(string containerPath, bool tree)
        {
            string key = (tree ? "T|" : "B|") + containerPath;
            if (!bags.TryGetValue(key, out var bag)) bags[key] = bag = Parameters.Read(g, containerPath, tree);
            return bag;
        }
        foreach (var path in paths)
        {
            packages++;
            IPackage? pkg;
            try { pkg = g.Provider.LoadPackage(path); } catch { failed++; continue; }
            if (pkg == null) { failed++; continue; }
            var exports = pkg.GetExports().ToList();
            bool endHere = endDirs.Any(d => path.StartsWith(d, StringComparison.OrdinalIgnoreCase));
            foreach (var e in exports.Where(x => x.ExportType == "AnimMontage")) ReadMontage(e, path, montages, endHere);
            var cdo = exports.FirstOrDefault(x => x.Name.StartsWith("Default__", StringComparison.Ordinal) && x.Name.EndsWith("_C", StringComparison.Ordinal));
            if (cdo == null) continue;
            var chain = CdoChain(cdo);
            if (!chain.Any(c => ClassName(c) == "NPCPawn_C")) continue;
            var tree = StateTreeOf(g, chain, out string referencePackage);
            if (tree == null) continue;
            string archetype = PackagePathOf(path) + "." + cdo.Name;
            var treeObject = tree.GetExports().FirstOrDefault(x => x.ExportType == "StateTree");
            if (treeObject == null) continue;
            // the parameters this creature's tree runs with: the tree's defaults, and what the Blueprint's reference overrides
            string parametersPackage = ParametersPackageOf(chain);
            var prm = Parameters.Effective(BagOf(ContainerPathOf(tree.Name), true), parametersPackage.Length > 0 ? BagOf(ContainerPathOf(parametersPackage), false) : null);
            string signature = tree.Name + "|" + string.Join(";", prm.OrderBy(x => x.Key, StringComparer.Ordinal).Select(x => x.Key + "=" + (x.Value is double d ? d.ToString("R", CultureInfo.InvariantCulture) : x.Value.ToString())));
            if (!treeCache.TryGetValue(signature, out var treeRows)) treeCache[signature] = treeRows = UseAbilityRows(treeObject, prm);
            if (!moveCache.TryGetValue(signature, out var treeMoves)) moveCache[signature] = treeMoves = MoveRows(treeObject, prm);
            foreach (var m in treeMoves)
            {
                moves.Add(new MoveRow
                {
                    Archetype = archetype, Order = m.Order, Index = m.Index, Class = m.Class, Movement = m.Movement, State = m.State, Target = m.Target, Arrival = m.Arrival, NoLos = m.NoLos, CheckLos = m.CheckLos,
                    StopAtArrival = m.StopAtArrival, Speed = m.Speed, Orientation = m.Orientation, Duration = m.Duration, Task = m.Task, Cooldown = m.Cooldown, MinDistance = m.MinDistance,
                    MaxDistance = m.MaxDistance, MaxAngle = m.MaxAngle, Gates = m.Gates, Unknown = m.Unknown, Conds = m.Conds, Why = m.Why, Starts = m.Starts, Follows = m.Follows, Orbit = m.Orbit
                });
            }
            foreach (var r in treeRows)
            {
                abilities.Add(new AbilityRow
                {
                    Archetype = archetype, Ability = r.Ability, Task = r.Task, Gates = r.Gates, Cooldown = r.Cooldown, StopMovement = r.StopMovement, Unknown = r.Unknown, Order = r.Order,
                    MinDistance = r.MinDistance, MaxDistance = r.MaxDistance, MaxAngle = r.MaxAngle, Fight = r.Fight, Conds = r.Conds, Why = r.Why, Starts = r.Starts, Rotate = r.Rotate, RotateTarget = r.RotateTarget, RotateIf = r.RotateIf, Forms = r.Forms, Leash = r.Leash, SpawnForms = r.SpawnForms, Arrival = r.Arrival,
                    Next = new List<long>(r.Next)
                });
            }
        }
        abilities = abilities.OrderBy(a => a.Archetype, StringComparer.Ordinal).ThenBy(a => a.Order).ThenBy(a => a.Ability).ToList();
        montages = montages.OrderBy(m => m.Montage, StringComparer.Ordinal).ToList();
        moves = moves.OrderBy(m => m.Archetype, StringComparer.Ordinal).ThenBy(m => m.Order).ThenBy(m => m.Index).ToList();
    }

    static string F(float v) => v.ToString("R", CultureInfo.InvariantCulture);

    public static string AbilitiesTsv(IEnumerable<AbilityRow> rows)
    {
        var sb = new StringBuilder();
        sb.Append(AbilitiesHeader).Append('\n');
        foreach (var r in rows)
            sb.Append(r.Archetype).Append('\t').Append(r.Ability.ToString(CultureInfo.InvariantCulture)).Append('\t').Append(r.Task).Append('\t').Append(F(r.Cooldown)).Append('\t').Append(r.StopMovement ? "1" : "0").Append('\t')
              .Append(r.Order.ToString(CultureInfo.InvariantCulture)).Append('\t').Append(F(r.MinDistance)).Append('\t').Append(F(r.MaxDistance)).Append('\t').Append(F(r.MaxAngle)).Append('\t')
              .Append(r.Gates).Append('\t').Append(r.Unknown ? "1" : "0").Append('\t').Append(r.Fight ? "1" : "0").Append('\t').Append(r.Conds).Append('\t').Append(r.Why).Append('\t').Append(r.Starts).Append('\t').Append(r.Rotate).Append('\t').Append(F(r.Arrival)).Append('\t')
              .Append(string.Join(";", r.Next.Select(n => n.ToString(CultureInfo.InvariantCulture)))).Append('\t').Append(r.RotateTarget).Append('\t').Append(r.RotateIf).Append('\t').Append(r.Forms).Append('\t').Append(r.Leash).Append('\t').Append(r.SpawnForms).Append('\n');
        return sb.ToString();
    }

    public static string MontagesTsv(IEnumerable<MontageRow> rows)
    {
        var sb = new StringBuilder();
        sb.Append(MontagesHeader).Append('\n');
        foreach (var r in rows)
        {
            sb.Append(r.Montage).Append('\t').Append(r.Guid.ToString(CultureInfo.InvariantCulture)).Append('\t').Append(r.Package).Append('\t').Append(r.PackageGuid.ToString(CultureInfo.InvariantCulture)).Append('\t')
              .Append(F(r.Length)).Append('\t').Append(F(r.RateScale)).Append('\t')
              .Append(string.Join(";", r.Sections.Select(s => s.Name + ":" + F(s.Start) + ":" + s.Next))).Append('\t')
              .Append(string.Join(";", r.Hits.Select(h => F(h.Time) + ":" + h.Key.ToString(CultureInfo.InvariantCulture)))).Append('\t')
              .Append(string.Join(";", r.RootMotion.Select(m => F(m.Time) + ":" + F(m.X) + ":" + F(m.Y) + ":" + F(m.Z)))).Append('\t')
              .Append(r.RootUnreadable ? "1" : "0").Append('\t')
              .Append(r.AnimEnd >= 0f ? F(r.AnimEnd) : "").Append('\t')
              .Append(string.Join(";", r.Fires.Select(f => F(f.Time) + ":" + f.Key.ToString(CultureInfo.InvariantCulture)))).Append('\t')
              .Append(string.Join(";", r.Windows.Select(w => F(w.Start) + ":" + F(w.End) + ":" + w.Key.ToString(CultureInfo.InvariantCulture) + (w.Interval > 0f ? ":" + F(w.Interval) : "")))).Append('\t')
              .Append(string.Join(";", r.Snapshots.Select(F))).Append('\t')
              .Append(string.Join(";", r.Dashes.Select(d => F(d.Start) + ":" + F(d.End) + ":" + F(d.Speed) + ":" + F(d.Arrive) + ":" + d.Type + ":" + (d.Constant ? "1" : "0") + ":" + (d.LookAt ? "1" : "0") + (d.Contact ? ":" + F(d.X) + ":" + F(d.Y) + ":" + F(d.Z) + ":1" : "")))).Append('\n');
        }
        return sb.ToString();
    }
}
