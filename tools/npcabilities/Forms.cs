// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
using System.Globalization;
using CUE4Parse.UE4.Assets;
using CUE4Parse.UE4.Assets.Exports;
using CUE4Parse.UE4.Assets.Objects;
using CUE4Parse.UE4.Objects.StructUtils;
using CUE4Parse.UE4.Objects.UObject;

namespace NpcAbilities;

/// <summary>
/// The changes of form a creature's state tree makes: three kinds of task set what the clients see of a creature and what it is for the players: "set animation value" (a named value its animation
/// reads: the Hoarder's IsClosed, the Animated Armor's BlastMode), "set targetable" and "toggle nameplate".  They sit in the state of an ability the creature plays, in a state above it, or in the
/// states the tree enters when the ability is over (the Hoarder opens, then becomes targetable, then shows its name).  The creature table says them in three more columns:
///   forms        entries `start:WHAT=VALUE` (set when the creature begins the ability) and `end:WHAT=VALUE` (set when the ability is over), ';' between them
///   leash        "first" or "home" for an ability the tree plays on the way home after a broken leash (before or after the walk home), else empty
///   spawn_forms  what the tree sets before the creature first idles, `WHAT=VALUE` joined by ';' (the Hoarder starts untargetable with its nameplate hidden)
/// WHAT is `anim.NAME` (VALUE is the task's bool, 0 or 1, and `/F` follows when its float is not 0), `targetable` or `nameplate` (VALUE 0 or 1).
/// </summary>
public static partial class Reader
{
    /// <summary>
    /// The state trees whose changes of form the world plays: the Hoarder's and the Animated Armor Blaster's.  The game's other trees set animation values, targetable and nameplate as well (the spiders
    /// that wait in ambush, the oozes that drop, the dragons that spawn in, the skeletons that lie in wait); those are played in later slices, one creature family at a time, and keep empty form cells.
    /// </summary>
    static readonly HashSet<string> FormTrees = new(StringComparer.Ordinal) { "ST_Hoarder", "ST_AnimatedArmor_Blaster" };

    const string SetAnimBpClass = "AoCSTT_SetAnimBPValue", SetTargetableClass = "STT_SetTargetable_C", ToggleNameplateClass = "STT_ToggleNameplate_C";

    /// <summary>Whether a task class is one of the three form tasks.</summary>
    static bool IsFormClass(string taskClass) => taskClass == SetAnimBpClass || taskClass == SetTargetableClass || taskClass == ToggleNameplateClass;

    /// <summary>The settings of the form tasks of one state, in the order of its tasks; `onlyForms` is false when the state has another task than a form task or a delay.</summary>
    static List<string> FormTasksOf(TreeInfo info, int state, out bool onlyForms)
    {
        var found = new List<string>();
        onlyForms = true;
        int tb = IntOf(info.States[state], "TasksBegin", 0), tn = IntOf(info.States[state], "TasksNum", 0);
        for (int k = tb; k < tb + tn && k < info.Nodes.Length; k++)
        {
            if (info.Nodes[k] == null) continue;
            if (info.Nodes[k].TryGetValue(out bool enabled, "bTaskEnabled") && !enabled) continue;
            string taskClass = ClassOf(info.Nodes[k], "TaskClass");
            if (!IsFormClass(taskClass))
            {
                if (taskClass.Length > 0) onlyForms = false;   // (the tree's own delay task names no class: a wait between two form tasks is no obstacle)
                continue;
            }
            var task = InstanceOf(info.Nodes[k], info.Defaults);
            if (task == null) { onlyForms = false; continue; }
            if (taskClass == SetAnimBpClass)
            {
                string name = NameOf(task, "PropertyName");
                if (name.Length == 0 || name.IndexOfAny(new[] { ';', ':', '=', '|', '/' }) >= 0) continue;
                bool b = task.TryGetValue(out bool bv, "BoolValue") && bv;
                float f = task.TryGetValue(out float fv, "FloatValue") ? fv : 0f;
                found.Add("anim." + name + "=" + (b ? "1" : "0") + (f != 0f ? "/" + F(f) : ""));
            }
            else if (taskClass == SetTargetableClass) found.Add("targetable=" + (task.TryGetValue(out bool t, "Targetable") && t ? "1" : "0"));
            else found.Add("nameplate=" + (task.TryGetValue(out bool s, "Show Nameplate") && s ? "1" : "0"));
        }
        return found;
    }

    /// <summary>The state the first unconditional "state completed" transition of `state` enters; -1 when it has none.</summary>
    static int CompletedTarget(TreeInfo info, int state)
    {
        int trb = IntOf(info.States[state], "TransitionsBegin", 0), trn = IntOf(info.States[state], "TransitionsNum", 0);
        for (int tr = trb; tr < trb + trn && tr < info.Transitions.Length; tr++)
        {
            var t = info.Transitions[tr];
            string trigger = TextOf(t, "Trigger");
            if (!(trigger.Contains("OnStateCompleted", StringComparison.Ordinal) || trigger.Contains("OnStateSucceeded", StringComparison.Ordinal)) || IntOf(t, "ConditionsNum", 0) != 0) continue;
            if (t.TryGetValue(out bool on, "bTransitionEnabled") && !on) continue;
            var goes = StructOf(t, "State");
            int index = goes == null ? -1 : IntOf(goes, "Index");
            if (index >= 0 && index < info.States.Length) return index;
        }
        return -1;
    }

    /// <summary>
    /// The form tasks the tree puts through while it follows `from` by completed states, up to the first state that does something else: the tasks of each state it enters, in order.
    /// `needForm`: a state with no form task ends the way too (after an ability: a wait is not part of "when it is over").
    /// </summary>
    static List<string> FormsAfter(TreeInfo info, int from, bool needForm)
    {
        var found = new List<string>();
        int at = from;
        for (int step = 0; step < 8; step++)
        {
            int next = CompletedTarget(info, at);
            if (next < 0) break;
            if (info.States[next].TryGetValue(out bool enabled, "bEnabled") && !enabled) break;
            var tasks = FormTasksOf(info, next, out bool onlyForms);
            if (!onlyForms || (needForm && tasks.Count == 0)) break;
            found.AddRange(tasks);
            at = next;
        }
        return found;
    }

    /// <summary>The `forms` cell of the use-ability task of state `si`: what the tree sets when it begins the ability (the form tasks of its state and the states above it) and when it is over.</summary>
    static string FormsOf(TreeInfo info, List<int> path, int si)
    {
        var entries = new List<string>();
        foreach (int p in path) entries.AddRange(FormTasksOf(info, p, out _).Select(t => "start:" + t));
        entries.AddRange(FormsAfter(info, si, needForm: true).Select(t => "end:" + t));
        return string.Join(";", entries);
    }

    /// <summary>
    /// The `leash` cell of the task: an ability the tree plays below its Leash state, which the creature enters when it breaks its leash.  "first": the ability comes before the state that walks the creature
    /// home (the Animated Armor drops out of blast mode, then walks); "home": after it (the Hoarder walks home, then closes).  Empty for a task that is not below such a state.  The walk home is the
    /// state whose movement task goes to the leash location (the Animated Armor's) or to a location (the Hoarder's, whose tree binds it to the same place).
    /// </summary>
    static string LeashOf(TreeInfo info, List<int> path)
    {
        int at = path.FindLastIndex(p => string.Equals(TextOf(info.States[p], "Name"), "Leash", StringComparison.OrdinalIgnoreCase));
        if (at < 0 || at + 1 >= path.Count) return "";
        int leash = path[at], mine = path[at + 1], home = -1;
        for (int q = 0; q < info.States.Length; q++)
        {
            if (!info.States[q].TryGetValue(out FStructFallback par, "Parent") || IntOf(par, "Index") != leash) continue;
            int tb = IntOf(info.States[q], "TasksBegin", 0), tn = IntOf(info.States[q], "TasksNum", 0);
            for (int k = tb; k < tb + tn && k < info.Nodes.Length; k++)
            {
                if (info.Nodes[k] == null || ClassOf(info.Nodes[k], "TaskClass") != "AoCSTT_Movement") continue;
                var task = InstanceOf(info.Nodes[k], info.Defaults);
                if (task != null && EnumOf(task, "MovementType") is "MoveToLeashLocation" or "MoveToLocation")
                {
                    home = q;
                    break;
                }
            }
            if (home >= 0) break;
        }
        return home < 0 || mine < home ? "first" : "home";
    }

    /// <summary>
    /// The `spawn_forms` cell of a tree: what it sets before the creature first idles.  The first state it enters is the first child of the root, then the first child of that, down to a leaf; the
    /// states that follow by completion (a wait, then the form tasks) are put through up to the first state that does something else.
    /// </summary>
    static string SpawnFormsOf(TreeInfo info)
    {
        if (info.States.Length == 0) return "";
        var found = new List<string>();
        int at = 0;
        for (int depth = 0; depth < 16; depth++)
        {
            found.AddRange(FormTasksOf(info, at, out _));
            int child = -1;
            for (int q = at + 1; q < info.States.Length && child < 0; q++)
            {
                if (info.States[q].TryGetValue(out FStructFallback par, "Parent") && IntOf(par, "Index") == at && !(info.States[q].TryGetValue(out bool enabled, "bEnabled") && !enabled)) child = q;
            }
            if (child < 0) break;
            at = child;
        }
        found.AddRange(FormsAfter(info, at, needForm: false));
        return string.Join(";", found);
    }
}
