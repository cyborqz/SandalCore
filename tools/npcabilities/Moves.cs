// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
using System.Globalization;
using System.Text;
using System.Text.RegularExpressions;
using CUE4Parse.UE4.Assets;
using CUE4Parse.UE4.Assets.Exports;
using CUE4Parse.UE4.Assets.Objects;
using CUE4Parse.UE4.Objects.StructUtils;
using CUE4Parse.UE4.Objects.UObject;

namespace NpcAbilities;

/// <summary>
/// The walks of a creature's fight, read from its state tree: every movement task in the Combat branch is one line of `npc_moves.tsv`, in the order the tree has its states.
///   archetype  order  class  movement  state  target  arrival  no_los  check_los  stop_at_arrival  speed  orientation  duration  task  cooldown  min_distance  max_distance  max_angle  gates  unknown  conds  why  starts  follows  orbit
/// `archetype` and `order` are the ones npc_abilities.tsv uses: the Blueprint, and the place of the task's state in the tree (the creature tries the states in this order, a move and an attack together).
/// `class` is the task's class (AoCSTT_MoveToTarget, AoCSTT_Movement, STT_Backpedal_C, STT_MoveToLocation_C or any other movement class a Combat state holds), `movement` the movement type of an
/// AoCSTT_Movement task (MoveToTarget, MoveToLeashLocation, MoveToLocation: empty for the other classes) and `state` the states from Combat down ("Combat/Flame Throw/MoveTo").
/// `target` is where the task walks to: empty for the creature's target of the fight, "bb:NAME" for the actor a selector of the tree keeps in the blackboard variable NAME (the Flame Throw's "Target",
/// the heal's "Heal Target"), "expr:TEXT" for any other expression (then the row is `unknown`).
/// `arrival` (ArrivalDistance, cm) is how near its target the task brings the creature (a move that stops at the arrival: the creature stands once it is nearer).  `no_los` is the task's
/// MinDistanceIfNoLoS (cm; the class default is 0) and `check_los` its bCheckLOSAtArrival (1, the class default, or 0): while the creature does not see its target the arrival distance is the lesser of
/// `arrival` and `no_los` (the game's own move request keeps the lesser of the two when the check is on), and the creature goes on walking until it sees its target again or has come that near.  `stop_at_arrival` is bStopAtArrival (1 is the class default), `speed` the task's speed multiplier (1: the creature's own pace),
/// `orientation` its OrientationType (FaceMovementDirection, FaceTarget ...), `duration` seconds a backpedal lasts (-1: not a timed task).  `task` and `cooldown` are the task's own cooldown
/// name and seconds, as use-ability tasks have them.  `min_distance`, `max_distance`, `max_angle`, `gates`, `unknown`, `conds` and `why` say the conditions of the states on the task's way down
/// exactly as npc_abilities.tsv says them (a move is only entered where they hold); a task a parameter of the tree switches off has `why` = "off".  A task whose class or settings this tool does not
/// read is `unknown` and its `why` says which.  A task of a state the designers switched off is left out.
/// `starts` are the cooldowns the creature starts when it takes the walk, besides the task's own (`task` under `cooldown` seconds): the timers of the other tasks of the state that holds the walk (a marker
/// task; not a use-ability task, whose timer is its move's), and of the state the tree runs just before it under the same parent when that state moves on to it (a cooldown state in front of the step back:
/// "name=seconds" joined by ';', the same way as npc_abilities.tsv writes them).  A timer of a state above the walk (a marker task of a parent state) is not the walk's: the game sets a timer when the state
/// of its task succeeds, so the timers of the parent states are set by what succeeds under them, and the abilities' rows start those.  A step back (`STT_Backpedal_C`) whose speed multiplier is not 1 is `unknown`: the task is Blueprint bytecode and the multiplier is not read.
/// An orbit (`STT_Orbit_C`) is read only in the one form the raven family's tree has, a state the tree enters when the use-ability task of the state before it succeeds, and is `unknown` in every other form.  `speed` is its
/// speed multiplier and `duration` its seconds.  `follows` is the ability whose success enters it (empty for any other row).  `orbit` is "distance:tolerance:direction:exit_gap:floor:pause_low:pause_high" (empty for any other
/// row): the creature circles its target at `distance` cm give or take `tolerance` (from the target's centre to its own), in the direction `rand` (drawn once), `cw` or `ccw`; the orbit ends early when the target comes within
/// `exit_gap` cm of the creature (the gap between the two bodies) or when the creature's health share falls to the stored floor or under, the floor being the share it had when the state before the orbit began less the fraction
/// `floor` of it; it then stands for `pause_low` to `pause_high` seconds (the delay of the state the tree moves on to), and the cooldowns of that state (`starts`) begin when that pause is over.
///
/// Both tables are written in sorted order with round-trip floats, so a second read of the same game files is byte for byte the same.
/// </summary>
public static partial class Reader
{
    public const string MovesFile = "npc_moves.tsv";
    public const string MovesHeader = "archetype\torder\tclass\tmovement\tstate\ttarget\tarrival\tno_los\tcheck_los\tstop_at_arrival\tspeed\torientation\tduration\ttask\tcooldown\tmin_distance\tmax_distance\tmax_angle\tgates\tunknown\tconds\twhy\tstarts\tfollows\torbit";

    public sealed class MoveRow
    {
        public string Archetype = "", Class = "", Movement = "", State = "", Target = "", Orientation = "", Task = "", Gates = "", Conds = "", Why = "", Starts = "", Orbit = "";
        public long Follows;
        public int Order, Index;
        public float Arrival = -1f, NoLos = 0f, Speed = 1f, Duration = -1f, Cooldown;
        public bool CheckLos = true, StopAtArrival = true, Unknown;
        public float MinDistance = -1f, MaxDistance = -1f, MaxAngle = -1f;
    }

    /// <summary>The classes of the tasks that walk a creature, as the Combat states of the trees hold them: those this tool reads, and the ones it only notes (a row that is `unknown`).</summary>
    static readonly Regex MovementClass = new(@"^(?:AoCSTT_|AocSTT_|STT_)(?:Move|Movement|Orbit|Strafe|Backpedal|Flee|Retreat|Follow|Approach|Dash|Leap)", RegexOptions.CultureInvariant);

    /// <summary>
    /// The conditions of the states on a task's way down, said into the row's columns (the state's own and every parent's, as the creature checks them on the way down): `min_distance`, `max_distance`
    /// and `max_angle` for the distance and angle checks, `gates` for the cooldown checks, `conds` for the rest, and `Unknown` with the reasons in `why` for a condition this tool cannot say.
    /// `off` is set when a condition is constant false (a parameter of the tree switches the task off for this creature).  The same reading serves a use-ability task and a move.
    /// </summary>
    static void PathConditions(TreeInfo info, List<int> path, Dictionary<string, object> prm, AbilityRow row, SortedSet<string> why, out bool off)
    {
        var states = info.States;
        var nodes = info.Nodes;
        var onPath = new HashSet<int>(path);
        var gates = new List<string>();
        var groups = new List<string>();
        off = false;
        foreach (int ps in path)
        {
            int cb = IntOf(states[ps], "EnterConditionsBegin", 0), cn = IntOf(states[ps], "EnterConditionsNum", 0);
            if (cn <= 0) continue;
            var tokens = new List<(string Operand, int Delta, Atom Atom)>();
            for (int c = cb; c < cb + cn && c < nodes.Length; c++)
            {
                string operand = tokens.Count == 0 ? "Copy" : TextOf(nodes[c], "Operand");
                tokens.Add((operand, IntOf(nodes[c], "DeltaIndent", 0), Encode(info, nodes[c], onPath, prm)));
            }
            foreach (var tk in tokens) if (tk.Atom.Unknown) { row.Unknown = true; why.Add(Uri.UnescapeDataString(tk.Atom.Text.Substring(1))); }
            foreach (var tk in tokens) if (tk.Atom.Kind == "cd" && tk.Atom.Name.Length > 0) row.Waits.Add(tk.Atom.Name);
            bool plain = tokens.Skip(1).All(x => x.Operand == "And") && tokens.All(x => x.Delta == 0);
            if (plain)
            {
                // a list of conditions that all have to hold: the table's own columns carry distance, angle and cooldown, `conds` the rest
                var rest = new List<string>();
                foreach (var (_, _, atom) in tokens)
                {
                    if (atom.Unknown) continue;
                    switch (atom.Kind)
                    {
                        case "dist":
                            if (atom.Inverse) row.MinDistance = Math.Max(row.MinDistance, (float)atom.Value);
                            else row.MaxDistance = row.MaxDistance < 0 ? (float)atom.Value : Math.Min(row.MaxDistance, (float)atom.Value);
                            break;
                        case "ang":
                            row.MaxAngle = row.MaxAngle < 0 ? (float)atom.Value : Math.Min(row.MaxAngle, (float)atom.Value);
                            break;
                        case "cd":
                            gates.Add(atom.Name);
                            break;
                        default:
                            if (atom.Constant == "F") off = true;
                            else if (atom.Constant != "T") rest.Add(atom.Text);
                            break;
                    }
                }
                if (rest.Count > 0) groups.Add(string.Join(" ", rest.Select((a, i) => (i == 0 ? "c0:" : "a0:") + a)));
            }
            else
            {
                // brackets or an `Or`: the group is kept whole, in the order the tree has it
                groups.Add(string.Join(" ", tokens.Select(x => (x.Operand == "Or" ? "o" : x.Operand == "And" ? "a" : "c") + (x.Delta > 0 ? "+" : "") + x.Delta.ToString(CultureInfo.InvariantCulture) + ":" + x.Atom.Text)));
            }
        }
        row.Gates = string.Join(";", gates);
        row.Conds = string.Join("|", groups);
    }

    /// <summary>The text of a property of a task that holds an expression (`{"Expression": "..."}`); null when the task does not set it.</summary>
    static string? ExpressionOf(UObject? task, string property)
    {
        var holder = task?.Properties.FirstOrDefault(p => p.Name.Text == property)?.Tag?.GenericValue is FScriptStruct es ? es.StructType as FStructFallback : null;
        return holder != null && holder.TryGetValue(out string expression, "Expression") ? expression : null;
    }

    /// <summary>The value of an enum property of a task without its type's name ("ENpcAIOrientationType::FaceTarget" is "FaceTarget"); empty when the task does not set it.</summary>
    static string EnumOf(UObject? task, string property)
    {
        var v = task?.Properties.FirstOrDefault(p => p.Name.Text == property)?.Tag?.GenericValue;
        if (v == null) return "";
        string text = v is FName n ? n.Text : v.ToString() ?? "";
        int colons = text.LastIndexOf("::", StringComparison.Ordinal);
        return colons >= 0 ? text.Substring(colons + 2) : text;
    }

    /// <summary>A number a task's setting has: the value of the tree parameter it is bound to, else its own, else `fallback` (the class default).  A setting bound to anything else is not known: `unknown` is set.</summary>
    static float MoveNumber(UObject? task, Dictionary<string, Source> binds, Dictionary<string, object> prm, string name, float fallback, ref string unsaid)
    {
        if (binds.TryGetValue(name, out var src))
        {
            if (src.Kind == "Parameter" && prm.TryGetValue(src.Path, out var v) && NumberOf(v) is { } bound) return (float)bound;
            unsaid = unsaid.Length > 0 ? unsaid : name + " is bound to " + src;
            return fallback;
        }
        return InstanceNumber(task, null, name) is { } own ? (float)own : fallback;
    }

    static bool MoveFlag(UObject? task, Dictionary<string, Source> binds, Dictionary<string, object> prm, string name, bool fallback, ref string unsaid)
    {
        if (binds.TryGetValue(name, out var src))
        {
            if (src.Kind == "Parameter" && prm.TryGetValue(src.Path, out var v)) return v is bool b ? b : NumberOf(v) is { } n ? n != 0 : fallback;
            unsaid = unsaid.Length > 0 ? unsaid : name + " is bound to " + src;
            return fallback;
        }
        return InstanceBool(task, null, name) ?? fallback;
    }

    /// <summary>A plain number the expression says ("0.2", "1.2"); null for any other expression.</summary>
    static float? ExpressionNumber(string? expression)
    {
        if (expression == null) return null;
        var m = PlainNumber.Match(expression);
        return m.Success ? (float)Parsed(m.Groups[1]) : null;
    }

    /// <summary>The movement tasks of a state tree's Combat branch with the conditions of the states they sit in.  `prm` holds the values of the tree's parameters for the creature the rows are made for.</summary>
    public static List<MoveRow> MoveRows(UObject tree, Dictionary<string, object> prm)
    {
        var rows = new List<MoveRow>();
        var info = LoadTree(tree);
        var states = info.States;
        var nodes = info.Nodes;
        for (int si = 0; si < states.Length; si++)
        {
            int tasksBegin = IntOf(states[si], "TasksBegin", 0), tasksNum = IntOf(states[si], "TasksNum", 0);
            for (int k = tasksBegin; k < tasksBegin + tasksNum && k < nodes.Length; k++)
            {
                if (nodes[k] == null) continue;
                string cls = ClassOf(nodes[k], "TaskClass");
                if (!MovementClass.IsMatch(cls)) continue;
                if (nodes[k].TryGetValue(out bool taskEnabled, "bTaskEnabled") && !taskEnabled) continue;
                var path = new List<int>();
                for (int p = si, guard = 0; p >= 0 && p < states.Length && guard < 64; guard++)
                {
                    path.Insert(0, p);
                    p = states[p].TryGetValue(out FStructFallback par, "Parent") ? IntOf(par, "Index") : -1;
                }
                if (path.Any(ps => states[ps].TryGetValue(out bool enabled, "bEnabled") && !enabled)) continue;
                if (!InFight(info, path)) continue;
                var t = InstanceOf(nodes[k], info.Defaults);
                var binds = BindingsOf(info, nodes[k]);
                var row = new MoveRow { Order = si, Index = k, Class = cls };
                int combat = path.FindIndex(p => string.Equals(TextOf(states[p], "Name"), "Combat", StringComparison.OrdinalIgnoreCase));
                row.State = string.Join("/", path.Skip(combat).Select(p => TextOf(states[p], "Name").Replace('\t', ' ').Replace('/', '|')));
                var unsaid = new List<string>();
                var orbitStarts = new List<string>();
                string problem = "";
                // what the task is
                if (t == null)
                {
                    unsaid.Add(cls + "(no settings)");
                }
                else if (cls == "AoCSTT_MoveToTarget" || cls == "AoCSTT_Movement")
                {
                    if (cls == "AoCSTT_Movement")
                    {
                        row.Movement = EnumOf(t, "MovementType");
                        if (row.Movement.Length == 0) unsaid.Add(cls + "(movement type not set)");
                        else if (row.Movement != "MoveToTarget") unsaid.Add(cls + "(" + row.Movement + ")");
                    }
                    row.Arrival = MoveNumber(t, binds, prm, "ArrivalDistance", 0f, ref problem);
                    row.NoLos = MoveNumber(t, binds, prm, "MinDistanceIfNoLoS", 0f, ref problem);
                    row.CheckLos = MoveFlag(t, binds, prm, "bCheckLOSAtArrival", true, ref problem);
                    row.StopAtArrival = MoveFlag(t, binds, prm, "bStopAtArrival", true, ref problem);
                    string? speed = ExpressionOf(t, "SpeedMultiplierExpression");
                    if (speed != null) { if (ExpressionNumber(speed) is { } v) row.Speed = v; else unsaid.Add(cls + "(speed expression)"); }
                    row.Orientation = EnumOf(t, "OrientationType");
                }
                else if (cls == "STT_Backpedal_C")
                {
                    string? duration = ExpressionOf(t, "Duration");
                    if (ExpressionNumber(duration) is { } d) row.Duration = d; else unsaid.Add(cls + "(duration expression)");
                    string? speed = ExpressionOf(t, "Speed Multiplier");
                    if (speed != null) { if (ExpressionNumber(speed) is { } v) row.Speed = v; else unsaid.Add(cls + "(speed expression)"); }
                    // what the task does with its multiplier is in its Blueprint's bytecode (the class default is 1; nothing in the data clamps it or says how it moves the creature): a multiplier of 1 is the
                    // creature's own pace, any other is not read
                    if (row.Speed != 1f) unsaid.Add(cls + "(speed multiplier " + F(row.Speed) + " is not read)");
                    string? target = ExpressionOf(t, "Target Expression");
                    if (!string.IsNullOrWhiteSpace(target)) unsaid.Add(cls + "(target expression)");
                }
                else if (cls == "STT_Orbit_C")
                {
                    // read only in the form the raven family's tree has (an orbit that follows a use-ability task, with its exits and the state after it); any other orbit is `unknown` as it always was
                    if (!ReadOrbit(info, path, si, t, binds, prm, row, orbitStarts)) unsaid.Add(cls);
                }
                else
                {
                    unsaid.Add(cls);
                }
                if (problem.Length > 0) unsaid.Add(problem);
                // where it walks to
                if (t != null && (cls == "AoCSTT_MoveToTarget" || cls == "AoCSTT_Movement"))
                {
                    string? target = ExpressionOf(t, "TargetExpression");
                    if (!string.IsNullOrWhiteSpace(target))
                    {
                        var m = BlackboardTarget.Match(target);
                        if (m.Success) row.Target = "bb:" + Escape(m.Groups[1].Value);
                        else { row.Target = "expr:" + Escape(target); unsaid.Add(cls + "(target expression)"); }
                    }
                    // the target the task is handed (its StoredTarget): the creature's own target of the fight, or the actor a Get BBCharacter task of the tree read from the blackboard
                    if (binds.TryGetValue("StoredTarget", out var stored))
                    {
                        if (IsPrimaryTarget(stored))
                        {
                            // the creature's target: the column stays empty
                        }
                        else if (row.Target.Length == 0 && stored.Kind == "Task" && stored.Class.Contains("GetBBCharacter", StringComparison.Ordinal) && stored.Path == "Output" && ReadBlackboard(info, nodes[k]).Length > 0)
                        {
                            row.Target = "bb:" + Escape(ReadBlackboard(info, nodes[k]));
                        }
                        else
                        {
                            unsaid.Add(cls + "(StoredTarget is bound to " + stored + ")");
                        }
                    }
                    foreach (string bound in new[] { "TargetExpression", "Target" })
                        if (binds.ContainsKey(bound)) unsaid.Add(cls + "(" + bound + " is bound)");
                }
                if (t != null)
                {
                    row.Task = NameOf(t, "TaskIdentifier");
                    row.Cooldown = CooldownOf(info, nodes[k], t, prm);
                }
                // the cooldowns the creature starts when it takes the walk: the timers of the other tasks of the state that holds the walk, use-ability tasks apart (that state succeeds when the walk does), and of the state
                // before it that moves on to it.  A timer of a state above the walk (a marker task of a parent state) is not the walk's: the game sets it when that state succeeds, and the rows of the abilities under it
                // start it; the timer of a use-ability task is its move's, started by the move's own row
                var started = new List<string>();
                void AddStarts(int state, int except, bool skipAbilities)
                {
                    int sb = IntOf(states[state], "TasksBegin", 0), sn = IntOf(states[state], "TasksNum", 0);
                    for (int j = sb; j < sb + sn && j < nodes.Length; j++)
                    {
                        if (j == except || nodes[j] == null) continue;
                        // a use-ability task (the class the ability rows are made from) beside the walk holds the move's own timer, which the move's row starts when it is cast: not the walk's
                        if (skipAbilities && ClassOf(nodes[j], "TaskClass") == "AoCSTT_UseAbility") continue;
                        if (nodes[j].TryGetValue(out bool otherEnabled, "bTaskEnabled") && !otherEnabled) continue;
                        var other = InstanceOf(nodes[j], info.Defaults);
                        if (other == null) continue;
                        string identifier = NameOf(other, "TaskIdentifier");
                        float seconds = CooldownOf(info, nodes[j], other, prm);
                        if (identifier.Length > 0 && seconds > 0f && identifier != row.Task && !identifier.Contains(';') && !identifier.Contains('=')) started.Add(identifier + "=" + F(seconds));
                    }
                }
                AddStarts(si, k, true);
                states[si].TryGetValue(out FStructFallback ownParent, "Parent");
                for (int q = 0; q < states.Length; q++)
                {
                    if (q == si || !states[q].TryGetValue(out FStructFallback qParent, "Parent") || ownParent == null || IntOf(qParent, "Index") != IntOf(ownParent, "Index")) continue;
                    if (states[q].TryGetValue(out bool qEnabled, "bEnabled") && !qEnabled) continue;
                    int trb = IntOf(states[q], "TransitionsBegin", 0), trn = IntOf(states[q], "TransitionsNum", 0);
                    bool leadsHere = false;
                    for (int tr = trb; tr < trb + trn && tr < info.Transitions.Length; tr++)
                    {
                        string trigger = TextOf(info.Transitions[tr], "Trigger");
                        if (!(trigger.Contains("OnStateCompleted", StringComparison.Ordinal) || trigger.Contains("OnStateSucceeded", StringComparison.Ordinal)) || IntOf(info.Transitions[tr], "ConditionsNum", 0) != 0) continue;
                        var goes = StructOf(info.Transitions[tr], "State");
                        if (goes != null && IntOf(goes, "Index") == si) leadsHere = true;
                    }
                    if (leadsHere) AddStarts(q, -1, false);
                }
                started.AddRange(orbitStarts);
                row.Starts = string.Join(";", started.Distinct());
                // the conditions of the states on the way down
                var cond = new AbilityRow();
                var why = new SortedSet<string>(StringComparer.Ordinal);
                PathConditions(info, path, prm, cond, why, out bool off);
                row.MinDistance = cond.MinDistance;
                row.MaxDistance = cond.MaxDistance;
                row.MaxAngle = cond.MaxAngle;
                row.Gates = cond.Gates;
                row.Conds = cond.Conds;
                if (row.Conds.Contains("pick(", StringComparison.Ordinal)) row.Conds = FixPickUses(row.Conds, ReadBlackboard(info, nodes[k]));
                foreach (string u in unsaid) { why.Add(u); cond.Unknown = true; }
                row.Unknown = cond.Unknown;
                row.Why = row.Unknown ? string.Join(",", why) : off ? "off" : "";
                rows.Add(row);
            }
        }
        return rows;
    }

    // ---- the orbit that follows a flap back --------------------------------------------------------------------------------------------------------

    static readonly Regex BlackboardFloat = new(@"^\s*GetBlackboardFloat\(\s*GetSource\(\)\s*,\s*""([^""]*)""\s*\)\s*;?\s*$", RegexOptions.CultureInvariant);
    static readonly Regex OwnHealthShare = new(@"^\s*GetHealthPercentage\(\s*GetSource\(\)\s*\)\s*;?\s*$", RegexOptions.CultureInvariant);
    static readonly Regex HealthLessShare = new(@"^\s*GetHealthPercentage\(\s*GetSource\(\)\s*\)\s*-\s*\(\s*GetHealthPercentage\(\s*GetSource\(\)\s*\)\s*\*\s*(" + NumberText + @")\s*\)\s*;?\s*$", RegexOptions.CultureInvariant);

    /// <summary>
    /// Reads an orbit task in the one form the world plays: its state is entered when the use-ability task of a sibling state before it succeeds, it ends after its seconds or early on a tick transition that asks whether the
    /// target is within a distance or the creature's health share has fallen to the floor a state above it stored (the same state the seconds lead to), and that state holds a delay and the cooldown timers.  Sets the row's speed,
    /// duration, `follows` and `orbit` and adds the cooldowns of the state it moves on to; false, with the row untouched, for any other form.
    /// </summary>
    static bool ReadOrbit(TreeInfo info, List<int> path, int si, UObject task, Dictionary<string, Source> binds, Dictionary<string, object> prm, MoveRow row, List<string> afterStarts)
    {
        var states = info.States;
        var nodes = info.Nodes;
        if (!binds.TryGetValue("Target", out var target) || !IsPrimaryTarget(target)) return false;
        foreach (string setting in new[] { "Orbit Distance", "Orbit Distance Tolerance", "Speed Multiplier", "Clockwise", "Duration" })
            if (binds.ContainsKey(setting)) return false;
        if (ExpressionNumber(ExpressionOf(task, "Speed Multiplier")) is not { } speed || !(speed > 0f)) return false;
        if (ExpressionNumber(ExpressionOf(task, "Duration")) is not { } seconds || !(seconds > 0f)) return false;
        if (InstanceNumber(task, null, "Orbit Distance") is not { } distance || InstanceNumber(task, null, "Orbit Distance Tolerance") is not { } tolerance || !(distance > 0) || !(tolerance >= 0)) return false;
        string direction = (ExpressionOf(task, "Clockwise") ?? "").Trim();
        direction = direction == "RandBool()" ? "rand" : direction == "true" ? "cw" : direction == "false" ? "ccw" : "";
        if (direction.Length == 0) return false;
        // what its state does besides circling: an effect on the creature and the stop on crowd control, which the world reads as this task's own
        int tb = IntOf(states[si], "TasksBegin", 0), tn = IntOf(states[si], "TasksNum", 0);
        for (int j = tb; j < tb + tn && j < nodes.Length; j++)
        {
            if (nodes[j] == null) return false;
            if (nodes[j].TryGetValue(out bool enabled, "bTaskEnabled") && !enabled) continue;
            string c = ClassOf(nodes[j], "TaskClass");
            if (c != "AoCSTT_ApplyEffect" && c != "STT_InterruptOnCrowdControl_C" && c != "STT_Orbit_C") return false;
        }
        // the ability whose success enters it: the use-ability task of a state under the same parent that moves on to it when it succeeds
        states[si].TryGetValue(out FStructFallback ownParent, "Parent");
        if (ownParent == null) return false;
        long follows = 0;
        for (int q = 0; q < states.Length; q++)
        {
            if (q == si || !states[q].TryGetValue(out FStructFallback qParent, "Parent") || IntOf(qParent, "Index") != IntOf(ownParent, "Index")) continue;
            if (states[q].TryGetValue(out bool qEnabled, "bEnabled") && !qEnabled) continue;
            bool leadsHere = false;
            int trb = IntOf(states[q], "TransitionsBegin", 0), trn = IntOf(states[q], "TransitionsNum", 0);
            for (int tr = trb; tr < trb + trn && tr < info.Transitions.Length; tr++)
            {
                var goes = StructOf(info.Transitions[tr], "State");
                if (TextOf(info.Transitions[tr], "Trigger") == "OnStateSucceeded" && IntOf(info.Transitions[tr], "ConditionsNum", 0) == 0 && goes != null && IntOf(goes, "Index") == si) leadsHere = true;
            }
            if (!leadsHere) continue;
            int qb = IntOf(states[q], "TasksBegin", 0), qn = IntOf(states[q], "TasksNum", 0);
            for (int j = qb; j < qb + qn && j < nodes.Length; j++)
            {
                if (nodes[j] == null || ClassOf(nodes[j], "TaskClass") != "AoCSTT_UseAbility") continue;
                if (nodes[j].TryGetValue(out bool taskEnabled, "bTaskEnabled") && !taskEnabled) continue;
                var use = InstanceOf(nodes[j], info.Defaults);
                if (use == null || !use.TryGetValue(out FStructFallback id, "AbilityId") || id == null || GuidOf(id) == 0) return false;
                if (follows != 0 && follows != GuidOf(id)) return false;
                follows = GuidOf(id);
            }
        }
        if (follows == 0) return false;
        // how it ends: after its seconds, or on a tick when the target is within a distance or the creature's health share is at the floor; both go to the same state
        var onPath = new HashSet<int>(path);
        int completed = -1, ticked = -1;
        double gap = -1, share = -1;
        int trb2 = IntOf(states[si], "TransitionsBegin", 0), trn2 = IntOf(states[si], "TransitionsNum", 0);
        if (trn2 != 2) return false;
        for (int tr = trb2; tr < trb2 + trn2 && tr < info.Transitions.Length; tr++)
        {
            var t = info.Transitions[tr];
            var goes = StructOf(t, "State");
            int to = goes != null ? IntOf(goes, "Index") : -1;
            string trigger = TextOf(t, "Trigger");
            int cb = IntOf(t, "ConditionsBegin", 0), cn = IntOf(t, "ConditionsNum", 0);
            if (t.TryGetValue(out bool transitionEnabled, "bTransitionEnabled") && !transitionEnabled) return false;
            if (trigger == "OnStateCompleted" && cn == 0)
            {
                completed = to;
            }
            else if (trigger == "OnTick" && cn == 2 && cb + 1 < nodes.Length)
            {
                ticked = to;
                var near = nodes[cb];
                var hurt = nodes[cb + 1];
                if (near == null || hurt == null || TextOf(near, "Operand") != "Copy" || TextOf(hurt, "Operand") != "Or" || IntOf(near, "DeltaIndent", 0) != 0 || IntOf(hurt, "DeltaIndent", 0) != 0) return false;
                if (ClassOf(near, "ConditionClass") != "AoCSTC_DistanceCheck" || ClassOf(hurt, "ConditionClass") != "STC_FloatDifference_C") return false;
                var nearAtom = Encode(info, near, onPath, prm);
                if (nearAtom.Unknown || nearAtom.Kind != "dist" || nearAtom.Inverse || !(nearAtom.Value >= 0)) return false;
                gap = nearAtom.Value;
                // the float difference: the stored floor (a blackboard variable) against the creature's own health share, with the class's own comparison (greater or equal, no difference expression)
                InstanceData(hurt, info.Shared, out var compare, out _);
                if (compare == null || HasInstanceProperty(compare, null, "Compare Operation") || HasInstanceProperty(compare, null, "Difference Expression")) return false;
                var hurtBinds = BindingsOf(info, hurt);
                foreach (string setting in new[] { "Left Expression", "Right Expression", "Compare Operation", "Difference Expression" })
                    if (hurtBinds.ContainsKey(setting)) return false;
                var left = BlackboardFloat.Match(ExpressionOf(compare, "Left Expression") ?? "");
                if (!left.Success || !OwnHealthShare.IsMatch(ExpressionOf(compare, "Right Expression") ?? "")) return false;
                // the state above that stores the floor: its variable, and the share of the health it had that the floor is under it
                foreach (int ps in path)
                {
                    if (ps == si) continue;
                    int pb = IntOf(states[ps], "TasksBegin", 0), pn = IntOf(states[ps], "TasksNum", 0);
                    for (int j = pb; j < pb + pn && j < nodes.Length; j++)
                    {
                        if (nodes[j] == null || ClassOf(nodes[j], "TaskClass") != "STT_SetBBFloat_C") continue;
                        if (nodes[j].TryGetValue(out bool setEnabled, "bTaskEnabled") && !setEnabled) continue;
                        var set = InstanceOf(nodes[j], info.Defaults);
                        if (set == null || NameOf(set, "Variable Name") != left.Groups[1].Value) continue;
                        var value = HealthLessShare.Match(ExpressionOf(set, "Value Expression") ?? "");
                        if (!value.Success || share >= 0) return false;
                        share = Parsed(value.Groups[1]);
                    }
                }
                if (!(share > 0 && share < 1)) return false;
            }
            else
            {
                return false;
            }
        }
        if (completed < 0 || completed != ticked || completed >= states.Length) return false;
        // the state it moves on to: a delay, the cooldown timers and the removal of the effect, with no transition of its own (it finishes into the state above)
        var next = states[completed];
        if (IntOf(next, "TransitionsNum", 0) != 0) return false;
        double low = 0, high = 0;
        int delays = 0;
        var timers = new List<string>();
        int nb = IntOf(next, "TasksBegin", 0), nn = IntOf(next, "TasksNum", 0);
        for (int j = nb; j < nb + nn && j < nodes.Length; j++)
        {
            if (nodes[j] == null) return false;
            if (nodes[j].TryGetValue(out bool nextEnabled, "bTaskEnabled") && !nextEnabled) continue;
            string c = ClassOf(nodes[j], "TaskClass");
            if (c.Length == 0)
            {
                InstanceData(nodes[j], info.Defaults, out var none, out var str);
                if (none != null || str == null || !HasInstanceProperty(null, str, "Duration") || !HasInstanceProperty(null, str, "RandomDeviation") || (InstanceBool(null, str, "bRunForever") ?? false)) return false;
                if (InstanceNumber(null, str, "Duration") is not { } wait || InstanceNumber(null, str, "RandomDeviation") is not { } spread || !(wait >= 0) || !(spread >= 0)) return false;
                low = Math.Max(0, wait - spread);
                high = wait + spread;
                ++delays;
            }
            else if (c == "AoCSTT_Base")
            {
                var timer = InstanceOf(nodes[j], info.Defaults);
                if (timer == null) return false;
                string identifier = NameOf(timer, "TaskIdentifier");
                float cooldown = CooldownOf(info, nodes[j], timer, prm);
                if (identifier.Length > 0 && cooldown > 0f && !identifier.Contains(';') && !identifier.Contains('=') && !identifier.Contains(':')) timers.Add(identifier + "=" + F(cooldown));
            }
            else if (c != "STT_RemoveEffect_C")
            {
                return false;
            }
        }
        if (delays != 1) return false;
        row.Speed = speed;
        row.Duration = seconds;
        row.Follows = follows;
        row.Orbit = Num(distance) + ":" + Num(tolerance) + ":" + direction + ":" + Num(gap) + ":" + Num(share) + ":" + Num(low) + ":" + Num(high);
        afterStarts.AddRange(timers);
        return true;
    }

    public static string MovesTsv(IEnumerable<MoveRow> rows)
    {
        var sb = new StringBuilder();
        sb.Append(MovesHeader).Append('\n');
        foreach (var r in rows)
            sb.Append(r.Archetype).Append('\t').Append(r.Order.ToString(CultureInfo.InvariantCulture)).Append('\t').Append(r.Class).Append('\t').Append(r.Movement).Append('\t').Append(r.State).Append('\t')
              .Append(r.Target).Append('\t').Append(F(r.Arrival)).Append('\t').Append(F(r.NoLos)).Append('\t').Append(r.CheckLos ? "1" : "0").Append('\t').Append(r.StopAtArrival ? "1" : "0").Append('\t')
              .Append(F(r.Speed)).Append('\t').Append(r.Orientation).Append('\t').Append(F(r.Duration)).Append('\t').Append(r.Task).Append('\t').Append(F(r.Cooldown)).Append('\t')
              .Append(F(r.MinDistance)).Append('\t').Append(F(r.MaxDistance)).Append('\t').Append(F(r.MaxAngle)).Append('\t').Append(r.Gates).Append('\t').Append(r.Unknown ? "1" : "0").Append('\t')
              .Append(r.Conds).Append('\t').Append(r.Why).Append('\t').Append(r.Starts).Append('\t').Append(r.Follows == 0 ? "" : r.Follows.ToString(CultureInfo.InvariantCulture)).Append('\t').Append(r.Orbit).Append('\n');
        return sb.ToString();
    }
}
