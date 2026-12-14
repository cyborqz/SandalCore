// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
using System.Globalization;
using System.Text.RegularExpressions;
using CUE4Parse.UE4.Assets.Exports;
using CUE4Parse.UE4.Assets.Objects;
using CUE4Parse.UE4.Objects.Engine.Curves;
using CUE4Parse.UE4.Objects.UObject;
using Mapc;

namespace NpcAbilities;

/// <summary>
/// The conditions of a state tree, one by one: what each tests, which values it tests them against, and where those values come from.  A state's enter conditions are
/// a list; each has an operand (how it joins what came before: the first copies, the rest `And` or `Or`) and an indent change (a positive one opens that many brackets before it,
/// a negative one closes that many after it).  A condition's own settings sit in its instance data, and a setting can be bound to a value the tree has elsewhere (the
/// creature's own actor, the target the hate list names, a task's timer, one of the tree's parameters): the tree's property bindings say which.
///
/// The table says a condition as an atom, one of:
///   T / F            true / false for good (a parameter switched it)
///   in(D) / out(D)   the target is nearer than D / farther than D (cm, from surface to surface)
///   cin(D) / cout(D) the centres of the creature and its target are nearer than D / not (cm, in 3D)
///   ang(A)           the target is within A degrees of the creature's facing
///   nang(A)          there is a target and it stands more than A degrees off the creature's facing (false without a target)
///   tnang(A)         there is a target and the creature stands more than A degrees off the TARGET's facing (false without a target)
///   cd(NAME)         the cooldown of that name is over
///   rand(P)          a fresh roll under P
///   hp(V) / nhp(V)   the creature's own health is under V of its maximum / is not
///   fc(OP,V)         the seconds since the creature's fight began compare as OP (eq ne lt le gt ge) to V
///   fcr(OP,B,P,L,H,N) the same against a number the creature rolls once when its fight begins (the tree's variable N): B, or with the chance P a fresh number between L and H
///   tt(OP,V)         the seconds the creature's tree has been running (since the creature came into the world, not since its fight began) compare as OP to V
///   mhc(T,N,K...)    the tree's STC_IncreasedRandomChanceForMissingHealth: it holds when the creature's health share is at or below T (or T is 1 or more), else with the chance the tree's own curve gives for
///                    the share of health lost (a fresh number not above it).  The curve is N keys, each 8 numbers: TIME,VALUE,INTERP (0 linear, 1 constant, 2 cubic),ARRIVE,LEAVE tangent,ARRIVE,LEAVE weight,
///                    WEIGHT mode (0 none, 1 arrive, 2 leave, 3 both); the game's weighted two-key evaluation (combat/rich_curve.h)
///   eff(G) / neff(G) the creature carries the effect record G / does not (its own effects: the ones its abilities put on it and its Blueprint's from spawn)
///   teff(G) / tneff(G) the same about its primary target (a player's effects, or another creature's)
///   los / nlos       the creature sees its target / does not
///   pick(SET,SCHEME,USE,FLAGS,FILTER,C...)  the tree's utility-score selector (Selectors.cs): the actors it scores (hated, perceived, spawned), how the scores combine
///                    (product, highest, average), whether the ability casts at the winner (t) or the selector only gates the state (g), its flags, the filter every candidate
///                    must pass and the considerations, each in the postfix terms of combat/npc_ability_data.h
///   ?NAME            a condition this tool cannot say (the task is left out)
/// </summary>
public static partial class Reader
{
    /// <summary>A tree and the arrays of it the conditions need.</summary>
    sealed class TreeInfo
    {
        public FStructFallback[] States = Array.Empty<FStructFallback>(), Nodes = Array.Empty<FStructFallback>(), Shared = Array.Empty<FStructFallback>(), Defaults = Array.Empty<FStructFallback>();
        public FStructFallback[] Batches = Array.Empty<FStructFallback>(), Paths = Array.Empty<FStructFallback>(), Sources = Array.Empty<FStructFallback>();
        public FStructFallback[] Transitions = Array.Empty<FStructFallback>();
    }

    /// <summary>Where a bound setting gets its value.</summary>
    sealed class Source
    {
        public string Kind = "", Class = "", Name = "", Path = "";   // Context / Parameter / Evaluator / Task / PropertyFunction ...; the struct's class and name; the property inside it
        public bool Global;
        public int State = -1;
        public FStructFallback? Handle;   // the data handle of the source in the tree's list of sources (source, index and state)
        public override string ToString() => Kind + ":" + (Class.Length > 0 ? Class + ":" : "") + Name + (Path.Length > 0 ? "." + Path : "");
    }

    /// <summary>One condition as the table says it.</summary>
    sealed class Atom
    {
        public string Text = "";
        public string Kind = "";        // dist, ang or cd for a condition the table's own columns carry, else empty
        public double Value;
        public bool Inverse;
        public string Name = "";
        public bool Unknown;
        public string Constant = "";    // "T" or "F"
    }
    static TreeInfo LoadTree(UObject tree)
    {
        var t = new TreeInfo
        {
            States = StructsOf(tree, "States").ToArray(),
            Nodes = Container(tree.Properties, "Nodes"),
            Shared = InstanceStructs(tree, "SharedInstanceData"),
            Defaults = InstanceStructs(tree, "DefaultInstanceData"),
            Transitions = StructsOf(tree, "Transitions").ToArray()
        };
        if (tree.TryGetValue(out FStructFallback bindings, "PropertyBindings") && bindings != null)
        {
            t.Batches = StructArray(bindings, "CopyBatches");
            t.Paths = StructArray(bindings, "PropertyPathBindings");
            t.Sources = StructArray(bindings, "SourceStructs");
        }
        return t;
    }

    static FStructFallback[] StructArray(FStructFallback owner, string name)
    {
        var prop = owner.Properties.FirstOrDefault(p => p.Name.Text == name);
        if (prop?.Tag?.GenericValue is not UScriptArray arr) return Array.Empty<FStructFallback>();
        return arr.Properties.Select(x => x.GenericValue is FScriptStruct ss && ss.StructType is FStructFallback f ? f : new FStructFallback()).ToArray();
    }

    static string TextOf(FStructFallback s, string name)
    {
        var v = s.Properties.FirstOrDefault(p => p.Name.Text == name)?.Tag?.GenericValue;
        if (v == null) return "";
        string text = v is FName n ? n.Text : v is FPackageIndex pi ? (pi.IsNull ? "" : pi.Name) : v.ToString() ?? "";
        int colons = text.LastIndexOf("::", StringComparison.Ordinal);
        return colons >= 0 ? text.Substring(colons + 2) : text;
    }

    static int IndexOf(FStructFallback s, string name)
    {
        var v = s.Properties.FirstOrDefault(p => p.Name.Text == name)?.Tag?.GenericValue;
        if (v is FScriptStruct ss && ss.StructType is FStructFallback f) return IntOf(f, "Value", IntOf(f, "Index"));
        return -1;
    }

    static string PathText(FStructFallback? p)
    {
        if (p == null) return "";
        var segs = p.Properties.FirstOrDefault(x => x.Name.Text == "Segments")?.Tag?.GenericValue as UScriptArray;
        if (segs == null) return "";
        return string.Join(".", segs.Properties.Select(x => x.GenericValue is FScriptStruct ss && ss.StructType is FStructFallback f ? TextOf(f, "Name") : "?"));
    }

    static FStructFallback? StructOf(FStructFallback s, string name) => s.Properties.FirstOrDefault(p => p.Name.Text == name)?.Tag?.GenericValue is FScriptStruct ss ? ss.StructType as FStructFallback : null;

    /// <summary>The state a data handle belongs to (the index of its state handle); -1 when it names none.</summary>
    static int StateIndexOf(FStructFallback? handle)
    {
        var state = handle != null ? StructOf(handle, "StateHandle") : null;
        return state != null ? IntOf(state, "Index") : -1;
    }

    /// <summary>Whether two data handles name the same data: the same kind of source, the same index and the same state.</summary>
    static bool SameHandle(FStructFallback a, FStructFallback b) => TextOf(a, "Source") == TextOf(b, "Source") && TextOf(a, "Index") == TextOf(b, "Index") && StateIndexOf(a) == StateIndexOf(b);

    static Source SourceOf(TreeInfo t, FStructFallback? handle, string path)
    {
        var src = new Source { Path = path };
        if (handle == null) return src;
        string source = TextOf(handle, "Source");
        foreach (var s in t.Sources)
        {
            // (the same source kind and index name a task in each of several states: the state tells them apart)
            var dh = StructOf(s, "DataHandle");
            if (dh == null || !SameHandle(dh, handle)) continue;
            src.Kind = TextOf(s, "DataSource");
            src.Class = TextOf(s, "Struct");
            src.Name = TextOf(s, "Name");
            src.Global = source.Contains("Global", StringComparison.Ordinal);
            src.State = StateIndexOf(dh);
            src.Handle = dh;
            return src;
        }
        return src;
    }

    /// <summary>The bound settings of a node: the setting's name -> where its value comes from.</summary>
    static Dictionary<string, Source> BindingsOf(TreeInfo t, FStructFallback node)
    {
        var result = new Dictionary<string, Source>(StringComparer.Ordinal);
        int batch = IndexOf(node, "BindingsBatch");
        if (batch < 0 || batch >= t.Batches.Length) return result;
        int begin = IndexOf(t.Batches[batch], "BindingsBegin"), end = IndexOf(t.Batches[batch], "BindingsEnd");
        for (int i = begin; i >= 0 && i < end && i < t.Paths.Length; i++)
        {
            var p = t.Paths[i];
            string target = PathText(StructOf(p, "TargetPropertyPath"));
            if (target.Length > 0) result[target] = SourceOf(t, StructOf(p, "SourceDataHandle"), PathText(StructOf(p, "SourcePropertyPath")));
        }
        return result;
    }

    static double? NumberOf(object? v) => v switch
    {
        double d => d,
        float f => f,
        int i => i,
        long l => l,
        uint u => u,
        ulong ul => ul,
        short s => s,
        ushort us => us,
        byte b => b,
        sbyte sb => sb,
        _ => null
    };

    /// <summary>A setting's number from the node's instance data (an object or a struct).</summary>
    static double? InstanceNumber(UObject? obj, FStructFallback? str, string name)
    {
        if (obj != null) return NumberOf(obj.Properties.FirstOrDefault(p => p.Name.Text == name)?.Tag?.GenericValue);
        if (str != null) return NumberOf(str.Properties.FirstOrDefault(p => p.Name.Text == name)?.Tag?.GenericValue);
        return null;
    }

    static bool? InstanceBool(UObject? obj, FStructFallback? str, string name)
    {
        object? v = obj != null ? obj.Properties.FirstOrDefault(p => p.Name.Text == name)?.Tag?.GenericValue : str?.Properties.FirstOrDefault(p => p.Name.Text == name)?.Tag?.GenericValue;
        return v is bool b ? b : null;
    }

    static bool HasInstanceProperty(UObject? obj, FStructFallback? str, string name) => obj != null ? obj.Properties.Any(p => p.Name.Text == name) : str != null && str.Properties.Any(p => p.Name.Text == name);

    /// <summary>The node's instance data: an object (a Blueprint or native condition class) or a struct (an engine condition).</summary>
    static void InstanceData(FStructFallback node, FStructFallback[] instances, out UObject? obj, out FStructFallback? str)
    {
        obj = null;
        str = null;
        if (!node.TryGetValue(out FStructFallback at, "InstanceTemplateIndex")) return;
        int i = IntOf(at, "Value");
        if (i < 0 || i >= instances.Length || instances[i] == null) return;
        if (instances[i].TryGetValue(out FPackageIndex o, "InstanceObject") && o != null && !o.IsNull) obj = Lv.Resolve(o);
        else str = instances[i];
    }

    /// <summary>A setting as a number: the value of the parameter it is bound to, or its own; null when it is bound to anything else or the parameter has no value.</summary>
    static double? Setting(UObject? obj, FStructFallback? str, Dictionary<string, Source> binds, Dictionary<string, object> prm, string name)
    {
        if (binds.TryGetValue(name, out var src))
        {
            if (src.Kind != "Parameter" || !prm.TryGetValue(src.Path, out var v)) return null;
            return NumberOf(v);
        }
        return InstanceNumber(obj, str, name);
    }

    static bool? SettingBool(UObject? obj, FStructFallback? str, Dictionary<string, Source> binds, Dictionary<string, object> prm, string name)
    {
        if (binds.TryGetValue(name, out var src))
        {
            if (src.Kind != "Parameter" || !prm.TryGetValue(src.Path, out var v)) return null;
            return v is bool b ? b : NumberOf(v) is { } n ? n != 0 : null;
        }
        return InstanceBool(obj, str, name);
    }

    /// <summary>
    /// Whether a source is the fight's clock: the elapsed time of a timer task that starts with the fight.  The trees name that task as they like ("Combat Timer", "CombatStartTime", "CombatTimer",
    /// "Temporary Combat Timer ..."), so the two names the first trees use still count, and so does any plain timer task (AoCSTT_Base) of the state the fight begins in (Aggroed) or runs in (Combat):
    /// its elapsed time is the seconds since the creature went into the fight.  A timer of any other state (a melee mode, an idle wait, a boss phase) is a clock of its own and does not count.
    /// </summary>
    static bool IsFightClock(TreeInfo t, Source l, HashSet<int> path)
    {
        if (l.Kind != "Task" || l.Global || l.Path != "TaskElapsedTime" || !path.Contains(l.State)) return false;
        if (l.Name == "Combat Timer" || l.Name == "CombatStartTime") return true;
        if (l.Class != "AoCSTT_Base" || l.State < 0 || l.State >= t.States.Length) return false;
        string state = TextOf(t.States[l.State], "Name");
        return string.Equals(state, "Aggroed", StringComparison.OrdinalIgnoreCase) || string.Equals(state, "Combat", StringComparison.OrdinalIgnoreCase);
    }

    /// <summary>Whether a source is the tree's own clock: the seconds the creature's state tree has been running (a timer task's "TreeElapsedTime", or the tree's time tracker the cooldown checks read).</summary>
    static bool IsTreeClock(Source l, HashSet<int> path) =>
        (l.Kind == "Task" && !l.Global && l.Class == "AoCSTT_Base" && l.Path == "TreeElapsedTime" && path.Contains(l.State))
        || (l.Kind == "Evaluator" && l.Class == "AoCSTE_TrackTime" && l.Path == "TreeElapsedTimeInSeconds");

    static bool IsSelf(Source s) => s.Kind == "Context" && s.Name == "Actor" && s.Path.Length == 0;
    /// <summary>The condition's target is the creature's primary target: the hate list's most hated character, the creature's own picker for it (the Raptor's Courage target is
    /// the player its Smell of Blood and Courage moves look at), or the tree's own target evaluator (a class named ..._UpdateTarget_C: its PrimaryTarget is what the tree's
    /// Rotate To and Use Ability tasks read as their target, as the Raptor's Tooth tree does for its Smell of Blood).</summary>
    static bool IsPrimaryTarget(Source s) =>
        (s.Kind == "Evaluator" && (s.Class == "AoCSTE_UpdateMostHated" || s.Class == "STE_UpdateMostHated_C") && s.Path == "PrimaryTarget")
        || (s.Kind == "Evaluator" && s.Class.StartsWith("STE_", StringComparison.Ordinal) && s.Class.EndsWith("_UpdateTarget_C", StringComparison.Ordinal) && s.Path == "PrimaryTarget")
        || s.Class == "STC_Raptor_PickCourageTarget_C";
    /// <summary>The target a Rotate To task of a state on the way down stored (the creature turned to it): for the condition of the move that follows, it is the creature's target.</summary>
    static bool IsStoredTarget(Source s, HashSet<int> path) =>
        s.Kind == "Task" && !s.Global && s.State >= 0 && path.Contains(s.State) && s.Class.Contains("RotateTo", StringComparison.OrdinalIgnoreCase);

    /// <summary>The names a tree's condition may give the effect it asks about and the setting that flips it (the C++ condition names the effect EffectToCheck and the flip bInverse; the Blueprints' say Effect and Invert).</summary>
    static readonly string[] EffectNames = { "Effect", "EffectToCheck", "EffectId" };
    static readonly string[] InvertNames = { "Invert", "bInvert", "Inverse", "bInverse" };

    /// <summary>The effect record a condition names: the Guid of the struct it holds, the number itself, or the value of the parameter it is bound to; 0 when it cannot be read.</summary>
    static long EffectOf(UObject? obj, FStructFallback? str, Dictionary<string, Source> binds, Dictionary<string, object> prm, string name)
    {
        if (binds.TryGetValue(name, out var src))
        {
            // a setting bound to one of the tree's parameters takes the parameter's own value (the Mummy's Earth Split and the Coal Element's checks name their effect so)
            if (src.Kind != "Parameter" || !prm.TryGetValue(src.Path, out var bound)) return 0;
            return bound switch
            {
                long l => l,
                ulong u => (long)u,
                int i => i,
                uint ui => ui,
                double d => (long)d,
                float fl => (long)fl,
                _ => 0
            };
        }
        object? v = obj != null ? obj.Properties.FirstOrDefault(p => p.Name.Text == name)?.Tag?.GenericValue : str?.Properties.FirstOrDefault(p => p.Name.Text == name)?.Tag?.GenericValue;
        if (v is FScriptStruct ss && ss.StructType is FStructFallback f) return GuidOf(f);
        return v switch
        {
            long l => l,
            ulong u => (long)u,
            int i => i,
            uint ui => ui,
            _ => 0
        };
    }

    /// <summary>The effect a condition asks about, by the first of its names that holds one.</summary>
    static long EffectOf(UObject? obj, FStructFallback? str, Dictionary<string, Source> binds, Dictionary<string, object> prm)
    {
        foreach (string name in EffectNames)
        {
            long effect = EffectOf(obj, str, binds, prm, name);
            if (effect != 0) return effect;
        }
        return 0;
    }

    /// <summary>Whether a condition inverts its test (null: the setting is bound to a value the table does not follow, so the answer is not known).</summary>
    static bool? InvertOf(UObject? obj, FStructFallback? str, Dictionary<string, Source> binds, Dictionary<string, object> prm)
    {
        foreach (string name in InvertNames)
        {
            if (!binds.ContainsKey(name) && !HasInstanceProperty(obj, str, name)) continue;
            return SettingBool(obj, str, binds, prm, name);
        }
        return false;
    }

    /// <summary>
    /// Whom a condition asks about: true for the primary target, false for the creature itself.  Null when one of its settings is bound to another actor or picker (a family's own
    /// target), which this table does not follow.  A condition with no such setting asks about the creature, as the game's own condition does.
    /// </summary>
    static bool? AboutTarget(Dictionary<string, Source> binds)
    {
        bool target = false;
        foreach (var b in binds)
        {
            if (Array.IndexOf(EffectNames, b.Key) >= 0 || Array.IndexOf(InvertNames, b.Key) >= 0) continue;
            Source src = b.Value;
            if (src.Kind == "Parameter") continue;
            if (IsPrimaryTarget(src)) target = true;
            else if (IsSelf(src)) { }
            else return null;
        }
        return target;
    }


    static string Escape(string s)
    {
        var sb = new System.Text.StringBuilder();
        foreach (char c in s)
        {
            if (char.IsAsciiLetterOrDigit(c) || c == '_' || c == '.' || c == '-') sb.Append(c);
            else sb.Append('%').Append(((int)c).ToString("X2", CultureInfo.InvariantCulture));
        }
        return sb.ToString();
    }

    static string Num(double v) => v.ToString("R", CultureInfo.InvariantCulture);
    static string Float(float v) => v.ToString("R", CultureInfo.InvariantCulture);

    static Atom Constant(bool value) => new Atom { Text = value ? "T" : "F", Constant = value ? "T" : "F" };
    static Atom Unsaid(string why) => new Atom { Text = "?" + Escape(why), Unknown = true };

    static string OpOf(string generic) => generic switch
    {
        "Equal" => "eq",
        "NotEqual" => "ne",
        "Less" => "lt",
        "LessOrEqual" => "le",
        "Greater" => "gt",
        "GreaterOrEqual" => "ge",
        _ => ""
    };

    static string Negate(string op) => op switch { "eq" => "ne", "ne" => "eq", "lt" => "ge", "ge" => "lt", "le" => "gt", "gt" => "le", _ => op };

    static bool Compare(string op, double a, double b) => op switch { "eq" => Math.Abs(a - b) < 1e-9, "ne" => Math.Abs(a - b) >= 1e-9, "lt" => a < b, "le" => a <= b, "gt" => a > b, "ge" => a >= b, _ => false };

    /// <summary>
    /// The angle check of the creature and its target: within `value` degrees of the creature's front, or, inverted, there is a target and it stands more than `value` degrees off it (false without a target,
    /// which the plain check is not: it holds without one).
    /// </summary>
    static Atom AngleAtom(double value, bool inverse) =>
        inverse ? new Atom { Text = "nang(" + Num(value) + ")", Kind = "nang", Value = value } : new Atom { Text = "ang(" + Num(value) + ")", Kind = "ang", Value = value };

    /// <summary>The inverse angle check the other way round: there is a target and the creature stands more than `value` degrees off the TARGET's front (false without a target).</summary>
    static Atom TargetAngleAtom(double value) => new Atom { Text = "tnang(" + Num(value) + ")", Kind = "tnang", Value = value };

    /// <summary>The checks of `npcabilities selftest` about conditions (no game files read): what the angle check is said as.  The failures, empty when all hold.</summary>
    public static List<string> ConditionsSelfTest()
    {
        var failed = new List<string>();
        void Check(string what, Atom got, string text, string kind)
        {
            if (got.Text != text || got.Kind != kind || got.Unknown) failed.Add(what + ": wanted " + text + " (" + kind + "), got " + got.Text + " (" + got.Kind + ")");
        }
        Check("the plain angle check", AngleAtom(90, false), "ang(90)", "ang");
        Check("the inverse angle check", AngleAtom(90, true), "nang(90)", "nang");
        Check("the inverse angle check of another angle", AngleAtom(120, true), "nang(120)", "nang");
        Check("a fractional angle", AngleAtom(37.5, true), "nang(37.5)", "nang");
        Check("the inverse angle check measured from the target's front", TargetAngleAtom(90), "tnang(90)", "tnang");
        Check("the same with a fractional angle", TargetAngleAtom(37.5), "tnang(37.5)", "tnang");
        return failed;
    }

    /// <summary>One condition node of a state's enter conditions, said as an atom.</summary>
    static Atom Encode(TreeInfo t, FStructFallback node, HashSet<int> path, Dictionary<string, object> prm)
    {
        string mode = TextOf(node, "EvaluationMode");
        if (mode == "ForcedTrue") return Constant(true);
        if (mode == "ForcedFalse") return Constant(false);
        string cls = ClassOf(node, "ConditionClass");
        InstanceData(node, t.Shared, out var obj, out var str);
        var binds = BindingsOf(t, node);
        bool Inv(string name) => (SettingBool(obj, str, binds, prm, name) ?? false);
        bool KnownTarget(Source s) => IsPrimaryTarget(s) || IsStoredTarget(s, path);
        bool Targeted(string a, string b, bool ordered)
        {
            if (!binds.TryGetValue(a, out var sa) || !binds.TryGetValue(b, out var sb)) return false;
            return (IsSelf(sa) && KnownTarget(sb)) || (!ordered && KnownTarget(sa) && IsSelf(sb));
        }
        switch (cls)
        {
            case "STC_UtilityScoreTargetSelector_C":
            {
                // the tree's own choice of target: the candidates, the filter each passes, the considerations and the scheme (Selectors.cs).  A form the reader does not know
                // leaves the task held with the reason; the row's Use Ability task decides whether the winner is its target (FixPickUses).
                if (obj == null) return Unsaid(cls);
                var rule = Selectors.Read(obj, str);
                if (rule == null) return Unsaid(cls + "(settings)");
                if (rule.Why.Length > 0) return Unsaid(cls + "(" + rule.Why + ")");
                return new Atom { Text = Selectors.Atom(rule), Kind = "pick" };
            }
            case "AoCSTC_DistanceCheck":
            {
                var d = Setting(obj, str, binds, prm, "Distance");
                if (d == null) return Unsaid(cls + "(distance)");
                if (!Targeted("Agent", "Target", false)) return Unsaid(cls + "(other target)");
                bool inverse = Inv("bInverse");
                return new Atom { Text = (inverse ? "out(" : "in(") + Num(d.Value) + ")", Kind = "dist", Value = d.Value, Inverse = inverse };
            }
            case "AoCSTC_AngleCheck":
            {
                var a = Setting(obj, str, binds, prm, "Angle");
                if (a == null) return Unsaid(cls + "(angle)");
                if (Targeted("Agent", "Target", true)) return AngleAtom(a.Value, Inv("bInverse"));
                // the pair the other way round (the Ocular's close blink): the creature's fought target is the one whose front is measured and the creature itself the one measured from it.  Only the inverse is said.
                if (Inv("bInverse") && binds.TryGetValue("Agent", out var measured) && binds.TryGetValue("Target", out var from) && KnownTarget(measured) && IsSelf(from)) return TargetAngleAtom(a.Value);
                return Unsaid(cls + "(other target)");
            }
            case "AoCSTC_CooldownCheck":
            {
                string name = obj != null ? NameOf(obj, "TaskIdentifier") : "";
                if (name.Length == 0 || Inv("bInverse")) return Unsaid(cls + (name.Length == 0 ? "(no name)" : "(inverse)"));
                return new Atom { Text = "cd(" + Escape(name) + ")", Kind = "cd", Name = name };
            }
            case "STC_Distance_C":
            {
                var d = Setting(obj, str, binds, prm, "Distance");
                if (d == null) return Unsaid(cls + "(distance)");
                if (!Targeted("Agent", "Target", false)) return Unsaid(cls + "(other target)");
                return new Atom { Text = (Inv("Inverse") ? "cout(" : "cin(") + Num(d.Value) + ")" };
            }
            case "STC_Angle_C":
            {
                var a = Setting(obj, str, binds, prm, "Angle");
                if (a == null) return Unsaid(cls + "(angle)");
                if (!Targeted("Agent", "Target", true) || Inv("Inverse") || Inv("Directional")) return Unsaid(cls + (Inv("Directional") ? "(directional)" : Inv("Inverse") ? "(inverse)" : "(other target)"));
                return new Atom { Text = "ang(" + Num(a.Value) + ")", Kind = "ang", Value = a.Value };
            }
            case "AoCSTC_HealthPercentageCheck":
            case "STC_HealthPercentage_C":
            {
                var thr = Setting(obj, str, binds, prm, "Threshold");
                if (thr == null) return Unsaid(cls + "(threshold)");
                if (!binds.TryGetValue("Target", out var who) || !IsSelf(who)) return Unsaid(cls + "(other creature)");
                bool inverse = Inv(cls == "STC_HealthPercentage_C" ? "Inverse" : "bInverse");
                return new Atom { Text = (inverse ? "nhp(" : "hp(") + Num(thr.Value) + ")" };
            }
            case "AoCSTC_EvaluateExpression":
            case "STC_ExpressionBool_C":
            {
                // "GetEffectCount(GetSelf(), <effect>) > 0": the effects another creature's ability puts on a creature (a rally) are not in our world, so every creature carries none and the count is 0
                var holder = obj?.Properties.FirstOrDefault(x => x.Name.Text == (cls == "AoCSTC_EvaluateExpression" ? "ExpressionToEvaluate" : "ExpressionValue"))?.Tag?.GenericValue is FScriptStruct es ? es.StructType as FStructFallback : null;
                if (holder == null || !holder.TryGetValue(out string expression, "Expression")) return Unsaid(cls + "(expression)");
                var counted = EffectCount.Match(expression);
                var health = counted.Success ? null : HealthChance.Match(expression);
                if (health != null && health.Success)
                {
                    double share = Parsed(health.Groups[3]), start = Parsed(health.Groups[4]), slope = Parsed(health.Groups[5]);
                    if (Math.Abs(Parsed(health.Groups[6]) - share) > 1e-9 || Math.Abs(Parsed(health.Groups[7]) - share) > 1e-9 || !(share > 0 && share <= 1) || start < 0 || start + slope > 1.0000001) return Unsaid(cls + "(health chance)");
                    // the curve of the chance by the share lost: constant 0 up to 1 - share, then a line from the start value to start + slope at a whole share lost (interpolation 0 is linear, 1 constant; no tangents)
                    string Key(double time, double value, int interp) => string.Join(",", Num(time), Num(value), interp.ToString(CultureInfo.InvariantCulture), "0", "0", "0", "0", "0");
                    return new Atom { Text = "mhc(0,3," + Key(0, 0, 1) + "," + Key(1 - share, start, 0) + "," + Key(1, start + slope, 0) + ")" };
                }
                if (!counted.Success)
                {
                    // "GetArraySize(GetHatedCharacters() # {GetDistanceBetween(GetSource(),@) < 250.}) > 0": a character of the set passes the filter (the Flame Ring's "a hated target within 250 cm").  It is the selector's
                    // atom with no scores and no blackboard variable: the state is entered when some candidate passes the filter, and the task keeps its own target.
                    var anyOf = AnyOfSet.Match(expression);
                    if (!anyOf.Success) return Unsaid(cls);
                    string? exists = Selectors.Exists(anyOf.Groups[1].Value, anyOf.Groups[2].Value, out string existsWhy);
                    return exists == null ? Unsaid(cls + "(" + existsWhy + ")") : new Atom { Text = exists, Kind = "pick" };
                }
                string op = counted.Groups[1].Value switch { ">" => "gt", ">=" => "ge", "<" => "lt", "<=" => "le", "==" => "eq", "!=" => "ne", _ => "" };
                if (op.Length == 0) return Unsaid(cls + "(operator)");
                return Constant(Compare(op, 0, Parsed(counted.Groups[2])));
            }
            case "STC_IncreasedRandomChanceForMissingHealth_C":
            {
                // the Blueprint condition's own test (its ReceiveTestCondition): the creature's health share, a threshold (HealthThresholdForMaxChance: the class default unless the tree sets it) at or
                // below which it always holds, else a roll against the tree's HealthCurve at the share lost.  Every value is the tree's own; one that cannot be read leaves the task held.
                if (obj == null) return Unsaid(cls);
                if (!binds.TryGetValue("Target", out var whose) || !IsSelf(whose)) return Unsaid(cls + "(other creature)");
                if (binds.ContainsKey("HealthCurve")) return Unsaid(cls + "(curve)");
                double? threshold;
                if (binds.ContainsKey("HealthThresholdForMaxChance")) threshold = Setting(obj, str, binds, prm, "HealthThresholdForMaxChance");
                else threshold = Lv.TryProp<double>(obj, "HealthThresholdForMaxChance", out var own) ? own : null;
                if (threshold == null) return Unsaid(cls + "(threshold)");
                if (!Lv.TryProp<FPackageIndex>(obj, "HealthCurve", out var curveRef) || curveRef == null || curveRef.IsNull) return Unsaid(cls + "(curve)");
                var curveObject = Lv.Resolve(curveRef);
                if (curveObject == null || !curveObject.TryGetValue(out FRichCurve curve, "FloatCurve") || curve == null || curve.Keys.Length == 0) return Unsaid(cls + "(curve)");
                if (curve.PreInfinityExtrap != ERichCurveExtrapolation.RCCE_Constant || curve.PostInfinityExtrap != ERichCurveExtrapolation.RCCE_Constant) return Unsaid(cls + "(curve extrapolation)");
                var keyText = new List<string>();
                double lastTime = double.NegativeInfinity;
                foreach (var k in curve.Keys)
                {
                    if (!(k.Time > lastTime) || k.InterpMode == ERichCurveInterpMode.RCIM_None) return Unsaid(cls + "(curve keys)");
                    lastTime = k.Time;
                    keyText.Add(string.Join(",", Float(k.Time), Float(k.Value), ((int)k.InterpMode).ToString(CultureInfo.InvariantCulture), Float(k.ArriveTangent), Float(k.LeaveTangent), Float(k.ArriveTangentWeight), Float(k.LeaveTangentWeight), ((int)k.TangentWeightMode).ToString(CultureInfo.InvariantCulture)));
                }
                return new Atom { Text = "mhc(" + Num(threshold.Value) + "," + curve.Keys.Length.ToString(CultureInfo.InvariantCulture) + "," + string.Join(",", keyText) + ")" };
            }
            case "STC_Random_C":
            {
                var p = Setting(obj, str, binds, prm, "Probability");
                return p == null ? Unsaid(cls + "(probability)") : new Atom { Text = "rand(" + Num(p.Value) + ")" };
            }
            case "STC_HasLineOfSight_C":
            {
                if (!binds.TryGetValue("Agent", out var agent) || !IsSelf(agent) || !binds.TryGetValue("TargetActor", out var target) || !IsPrimaryTarget(target)) return Unsaid(cls + "(other target)");
                return new Atom { Text = Inv("Inverse") ? "nlos" : "los" };
            }
            case "STC_HasEffect_C":
            case "AoCSTCBot_HasEffect":
            {
                // the effect's record, whether it must be absent, and whom the condition asks (the creature itself unless the tree binds it to the primary target)
                long effect = EffectOf(obj, str, binds, prm);
                if (effect == 0) return Unsaid(cls + "(effect)");
                bool? effectInvert = InvertOf(obj, str, binds, prm);
                if (effectInvert == null) return Unsaid(cls + "(invert)");
                bool? aboutTarget = AboutTarget(binds);
                if (aboutTarget == null) return Unsaid(cls + "(other target)");
                string prefix = aboutTarget.Value ? (effectInvert.Value ? "tneff(" : "teff(") : (effectInvert.Value ? "neff(" : "eff(");
                return new Atom { Text = prefix + effect.ToString(CultureInfo.InvariantCulture) + ")" };
            }
        }
        if (cls.Length > 0) return Unsaid(cls);
        // an engine condition: it is told apart by the settings of its instance data
        if (str == null) return Unsaid("struct:" + TextOf(node, "Name"));
        bool invert = node.TryGetValue(out bool bInvert, "bInvert") && bInvert;
        if (HasInstanceProperty(null, str, "bLeft"))
        {
            var left = SettingBool(null, str, binds, prm, "bLeft");
            var right = SettingBool(null, str, binds, prm, "bRight");
            if (left == null || right == null) return Unsaid("Bool Compare(" + (binds.TryGetValue("bLeft", out var s0) ? s0.ToString() : "") + ")");
            return Constant((left.Value == right.Value) != invert);
        }
        if (HasInstanceProperty(null, str, "Threshold") && !HasInstanceProperty(null, str, "Left"))
        {
            var thr = Setting(null, str, binds, prm, "Threshold");
            return thr == null ? Unsaid("Random(threshold)") : new Atom { Text = "rand(" + Num(thr.Value) + ")" };
        }
        if (HasInstanceProperty(null, str, "Left") && HasInstanceProperty(null, str, "Right"))
        {
            string op = OpOf(TextOf(node, "Operator"));
            if (op.Length == 0) return Unsaid("Compare(operator)");
            if (invert) op = Negate(op);
            // a timer's charge (the creature's accumulators: its global cooldown, a special attack's): the timer holds one charge once its seconds have passed since it was emptied, so "has a charge" is a cooldown that is over
            if (binds.TryGetValue("Left", out var timer) && timer.Kind == "Task" && !timer.Global && timer.Class == "STT_Accumulator_Timer_C" && timer.Path == "Charge")
            {
                var charges = Setting(null, str, binds, prm, "Right");
                var accumulator = charges == null ? null : AccumulatorOf(t, timer);
                if (charges == null || accumulator == null) return Unsaid("Compare(accumulator:" + timer.Name + ")");
                bool atZero = Compare(op, 0, charges.Value), atOne = Compare(op, 1, charges.Value);
                if (atOne && !atZero) return new Atom { Text = "cd(" + Escape("acc." + accumulator.Identifier) + ")", Kind = "cd", Name = "acc." + accumulator.Identifier };
                if (atOne == atZero) return Constant(atOne);
                return Unsaid("Compare(accumulator empty:" + timer.Name + ")");
            }
            // the fight's clock: the elapsed time of the fight's timer task, of a state on the way down to this condition
            bool clock = binds.TryGetValue("Left", out var l) && IsFightClock(t, l, path);
            // the tree's own clock: how long the creature's tree has been running
            bool treeClock = binds.TryGetValue("Left", out var tl) && IsTreeClock(tl, path);
            var right = Setting(null, str, binds, prm, "Right");
            if (right == null)
            {
                // ... against a number the tree rolled when the fight began
                if (clock && binds.TryGetValue("Right", out var rolled) && FightRoll(t, rolled, path) is { } roll) return new Atom { Text = "fcr(" + op + "," + roll + ")" };
                return Unsaid("Compare(right:" + (binds.TryGetValue("Right", out var s1) ? s1.ToString() : "") + ")");
            }
            if (clock) return new Atom { Text = "fc(" + op + "," + Num(right.Value) + ")" };
            if (treeClock) return new Atom { Text = "tt(" + op + "," + Num(right.Value) + ")" };
            var leftValue = Setting(null, str, binds, prm, "Left");
            if (leftValue == null) return Unsaid("Compare(left:" + (binds.TryGetValue("Left", out var s2) ? s2.ToString() : "") + ")");
            return Constant(Compare(op, leftValue.Value, right.Value));
        }
        return Unsaid("struct:" + TextOf(node, "Name"));
    }

    /// <summary>The blackboard variable a task's StoredTarget reads (a Get BBCharacter task's Variable Name); "" when it names none.</summary>
    static string ReadBlackboard(TreeInfo t, FStructFallback node)
    {
        if (!BindingsOf(t, node).TryGetValue("StoredTarget", out var src) || src.Handle == null) return ExpressionBlackboard(t, node);
        if (src.Kind != "Task" || !src.Class.Contains("GetBBCharacter", StringComparison.Ordinal) || src.Path != "Output") return "";
        foreach (var task in t.Nodes)
        {
            if (task == null || !ClassOf(task, "TaskClass").Contains("GetBBCharacter", StringComparison.Ordinal)) continue;
            var handle = StructOf(task, "InstanceDataHandle");
            if (handle == null || !SameHandle(handle, src.Handle)) continue;
            var instance = InstanceOf(task, t.Defaults);
            return instance != null ? NameOf(instance, "Variable Name") : "";
        }
        return "";
    }

    /// <summary>The blackboard variable a Use Ability task's own target expression reads: `GetBlackboardGuid(GetSource(),"Target")` (the task aims at what a selector kept there).</summary>
    static readonly Regex BlackboardTarget = new(@"^\s*GetBlackboardGuid\(\s*GetSource\(\)\s*,\s*""([^""]*)""\s*\)\s*;?\s*$", RegexOptions.CultureInvariant);

    /// <summary>The blackboard variable the task's target expression names (the Flame Throw's aims at "Target", where its selector keeps the winner); "" when it names none.</summary>
    static string ExpressionBlackboard(TreeInfo t, FStructFallback node)
    {
        var task = InstanceOf(node, t.Defaults);
        var holder = task?.Properties.FirstOrDefault(p => p.Name.Text == "TargetExpression")?.Tag?.GenericValue is FScriptStruct es ? es.StructType as FStructFallback : null;
        if (holder == null || !holder.TryGetValue(out string expression, "Expression")) return "";
        var m = BlackboardTarget.Match(expression);
        return m.Success ? m.Groups[1].Value : "";
    }

    /// <summary>One selector atom in a task's conditions: `pick(...)`, whose arguments are filled in for the task (FixPickUses).</summary>
    static readonly Regex PickAtom = new(@"pick\(([^()]*)\)", RegexOptions.CultureInvariant);

    /// <summary>
    /// Sets each pick atom's USE: "t" when the task reads the selector's blackboard variable (its StoredTarget comes from the Get BBCharacter task of that name), "g" when the
    /// selector only gates the state and the task keeps its own target.  Returns the conditions text.
    /// </summary>
    static string FixPickUses(string conds, string readBlackboard)
    {
        return PickAtom.Replace(conds, m =>
        {
            var args = m.Groups[1].Value.Split(',');
            if (args.Length < 5) return m.Value;
            string bb = "";
            foreach (string flag in args[3].Split(';'))
            {
                if (flag.StartsWith("bb:", StringComparison.Ordinal)) bb = Uri.UnescapeDataString(flag.Substring(3));
            }
            args[2] = bb.Length > 0 && bb == readBlackboard ? "t" : "g";
            return "pick(" + string.Join(",", args) + ")";
        });
    }

    const string NumberText = @"(?:-?[0-9]+\.?[0-9]*|-?\.[0-9]+)";    static readonly Regex PlainNumber = new(@"^\s*(" + NumberText + @")\s*;?\s*$", RegexOptions.CultureInvariant);
    static readonly Regex RangeOnly = new(@"^\s*RandDoubleRange\(\s*(" + NumberText + @")\s*,\s*(" + NumberText + @")\s*\)\s*;?\s*$", RegexOptions.CultureInvariant);
    static readonly Regex ChanceOfRange = new(@"^\s*var\s+(\w+)\s*=\s*(" + NumberText + @")\s*;\s*if\s*\(\s*RandDouble\(\)\s*<\s*(" + NumberText + @")\s*\)\s*\{\s*set\s+\1\s*=\s*(?:RandDoubleRange\(\s*(" + NumberText + @")\s*,\s*(" + NumberText + @")\s*\)|(" + NumberText + @"))\s*;\s*\}\s*\1\s*;?\s*$", RegexOptions.CultureInvariant);
    /// <summary>A range that a chance replaces with one number: "var cooldown = RandDoubleRange(6.,12.); if(RandDouble() &lt; 0.2) { set cooldown = 0.; } cooldown" (the arsonists' first special attacks: a number between 6 and 12 seconds, or none at all one time in five).</summary>
    static readonly Regex RangeOrNumber = new(@"^\s*var\s+(\w+)\s*=\s*RandDoubleRange\(\s*(" + NumberText + @")\s*,\s*(" + NumberText + @")\s*\)\s*;\s*if\s*\(\s*RandDouble\(\)\s*<\s*(" + NumberText + @")\s*\)\s*\{\s*set\s+\1\s*=\s*(" + NumberText + @")\s*;\s*\}\s*\1\s*;?\s*$", RegexOptions.CultureInvariant);

    static double Parsed(Group g) => double.Parse(g.Value, NumberStyles.Float, CultureInfo.InvariantCulture);

    /// <summary>An expression that compares how many of an effect the creature itself (or the condition's source, the creature) carries with a number.</summary>
    /// <summary>An expression that asks whether at least one character of a set passes a filter: the set's function, then the filter in braces after a '#'.</summary>
    static readonly Regex AnyOfSet = new(@"^\s*GetArraySize\(\s*(GetHatedCharacters|GetPerceivedActors)\(\)\s*#\s*\{(.*)\}\s*\)\s*(?:>\s*0|>=\s*1|!=\s*0)\s*;?\s*$", RegexOptions.CultureInvariant | RegexOptions.Singleline);

    /// <summary>A chance that grows as the creature's own health falls under a share: "var Perct = GetHealthPercentage(GetSource()); var Chance = 0.0; if(Perct < 0.6) { set Chance = 0.25 + 0.75 * (0.6 - Perct) / 0.6; } RandDouble() < Chance"  (the Minotaur Summoner's Spirit Aid: nothing at 60 % health or more, a quarter just under it, a sure thing at none).  It is the curve of the chance by the share of health lost, read as the missing-health condition: 0 up to 1 - T, A at 1 - T and A + B at 1.</summary>
    static readonly Regex HealthChance = new(@"^\s*var\s+(\w+)\s*=\s*GetHealthPercentage\(\s*Get(?:Self|Source)\(\)\s*\)\s*;\s*var\s+(\w+)\s*=\s*0(?:\.0*)?\s*;\s*if\s*\(\s*\1\s*<\s*(" + NumberText + @")\s*\)\s*\{\s*set\s+\2\s*=\s*(" + NumberText + @")\s*\+\s*(" + NumberText + @")\s*\*\s*\(\s*(" + NumberText + @")\s*-\s*\1\s*\)\s*/\s*(" + NumberText + @")\s*;\s*\}\s*RandDouble\(\)\s*<\s*\2\s*;?\s*$", RegexOptions.CultureInvariant);

    static readonly Regex EffectCount = new(@"^\s*GetEffectCount\(\s*Get(?:Self|Source)\(\)\s*,\s*\$#\d+:\d+\$\s*\)\s*(>=|<=|==|!=|>|<)\s*(" + NumberText + @")\s*$", RegexOptions.CultureInvariant);

    /// <summary>
    /// A number the tree rolls when the fight begins and then compares the fight's clock with: the "Stored Value" of a "Set BBFloat" task in a state the fight began in, or the output of a "Generate Random Float In Range"
    /// task of a state on the way down (its Min and Max are the range).  The task's expression is a number, a range
    /// ("RandDoubleRange(6.0, 9.0)") or a chance of one ("var Result = 0.; if (RandDouble() < 0.65) { set Result = RandDoubleRange(6.0, 9.0); } Result").  Said as "base,chance,low,high,name": the number is
    /// `base`, or with that chance a fresh one between `low` and `high`.  Null when the binding is anything else or the expression is of another form.
    /// </summary>
    static string? FightRoll(TreeInfo t, Source src, HashSet<int> path)
    {
        // a "Set BBFloat" task's stored value, or a "Generate Float" task's value (a tree's "initial cooldown" of a special attack)
        // or a "Generate Random Float In Range" task's output (the goblins' wait before they rally: a number between the task's Min and Max)
        bool stored = src.Class == "STT_SetBBFloat_C" && src.Path == "Stored Value", generated = src.Class == "STT_GenerateFloat_C" && src.Path == "Value";
        bool ranged = src.Class == "STT_GenerateRandomFloatInRange_C" && src.Path == "Output";
        if (src.Kind != "Task" || src.Global || !(stored || generated || ranged) || src.Handle == null || !path.Contains(src.State)) return null;
        foreach (var node in t.Nodes)
        {
            if (node == null || ClassOf(node, "TaskClass") != src.Class) continue;
            var handle = StructOf(node, "InstanceDataHandle");
            if (handle == null || !SameHandle(handle, src.Handle)) continue;
            if (node.TryGetValue(out bool enabled, "bTaskEnabled") && !enabled) return null;
            var task = InstanceOf(node, t.Defaults);
            if (task == null) return null;
            if (ranged)
            {
                // the number is drawn once between Min and Max (when the task's state is entered), so it is said as a roll that always comes up: the chance 1 of a fresh number in [Min, Max]
                var bound = BindingsOf(t, node);
                double? least = InstanceNumber(task, null, "Min"), most = InstanceNumber(task, null, "Max");
                if (bound.ContainsKey("Min") || bound.ContainsKey("Max") || least == null || most == null || !(least.Value <= most.Value) || src.Name.Length == 0) return null;
                return "0,1," + Num(least.Value) + "," + Num(most.Value) + "," + Escape(src.Name);
            }
            string name = stored ? NameOf(task, "Variable Name") : src.Name;
            var expression = task.Properties.FirstOrDefault(p => p.Name.Text == (stored ? "Value Expression" : "Value Expr"))?.Tag?.GenericValue is FScriptStruct ss ? ss.StructType as FStructFallback : null;
            if (name.Length == 0 || expression == null || !expression.TryGetValue(out string text, "Expression")) return null;
            double basis, chance, low, high;
            Match m;
            if ((m = PlainNumber.Match(text)).Success) { basis = Parsed(m.Groups[1]); chance = 0; low = high = basis; }
            else if ((m = RangeOnly.Match(text)).Success) { basis = 0; chance = 1; low = Parsed(m.Groups[1]); high = Parsed(m.Groups[2]); }
            else if ((m = ChanceOfRange.Match(text)).Success)
            {
                basis = Parsed(m.Groups[2]);
                chance = Parsed(m.Groups[3]);
                low = m.Groups[4].Success ? Parsed(m.Groups[4]) : Parsed(m.Groups[6]);
                high = m.Groups[5].Success ? Parsed(m.Groups[5]) : low;
            }
            else if ((m = RangeOrNumber.Match(text)).Success)
            {
                // the number is the range's, unless the chance comes up and the number replaces it: said as the replacing number with the chance (1 - P, to the 12th place) of a fresh one in the range
                double replaced = Parsed(m.Groups[4]);
                basis = Parsed(m.Groups[5]);
                chance = Math.Round(1.0 - replaced, 12);
                low = Parsed(m.Groups[2]);
                high = Parsed(m.Groups[3]);
                if (!(replaced >= 0 && replaced <= 1)) return null;
            }
            else return null;
            if (!(chance >= 0 && chance <= 1) || !(low <= high)) return null;
            return Num(basis) + "," + Num(chance) + "," + Num(low) + "," + Num(high) + "," + Escape(name);
        }
        return null;
    }

    /// <summary>A timer of the tree that holds a charge once `Low` to `High` seconds (a number, or a range the tree rolls anew each time) have passed since it was emptied.</summary>
    sealed record Accumulator(string Identifier, double Low, double High);

    static bool TargetSeconds(string text, out double low, out double high)
    {
        Match m;
        low = high = 0;
        if ((m = PlainNumber.Match(text)).Success) { low = high = Parsed(m.Groups[1]); return true; }
        if ((m = RangeOnly.Match(text)).Success) { low = Parsed(m.Groups[1]); high = Parsed(m.Groups[2]); return low <= high; }
        return false;
    }

    /// <summary>An accumulator task: its identifier and seconds; null when it starts empty, holds more than one charge or its seconds are of another form.</summary>
    static Accumulator? AccumulatorTask(TreeInfo t, FStructFallback node)
    {
        if (node.TryGetValue(out bool enabled, "bTaskEnabled") && !enabled) return null;
        var task = InstanceOf(node, t.Defaults);
        if (task == null) return null;
        string id = NameOf(task, "Identifier");
        var expression = task.Properties.FirstOrDefault(p => p.Name.Text == "Target Value Expr")?.Tag?.GenericValue is FScriptStruct ss ? ss.StructType as FStructFallback : null;
        if (id.Length == 0 || expression == null || !expression.TryGetValue(out string text, "Expression") || !TargetSeconds(text, out double low, out double high)) return null;
        double initial = InstanceNumber(task, null, "InitialCharge") ?? 0, most = InstanceNumber(task, null, "MaxCharge") ?? 1;
        return initial >= 1 && most == 1 ? new Accumulator(id, low, high) : null;
    }

    /// <summary>The accumulator timer that a bound source names.</summary>
    static Accumulator? AccumulatorOf(TreeInfo t, Source src)
    {
        if (src.Handle == null) return null;
        foreach (var node in t.Nodes)
        {
            if (node == null || ClassOf(node, "TaskClass") != "STT_Accumulator_Timer_C") continue;
            var handle = StructOf(node, "InstanceDataHandle");
            if (handle != null && SameHandle(handle, src.Handle)) return AccumulatorTask(t, node);
        }
        return null;
    }

    /// <summary>
    /// The accumulators a task's completion empties: a state on the task's way down (below the Combat state) moves on, when it is done and with no condition, to a state with a task that consumes the
    /// timer's charge (STT_ConsumeAccumulatorCharges: a state that moves on when it is completed).  A state that moves on when its ability only succeeded (OnStateSucceeded) to a task that starts the timer over
    /// (STT_ChargeAccumulator with its ResetAccumulator, which the class sets and the tree's own instance may switch off) counts too: the Flame Throw's "Reset Flame Throw Cooldown".  Said as (identifier,
    /// low, high seconds until it holds a charge again).
    /// </summary>
    static List<(string Name, double Low, double High)> ConsumedAfter(TreeInfo t, List<int> path)
    {
        var found = new List<(string Name, double Low, double High)>();
        var timers = new Dictionary<string, Accumulator>(StringComparer.Ordinal);
        foreach (var node in t.Nodes)
            if (node != null && ClassOf(node, "TaskClass") == "STT_Accumulator_Timer_C" && AccumulatorTask(t, node) is { } timer) timers.TryAdd(timer.Identifier, timer);
        for (int i = path.Count - 1; i >= 0; i--)
        {
            int ps = path[i];
            if (string.Equals(TextOf(t.States[ps], "Name"), "Combat", StringComparison.OrdinalIgnoreCase)) break;
            int trb = IntOf(t.States[ps], "TransitionsBegin", 0), trn = IntOf(t.States[ps], "TransitionsNum", 0);
            for (int k = trb; k < trb + trn && k < t.Transitions.Length; k++)
            {
                var tr = t.Transitions[k];
                string trigger = TextOf(tr, "Trigger");
                bool completed = trigger.Contains("OnStateCompleted", StringComparison.Ordinal), succeeded = trigger.Contains("OnStateSucceeded", StringComparison.Ordinal);
                if (!(completed || succeeded) || IntOf(tr, "ConditionsNum", 0) != 0) continue;
                var target = StructOf(tr, "State");
                int to = target != null ? IntOf(target, "Index") : -1;
                if (to < 0 || to >= t.States.Length) continue;
                int tb = IntOf(t.States[to], "TasksBegin", 0), tn = IntOf(t.States[to], "TasksNum", 0);
                for (int j = tb; j < tb + tn && j < t.Nodes.Length; j++)
                {
                    if (t.Nodes[j] == null) continue;
                    string taskClass = ClassOf(t.Nodes[j], "TaskClass");
                    if (!((succeeded && taskClass == "STT_ChargeAccumulator_C") || (completed && taskClass == "STT_ConsumeAccumulatorCharges_C"))) continue;
                    var task = InstanceOf(t.Nodes[j], t.Defaults);
                    if (task == null || (taskClass == "STT_ChargeAccumulator_C" && InstanceBool(task, null, "ResetAccumulator") == false)) continue;   // (a charge that does not start the timer over is no cooldown)
                    if (timers.TryGetValue(NameOf(task, "Identifier"), out var timer) && !found.Any(f => f.Name == timer.Identifier)) found.Add((timer.Identifier, timer.Low, timer.High));
                }
            }
        }
        return found;
    }

    /// <summary>The names of the states on a task's way down, root first.</summary>
    static bool InFight(TreeInfo t, List<int> path) => path.Any(p => string.Equals(TextOf(t.States[p], "Name"), "Combat", StringComparison.OrdinalIgnoreCase));
}
