# npcabilities

Reads what the creatures of the game attack with out of your own game files, for the creatures that play their attacks with their own animation.

    dotnet tools/npcabilities/bin/Release/net8.0/npcabilities.dll read --dir AOC/Content/DesignAssets/Population/NPC/Beast/Rabid [--dir ...] [--senses-dir AOC/Content/DesignAssets/Population] [--out-dir dist/content] [--check]

`scripts/extract_game_data.ps1` runs it as the `npcabilities` step (`-Only tools,npcabilities`); it needs only the game's containers (no map read, about a minute).
The folders it reads are listed in the script (`$NpcFolders`): one per creature kind, holding the kind's Blueprints and the animation montages beside them.
A kind that is not listed keeps the single swing every creature had before. `--check` writes nothing and exits 1 when `--out-dir` holds different files.

It writes four tables (six with `--senses-dir`):

- `npc_abilities.tsv`: one line per use-ability task of a creature Blueprint's state tree: the Blueprint (as `npc_motion.tsv` names it), the ability record, the task's name,
  the seconds the creature waits before it uses the ability again, whether it stands still to use it, the task's place in the tree (`order`) and the conditions the tree puts on it:
  `min_distance`, `max_distance` and `max_angle` the target must satisfy (-1: none), `gates` the cooldown names that must be over, and `unknown` = 1 when a condition is of a kind the
  tool does not say (`why` names it). An angle check of the creature and the target it fights is `max_angle` (the target within so many degrees of the creature's front), or, inverted, the condition `nang(A)` in `conds`: there is a target and it stands more than A degrees off the front (false without a target); the inverse check the other way round (the Ocular's close blink: the fought target's front, measured towards the creature) is `tnang(A)`: there is a target and the creature stands more than A degrees off the target's front; an angle check about any other pair stays held. `fight` is 1 for a task of the state the creature fights in (the openings, idle and ambient abilities are 0). `conds` holds the other conditions as
  short atoms, one group per state of the task's way down (a roll, the creature's own health, the seconds into the fight - also against a number the tree rolls once when a fight begins, for the
  first special attack of the bandits - line of sight, the distance between the centres; a state whose
  list uses `or` or brackets is kept whole, in the order the tree has it). `starts` are the cooldowns the creature starts when it takes the task besides its own: the tasks of the states
  above it may start some. A Blueprint without a tree of its own plays its parent's, and a task below a state the designers switched off is left out.
  `rotate` is "speed:duration" of the Rotate To task (turn towards the target) that runs with the ability, in its state, in one above it or in the child state the tree enters with it: while the ability plays the creature keeps turning to its
  target at `speed` degrees a second (-1: the task names none, so the creature's own rotation rate) for `duration` seconds (0: until the ability is over); empty when no such task runs with it (the Grem's
  Snap and Fury do not turn it; the wolf's bite, the bear's swings and the goblin's swings do).  The child state is the first, in the tree's order, whose enter conditions hold: a state with none, or one that only
  asks whether the creature the ability is cast on is not the creature itself (the healer's "Rotate To Target" next to its "No Rotation"); when a condition is not one of those, every child it could lead to must
  turn the same way for the turn to count.  A child the tree reaches only later, by a transition when a walk state before it is done (the Minotaur's "Move" then "Rotate"), is not entered with the ability and is
  left out.  RotateToTarget and RotateToTargetRestrictive count (the game turns the creature towards the target actor for both; a state whose way down has both keeps the plain one, as the table always said it); RotateToLocation turns
  towards a place the task's expression computes, and is left out.  `rotate_target` is empty when the turn is towards the creature's target of the fight and `cast` when it is towards the creature the ability is cast on (the creature the Use Ability task's own target
  names, as the healer's `Heal Target`); `rotate_if` is `not_self` when the turn happens only while that creature is not the creature itself (the tree enters its "No Rotation" state when it is).  Both come
  after `next`, and `targeting.py` adds `branches` after them.
  The changes of form a creature's tree makes are three more columns, after `rotate_if` and before `branches`, written for the trees the world plays them for (`FormTrees` in Forms.cs: the Hoarder's and the Animated Armor Blaster's; every other tree keeps them
  empty): the tree's tasks that set an animation value, targetable or the nameplate (`AoCSTT_SetAnimBPValue`, `STT_SetTargetable_C`, `STT_ToggleNameplate_C`). `forms` is `start:WHAT=VALUE` for what the tree sets when it begins the ability
  (the tasks of its state and the states above it) and `end:WHAT=VALUE` for what it sets when the ability is over (the states the tree enters by completion that only set a form), ';' between them; WHAT is `anim.NAME` (VALUE the task's bool, 0 or 1, and
  `/F` after it when its float is not 0), `targetable` or `nameplate`. `leash` is `first` or `home` for an ability the tree plays below its Leash state, before or after the state that walks the creature home, else empty. `spawn_forms` is what the
  tree sets before the creature first idles (the same cell on every row of the Blueprint): the Hoarder starts untargetable with its nameplate hidden. The Hoarder's Recovery states (it closes, waits and opens again in a fight) stay held: their rows say why.
  `arrival` is how near its target the creature's approach brings it: the arrival distance of the move-to-target task in a state directly below the Combat state (-1: none). A creature whose attacks
  launch projectiles casts from as far as its tree allows (the largest `max_distance` of those tasks) and closes in to that distance between two casts. A timer of the tree that holds a charge once its seconds have passed since it was emptied (the accumulator tasks: a global cooldown, a special
  attack's) is said as a cooldown named `acc.<identifier>`: the task's `gates` hold it, and `starts` has it as `acc.<identifier>=seconds` (or `=low~high` when the tree rolls the seconds anew each
  time) for the task whose completion empties it (a state of the tree that moves on when it is done to one that consumes the timer's charge, or, when the ability only succeeded, to one that starts the timer over: the Flame Throw's own 10 to 15 s); a task that compares the fight's clock with a number the tree generates at the start of the fight (a stored or generated number, or the
  random number a "Generate Random Float In Range" task draws between its Min and Max: the goblins' wait before they rally; a "Generate Float" task whose expression is a range with a chance of a plain number in its place, the arsonists' first Flame Throw and Flame Burst) is said with `fcr`. A condition that asks whether a hated or perceived character passes a filter ("GetArraySize(GetHatedCharacters() # {GetDistanceBetween(GetSource(),@) < 250.}) > 0": the Flame Ring's "a hated target within 250 cm") is the selector's atom with no scores and no variable, `pick(hated,product,g,,d;250;lt)`. A selector whose variable the ability task's own target expression reads (`GetBlackboardGuid(GetSource(),"Target")`) aims the cast at its winner (`t`). A few abilities the world
  cannot play yet are left out whatever their conditions say: their rows are `unknown`, and `why` says what they wait for (a change of form, a spawn, a montage with no hit; the Frost Spiders' Spawn Spiderlings is played now: the world brings its two creatures, where the tree has it on: the rare Ysshokk's, not the common Frost Spider's).
  `targeting.py` finishes the table: its last column `branches` lists the montages an ability enters when its root motion is obstructed, `obstructed:montage` separated by ';' (the conditional branch of
  the ability record is bound to the movement event RootMotionObstructed, a body in the ability's freeze box; a branch bound to another movement event or entering a named section of a montage is not
  listed), and a row held for "a hit notify in its montage" is played (`unknown` 0, `why` empty) once the ability's montage has a hit window of a key the ability has a hit for, or such a branch montage has
  a hit notify of one.
  A move that hurts nobody (a growl, a yawp, a rally) is read like any other; whether the world plays it as a show is decided by its ability record, not by this table.
  A tree takes some settings from its parameters (the distance of a bite, whether the creature may pounce); the tool reads them from the Blueprint's reference to the tree and the tree's
  own defaults and folds them in: a condition that compares parameters is decided when the table is made, and a task a parameter switches off for the creature has `why` = `off`.
  A cooldown a task takes from a parameter (the Goblin Flayer's Overhead Slash waits as long as its Blueprint's parameter says) is that parameter's value for the creature. The time into the fight is
  read from the tree's fight timer, whichever name the tree gives the timer task (a plain timer task of the state the fight begins in or runs in); a wait on the tree's own clock (how long the creature's tree has run: the clock the
  tree's cooldowns read too, not the fight's) is said as `tt(op,seconds)`. A condition that counts the effects the creature itself carries (a rally's) holds none: nothing in the world puts
  one on a creature, so the count is 0.
- `npc_montages.tsv`: one line per animation montage: its object path as an ability record names it, the ids the network layer knows the montage and its package by,
  its length in seconds at a play rate of 1, its rate scale, its sections (`name:start:next`), its hit notifies (`time:key`; the key picks which hit of the ability lands) and
  its root motion (`time:x:y:z`, in cm from where the creature stood when the montage began, x ahead of it and y to its right: how far the animation carries the creature,
  read from the root bone of the animations the montage's first slot track plays, segment after segment (a segment travels what its animation travels between the segment's first and last
  time, the other way round at a negative play rate, and the next segment goes on from where the creature then stands; empty for a montage that stays in place) and `root_unreadable`: 1 for a
  montage whose animation moves the creature in a form the tool cannot read (an animation stored in a form other than the three it reads, a looping or composite segment, a further slot track
  that moves the root); its root motion is empty then, and a creature does not play an ability whose
  montages are all unreadable (one that has other montages plays those; the unreadable one is left out of its choice). The three forms are the engine's per-track and variable-key forms and the
  Animation Compression Library's (`Acl.cs`: the translation of the root bone's track, read the way the client's own decompression reads it). The client moves a creature along that travel by itself while the
  montage plays. `anim_end` is the time of the montage's animation-end notify (the animation is over there and the rest of the montage is its blend out): the creature's ability task is
  done at that time, and the cooldowns the task starts run from there. It is filled for the folders the extractor lists as `$NpcAnimEndFolders` (the bandits) and empty for the others,
  whose cooldowns run from the start of the cast. `fires` is `time:key` for every notify of the montage that launches a projectile (the time in seconds at a play rate of 1; the key picks the
  ability's projectile record).  A throw has two notifies: a spawn notify makes the projectile (its `ProjectileKey`) and a fire notify lets it go.  A fire notify that does not fire an existing projectile (its
  `bFireExistingProjectile` saved false) makes the projectile itself and names it with its own `ProjectileKey`; any other fire, and a property at its default is not saved so this is the usual one, lets go the oldest
  projectile that a spawn notify made and no fire has let go (the newest when its `SelectionOrder` is Newest), whatever `ProjectileKey` it carries, and takes that spawn notify's key.  The notifies are taken in
  the montage's own order.  A fire that finds none waiting (a montage with no spawn notify) keeps its own key, 0 when it names none.  `npcabilities selftest` checks the rule on made-up notifies (no game files are read): the projectile leaves the creature there, flies by its record's speed and path, and lands the hits of its record when it arrives.
  `hit_windows` is `start:end:key` for every hit-window notify state of the montage (`AoCAnimNotifyState_AbilityHit`, kept in the event's `NotifyStateClass`, with the key in its `AbilityHitKey`): while
  the state is open its tick lands the hit of the ability that the key names, once on each target the hit's targeting record reaches; a state that allows several hits (`bEnableMultipleHits`) has a
  fourth field, `interval` (`HitIntervalInSeconds`, 0.001 when it names none), and lands the hit on a target again every `interval` seconds the target stays in reach.
  `snapshots` is the time of every notify of the montage that stores the place of the cast's target (`AoCAnimNotify_TargetSnapshot`; seconds at a play rate of 1, `;` between them, in time order; empty for
  a montage with none): the game keeps the target's position at that moment with the cast, and the hit volumes whose origin is the AoE place (`aoe-sphere` below) are swept there when the hit notify falls due.
- `npc_moves.tsv`: one line per movement task of a creature Blueprint's fight, in the order its state tree has its states. A creature walks as its tree says: between two casts it takes the first
  walk whose states' conditions hold, and the task says where it walks to and how near it comes. `archetype` and `order` are the ones `npc_abilities.tsv` uses (the place of the task's state in the tree,
  so a walk and an attack are put in one order); `class` is the task's class (`AoCSTT_MoveToTarget`, `AoCSTT_Movement`, `STT_Backpedal_C`, or any other movement class a Combat state holds, which is
  `unknown`), `movement` the type of an `AoCSTT_Movement` task (`MoveToTarget`, `MoveToLeashLocation`, `MoveToLocation`), `state` the states from Combat down. `target` is empty for the creature's own
  target, `bb:NAME` for the actor a selector of the tree keeps in the variable NAME (the Flame Throw's "Target", the heal's "Heal Target"). `arrival` is ArrivalDistance (cm): the walk ends when the creature
  is that near its target. `no_los` is MinDistanceIfNoLoS (0 when the task does not set it) and `check_los` bCheckLOSAtArrival (1 when the task does not set it): while the creature does not see its target the
  arrival is the lesser of `arrival` and `no_los`, so it goes on walking until it sees the target again or is that near (the game's own move request keeps the lesser of the two).
  `stop_at_arrival` is bStopAtArrival, `speed` the task's speed multiplier, `orientation` its OrientationType and `duration` the seconds a backpedal lasts (-1: not a timed task). A backpedal
  (`STT_Backpedal_C`, Blueprint bytecode) whose speed multiplier is not 1 is `unknown` (`why` "speed multiplier N is not read"): nothing in the data says how the task moves the creature with it. `task` and `cooldown` are the
  task's own cooldown name and seconds, and `starts` (the last column) the cooldowns the creature starts when it takes the walk besides its own, `name=seconds` joined by `;` as `npc_abilities.tsv` writes them: the timers of the
  other tasks of the state that holds the walk (a marker task, as the Minotaur Hunter's step back has; not a use-ability task, whose timer is its move's), and of the state the tree runs just before it under the same parent when that state moves on to it (the Frost Spider's cooldown state in front
  of its step back). A timer of a state above the walk (a marker task of a parent state) is not the walk's: the game sets a timer when the state of its task succeeds, so the timers of the parent states are set by what succeeds under
  them, and the abilities' rows start those timers. `min_distance`, `max_distance`, `max_angle`, `gates`, `unknown`, `conds` and `why` say the conditions of the states on the task's way down exactly as
  `npc_abilities.tsv` says them (-1: none; `why` is `off` for a task a parameter of the tree switches off). A task whose class or settings the tool does not read is `unknown` and its `why` names it.
  The last two columns, `follows` and `orbit`, are for an orbit (`STT_Orbit_C`) of the one form the raven family's tree has: a state the tree enters when the use-ability task of the state before it succeeds (`follows` is that
  ability), whose seconds and speed multiplier are `duration` and `speed`, that ends early on a tick transition (the target within a distance, or the creature's health at or under the floor an earlier state stored: a share of
  the health it had) and moves on to a state that waits a delay and starts cooldown timers (they are this row's `starts`, begun when that wait is over).  `orbit` is
  `distance:tolerance:direction:exit_gap:floor:pause_low:pause_high` (cm, cm, `rand`/`cw`/`ccw`, cm, the share, seconds, seconds); both columns are empty for every other row, and an orbit of any other form stays `unknown`.
  worldd reads it beside `npc_abilities.tsv` (the same folder; a folder without it has no walks, and every creature keeps the approach it had). A creature whose tree has no movement task is
  not in it.
- `npc_targeting.tsv` (`targeting.py`, from content.db): where each listed ability's hit lands, one line per targeting record of the ability (`key`):
  - `discovery` is how the record finds its target: `none`, `prefers_active` (what the creature fights now, else the one the cast was aimed at), `only_locked` (the one the cast was aimed at),
    `only_active` or `prefers_locked`.
  - `check_validity` says whether the record measures anything. At 0 the hit lands on that target wherever it stands, and the distance and angle on the line are only what the record states, not
    tested (the wolf's and the bear's bites and swings, the Grem's snap, the goblin's swings are of this kind). At 1 the target part tests: `cone_check` 1 = the target's body is no farther than `distance`
    (cm) from the point `distance_center` ahead of the creature, no nearer than `min_distance`, and within half of `angle` (degrees) either side of the creature's facing turned by `angle_center` (an
    angle of 0 or 360 is all round); `los_check` 1 = the creature has to see the target.
  - `volumes` is how many shapes the record sweeps, and `shapes` lists them: `aoe-sphere:radius:los` (a sphere whose origin is the AoE place the ability stored: the target's place at the montage's
    snapshot (`snapshots` of `npc_montages.tsv`), else the creature's own; the volume's own offset does not count and a sphere needs no turn), `sphere:ox:oy:oz:radius:los` and `box:ox:oy:oz:hx:hy:hz:yaw:los` (centred ox ahead of the creature, oy to its right and oz above
    its feet, in cm; `los` 1 = the target has to be seen), `cone:ox:oy:oz:angle:min:max:yaw:los` (the apex ox ahead of the creature, negative for one behind it: a cone's heights are lengths along its axis from the apex, `angle` is how wide it is in all, `yaw` how far its axis is turned from the creature's facing; the Flame Burst's apex is 2 m behind the creature, so its cone begins at the creature itself) and `other:why` for a volume the world cannot place (a capsule, a point, a hollow or moving one, a tilted cone, a cone that names a start radius, another origin). An enemy whose body overlaps
    a volume is hit; an ability with a volume of the last kind is not animated, and the creature keeps its single swing.
  - `freeze` (none, pause or stop), `freeze_distance` (cm ahead of the creature's scaled body), `freeze_scale` (the creature's own radius counts this many times) and `ignore_non_target` (1: only the
    ability's target counts) say what the ability record says its root motion does when a body comes ahead of the creature. A creature whose lunge `stop`s halts it for the rest of the montage once a body is
    in that box; one whose lunge `pause`s is held while a body is in it, with `bRootMotionObstructed` going out (the client then holds its own copy too), and goes on by what the montage still travels when
    the box is clear. The box decides only where a lunge halts; it never decides whether a hit lands.

- `npc_senses.tsv` and `npc_aggro_curves.tsv` (only with `--senses-dir`, which the extractor gives the whole population folder: every creature, animated or not): what each creature Blueprint
  notices and how far it follows. One line per Blueprint of the folder whose class descends from the base pawn (1,194 of them), with the settings of its intelligence component along its parents
  (a child sets only what it changes; an empty cell is "no Blueprint on the chain sets it": the game's own default stands):
  - `aggro_radius` (cm) and `aggro_curve` (the curve that scales the radius by the creature's level; `npc_aggro_curves.tsv` holds its factor at the levels 1 to 100: 0.1 at level 1, 0.63 at
    level 2, 1 from level 3), `link_radius` (a pack: creatures this close to one that notices someone);
  - `sight` / `sight_radius` / `sight_vertical` / `sight_cone` (0 or 1, cm, cm, the half angle either side of the creature's facing in degrees), `hearing` / `hearing_radius` / `hearing_vertical`;
  - `threat_cooldown` (seconds), `pc_interval` (seconds between its looks for players), `leash_distance` (cm), `detect_players` (0 or 1);
  - `leash_anchor` is `combat_start` when the creature's state tree saves the place its fight began as its leash location (866 of the 1,194), else empty.
  The extractor reads the folder in about a minute and keeps the .NET heap under 4 GB (reading every Blueprint peaks near 8 GB without the limit).

worldd reads all five (`--npc-abilities`, `--npc-montages`, `--npc-targeting`, `--npc-senses`, `--npc-aggro-curves`). A creature whose Blueprint is in the first table uses its abilities in the order the tree tries them, among
the tasks of its fight whose conditions the tables can say (the conditions are asked afresh at every try, a roll included); starts each attack with the ability's montage, lands every hit when its notify says, by the hit's targeting record (on the target wherever it stands unless the record measures, and on everyone inside its volumes), stands still for the montage when the task says so,
moves the creature along the montage's root motion as the client does (it stops at a player's capsule and at the edge of the walkable ground, is held or stopped by its freeze box, and the
world says where it is at every step), turns it to its target while the ability plays when the tree says so (the lunge then goes the way the creature faces at each step), keeps the AI's walk orders waiting until
the montage is over, and starts the next attack when the montage is over.  A creature chases its target by a walk that follows it at every step (it never runs to where the target was and waits there) and turns at
its rotation rate: its facing never jumps, and it is never stopped only to turn.

## The people's looks and names

    dotnet tools/npcabilities/bin/Release/net8.0/npcabilities.dll looks [--out-dir dist/content] [--check]
    python tools/npcabilities/looks.py --content-db dist/content/content.db --out-dir dist/content

The same step (`-Only tools,npcabilities`) also writes four tables that dress and name the humanoid NPCs (about a minute more; worldd reads them from the folder of `npc_motion.tsv`):

- `npc_looks.tsv` (`looks`, from the game's containers): one line per pawn Blueprint whose class defaults, or its parents', name an NPCAppearance record: the Blueprint (as `npc_motion.tsv`
  names it), the `appearance` record guid, the `name` the Blueprint carries, and the `race` and `gender` its BaseCharacterInfo sets (empty: the defaults, Kaelar and Male).
- `npc_appearances.tsv` (`looks.py`, from content.db): the NPCAppearance records (shared appearance info, the outfit options, the curve that weighs them and the customization preset a record pins), the customization presets that the records which do not randomize their face pin (their saved face, hair, eyes and colours, and the race and gender of the body they were made for; for a record that pins one, the shared appearance info that has a body for it), the outfits (the item
  appearance records of each slot and the curve that weighs them) and the races and genders each shared appearance info may make. `looks.py` documents the lines.
- `npc_names.tsv` (`looks.py`): the display names of the population instances, asset sets and assets; the game's server takes the NPC's name from the first non-empty list of them.
- `npc_display_names.tsv` (`looks`, from the game's containers): one line per pawn Blueprint the reader knows: the Blueprint (as `npc_motion.tsv` names it), the name the game shows for
  its people (the CharacterName its BaseCharacterInfo component carries, or the nearest parent Blueprint's; empty when neither names it) and where the name was read (`info`, `parent_info`,
  `blueprint` or `none`). The pawn base class's `NPC` is a placeholder, not a name. worldd reads it beside `npc_motion.tsv` for its mob log lines.
- `npc_trees.tsv` (`looks`, from the game's containers): one line per pawn Blueprint that plays a state tree (its own reference, else the nearest parent's): the Blueprint, the `tree`, and whether
  the tree, or a tree one of its states plays, has a task that wanders (`wander`) and one that patrols (`patrol`), 1 or 0. A creature can only do what its tree has states for: the quest
  givers' tree only idles, so they stand at their post whatever their population instance says (worldd reads the Blueprints whose tree has neither task as `standing` NPCs).
- `npc_levels.tsv` (`looks`, from the game's containers): one line per pawn Blueprint the reader knows: the Blueprint (as `npc_motion.tsv` names it), the `level` it names for itself and where
  the level was read (`info`: its own BaseCharacterInfo component sets a Level, `parent_info`: the component's archetype or a parent Blueprint's component does, `none`: no component on the chain
  sets one, so the level is 0). The first Level found wins, along the Blueprint's own component, then the archetype chain of that component,
  then the parent Blueprints' components, nearest first (a child that sets nothing of its own takes its parent's: `Cultist2` has none, `Cultist1` has none, `Cultist` sets 10). A Level that is not
  a number stops the tool. worldd reads it beside `npc_motion.tsv`: a mob whose population records name no level (the placement's override and the instance's range are both 0) takes this one,
  and a missing file keeps every such mob at level 0 (one log line says so).

The tool is a project of its own (it builds on `tools/mapc`'s `Game` class) so that a change to it restamps only its own step.
