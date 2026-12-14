// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
namespace NpcAbilities;

/// <summary>
/// The key of the ability's projectile record that each fire notify of a montage launches.  A throw has two notifies: AoCAnimNotify_SpawnProjectile makes the projectile (its `ProjectileKey` picks the
/// record) and AoCAnimNotify_FireProjectile lets it go.  The fire notify has a `ProjectileKey` of its own too, but the client reads it only when the notify does not fire an existing projectile
/// (`bFireExistingProjectile` false: the notify then makes the projectile itself); with the flag true, which is the class default and so is not saved in a montage, the notify lets go the oldest
/// projectile a spawn notify made and nobody has fired yet, or the newest when its `SelectionOrder` says Newest.  A montage whose fire notify says nothing of its own and whose throw is made by
/// a spawn notify therefore names its projectile only on the spawn notify, and a table that read the fire notify alone wrote key 0 for it (the Skeleton's Rib Toss, the Reaper's Shadow Dart).
/// </summary>
public static class FireKeys
{
    /// <summary>One projectile notify of a montage, in the montage's own order.</summary>
    public readonly record struct Notify(bool Spawn, float Time, int Key, bool FireExisting = true, bool Newest = false);

    /// <summary>
    /// The (time, key) of every fire notify, in the montage's own notify order: a spawn notify puts its key on the list of the projectiles that wait; a fire notify with `FireExisting` takes the oldest
    /// that waits (the newest when it is `Newest`) and, with none waiting, keeps the key it names itself (0 when it names none: a montage with no spawn notify keeps the answer it always had); a fire
    /// notify that does not fire an existing projectile uses its own key and leaves the waiting ones for a later fire.
    /// </summary>
    public static List<(float Time, int Key)> Resolve(IEnumerable<Notify> notifies)
    {
        var waiting = new List<int>();
        var fires = new List<(float Time, int Key)>();
        foreach (var n in notifies)
        {
            if (n.Spawn) { waiting.Add(n.Key); continue; }
            if (!n.FireExisting || waiting.Count == 0) { fires.Add((n.Time, n.Key)); continue; }
            int at = n.Newest ? waiting.Count - 1 : 0;
            fires.Add((n.Time, waiting[at]));
            waiting.RemoveAt(at);
        }
        return fires;
    }

    /// <summary>The checks of `npcabilities selftest` (no game files read): what each kind of montage gets as its fire keys.  The failures, empty when all hold.</summary>
    public static List<string> SelfTest()
    {
        var failed = new List<string>();
        void Check(string what, IEnumerable<Notify> montage, params int[] keys)
        {
            var got = Resolve(montage).Select(f => f.Key).ToArray();
            if (!got.SequenceEqual(keys)) failed.Add(what + ": wanted [" + string.Join(",", keys) + "], got [" + string.Join(",", got) + "]");
        }
        Notify Spawn(float t, int key) => new(true, t, key);
        Notify Fire(float t, int key = 0, bool existing = true, bool newest = false) => new(false, t, key, existing, newest);
        // the key is on the spawn notify only (the Skeleton's Rib Toss: the fire names a targeting record and no projectile)
        Check("key on the spawn notify only", new[] { Spawn(0.45f, 3), Fire(1.58f) }, 3);
        // the key is on the fire notify only, which makes the projectile itself (the flag is off): the spawn notify's key does not matter
        Check("key on the fire notify (not firing an existing projectile)", new[] { Fire(1f, 2, existing: false) }, 2);
        Check("key on the fire notify, a spawn notify of another key before it", new[] { Spawn(0.5f, 7), Fire(1f, 2, existing: false) }, 2);
        // a fire that names a key of its own and fires an existing projectile takes the spawn's key: the client reads the fire's key only when it makes the projectile itself
        Check("a key saved on a fire that fires an existing projectile is not read", new[] { Spawn(0.5f, 3), Fire(1f, 1) }, 3);
        // neither notify names a key: today's answer, 0
        Check("a spawn notify with no key and a fire with none", new[] { Spawn(0.5f, 0), Fire(1f) }, 0);
        Check("a fire notify alone", new[] { Fire(1f) }, 0);
        Check("a fire notify alone with a key of its own", new[] { Fire(1f, 4) }, 4);
        // a fire before any spawn notify finds none waiting and keeps its own key; the spawn after it waits for a later fire
        Check("the fire comes before the spawn", new[] { Fire(0.2f, 5), Spawn(0.5f, 3), Fire(1f) }, 5, 3);
        // two projectiles spawned: each SelectionOrder
        Check("two spawned, oldest first", new[] { Spawn(0.1f, 1), Spawn(0.2f, 2), Fire(1f), Fire(1.1f) }, 1, 2);
        Check("two spawned, newest first", new[] { Spawn(0.1f, 1), Spawn(0.2f, 2), Fire(1f, 0, true, true), Fire(1.1f, 0, true, true) }, 2, 1);
        Check("two spawned, newest then oldest", new[] { Spawn(0.1f, 1), Spawn(0.2f, 2), Fire(1f, 0, true, true), Fire(1.1f) }, 2, 1);
        Check("two spawned, a fire of the first only", new[] { Spawn(0.1f, 1), Spawn(0.2f, 2), Fire(1f, 0, true, true) }, 2);
        // a projectile is let go once: a third fire with none waiting keeps its own key
        Check("more fires than spawns", new[] { Spawn(0.1f, 1), Fire(1f), Fire(1.1f) }, 1, 0);
        // a fire that makes its own projectile leaves the waiting one for the next fire
        Check("a self-made fire leaves the waiting projectile alone", new[] { Spawn(0.1f, 3), Fire(1f, 2, existing: false), Fire(1.1f) }, 2, 3);
        // the spawn notifies and the fires interleave (one wave after another)
        Check("waves", new[] { Spawn(1.5f, 1), Fire(3f, 1), Spawn(8.5f, 3), Fire(10f, 1), Spawn(15.5f, 5), Fire(17f, 1) }, 1, 3, 5);
        // times are carried through unchanged
        var timed = Resolve(new[] { Spawn(0.4f, 3), Fire(1.5f) });
        if (timed.Count != 1 || timed[0].Time != 1.5f) failed.Add("the fire keeps its own time");
        if (Resolve(Array.Empty<Notify>()).Count != 0) failed.Add("a montage with no projectile notify has no fire");
        return failed;
    }
}
