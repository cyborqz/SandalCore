# Go services

Platform services for the live backend (architecture spec:
`docs/superpowers/specs/2026-09-28-backend-architecture-design.md`).

| Binary | Listens | Role |
|---|---|---|
| `auth` | HTTP `127.0.0.1:8081`, gRPC `127.0.0.1:50051` | The launcher's login/register API; `AuthService.ValidateToken` for other services |
| `character` | gRPC `127.0.0.1:50052` | `CharacterService`: the runtime writer of character records (`charimport` is the offline exception); checks a new character's race, gender, class and customization against `content.db` (below), gives it its class's starting kit and saves its items ("Items and inventory") |
| `citynode` | gRPC `127.0.0.1:50055` | `CityNodeService` (Nodes 1): the live state of the game world's city nodes (level, XP, vassal link), the node clock and the stream of changes; API-first, see "City nodes" below |
| `quests` | gRPC `127.0.0.1:50058` | `QuestService` (quests, slice 1): the saved quest log of each character (the quests it took, finished and the variables), the inbox of GM commands for a character; API-first, see "The quest service" below |
| `charimport` | - | Carries the legacy `dist/Release/data/characters.json` into the database (race, gender, class and appearance taken from each character's `create_info`) |
| `mesh` | gRPC `127.0.0.1:50053` | `MeshService`: world-server registry and placement (one world: worldd when it has registered, else the configured static world `AOC_MESH_STATIC_WORLD`, none by default) |
| `gateway` | ICS gRPC over TLS `127.0.0.1:443`, gRPC `127.0.0.1:50054` | The game client's session, world and character screens and Play; `GatewayService.RedeemTicket` for world servers |

The C++ world server, `worldd` (`server/worldd`, UDP `127.0.0.1:7777`), is started by `run`; see
`server/worldd/README.md`.

Every internal gRPC server (auth, character, citynode, mesh, and the gateway's internal port) refuses calls
without the service token (`internal/svcauth`): "authorization: Bearer" and 64 hex digits from
`dist\services\service.token`. `run` creates that file once, readable by this user only; the
gateway and worldd send it. The game client's ICS stream does not use it.

## Run

```powershell
scripts\services.ps1 up      # PostgreSQL in Docker
scripts\services.ps1 build   # build auth, character, citynode, nodectl, worldctl, charimport, mesh and gateway into dist\services: only those whose sources changed (`stale` lists them)
scripts\services.ps1 run     # build, then start auth, character, citynode, mesh, gateway and dist\Release\worldd.exe hidden, logging to files
scripts\services.ps1 stop    # stop those processes (worldd included)
scripts\services.ps1 login   # sign in with config\dev_login.local.json, save the token for tether_server
scripts\services.ps1 down    # stop the containers (the data volume is kept)
```

`run` starts auth, character, citynode, mesh, gateway and worldd without windows. Each writes its log (slog, on
stderr) to `dist\services\logs\<name>.log` and anything on stdout to `<name>.out.log`; the previous
run's files are kept as `<name>.prev.log` and `<name>.out.prev.log`. It waits a moment and fails,
naming the service, its exit code and its log, if one has already exited. It refuses to start
while any of them is still running from this checkout: `stop` them first. `stop`
terminates the processes outright (there is no graceful drain). The services keep no state that
outlives them, but the gateway's live client sessions are dropped: a game client connected to it
loses its session. `stop` needs neither Go nor Docker.

`run` clears `AOC_MESH_STATIC_WORLD`: worldd registers itself, and a static world would take players
whenever worldd's heartbeats lapse, with tickets worldd could never redeem.

The whole stack with the game client is `launch.bat` (`scripts\launch_all.bat` does the work and
takes no arguments): the Go services and worldd, the tether and the launcher window. Build worldd
first (`scripts\build.ps1 -Target worldd`). It first stops any of them left running from this checkout.
`launch_all.bat` checks that the process on each port it waits for (TCP, and the UDP ports of worldd, 7777,
and tether_server, 19021) is the expected program running from this checkout. The same program from another
checkout or worktree fails the launch, as does anything else, with `port N is held by <name> (pid P) at
<path>`. Stop the other checkout's servers first. When it fails, it points to the log files above.

The game client learns its session token from tether_server. `launch_all.bat` starts it with
`--login-token-file`, which makes it hand a game client on this machine (127.0.0.0/8 only) the
token launcher.exe saved at login, `dist\Release\data\ics_auth_token.txt`; without the flag it sends
the emulator token, which the gateway refuses, and never reads the file. `launch_all.bat` deletes
the file from an earlier sign-in first. It then just opens the launcher window: you sign in there
(or "Keep me signed in" does it) and press LAUNCH GAME, which starts the game client with the tether
port and the arguments of `config\server.json`. To sign in without the launcher window, put an
account registered through the launcher in `config\dev_login.local.json`
(git-ignored; `launch_all.bat` does not copy `*.local.json` into `dist`):

    {"username": "admin", "password": "..."}

and `scripts\services.ps1 login` signs in with it and saves the token for tether_server. The file
is read as UTF-8, so passwords with non-ASCII characters work.

The gateway serves TLS with `certs\server.pem` and `certs\server.key`, relative to the directory
it runs in (the repo root under `services.ps1`), the certificate `launch_all.bat` makes the client
trust. The key is not in git, so a fresh clone or worktree has none, and the gateway refuses to
start without it (it never falls back to plaintext). It checks the key before it opens the
database. For `launch_all.bat` in a worktree, copy the main checkout's `certs\server.key` into the
worktree's `certs\`: `certs/*.key` is git-ignored.
`AOC_GATEWAY_TLS_KEY` and `AOC_GATEWAY_TLS_CERT` point the gateway alone elsewhere.

A client whose TLS handshake fails is logged as `WARN ics: TLS handshake failed remote=...
err=...` in `gateway.log`. The gateway's gRPC library requires the client to offer ALPN `h2`. If
the log says `missing selected ALPN property`, set `GRPC_ENFORCE_ALPN_ENABLED=false` for the
gateway: the game client has only been proven against the retired grpc-c++ login server, which does not
enforce ALPN. `services.ps1 run` passes its environment on, so in a console run
`set GRPC_ENFORCE_ALPN_ENABLED=false` and then `scripts\launch_all.bat` from that console.

What the gateway answers the game client:
- Replies echo the request's `system_data`; pushes echo nothing.
- `PlayRequest` is acknowledged at once (status 1), before the character lookup, placement and
  join ticket, as the real server does. On success a status report and the `PlayReply` with the
  world address and ticket follow, 400 ms apart. A failure after the acknowledgement is one
  `PlayReply` with an error code:
  - 59: the character is missing, is not this account's, or was deleted meanwhile;
  - 51: no world server;
  - 22: anything else, a mesh that is not listening included.
- Creating a character answers 24 when its data is over 64 KiB or its name over 64 bytes, or when the
  character service refuses its race, gender, class or customization ("Character creation" below), 47
  when the name is taken, and 48 beyond 16 characters per account. The character service checks this limit
  inside the creation transaction, so simultaneous sessions cannot exceed it. Offline `charimport` preserves
  existing characters without applying this runtime cap. The production gateway uses the shared limit of 16;
  `ics.Config.MaxCharacters` is an internal per-stream guard, not a configurable account limit. With no usable `content.db` the
  character service refuses every creation, and the client gets an internal error, 22 (the reason is in
  the gateway's and the character service's logs). A refused create is a `CreateCharacterReply` with an
  empty body that echoes the request's tracking tag.
- Deleting a character that is not there answers SUCCESS, like the old login server.
- `AuthRefreshRequest` checks the login token again: once it has expired (after 24 h) the session
  ends with 40. A session request with a token the auth service does not know is answered 40 as well,
  and any other request on a stream with no session 43.

The status numbers are the game executable's own `IcsStatusCodeEnum` (`proto/ics_common.proto` keeps its
names; `internal/ics/testdata/ics_status_codes_exe.txt` is the dump they are tested against): a result is
0-3 (success 0, acknowledged 1, pending 2, stream finished 3) and an error 10-127 (internal 22, invalid
request 24, authentication failed 40, session check failed 43, existing name 47, character count 48,
play reservation no server 51, character record not found 59, world offline 65, session terminations
100-105). The repo's first numbers for the errors (the 2xx ones) were not the executable's, and the client
left a call that got one waiting for its 10 s expiry: a refused create hung that long, and the next
create said "Cannot set new client state". Only 0 and 1 have been seen answered in play; that an error
number shows the client's dialog at once is what the executable's enum says, not yet a recording.

With the Go auth service, register once through the launcher's Register button.
Then, to keep a character the retired login server saved in `dist\Release\data\characters.json`:

```powershell
dist\services\charimport.exe -account <your username>
```

It prints one line per character and a summary (`imported N, already present N, conflicts N,
invalid N`) and never overwrites, so a rerun is safe: a character that is already present is
reported and is not an error (exit 0). It exits 1 when a character conflicts (its id or name
belongs to another character) or is invalid, and when anything else goes wrong (a missing or
malformed file, an unknown account, the database down); an unknown flag exits 2. The file is
checked before the database is touched: that includes each record's own consistency (plan B1; below),
so a character whose `race_name`, `gender_name` or `class_name`, or whose customization JSON, names
another race, gender or class than its `create_info` fields fails the whole file, naming the record.
`charimport` does not apply the creation rules (it carries characters the client already made), except the level: the game's maximum is 25 (`character.MaxLevel`; the store refuses a level above it
on create and on every save), so a record's level above 25 is imported as 25.

`-file` defaults to `dist/Release/data/characters.json` relative to the current directory: run
`charimport` from the repo root, and pass `-file` explicitly from a worktree or anywhere else.

## Messaging (later)

The services and worldd talk to each other over gRPC; no message bus runs, and the compose file starts PostgreSQL alone (a NATS container used to start with it, but no program ever
connected to it). When the world spans several world servers (server meshing), a bus can carry what has to reach many servers at once: core NATS for the fan-out events (a player
moving between servers, chat, a node changing level), and JetStream only for streams that must survive a restart. Until then nothing is added.

## Character creation: race, gender, class (plan B1)

A character's race, gender and class are the client's own enums (`internal/chardef`), as the game
executable's embedded protobuf descriptors have them: `CreateCharacterInfo {json_blob_map 1, gender 2,
race 3, primary_class 4, starting_location 5}` and `CharacterInformation {level 2, gender 4, race 5,
primary_class 6}`.

| | |
|---|---|
| race (`ECharacterRace`) | 0 Kaelar, 1 Vaelune, 2 Vek, 3 Renkai, 4 Empyrean, 5 Pyrai, 6 Dunir, 7 Nikua; 8 Tulnar is in the enum and is never created |
| gender (`ECharacterGender`) | 0 Male, 1 Female |
| class (`ECharacterClass`) | 1 Ranger, 2 Bard, 3 Cleric, 4 Fighter, 5 Rogue, 6 Summoner, 7 Tank, 8 Mage |

proto3 leaves a zero out of the wire, so a Kaelar male Bard (cyb) sends field 4 = 2 and nothing else. Until
plan B1 the services read field 4 as the *race* and wrote it back at the field the client reads as the
race, with the class's archetype record id there: the "races" 2, 7 and 8 that worldd accepted were the
class ids of a Bard, a Tank and a Mage. Now:

- The gateway reads gender (field 2), race (3) and class (4) from the create payload and passes them, with
  the customization JSON, to `CharacterService.CreateCharacter` (`race_id`, `gender_id`, `class_id`; the
  class name and archetype id are derived from the class).
- The character list and the create reply write them where the client reads them: level at 2, gender at
  4, race at 5, class at 6 of `CharacterInformation` (`internal/aocchar`).
- The store keeps them in the columns `race`, `gender` and `class_id` of `characters`. `race_id` and
  `gender_id` of the first schema are the legacy backup (migration 0003): not read or written any more.
- worldd takes race, gender and class as they are (`server/worldd/README.md`).

**Rules** (`internal/customization`, checked by the character service on every creation). The race is 0-7
(Tulnar has no player appearance in the design data and is refused), the gender 0-1, the class 1-8; the
customization JSON's own `race`, `gender` and `class` names must agree with them (a Kaelar male sends
neither field 2 nor field 3, so a JSON that says Dunir with no field 3 is refused); and the JSON is checked
against `RaceGenderAppearanceMap` (record `PlayerCharacter`) -> `RaceGenderAppearance` ->
`RaceGenderCustomizationDef` and its `CharacterCustomizationEntitlements` in `content.db` for the character's
race and gender: head hair, lip/chin/cheek hair, brows, horns, eye shape, sclera, eye, hair and nail
colours must be 0 or one of that race's options (horns `0x9F65000082A14F49` is "none"), `skinSet` below the
number of skin sets, `presetGuid` 0 or one of its presets, the normalized members in their ranges, each
face morph weight within -1..1 and each body section within 0..1. The morph sliders' own ranges and the races'
section limits are not enforced: the creator's own default Dunir male look breaks them (in game, 2026-10-02).
Entitlements (which options an account has bought) are ignored. All 125 customizations in the community's
retail captures and the real client's own cyb pass (`testdata/retail_customizations.json`).

**What worldd needs** (a character the service accepts must also join). worldd's `customization_from_json`
refuses what the service's ranges and options do not look at, so `Check` also holds the stored text to it:
`randomSeed` and `skinSet` are integers (`1.5`, `1.0`, `1e2` are not) that fit 32 bits; every float member,
the three without a range (`eyelashLength`, the two normal detail strengths) included, is a number a float32
holds (not `1e39`); no member is `null`; the decal data and blend groups are arrays of `null` and of objects
with all their members of the right type (a decal's `slotIndex` an integer of 0-255); the body sections are
the 30 of the client's enum (`chest`, not `Chest`); face morph names are unique once the first letter's case
is folded (`noseBridge` and `NoseBridge` are one replicated morph); no number is past a double (worldd's
parser refuses the whole text for one, in an unknown member too); the text is within 64 KiB as the database
stores it (jsonb text: a space after each `:` and `,`, numbers written out in full), which is what worldd
reads; at most 256 morphs, 256 sections and 100 members nothing reads. A **creator preset** (a non-zero
`presetGuid` that is one of the race's presets) is accepted and stored as `"presetGuid":"0"`
(`customization.Normalize`; `create_info` stays as sent): the creator's JSON carries every member the
preset resolved to, and worldd takes no real preset because the client's preset table
is not decoded. The one corpus `fixtures/customization_cases.json` (cyb, the 125 retail
customizations and the hostile cases, each with whether the service accepts it and whether worldd builds
it) is run through `Check` and `Normalize` by `internal/customization` and through worldd's
`customization_from_json` by `test_worldd_character_setup`: accepted must imply built, on both sides.

**Without `content.db`.** The character service starts without one and serves everything else (list, get,
delete, saving positions), and refuses every `CreateCharacter` with `FailedPrecondition` ("character
creation is unavailable: the content.db ... cannot be used: build it with contentc ... and restart") rather
than accept a customization it cannot check. It reads the file once, at start: build it (below) and restart
the service. The path is `--content-db`, else `AOC_CONTENT_DB`, else `dist/content/content.db`;
`scripts\services.ps1 run` passes it (the same file worldd gets) and warns when it is missing.

**Migration 0003** (runs when any service starts, like every migration: in its own transaction, under the
advisory lock, with a 10 s `lock_timeout` so a locked table fails the start instead of waiting). It adds
`race`, `gender` and `class_id` (checked: 0-8, 0-1, 1-8) and fills them where they are still NULL: race
and gender from the names the client wrote into `appearance` (`"race":"Kaelar"`, `"gender":"Male"`), the
class from `class_name` when that names a class and otherwise from the old `race_id` (which held the class,
1-8).
**Nothing is lost or guessed**: `race_id` and `gender_id` stay exactly as they were (they are the backup;
their default is now 0), a value is never overwritten (every UPDATE is `WHERE ... IS NULL`, so running the
file again changes nothing, and a row the new services wrote is left alone), and a row whose JSON has no
usable race or gender name keeps NULL there, which the services read as 0 (Kaelar, Male). The log has one
`postgres: migration 0003: ...` line with the counts (info) and one warning per character left without
something, and per character whose `class_name` class differs from what its old `race_id` said (the
`class_name` class is kept). A character the store reads with a NULL race or gender (one of those left
without) is logged with its id the first time it is read. To list what was left: `SELECT name FROM characters WHERE race IS NULL OR gender IS NULL OR class_id IS NULL`.
cyb (a Kaelar male Bard, `race_id` 2) becomes race 0, gender 0, class 2. Tested on `aoc_test` with rows
shaped like the real ones (`internal/db/migration0003_test.go`), including a table held locked (SQLSTATE
55P03, nothing applied, the retry works).

**Rolling back migration 0003** (there is no dual-write: the B1 services write `race`, `gender` and `class_id`
and leave `race_id` and `gender_id` at 0, so a pre-B1 binary reads a character made since as class 0 and
gender 0 until this is run). Stop the services, run it, start the old binaries. The first statement is all a
pre-B1 binary needs; the rest puts the first schema back (the new columns are harmless to leave, and the
migration can be applied again at any time, it only fills what is NULL). It loses the race, which the first
schema never had.

```sql
-- rollback of migration 0003 (plan B1)
BEGIN;
UPDATE characters SET race_id = COALESCE(class_id, 0), gender_id = COALESCE(gender, 0) + 1
WHERE race_id = 0 AND gender_id = 0;
ALTER TABLE characters ALTER COLUMN race_id DROP DEFAULT, ALTER COLUMN gender_id DROP DEFAULT;
ALTER TABLE characters DROP COLUMN race, DROP COLUMN gender, DROP COLUMN class_id;
DELETE FROM schema_migrations WHERE version = 3;
COMMIT;
```

The rows that had `race_id` 0 and `gender_id` 0 are the ones B1 wrote: the old services wrote the class (1-8)
and gender 1 or 2 there, never 0. `internal/db/migration0003_test.go` runs this block, copied from this file,
on `aoc_test`.

## Items and inventory (plan B2)

**The table.** A character's items are the rows of `character_items` (migration 0004: it adds this table, changes nothing else and grants
nothing): one row per item instance, primary key `(character_id, container, slot)`. `container` is Backpack (slots 0-69), Equipment (0-82; the slot
is the client's own `EEquipSlot`: 2 Chest, 15 Primary ...) or Quest (0-99). `item_record_id` is the design database's ItemRecord Guid (`content.db`
`item.guid`). `instance_guid` is the item's own FGuid, 32 lowercase hex digits, unique per character and never all zero. `quantity` is 1 to 1,000,000, `quality` 1
to 200 (an index into the item's quality curve), `durability` a float32 from 0 to 1e9, and `created_at` the creation time. PostgreSQL enforces all of it, whoever writes,
and the rows go with their character (`ON DELETE CASCADE`).

**Who writes.** The character service writes a character's items when it creates the character; from then on worldd is the only writer:
`SaveInventory(id, items)` replaces the character's whole set in one transaction under the character's row lock, so the latest save wins and a half-saved inventory is never read.
It refuses, changing nothing, items that break the rules above, two items in one slot or with one guid, more than 253, and an empty set (a character keeps its items; saving none
would erase its kit; part 2 of the complete character, which can destroy, sell and consume items, must add an explicit "replace with an empty set" before an inventory can become empty):
`InvalidArgument`, and `NotFound` for a character that is not there. `GetCharacter` returns the items only when the request sets `include_items` (worldd's login does;
the gateway's lists do not): the Backpack's by slot, then the Equipment's, then the Quest storage's. The reply of `CreateCharacter` carries the kit it made.

**The starting kit.** A new character starts with its class's `StartingEquipmentRecord` (`internal/kit`, from `content.db`): the `EquippedItems` go to the Equipment in the
slot the record names (an item named for two slots, a Mage's Focus, is two instances) and the `StoredItems` to the Backpack from slot 0. A fresh instance is quantity 1, the item's default
quality, a new random guid, a durability that is the item's MaxDurability stat at that quality rounded half up (11 for a starter armor piece, 12 for the Book, 38 for a tool, 0 for an item with
none) and, for the whole kit, one creation time, a whole second. For the Bard that is exactly the captured original server's 13 items (a test; the eight classes' kits hold
11, 13, 12, 11, 11, 13, 12 and 13 items, Ranger to Mage by class id 1-8, each checked against the rules). The kit is made before anything is stored and stored in the
same transaction as the character: a character exists with its kit or not at all. A class with no kit is an `Internal` error, logged; a `content.db` without the item tables refuses
every creation like any unusable one.

**The backfill** (what happens to the characters that exist). When the character service starts, before it serves, it gives every character that has no items its class's kit
(`GrantMissingKits`). It never touches a character that has any item: each grant is its own transaction, locks the character, checks again that it has none and inserts the
kit, so running it again (every start does) changes nothing and it cannot race a save of worldd's. It is logged: one `info` line per character granted (name, id, class, item count), one `warn` per character skipped
with the reason (`class_id` NULL, or a kit that cannot be made, the same at every start; or a row that stayed locked for 5 s, `lock_timeout`, because a save of worldd's was in flight: the pass goes on with the others and the next start grants it) and a summary line (`characters_without_items`, `granted`, `items`, `skipped`). On the real database that
gives cyb (a Kaelar male Bard) the Bard's 13 items, and every other character without items its class's kit; a character with some items is left alone. Without a usable `content.db` it grants nothing and says
so; `--no-kit-backfill` turns it off. A database error stops the pass, is logged and the service goes on (the next start runs it again). To see what it did:
`SELECT c.name, count(i.*) FROM characters c LEFT JOIN character_items i ON i.character_id = c.id GROUP BY c.name`.

**Rolling back migration 0004.** Nothing in it touches an older table, so the pre-B2 binaries run on the migrated database as they are (they do not know the table; deleting a character deletes its
items). This block removes the table, and with it every item (the kits, the saves), and the record of the version; the migration can be applied again.
`internal/db/migration0004_test.go` runs it, copied from this file.

```sql
-- rollback of migration 0004 (plan B2)
BEGIN;
DROP TABLE character_items;
DELETE FROM schema_migrations WHERE version = 4;
COMMIT;
```

**Content.** contentc version 3 adds `equip_slot`, `item`, `item_equip_slot` and `starting_equipment` to `content.db` (see "Content"). A `content.db` built before B2 has none of them, so after pulling B2 **rebuild it with contentc (`cd services && go run ./cmd/contentc`) and restart both services**: with the old file
the character service cannot make kits (it refuses every creation and skips the backfill with a warning) and **worldd refuses every login** (`ContentDb::open` fails on the missing item tables, like a missing file; see
`server/worldd/README.md`, "Items and inventory"). `internal/kit`'s `TestLoadRefusesAContentDBBuiltBeforeB2` and worldd's `test_worldd_session` pin both.

worldd's side (the inventory at the join, equip, unequip and move, saving) is in `server/worldd/README.md`.

## Progress and the GM starter set (plan D1, stage 1; an uncommitted draft)

**The table.** A character's XP is the rows of `character_experience` (migration 0005: one row per character and leveling type, the design database's
`LevelingTypeDef` Guid, Adventuring 108651085518458; `xp` and `debt` are 0 or more; the rows go with the character). The level stays in `characters.level`
(the character list shows it, worldd joins with it) and worldd keeps it consistent with the Adventuring row when it saves. A character with no row has the XP
of its level's threshold and no debt. The same migration adds `characters.gm_starter_set_granted_at`, NULL until the GM starter set was put into the bag. The weapon lines' totals are
rows of the same table too, one per line that has XP, under the line's own leveling type (`Weapon_1H_Axe` ... `Weapon_Ranged_Wand`, 21 in all; no debt): worldd saves them with the rest of the
progress, no migration was needed.
Nothing else is touched.

**Who writes.** worldd saves a level, class or XP change at once with `SaveProgress(id, level, class_id, experience)`: one transaction under the character's row
lock; a zero level or class leaves that value, each experience row replaces the character's row of its type; the class's name and archetype id follow the class.
Refused, changing nothing: a level outside 1-25, a class outside 1-8, a leveling type of 0, a negative XP or debt, a type given twice (`InvalidArgument`);
an unknown character is `NotFound`. `GetCharacter` carries the rows with the items (`include_items`).

**The GM starter set** (`AOC_GM_STARTER_SET=1`, exactly this name; off by default; the user's launcher sets it): `GM_Scroll_MakeMeLevel10/15/20/25`, the eight
`GM_Scroll_PrimaryArchetype<Class>` scrolls and the gear scroll of the character's level band (`GM_Scroll_Gear NN ...`: the highest NN at or below the level; when
the band has several, the class's usual kind: Light Magical for Bard, Cleric, Mage and Summoner, Medium Physical for Ranger and Rogue, Heavy Physical for Fighter
and Tank, else the band's first by name; a level-1 character gets `GM_Scroll_Gear 01 (Light ) Starter`), each a fresh instance (`internal/kit` `StarterMaker`).
A new character gets it in its bag's free slots after its kit and is marked; when the service starts it gives it once to every character whose column is NULL
(`GrantMissingStarterSets`: its own transaction per character under the row lock, the column checked again, what does not fit a full bag logged and left out,
the character marked anyway; a NULL class or a row locked for 5 s is skipped for this start, logged). One log line per character and a summary. Without the
variable nothing of this runs and nothing is marked.

**Rolling back migration 0005.** The table and the column go (and with them every XP row and the record of who got the set), the characters are as they were,
and the migration applies again. `internal/db/migration0005_test.go` runs it, copied from this file.

```sql
-- rollback of migration 0005 (plan D1)
BEGIN;
DROP TABLE character_experience;
ALTER TABLE characters DROP COLUMN gm_starter_set_granted_at;
DELETE FROM schema_migrations WHERE version = 5;
COMMIT;
```

**Talents and the action bar (plan D1, stage 2).** Migration 0006 adds `character_skill_ranks` (the ranks a character bought, per skill tree and in the order it bought them; the
ranks a level grants by itself are not stored) and `character_action_bar` (one row per slot, bank 0-19 and slot 0-15, `FActionbarSlotUseData`'s members); both go with the
character, nothing existing is changed, and 0005 is not edited (the play database of stage 1 has it). `SaveProgress` stores them with the level, class and XP: with
`replace_skill_ranks` the character's ranks become exactly the request's `skill_ranks` (a tree not listed has none left), with `replace_action_bar` its bar becomes exactly `action_bar`;
without a flag they are left alone, so the XP save of a level-up cannot wipe a character's talents. `GetCharacter` with `include_items` carries `skill_ranks` and `action_bar`.
A rank of 0, a rank twice in a tree, a tree twice, a bank outside 0-19, a slot outside 0-15, a use type outside 1-9, a slot held twice or an item guid that is not 32 lowercase
hex digits is `InvalidArgument` with nothing changed. A character that switches class keeps each class's ranks under that class's own tree, so they come back with the class.

**Rolling back migration 0006.** The two tables go (and with them every stored rank and bar), the record of version 6 too; 0005's table and the characters are as they were, and the
migration applies again. `internal/db/migration0006_test.go` runs it, copied from this file.

```sql
-- rollback of migration 0006 (plan D1, stage 2)
BEGIN;
DROP TABLE character_skill_ranks;
DROP TABLE character_action_bar;
DELETE FROM schema_migrations WHERE version = 6;
COMMIT;
```

## What a mount item persists (the mounts milestone, stage 1; migration 0007)

A mount item keeps state between sessions: retail's login shows it on all 24 mount items of the retail capture, as the two persisted stats of the item's `FItemInstance` (the mount's Health and Mana as they were when it was last desummoned or died: 3572 and 1 for a level 20
owner's mount) and its `LockExpiration` (Unix seconds; a time in the past means unlocked). A mount that dies locks its item for the lock time the data gives and comes back with the Health it was saved with. `character_items` has three more columns for it:
`persisted_health` and `persisted_mana` (REAL, NULL: the item keeps none; checked 0 to 1e9) and `lock_expiration` (BIGINT, default 0; checked 0 to the end of the year 9999). `character.Item` (and the proto `Item`: `persisted_health` 9, `persisted_mana` 10,
`lock_expiration` 11) carries them; every other item has nil, nil and 0.

**Migration 0007 adds columns only**: no row is rewritten (every existing item reads NULL, NULL and 0: "keeps nothing"), no constraint on the existing columns changes, nothing is dropped, and the user's play database migrates in place when the services start
(the migration's own transaction, under the advisory lock, `lock_timeout` 10 s). Tested on `aoc_test` (`internal/db/migration0007_test.go`): the items of a play database as of 0006 are read back identical after it and after a second run, the column types and defaults,
what the checks refuse, and the rollback below, run as written.

**Rolling back migration 0007.** The three columns and their constraints go (with whatever mount state they hold), the items are as they were and the migration applies again; a pre-0007 binary needs no rollback (it does not select the columns).

```sql
-- rollback of migration 0007 (the mounts milestone)
BEGIN;
ALTER TABLE character_items
    DROP CONSTRAINT character_items_persisted_health,
    DROP CONSTRAINT character_items_persisted_mana,
    DROP CONSTRAINT character_items_lock_expiration,
    DROP COLUMN persisted_health,
    DROP COLUMN persisted_mana,
    DROP COLUMN lock_expiration;
DELETE FROM schema_migrations WHERE version = 7;
COMMIT;
```

**Rolling back migration 0008.** The one column goes (the mounts already in the bags stay as items); the migration applies again.

```sql
-- rollback of migration 0008 (the mounts milestone, stage 3)
BEGIN;
ALTER TABLE characters DROP COLUMN gm_starter_mounts_granted_at;
DELETE FROM schema_migrations WHERE version = 8;
COMMIT;
```

## City nodes (Nodes 1, stage 1; migration 0009)

`citynode` (`cmd/citynode`, `internal/citynode`, `internal/citynodegrpc`, proto `proto/internal/aoc/citynode/v1/citynode.proto`) is the live state of the game world's
city nodes, like retail's CityNodeService. It uses the same database (`AOC_DATABASE_URL`) and the same service token as the character service, listens on
`127.0.0.1:50055` (`AOC_CITYNODE_GRPC_ADDR`) and runs migration 0009 at its start. **It is API-first:** every read and every control of the nodes is a
`CityNodeService` method, and nothing is reachable only from inside worldd. worldd (later stages), `nodectl` and the admin app to come (a 3D viewer that controls
the server) call the same methods.

**The nodes.** The roster is the 46 city nodes the retail game state carries (`internal/citynode/roster.json`: guid, record name, display name; a test checks it
against `content.db`). A node is named by its guid, its record name (`Verra_RVR_Joeva`, what the client's GM commands take), the same without `Verra_`, or its display
name (`Joeva`). A node has a level (0 Wilderness, 1 Crossroads, 2 Encampment, 3 Village, 4 Town; `MaxNodeLevel` is Town, the data's), its XP in total, and a vassal link
(`parent_guid`). The XP thresholds are `CityNodeExpToLevel` from the client's ini, generated into `internal/citynode/constants_gen.go` (see "City node data" below).

**The methods.**
- Reads: `ListNodes` (all 46, the node clock, the sequence number of the last change), `GetNode`, `GetClock`, and `WatchNodes`, a stream: the whole state first, then every
  change in the order it was made. Each message has a `seq`; the first change after the snapshot has the snapshot's `seq + 1` and each next one the one before + 1, so a
  reader sees no gap and no repeat. A reader that falls 1,024 changes behind is cut off with `Aborted` (watch again: the snapshot is the whole state); the service's
  shutdown ends the streams with `Unavailable`.
- Controls: `SetNodeLevel(node, level, disable_vassalship)` (0..4; `InvalidArgument` outside; with leveling on it also brings the XP to the level's threshold; the vassal
  links follow the level in the same transaction, see "Vassals" below; the flag is the client's GM flag `bDisableVassalshipSystem`: with it the change leaves every link as
  it is), `AddNodeExperience(node, amount)` (stores the XP and moves the progress toward
  the next threshold; a negative amount may not take the total below 0), `AdvanceClock(seconds)`, `SetClockSpeed(factor)` and `ApplySeed(force, seed_json)`.

**Leveling (Nodes 2, `internal/citynode/leveling.go`).** A node whose XP reaches its next threshold gets a countdown (`Node.level_up_at_ms`, a `LEVEL_UP_PENDING` change;
`--level-up-countdown`, 5 s: the client's toast) and then the level (`LEVEL_UP`), one at a time, unless it is a Town or a vassal whose lord's VassalshipDef allows no more
vassals of the new level (a Village lord one Encampment, a Town lord two Encampments and two Villages): a node held back keeps no XP past the next threshold, a Town one span
past its own. The atrophy: every minute each node loses `--atrophy-per-hour` (0.01) of its level's span per hour (`ATROPHY` when the percent moves), and the level
(`LEVEL_DOWN`) once it is more than `--delevel-grace` (0.25) of the span below under its threshold. `--level-up=false` and `--atrophy-per-hour 0` give the Nodes 1 behaviour.
At the start (and after a seed) a node below its level's threshold is brought to it. worldd sends the players' XP (`--node-exp-rate`, 100: the base XP they earn in a
node's zone times it) every 10 s. `config/rates.json` lists `node_exp_rate`, `node_atrophy_per_hour` and `node_delevel_grace` for these flags.

**Vassals (`internal/citynode/vassals.go`, `vassalsdata.go`, `vassalslink.go`).** A node's lord follows the levels. `ReconcileVassals` is one pure function (no database, no clock):
it takes every node's level, XP and lord, which nodes touch each other and the rules, and gives the new lord of every node. The rules are the game's data: a lord is at least a
Village and above its vassal, a vassal is at least level 1, the vassal's zone touches the zone of some node of its lord's realm (the top lord and everything under it, not
counting the vassal and its own vassals), a node's tree (itself, its vassals, their vassals) has at most `vassalship_region_size[level]` nodes, a lord has at most
`child_node_rule[lord level, vassal level]` direct vassals of a level where the data has a row (it has none for level 1) and at most `max_vassals` in all. The data does not
say in what order nodes are taken, so the order is this server's own: every valid link stays; a lord with too many vassals ends the last of them (the lowest level, then the
least XP, then the last in the node list) and keeps one that still fits; then free nodes are taken until none can be: lords by level, then XP, then the node list's order, each
taking the highest level it can, then the most XP, then the list's order, a node bringing its own vassals along. A node on a loop of lords loses its lord. The answer is its own
fixed point. It runs inside the transaction of every change of a level (`SetNodeLevel`, a level-up, the atrophy, a forced seed) and once at the start (a world that has levels and no
links gets them then, each one logged): all node rows are locked FOR UPDATE in guid order first, so two changes at once, in this process or in a second one, queue up and never
deadlock; a change of XP alone locks one row and waits for no other. After the commit the watchers get the level's own change, then one change for every node whose lord changed
(cause `VASSAL`, `previous_parent_guid` the lord it had). A countdown that runs while a node gets a lord is judged again when it ends, and two that end in one tick go in the order
they ended, then by guid. The rules and the neighbours (`city_zoi_adjacent`, read both ways) come from the content.db (`--content-db`, else `AOC_CONTENT_DB`, else
`dist/content/content.db`; `scripts\services.ps1 run` passes it): a file that is missing or too old is one warning at the start and the links stay as they are.

**The node clock** = real time x speed + offset (unix seconds; `city_node_clock`). `AdvanceClock` (1 second to 100 years) grows the offset: a GM's skip. `SetClockSpeed`
(0.001 to 100,000; 1 is real time) is the test servers' speed knob; node time does not jump when the speed changes (the offset is recomputed, to the second). Retail's timers
(dues, builds, elections) read this clock when they come.

**The seed** `deploy/citynode_seed.json` is the fresh start of decision D2: Joeva a Town (4), Halcyon a Village (3) and Joeva's vassal, every node left out Wilderness (0) with
no lord. It is applied once, at the first start of citynode, in one transaction, when `city_node_seed.applied_at` is null; a seed file that is missing or wrong stops the
start and applies nothing. Later edits to the file do nothing until `nodectl seed --force`, which applies it again, overwrites EVERY node's level and parent (a node left out
becomes Wilderness; the XP is not touched), logs a warning and says so. The links a seed sets are judged by the vassal rules like any other change of levels (a link that breaks one ends).

**`nodectl`** (`dist\services\nodectl.exe`; it finds `service.token` beside itself, or `--token-file` / `AOC_SERVICE_TOKEN_FILE`, and the service at `--addr` /
`AOC_CITYNODE_GRPC_ADDR`):

```powershell
dist\services\nodectl.exe list                       # the 46 nodes, their levels, XP, lords, and the node clock
dist\services\nodectl.exe get Joeva
dist\services\nodectl.exe set-level Winstead 2       # 0..4; --disable-vassalship is the client's GM flag
dist\services\nodectl.exe add-xp Winstead 1000000    # stores XP; the level does not change
dist\services\nodectl.exe clock                      # the node clock; "clock advance <seconds>", "clock speed <factor>"
dist\services\nodectl.exe seed                       # applies the seed if none was applied; --force overwrites every level and parent; --file seed.json
dist\services\nodectl.exe watch                      # the state, then every change, until Ctrl+C
```

**Migration 0009 adds three tables and touches nothing else:** `city_node_state` (`node_guid`, `level`, `experience`, `parent_guid`, `updated_at`), `city_node_clock` (one row:
`offset_seconds` and the `speed` knob) and `city_node_seed` (one row: `applied_at`). citynode makes the 46 node rows when it starts (Wilderness, no lord, no XP). Tested on
`aoc_test` (`internal/db/migration0009_test.go`): the characters of a play database as of 0008 are read back identical, the tables, their constraints and the first rows, a
second run, and the rollback below, run as written. The user's play database migrates in place when the services start (the migration's own transaction, under the advisory
lock, `lock_timeout` 10 s).

**Rolling back migration 0009.** The three tables go with whatever node state they hold (the characters are untouched); the migration applies again. Stop citynode first.

```sql
-- rollback of migration 0009 (Nodes 1, stage 1)
BEGIN;
DROP TABLE city_node_state;
DROP TABLE city_node_clock;
DROP TABLE city_node_seed;
DELETE FROM schema_migrations WHERE version = 9;
COMMIT;
```

**Rolling back migration 0010.** Migration 0010 (Gathering stage 2) adds ONE table, `character_professions` (a character's certification tier, level and XP in each of the 22 professions), and
backfills it with 22 Novice, level 1, XP 0 rows for every character that exists; it writes nowhere else. The rollback drops the table with whatever professions it holds (the characters
are untouched, and the next start of the services migrates and backfills again, with every profession back at Novice level 1). Stop the character service and worldd first.

```sql
-- rollback of migration 0010 (Gathering stage 2)
BEGIN;
DROP TABLE character_professions;
DELETE FROM schema_migrations WHERE version = 10;
COMMIT;
```

**Rolling back migration 0011.** Migration 0011 (Gathering stage 3, "Resource storage") adds ONE table, `character_resource_items` (the items a character keeps in its resource containers
Resource0 to Resource2, which are the resource bags worn in Equipment slots 23 to 25), with the columns and constraints of `character_items`; it writes nowhere else, backfills nothing
and does not touch `character_items` (whose container CHECK stays Backpack / Equipment / Quest). The rollback drops the table with whatever it holds: the resource items of the characters
are gone (the characters and the rest of their items are untouched; a character that harvested after the migration loses those harvests). Stop the character service and worldd first.
After the rollback an older worldd, which does not know the containers, plays the characters again; the next start of the services migrates again.

```sql
-- rollback of migration 0011 (Gathering stage 3, Resource storage)
BEGIN;
DROP TABLE character_resource_items;
DELETE FROM schema_migrations WHERE version = 11;
COMMIT;
```

**Rolling back migration 0012.** Migration 0012 (the vendors milestone, step 0) adds ONE table, `character_wallet` (the money a character carries, one row per currency in the currency's base unit:
copper for money); it writes nowhere else, backfills nothing and touches no existing table. The character service gives a character with no wallet row its start purse ONCE, the
first time its wallet is read: an empty one, or 210,000 copper (21 gold) on a server set up for testing and development (AOC_GM_STARTER_SET=1); worldd saves the wallet with the items. The rollback
drops the table with whatever it holds: every character's money is gone, and the next start of the services gives each character its start purse again. The characters and their items are untouched. Stop the character service and worldd first.

```sql
-- rollback of migration 0012 (vendors, step 0: the wallet)
BEGIN;
DROP TABLE character_wallet;
DELETE FROM schema_migrations WHERE version = 12;
COMMIT;
```

**Rolling back migration 0013.** Migration 0013 (the crafting milestone, step 1) adds ONE table, `character_processing_jobs` (the processing jobs a character started at the crafting stations, one
row each, in the order they were queued, with the wall-clock time each began and how long it runs); it writes nowhere else, backfills nothing and touches no existing table. worldd keeps a
character's jobs while it plays and saves them with the items and the wallet in the same call (`SaveInventory` with `replace_processing_jobs`). The rollback drops the table with whatever it
holds: every job that is running or waiting is gone, and the materials and the coin they took do not come back. The characters, their items and their money are untouched. Stop the character
service and worldd first.

```sql
-- rollback of migration 0013 (crafting, step 1: the processing jobs)
BEGIN;
DROP TABLE character_processing_jobs;
DELETE FROM schema_migrations WHERE version = 13;
COMMIT;
```

**Rolling back migration 0014.** Migration 0014 (the crafting milestone, step 3) adds ONE table, `character_known_recipes` (the recipes a character was taught although the game makes a player learn
them, one row each); it writes nowhere else, backfills nothing and touches no existing table. worldd keeps a character's taught recipes while it plays, sends them to the client and saves them with
the items and the wallet in the same call (`SaveInventory` with `replace_known_recipes`). The rollback drops the table with whatever it holds: every taught recipe is forgotten (a recipe the game
does not make a player learn is known to everybody and is not stored). The characters, their items, their money and their jobs are untouched. Stop the character service and worldd first.

```sql
-- rollback of migration 0014 (crafting, step 3: the taught recipes)
BEGIN;
DROP TABLE character_known_recipes;
DELETE FROM schema_migrations WHERE version = 14;
COMMIT;
```

**Rolling back migration 0015.** Migration 0015 (missing systems, step 0, "tutorials stay done") adds ONE table, `character_completed_ftues` (the tutorials a character finished, one row each with its place
in the character's list); it writes nowhere else, backfills nothing and touches no existing table. worldd keeps a character's finished tutorials while it plays, sends them to the client and saves them
with the progress (`SaveProgress` with `replace_completed_ftues`). The rollback drops the table with whatever it holds: every finished tutorial is forgotten (the client then reports each hint again, once,
as for a new character). The characters, their items, their progress and their jobs are untouched. Stop the character service and worldd first.

```sql
-- rollback of migration 0015 (missing systems, step 0: the finished tutorials)
BEGIN;
DROP TABLE character_completed_ftues;
DELETE FROM schema_migrations WHERE version = 15;
COMMIT;
```

**Rolling back migration 0016.** Migration 0016 (quests, slice 1, "take a quest") adds FOUR tables, `character_quests` (the quests a character took, with the instance guid the client knows each by and
its objectives as JSON), `character_quests_completed`, `character_quest_variables` and `character_quest_commands` (the inbox of GM commands); it writes nowhere else, backfills nothing and touches no
existing table. worldd loads a character's log at login and saves it whenever it changes (`QuestService.SaveLog`). The rollback drops the four tables with whatever they hold: every quest a character
took, finished or set is forgotten, and a command nobody took is lost. The characters, their items, their progress, their jobs and their tutorials are untouched. Stop the quest service and worldd first.

```sql
-- rollback of migration 0016 (quests, slice 1: the quest log)
BEGIN;
DROP TABLE character_quest_commands;
DROP TABLE character_quest_variables;
DROP TABLE character_quests_completed;
DROP TABLE character_quests;
DELETE FROM schema_migrations WHERE version = 16;
COMMIT;
```

**Rolling back migration 0017.** Migration 0017 (storage clerks, step 0, "put it in, take it out") adds ONE table, `character_warehouse_items` (the items a character keeps in the item chunks, the material tabs
and the cargo tab of the warehouse, one row each); it writes nowhere else, backfills nothing and touches no existing table.
worldd keeps a character's warehouse while it plays and saves it with the items (`SaveInventory` with `replace_warehouse`). The rollback drops the table with
whatever it holds: every stored item is lost. The characters, their bags, their money and their jobs are untouched. Stop the character service and worldd first.

```sql
-- rollback of migration 0017 (storage clerks, step 0: the warehouse items)
BEGIN;
DROP TABLE character_warehouse_items;
DELETE FROM schema_migrations WHERE version = 17;
COMMIT;
```

**Rolling back migration 0018.** Migration 0018 (Embersprings, "respawn points a player discovers and attunes to") adds TWO tables, `character_attunements` (the places a character discovered, one row each
with its place in the character's list) and `character_home_attunement` (the place it made its home and when its home respawn was last used); it writes nowhere else, backfills nothing and touches no
existing table. worldd loads a character's places at login and saves them with the progress (`SaveProgress` with `replace_attunements`). The rollback drops the two tables with whatever they hold: every
discovered place and every home is forgotten (a character discovers the places again by walking up to them). The characters, their items, their progress, their jobs, their tutorials and their quests are
untouched. Stop the character service and worldd first.

```sql
-- rollback of migration 0018 (Embersprings: the discovered places and the home)
BEGIN;
DROP TABLE character_home_attunement;
DROP TABLE character_attunements;
DELETE FROM schema_migrations WHERE version = 18;
COMMIT;
```

**Rolling back migration 0019.** Migration 0019 (crafting quality, "a job keeps the ratings it was queued with") adds THREE columns to `character_processing_jobs`, `rating_xp`, `rating_quantity` and `rating_rarity` (the crafter's artisan
ratings for the job's formulas when it was queued: DOUBLE PRECISION, default 0, checked 0 to 1e9); it writes nowhere else, rewrites no row and touches no other table or column. worldd saves them with the job (`SaveInventory` with
`replace_processing_jobs`) and reads them back at login. The rollback drops the three columns and their checks with the ratings they hold: a job that is running or waiting is then paid at the base tables (no extra unit, no unit one rarity higher,
the base experience), the same as a job saved before 0019. The jobs themselves, the characters, their items and their money are untouched, and the migration applies again. A pre-0019 worldd or character service needs no rollback (it does not
select the columns). Stop the character service and worldd first.

```sql
-- rollback of migration 0019 (crafting quality: the ratings a job was queued with)
BEGIN;
ALTER TABLE character_processing_jobs
    DROP CONSTRAINT character_processing_jobs_rating_xp,
    DROP CONSTRAINT character_processing_jobs_rating_quantity,
    DROP CONSTRAINT character_processing_jobs_rating_rarity,
    DROP COLUMN rating_xp,
    DROP COLUMN rating_quantity,
    DROP COLUMN rating_rarity;
DELETE FROM schema_migrations WHERE version = 19;
COMMIT;
```

**Rolling back migration 0020.** Migration 0020 (node citizenship) adds one table, `account_citizenship`, and writes to nothing else. worldd saves an account's
citizenship with the progress of the character that acts (`SaveProgress` with `replace_citizenship`) and reads it at the join (`GetCharacter`, `citizenship`). Rolling it
back makes every account a non-citizen again and loses the renounce cooldowns, and nothing else (the Tax Vouchers paid stay spent); stop worldd first, or its progress saves
fail until it runs a build without citizenship.

```sql
-- rollback of migration 0020 (node citizenship)
BEGIN;
DROP TABLE account_citizenship;
DELETE FROM schema_migrations WHERE version = 20;
COMMIT;
```

**Rolling back migration 0021.** Migration 0021 (social, step 6, "the ignore list") adds ONE table, `character_ignored_names` (the players and the guilds a character ignores, one row each with its kind and its place in the character's list of that kind); it writes nowhere else, backfills nothing and touches no existing table or column. worldd loads a character's lists at login, hands them to the game client, which hides the chat lines of every name on them by itself, and saves them with the progress (`SaveProgress` with `replace_ignored_names`). The rollback drops the table with whatever it holds: every ignored name is forgotten (a player ignores them again with the ignore command). The characters, their items, their progress, their jobs, their tutorials, their places and their quests are untouched, and the migration applies again. Stop the character service and worldd first, and start the ones from before 0021 afterwards: the character service of 0021 reads the table at every login.

```sql
-- rollback of migration 0021 (social, step 6: the ignore list)
BEGIN;
DROP TABLE character_ignored_names;
DELETE FROM schema_migrations WHERE version = 21;
COMMIT;
```

**Rolling back migration 0025.** Migration 0025 (PvP) adds one table, `character_pvp`, and writes to nothing else. worldd saves a character's corruption and blight with
the progress of that character (`SaveProgress` with `replace_pvp`) and reads them at the login (`GetCharacter`, `pvp`). Rolling it back clears every character's corruption and
blight and nothing else; stop worldd first, or its progress saves fail until it runs a build without PvP persistence.

```sql
-- rollback of migration 0025 (PvP)
BEGIN;
DROP TABLE character_pvp;
DELETE FROM schema_migrations WHERE version = 25;
COMMIT;
```

**Rolling back migration 0024.** Migration 0024 (social, step 7, "the friends list") adds TWO tables, `character_friends` and `character_friend_requests` (a character's friends, and the friend requests waiting for it, each with its place in the list, oldest first); it writes nowhere else, backfills nothing and touches no existing table or column. worldd loads both lists at the login and saves them with the progress (`SaveProgress` with `replace_friends` and `replace_friend_requests`). The rollback drops the tables with whatever they hold: every friend and every pending request is forgotten (a player adds them again). The characters, their items, their progress, their jobs, their tutorials, their places, their quests and their ignored names are untouched, and the migration applies again. Stop the character service and worldd first, and start the ones from before 0024 afterwards: the character service of 0024 reads the tables at every login.

```sql
-- rollback of migration 0024 (social, step 7: the friends list)
BEGIN;
DROP TABLE character_friend_requests;
DROP TABLE character_friends;
DELETE FROM schema_migrations WHERE version = 24;
COMMIT;
```

**Rolling back migration 0026.** Migration 0026 (social, step 9, "the guilds") adds FOUR tables, `guilds`, `guild_ranks`, `guild_members` and `character_guild_cooldowns` (a guild, its three ranks, its members and the join cooldown a character carries after leaving one); it writes nowhere else, backfills nothing and touches no existing table or column. worldd reads a character's guild with the character at the login (`GetCharacter`) and saves it whole after every change (`SaveGuild`, with `disband` for a guild that is done away with) and the cooldown with `SaveGuildCooldown`. The rollback drops the tables with whatever they hold: every guild, its ranks and members and every cooldown are forgotten (the players make or join a guild again). The characters and everything else they own are untouched, and the migration applies again. Stop the character service and worldd first: a worldd of this version reads the tables at every login.

```sql
-- rollback of migration 0026 (social, step 9: the guilds)
BEGIN;
DROP TABLE character_guild_cooldowns;
DROP TABLE guild_members;
DROP TABLE guild_ranks;
DROP TABLE guilds;
DELETE FROM schema_migrations WHERE version = 26;
COMMIT;
```

**Rolling back migration 0027.** Migration 0027 (mail) adds TWO tables, `character_mails` and `character_mail_items` (a character's mails with their sender, subject, body, status and times, and the items attached to each mail with its claimed flag); it writes nowhere else, backfills nothing and touches no existing table or column. worldd reads a character's mails at login and when the mail window opens (`GetMails`) and saves one mail whole after every change (`SaveMail`: the read and delete marks, and the items claimed); the admin send adds one (`CreateMail`). The rollback drops the tables with whatever they hold: every mail and every item still attached to one is forgotten (an item already claimed into the bags is in `character_items` and stays). The characters and everything else they own are untouched, and the migration applies again. Stop the character service and worldd first: a worldd of this version reads the mails at every login.

```sql
-- rollback of migration 0027 (mail)
BEGIN;
DROP TABLE character_mail_items;
DROP TABLE character_mails;
DELETE FROM schema_migrations WHERE version = 27;
COMMIT;
```

**Rolling back migration 0030.** Migration 0030 (Marketplace listings) adds ONE table, `character_market_listings` (the listings a player registers at a Marketplace Manager: the market node, the seller, the listed stack, the unit price, the status and the dates); it writes nowhere else, backfills nothing and touches no existing table or column. worldd reads every listed row when it starts and inserts one listing with the seller's bags, wallet, jobs, recipes and warehouse in one transaction. The rollback drops the table with whatever it holds: every stored listing is forgotten and its item is not given back to the seller's bags (the bag rows of a listing's transaction are separate and stay as they were written). Stop the character service and worldd first.

```sql
-- rollback of migration 0030 (market listings)
BEGIN;
DROP TABLE character_market_listings;
DELETE FROM schema_migrations WHERE version = 30;
COMMIT;
```

**Rolling back migration 0031.** Migration 0031 (Marketplace sales) adds THREE tables and writes nowhere else: `character_mail_money` (the money a mail carries: a sale's price, whether the player took it into the purse, and for a sale mail its listing and the units it sums up), `node_market_taxes` (the rate each node's sales tax charges and the copper its sales have paid in; a node with no row charges the game's default, 0.5) and `market_purchases` (the id of every purchase, so one asked for again is answered "done" and writes nothing). It backfills nothing and touches no existing table or column. The character service's `BuyListing`, `RemoveListing` and `ExpireListing` store a sale, a removal and an expiry in one transaction each, and `ClaimMailItems` takes a mail's money into the purse in the transaction that marks it claimed. The rollback drops the three tables with whatever they hold: every sale mail's money that was not claimed is forgotten (the mails themselves stay, with their text), every node's total of tax is forgotten, and a purchase asked for again after the rollback is a new purchase. A listing keeps its status (1 sold, 2 removed, 4 expired and mailed) and the mails of expired listings keep their attached items. Stop the character service and worldd first.

```sql
-- rollback of migration 0031 (market sales)
BEGIN;
DROP TABLE market_purchases;
DROP TABLE node_market_taxes;
DROP TABLE character_mail_money;
DELETE FROM schema_migrations WHERE version = 31;
COMMIT;
```

**Rolling back migration 0033.** Migration 0033 (node reputation) adds one table, `character_node_reputation`, and writes to nothing else. worldd saves a character's
reputations with the nodes with the progress of that character (`SaveProgress` with `replace_node_reputation`) and reads them at the join (`GetCharacter`, `node_reputation`).
Rolling it back loses every character's node reputation and nothing else; stop worldd first, or its progress saves fail until it runs a build without node reputation.

```sql
-- rollback of migration 0033 (node reputation)
BEGIN;
DROP TABLE character_node_reputation;
DELETE FROM schema_migrations WHERE version = 33;
COMMIT;
```

**Rolling back migration 0034.** Migration 0034 (Marketplace storefront descriptions) adds TWO tables and writes nowhere else: `market_storefronts` (the description a seller gave his storefront at one Marketplace: the node, the seller, the text of 1 to 50 characters; a storefront with no row shows the default "<name>'s Storefront") and `node_market_headers` (how many times a node's storefront pages changed; the page version a client holds is the game's own 1843 plus this count). It backfills nothing and touches no existing table or column. The character service's `SetStorefrontDescription` writes the text and raises the node's count in one transaction, and `ListMarketListings` sends both tables' rows to worldd when it starts. The rollback drops the two tables with whatever they hold: every seller's description is forgotten (every storefront shows its default text again) and every node's count starts from 0 (a client that holds a higher version asks again only after it reconnects). No listing, mail or purchase is touched. Stop the character service and worldd first.

```sql
-- rollback of migration 0034 (market storefronts)
BEGIN;
DROP TABLE node_market_headers;
DROP TABLE market_storefronts;
DELETE FROM schema_migrations WHERE version = 34;
COMMIT;
```

**The node state (migrations 0035, 0036 and 0037).** The state of a city node beside its level (the citynode service's) is kept in Postgres and served by the character process on its own gRPC address as `aoc.nodestate.v1.NodeStateService` (`internal/nodestate` is the store, `internal/nodestategrpc` the service). It holds, per node: the election (its state, times and first-election mark), the mayor and the mayor's message, the candidates and the ranked ballots, the dues schedule and switch, the treasury, the stocking mark, the mayor's taxes, the notification feed (the newest 32), the stores, the buy orders with their materials and what each character gave, the order serial, the upkeep and income times, and the service buildings' plots with their gifts, expansions and votes. A node's citizens are not stored again: they are the rows of `account_citizenship` (migration 0020) with that node. Each node has a `version` that is 1 when its row is made and goes up by 1 with every change; `SaveNode` names the version it was made from (`expected_version`, 0 to make the node) and the parts of the node it replaces (a bit set: 1 core, 2 taxes, 4 stores, 8 news, 16 candidates, 32 ballots, 64 orders, 128 plots), and a node at another version is `FailedPrecondition` with nothing written. `LoadNodes` reads every node in one snapshot, `ListNodeVersions` the versions (for a world server that polls for another one's change), `AddTreasury` moves the treasury by a delta with no version check (it never goes below 0), and `ImportNodes` writes the nodes of a file an older worldd kept (`dist/services/elections.json`) in one transaction and is refused (`AlreadyExists`) unless the database holds no node: worldd imports that file once and never reads or writes it again. Migration 0035 adds `node_state`, `node_candidate`, `node_ballot`, `node_tax`, `node_news` and `node_store`, 0036 adds `node_buy_order`, `node_buy_order_material` and `node_buy_order_given`, and 0037 adds `node_plot`; all of them only add tables, and none references a character or an account (a person is kept by value).

**Rolling back migrations 0035, 0036 and 0037.** Migration 0037 (node plots) adds one table, `node_plot`, and writes nowhere else; 0036 (node buy orders) adds three, `node_buy_order`, `node_buy_order_material` and `node_buy_order_given`; 0035 (node state) adds six, `node_state` and the five tables of its parts. The later migrations' tables reference `node_state`, so roll the migrations back in the order 0037, 0036, 0035, each only after the one above it. Rolling one back loses what its tables hold (the plots, the buy orders, or every node's election, mayor, treasury, stores, taxes and news) and nothing else; stop worldd first, or it starts without its nodes (it refuses node features while the service cannot give them) until it runs a build that keeps them in a file.

```sql
-- rollback of migration 0037 (node plots)
BEGIN;
DROP TABLE node_plot;
DELETE FROM schema_migrations WHERE version = 37;
COMMIT;
```

```sql
-- rollback of migration 0036 (node buy orders)
BEGIN;
DROP TABLE node_buy_order_given;
DROP TABLE node_buy_order_material;
DROP TABLE node_buy_order;
DELETE FROM schema_migrations WHERE version = 36;
COMMIT;
```

```sql
-- rollback of migration 0035 (node state)
BEGIN;
DROP TABLE node_store;
DROP TABLE node_news;
DROP TABLE node_tax;
DROP TABLE node_ballot;
DROP TABLE node_candidate;
DROP TABLE node_state;
DELETE FROM schema_migrations WHERE version = 35;
COMMIT;
```

**Rolling back migration 0038.** Migration 0038 (buffs that stay through a logout) adds ONE table, `character_effects` (the food, drink, elixir and scroll buffs, and the other effects the game's data marks as kept, that a character still had on when its player left: one row per buff, with its stacks, when it ends, how long it lasts in all, when its next tick was due, its numbers at the item's quality and the item it came from); it writes nowhere else, backfills nothing and touches no existing table or column. worldd reads a character's kept buffs with the character at the login (`GetCharacter`) and saves them with the items, in the same call and the same transaction (`SaveInventory` with `replace_effects`). The rollback drops the table with whatever it holds: every kept buff is forgotten (the character logs in without it). The characters, their items and everything else they own are untouched, and the migration applies again. Stop the character service and worldd first, and start the ones from before 0038 afterwards: the character service of 0038 reads the table at every login, and the worldd of 0038 saves the buffs with the bags.

```sql
-- rollback of migration 0038 (kept effects)
BEGIN;
DROP TABLE character_effects;
DELETE FROM schema_migrations WHERE version = 38;
COMMIT;
```

**Node actions (migration 0039).** An action of a character that moves items or money with a node (a join, the dues, a renounce, a deposit to a construction, a delivery to a buy order, a shop's tax) is stored by `CharacterService.SaveInventoryAndNode` in ONE transaction. It takes the character's row lock, then writes what the request names, in this order: the bags (when `write_bags` is set, exactly as `SaveInventoryAndCitizenship` writes them; a save of no items is refused), the account's citizenship, one node save (`node_guid`, `expected_version`, `parts` and `node_state`, under the rules of `SaveNode`), a treasury change (`treasury_node_guid` and `treasury_delta`, above 0, no version check) and one node reputation row of the character (a reputation of 0 keeps no row). All of it is written or none of it: a node at another version is `FailedPrecondition` (the message says the version it has) and the bags, the citizenship and the key stay as they were; `InvalidArgument` for what the rules refuse; `NotFound` for an unknown character or a node with no row. Each call carries an `action_key` (1 to 64 of `A-Z a-z 0-9 . _ : -`, one per action) that is written to `node_action_done` in the same transaction. A key the character used in the last 7 days answers Ok with `duplicate` set, the versions the nodes have now and the treasury, and writes nothing, so a caller whose answer was lost asks again with the same key and neither gives the action twice nor loses it; a refused call leaves no key behind, and another character's key is another key. Each call also removes up to 100 keys older than 7 days. Migration 0039 adds `node_action_done` (character id, key, time) and an index on its time; it only adds, references nothing, and writes nowhere else.

**Rolling back migration 0039.** Migration 0039 adds one table, `node_action_done`, and writes nowhere else. Rolling it back loses the keys of the last 7 days and nothing else; stop worldd first, or its actions with a node fail until it runs a build that does not use this call.

```sql
-- rollback of migration 0039 (node actions done)
BEGIN;
DROP TABLE node_action_done;
DELETE FROM schema_migrations WHERE version = 39;
COMMIT;
```

**Rolling back migration 0040.** Migration 0040 (buying more room at a storage clerk) adds ONE table, `character_warehouse_containers` (the item chunks, material tabs and cargo tabs a character bought beyond the free base ones: one row each, with the place it holds in the list); it writes nowhere else, backfills nothing and touches no existing table or column. worldd reads a character's bought containers with the character at the login (`GetCharacter`) and saves them with the warehouse items, as rows of the warehouse list that hold no item (`container_only`): every call that replaces the warehouse (`SaveInventory`, the Marketplace steps, a mail claim, a player trade) stores them in the same transaction as the purse and the items. The rollback drops the table with whatever it holds: every bought chunk is forgotten (the character logs in with its free base storage; the items it kept in a bought chunk stay in `character_warehouse_items`, unreachable until the chunk is bought again, and the Gold it paid is not given back). The characters, their items and everything else they own are untouched, and the migration applies again. Stop the character service and worldd first, and start the ones from before 0040 afterwards: the character service of 0040 reads the table at every login, and the worldd of 0040 saves the containers with the bags.

```sql
-- rollback of migration 0040 (bought warehouse containers)
BEGIN;
DROP TABLE character_warehouse_containers;
DELETE FROM schema_migrations WHERE version = 40;
COMMIT;
```

**Rolling back migration 0041.** Migration 0041 (specializing material tabs at a storage clerk) adds ONE column and one check to `character_warehouse_containers`: `specialization_guid`, the specialization a bought material tab was given (a gathering profession or General), 0 for none; and ONE table, `character_warehouse_free_tab_jobs`, the specialization each town's free base tab was given (one row for each town whose free tab has one: the town, the tab and the job). The free tab is the character's without buying it, so it is never a row of `character_warehouse_containers`. The migration writes nowhere else, backfills nothing (every container keeps the 0 it reads as and the new table is empty) and touches no existing column or constraint. worldd reads the specializations with the character at the login (`GetCharacter`: the bought containers with their column, the free tabs in `warehouse_free_tab_jobs`) and saves them with the warehouse, in the same transaction as the purse and the items. The rollback drops the table, the check and the column: every tab is a plain tab again after it (its town's grid, 8 x 16 or 8 x 8; the items in a specialized tab stay in `character_warehouse_items`, and the ones in slots past the grid are unreachable until the tab is specialized again), and nothing else changes. Roll 0041 back before 0040 when both go. Stop the character service and worldd first, and start the ones from before 0041 afterwards: the character service of 0041 reads and writes the column and the table at every login and save.

```sql
-- rollback of migration 0041 (specializations of material tabs)
BEGIN;
DROP TABLE character_warehouse_free_tab_jobs;
ALTER TABLE character_warehouse_containers DROP CONSTRAINT character_warehouse_containers_job;
ALTER TABLE character_warehouse_containers DROP COLUMN specialization_guid;
DELETE FROM schema_migrations WHERE version = 41;
COMMIT;
```

**Rolling back migration 0042.** It drops the two columns character_quests.preview_guid and character_quests.node_id with their checks, so a commission that was taken from a board loses its card and its town (the quest itself, its objectives and its guid stay), and the migration applies again. Stop the quest service and the character service first.

```sql
-- rollback of migration 0042 (the card and the town a commission was taken with)
BEGIN;
ALTER TABLE character_quests
    DROP CONSTRAINT character_quests_preview_guid,
    DROP CONSTRAINT character_quests_node_id,
    DROP COLUMN preview_guid,
    DROP COLUMN node_id;
DELETE FROM schema_migrations WHERE version = 42;
COMMIT;
```

**Rolling back migration 0043.** Migration 0043 (ground crates) adds ONE table, `world_crates`, and its expiry index `world_crates_expires_at_idx`; it writes nowhere else, backfills nothing, and touches no existing table or column. The rollback drops the table with whatever dropped crates it holds and removes version 43 from `schema_migrations`; characters and their inventories are untouched and the migration applies again. Stop `worldd` and the character service first before rolling back.

```sql
-- rollback of migration 0043 (world crates)
BEGIN;
DROP TABLE world_crates;
DELETE FROM schema_migrations WHERE version = 43;
COMMIT;
```

**Rolling back migration 0044.** Migration 0044 (crate origin provenance and commodity turn-in counts) adds `origin_node_id` (default 0, checked `>= 0`) to `character_items` and `character_warehouse_items`, plus one table `commodity_turnins` keyed by `(node_guid, item_record_id, turnin_day)`. Existing items keep `origin_node_id = 0` and nothing else changes (`world_crates.origin_node_id` belongs to migration 0043 and is left intact). The rollback drops `commodity_turnins` and the `origin_node_id` columns and constraints on `character_items` and `character_warehouse_items` while leaving all characters, items, and world crates intact. Stop the character service and worldd before rolling back.

```sql
-- rollback of migration 0044 (crate origin node and commodity turn-ins)
BEGIN;
DROP TABLE commodity_turnins;
ALTER TABLE character_warehouse_items DROP CONSTRAINT character_warehouse_items_origin_node;
ALTER TABLE character_warehouse_items DROP COLUMN origin_node_id;
ALTER TABLE character_items DROP CONSTRAINT character_items_origin_node;
ALTER TABLE character_items DROP COLUMN origin_node_id;
DELETE FROM schema_migrations WHERE version = 44;
COMMIT;
```

**Rolling back migration 0045.** It drops the three tables `node_commission_done`, `node_commission` and `node_commission_state`, so the nodes lose their hands of commissions, the commissions their mayors bought and who handed them in (the nodes' treasuries, mayors and every other part of a node stay), and the migration applies again. Stop worldd and the character service first.

```sql
-- rollback of migration 0045 (the mayor's commissions)
BEGIN;
DROP TABLE node_commission_done;
DROP TABLE node_commission;
DROP TABLE node_commission_state;
DELETE FROM schema_migrations WHERE version = 45;
COMMIT;
```

**The vassal tax (migration 0046).** `NodeStateService.RunVassalTaxes` runs the tax of the vassal nodes in ONE transaction: the world server (worldd, on its node tick) sends the clock, the period, the share (parts per million: the game data's 0.1 is 100000) and the link of every node of the world (its lord, or 0 for none). For each node with a lord the call keeps one row of `node_vassal_tax` (the lord and the due time, Unix milliseconds): a missing row is made, due one period from now, and nothing is paid; a row whose lord is not the one sent starts again (due one period from now); a row more than one period away comes forward to one period from now (a shorter period, for a test); a node with no lord loses its row. A vassal whose due time has passed pays its lord the share of its treasury (rounded down; the treasury never goes below 0) and its due time moves to one period from now (no catch-up for the periods the server was down): the vassal's and the lord's `node_state` rows get the new treasury and a version one higher per payment, and the move of the due time is a compare-and-set on the old one, so a second caller, or a retry, finds it moved and pays nothing. A vassal with nothing to pay only moves its due time (no money, no version, no error). Every lock is taken in guid order (the tax rows, then the nodes), and a call that fails halfway writes nothing. The call checks no node version (money moves commute, as `AddTreasury`'s do), and a save of a node that was made from the version before the tax is refused as stale. worldd's `--node-vassal-tax-seconds` (`AOC_NODE_VASSAL_TAX_SECONDS`, `config/rates.json` `node_vassal_tax_seconds`; 0, the default, is the data's 2,628,288 s) makes the period shorter for a test.

**Rolling back migration 0046.** Migration 0046 (the vassal tax) adds ONE table, `node_vassal_tax` (one row per vassal node that has a lord: the lord and the time its next payment is due); it writes nowhere else, backfills nothing, and touches no existing table or column. The rollback drops the table and removes version 46 from `schema_migrations`. The nodes' treasuries stay as the payments left them; the due times are lost, so after the migration is applied again every vassal starts a new period from the moment worldd sees it. Stop `worldd` and the character service first: a character service that still runs the call (`RunVassalTaxes`) answers it with an error until it is restarted without it.

```sql
-- rollback of migration 0046 (the vassal tax)
BEGIN;
DROP TABLE node_vassal_tax;
DELETE FROM schema_migrations WHERE version = 46;
COMMIT;
```

**The quest service (quests, slice 1).** `quests` listens on gRPC `127.0.0.1:50058` (`AOC_QUESTS_GRPC_ADDR`) and serves `QuestService`: `LoadLog` and `SaveLog` (a character's whole log: the quests it took,
the ones it finished and its quest variables, replaced in one transaction), and `QueueCommand` / `TakeCommands` (the inbox of GM commands for a character). `questctl give|finish|fail|abandon <character> <quest>`,
`questctl clear <character> [quest]`, `questctl set-var <character> <name> <value>` and `questctl log <character>` call it; a quest is named by its record id or its design name, a character by its id or
its name. worldd takes the commands of a character that plays every moment and does them in its session; a command for a character that is away waits for its next login. Content: contentc version 21 adds
`quest`, `quest_objective`, `npc_offered_quest` and `dialogue_accept` (`internal/content/quests.go` says what each holds).

**Content (storage, step 0).** contentc version 25 adds the warehouse tables (`internal/content/warehouse.go`): `warehouse_node` (the three defs a city node names), `warehouse_def` and `warehouse_def_tab` (the material and cargo tab defs and their tabs in order), `warehouse_tab` (kind, member, availability expression, costs), `warehouse_chunks_def`, `warehouse_chunks_def_chunk` and `warehouse_chunk` (the item chunks: slots, level, availability expression, costs). contentc version 58 adds `warehouse_specialization` (the six specializations a material tab can be given: name, text, the storage-definition bag that sets the grid, that grid). The dialogue lines' actions JSON also names the action response a clerk's line runs (`"r": "OpenPlayerWarehouse"`, `"sc"`: its access config).

**Content (vendors, step 0).** contentc version 18 adds `npc_vendor_link` (which shop a shopkeeper's use opens), `vendor_def_data`, `vendor_def_modifier`, `vendor_def_sell_filter`, `vendor_modifier`, `vendor_sell_filter`, `base_item_value`, `item_base_value`, `vendor_offer`, `vendor_availability` and `vendor_price` (`internal/content/vendors.go` says what each holds; `cmd/contentc/vendors.go` writes them), and the `OpenWindow` actions of the dialogue tables carry the shop they open (`vd`). `vendor_price` holds, for every listing of every shop, its price per unit before the town's tax: the listing's value (the offer's, when it has one) rounded up, through the shop's buy modifiers, rounded up, evaluated with `aocexpr` (`Env.IntDivide` makes a division of two whole numbers truncate, as the formulas expect); a listing that needs more than the item gets no row. Rebuild `content.db` (the extractor's `database` step) after pulling it. The character service's `GetCharacter` (with items) also returns the wallet and gives a character with none its start purse once (empty, or 210,000 copper with AOC_GM_STARTER_SET=1, for testing); `SaveInventory` stores the wallet in the same transaction when `replace_wallet` is set.

**Content (crafting, step 0).** contentc version 20 adds the crafting tables (`internal/content/crafting.go`): `craft_station_def` (the 130 station definitions: kind, title, certification tier, queue, tax tag, recipe set), `craft_station_asset` (which population asset is whose station, by name), `craft_recipe_set` with `craft_recipe_set_list`, `craft_recipe_list` with `craft_recipe_list_member`, `craft_pred` (the biome, node level, node and building-modification predicates of lists and recipes), `craft_recipe` (4,274 recipes: profession, tier, durations and formulas, cost, flags) with `craft_recipe_input` (what it takes), `craft_cost` and `craft_reward` (the reward tables the recipes name and the sub-tables they reach, as JSON). worldd reads the definitions and the asset link; the steps that start and collect a job read the rest.

**Processing jobs (crafting, step 1).** Migration 0013 adds `character_processing_jobs`: the batches a player started at the processing stations, in the order they were queued, each with the station it is at (`station_key`, 16 hex digits made from the station's place in the world's data, the same on every start of the server), the recipe and quantity, what was paid (`resources`, JSON), when it was queued and began (`started_at`: queued, or the end of the job before it) and how long it runs. A job runs on the wall clock, so it goes on while its player is logged out. worldd reads the jobs with `GetCharacter` (with items) and saves them with the items and the wallet in the same transaction (`SaveInventory` with `replace_processing_jobs`): a job and the materials and coin it took are stored together or not at all. Migration 0019 adds the crafter's artisan ratings the job was queued with (`rating_xp`, `rating_quantity`, `rating_rarity`: the sums its formulas add up, 0 for a job saved before them), so a job pays what it was started with after any login. worldd prices and times a job from the recipes in `content.db`: one unit costs the recipe's copper plus the station's service tax, rounded half up, and takes the recipe's base duration.

**Known recipes (crafting, step 3).** Migration 0014 adds `character_known_recipes`: the recipes a game master taught a character although the game makes a player learn them (a recipe the game does not make a player learn is known to everybody and has no row). worldd reads them with `GetCharacter` (with items) and saves them with the items and the wallet in the same transaction (`SaveInventory` with `replace_known_recipes`). The admin API's `TeachRecipe`, `ForgetRecipe` and `ListTaughtRecipes` (`worldctl craft teach`, `forget`, `taught`) change the list of a character in the world.

**Finished tutorials (missing systems, step 0).** Migration 0015 adds `character_completed_ftues`: the tutorials a character finished, in the order they were finished. worldd reads them with `GetCharacter` (with items) and saves them with the progress (`SaveProgress` with `replace_completed_ftues`: the list is replaced whole, at most 1,024 ids, each a positive record Guid once). The admin API's `ResetTutorials` (`worldctl tutorials reset <character>`) empties the list of a character in the world.

**Friends (social, step 7).** Migration 0024 adds `character_friends` and `character_friend_requests`: a character's friends and the friend requests waiting for it, each list in the order it was added (oldest first), at most 100 in each (the game data's `MaximumFriendsListCount` for the friends, the owner's pick for the requests). A friend is stored with its character GUID, name, level, class, subclass, guild name and whether it still counts the character as a friend; a request with its sender's GUID and name, the recipient's GUID and its expiry in Unix milliseconds. worldd reads both lists with `GetCharacter` (with the items: `friends` and `friend_requests`) and saves them whole with the progress (`SaveProgress` with `replace_friends` and `replace_friend_requests`). The character service refuses a list over 100 entries, a GUID that is not 32 lower-case hex digits or is all zero, a name that is empty, over 64 bytes, with a space at either end or with a control character, a level outside 1-25, a class or subclass outside 0-8, a request whose sender is the character or whose recipient is another character, an expiry of 0 or less, and a GUID or a sender twice in a list. A request at or past its expiry is dropped when the lists are read, so it is not delivered at the next login. The names are kept as they were typed; the online flag and the last online time are not stored yet (the world server sends online from the sessions in its world and 0 for the last online time).

**Ignored names (social, step 6).** Migration 0021 adds `character_ignored_names`: the players and the guilds a character ignores, each list in the order the names were added, at most 50 names in each. worldd reads them with `GetCharacter` (with items: `ignored_character_names` and `ignored_guild_names`) and saves them with the progress (`SaveProgress` with `replace_ignored_names`: both lists are replaced whole). The character service refuses a list over 50 names, a name that is empty, over 64 bytes, with a space at either end or with a control character, and a name twice in a list (the letters A to Z count as the same in either case, as they do in the game client's list). The names are kept as they were typed, and a name that no character has is kept as well. The game client hides the chat lines of a name on its list by itself; the server still sends them.

**Content (vendors, step 1).** contentc version 19 adds `item_vendor` (per item: Vendorable, Blacklisted and the range its rarity is held inside) and `item_sell_value` (per item with a base value, vendorable or not, rarity and currency: the item's base value for a sale or a repair, per unit, rounded up; the record's own sale expressions when it overrides them, else its buy expressions), evaluated with `aocexpr` like `vendor_price`; the shops' sell modifiers and filters are read from the step 0 tables. Rebuild `content.db` (the extractor does it) after pulling. **The test mounts of the GM starter set are given once:** the character service gives them to a character that had the set before the mounts existed (`gm_starter_set_granted_at` set, `gm_starter_mounts_granted_at` not), the ones it holds nowhere, and marks it in the same transaction, also when it held them all; a mount thrown away later stays gone (a character created with the set is marked at once).

**Content.** contentc version 5 adds `item_use`, `item_action`, `action_response`, `action_reward`, `reward_table`, `reward_item`, `reward_xp`, `leveling_type`,
`leveling_curve`, `skill_auto_grant` and `skill_rank_stat_mod` (`internal/content/schema.go` says what each holds; `cmd/contentc/progression.go` writes them).
Version 5 is the oldest file this checkout reads (`RequireVersion`, and worldd's `ContentDb::open`): after pulling D1 rebuild `content.db` and restart both services.
The level scrolls' `ExperienceValue` is resolved to its parameters (target level, curve, multiplier stat, margin) after contentc has checked, with `aocexpr`
over the real curve, that the expression is `(curve(target) - curve(level) + debt_ratio * xp_of_level) / max(0.001, 1 + mult) + margin` at every level and several
debts and multipliers; the Weapon rewards of the same scrolls are of another shape and are written with `target_level` 0 (worldd skips them and says so).

Stage 2 of D1 adds the talents to version 5 (it is not merged, so the version stays): `skill_point_type`, `leveling_point` (what reaching each level of a leveling type gives: an
Archetype and a Stamina point for each Adventuring level from 2, a Weapon point for each level of a weapon line from 2), `skill_tree` (every tree with its kind: `class`,
`universal`, `weapon`, `profession` or `other`), `skill_node` (each tree's nodes in the tree's order with the level and the points spent in the tree a node needs, `auto_granted`
and `auto_hotbar`), `skill_node_require` and `skill_node_exclusive` (the skills a node needs, any of them unless `all_required`, and the skills it excludes), `skill_rank` (each skill's
ranks in order with the ability and the passive effect, and for the effect whether it is infinite or its duration: an empty or formula duration is infinite), `skill_rank_cost`
(what a rank costs in points of a type), `skill_rank_stat_mod` (now written for every rank with an infinite effect, not only for the auto-granted ones) and `item_weapon` (the combo
ability and the weapon line of every weapon item). `cmd/contentc/talents.go` writes them; `internal/content/talents.go` reads them (the tests do). A node can be in several trees
(the key is the pair), a node that names neither a skill nor a slot is left out, and a node listed twice in one tree counts once. A node that names no skill but a
`SkillTreeSlot` (`SkillSlotId`: a talent choice, 128 nodes: the Bard's songs, Instrument and masteries, the Rogue's and Tank's picks, the weapon lines' procs and training picks) is
written once per option of the slot: the same `node_guid` and `ord`, `opt` 0, 1 ... and `slot_guid` in `skill_node` (`opt` and `slot_guid` are part of the key), each option's skill with its own
ranks. A requirement that names a slot node is written in `skill_node_require` with `slot_node_guid` (and skill 0): any option of the node that the character owns meets it.

## Stats (plan B3)

The stats of a character are not stored anywhere in the design data: they are a graph of formulas (`internal/statprog`, [README](internal/statprog/README.md)). **contentc version 4**
compiles that graph into a stat program (`stat_program`: 473 stats, 8 classes, 166 programs; 50,205 bytes for the graph alone in format version 1, 70,091 in version 2 with the ability expressions of "Abilities (plan D2)") and writes what an item adds to the stats; worldd runs the program at the join and on
every equip and unequip (`server/worldd/README.md`, "Stats"). The tables, all in `internal/content/schema.go`:

| Table | Rows (the real file) | What |
|---|---|---|
| `stat_program` | 1 | the compiled bundle (`statprog.Compile` + `Encode`, then `Decode` as a check: contentc stops when the bytes do not verify or do not encode back to themselves), its format version, mode, stat and class counts and the body's crc32; `meta` has `statprog.version`, `.mode`, `.bytes`, `.stats` and `.classes` |
| `quality_curve` | 14 | the two `QualityCurve` records: the range of Quality of each of the seven rarities (Common 1-5 ... Artifact 101-200) |
| `stat_block_stat` | 18,395 | the 3,679 `ItemStatBlock`s: per stat the Min and Max at each rarity (an item's value is interpolated in the band its Quality falls in); six stat keys are no `StatTypeDef` row and are kept (the engine ignores such a mod and counts it); `MaxDurability` is among them |
| `item_set`, `set_bonus` | 2,513; 269 | the sets an item belongs to (record order) and each `SetBonus`'s tiers: per tier (the pieces worn) and bonus the stat and its value at each rarity (NULL: none for that rarity, which adds 0) |
| `item_tag` | 16,815 | an item's `GameplayTags` (the formulas ask `EquippedItemInSlotHasTag`) |
| `item.quality_curve_guid` | | the curve an item's Quality is read against (0: none, 244 items) |

contentc checks what the engine needs to hold: every curve an item names exists and has its seven rarities, every stat block and set it names exists, a stat appears once in a block, every number is finite.
`go test ./internal/statprog` proves the tables equal the records: the engine's own reading of the records' JSON (`Gear.Mods`, `Gear.Tags`) and the same rules over the tables give the same mods and tags bit for bit for all
10,568 items at six qualities and both roundings and for 400 random sets of worn items (whole sets, so that the tiers apply), and the stored bundle is exactly what compiling the file's own graph gives.

**Rebuild and refusal.** Version 4 is the oldest `content.db` this checkout reads: `content.DB.RequireVersion` refuses an older file (and one with no `stat_program` row) with "built by contentc version 3, this checkout needs version 4 or later
(the stat program and the item stat tables, plan B3): rebuild it with this checkout's contentc: cd services && go run ./cmd/contentc". The character service calls it when it loads the file (it then refuses every creation and skips the
backfill, as for a missing file), and **worldd refuses every login** with an older file or a damaged stat program (`server/worldd/README.md`). After pulling B3 rebuild `content.db` and restart both services. Going back is safe: a version 4
file only adds tables and one column (`item.quality_curve_guid`), so B2's worldd and character service read it as before.

## Abilities (plan D2, contentc version 6)

The data of the ability pipeline: **contentc version 6** writes every ability of every class and what it reaches (`internal/content/abilities.go` has the tables and the Go readers, `cmd/contentc/abilities.go` the writer), and compiles
their expressions into the stat program (`internal/statprog`, "D2 engine layer"). Plain data, in `ab_*` tables, and expressions, once each in `ab_expr`
(the same text and terms share a row; `program` is the index in `stat_program`'s bundle, `uses_target`, `error`). **The ranks are plan D1's** (`skill_tree`, `skill_node`, `skill_rank` with their costs and `skill_rank_stat_mod`, "Talents and the action bar"): there is
no table of ranks of its own (the first draft had `ab_rank`; it is gone, `buildTalents` runs first and `buildAbilities` seeds its closure from `skill_rank`). A node with a talent choice counts every option, so the Bard has 37 abilities now, not the research's 27 (the
other 10 are the songs of the slot nodes: stage 2):

| Table | Rows | What |
|---|---|---|
| `ab_ability` | 789 (D2: 249; E1 stage 3 adds the 540 NPC abilities of `ability_names.tsv`) | the abilities of the eight class trees (Ranger 26, Bard 37, Cleric 21, Fighter 19, Rogue 25, Summoner 40, Tank 27, Mage 21; the research's 189 without the talent slots' options), the rest the ranks of other trees grant, and Sprint, Dodge and Rest: targeting (`applicable_targets` mask Self 1, Enemy 2, Ally 4, Party 8, Raid 16, `target_requirement`), held behaviour, usability, shared cooldown group, and the expressions for cooldown, charges, cast time, requirement |
| `ab_cost`, `ab_effect_cost` | | what an ability spends: a stat (`amount_expr`, `enabled_expr`, `triggers_cooldown`) and effect stacks (Fortissimo: 5 of Bard_Resonance) |
| `ab_montage` | 389 | per `AnimationIndex` (the position in `AnimMontages`): path, direction, the expression that selects it, and **`net_guid`** (179 when D2 wrote this table, 251 in the version 11 file, `Summon_Mount`'s among them) where a retail capture names exactly one id (`cmd/contentc/montage_ids.tsv`, from the research's captures; a uint64 stored as int64 bits) |
| `ab_ability_hit`, `ab_ability_effect`, `ab_targeting` | | the hits an ability fires directly, through a projectile or through a lingering zone (with the zone's list), the effects it applies, its targeting records |
| `ab_hit`, `ab_hit_effect`, `ab_hit_projectile`, `ab_hit_zone` | 1,296 hits (D2: 697) | hits as plain data: `net_type` (`NET_ServerVerify`: the client verifies it), targets, what it applies (`apply` to targets, `self`), fires and spawns |
| `ab_projectile`, `ab_projectile_hit`, `ab_zone`, `ab_zone_hit` | 195; 58 (D2: 125; 31) | projectiles (speed, range, life time, hits) and lingering zones (life time, tick rate, delay, hits by role) |
| `ab_effect`, `ab_effect_hit`, `ab_mod` | 1,145; 1,409 mods (D2: 898; 852) | effects: duration and tick, stacking, persistence, the hits of each phase; the stat mods of effects and hits with the value as an expression and its terms |
| `ab_expr` | 1,845 (1,308 of the abilities, `meta` `ab.exprs`; 537 of the reward tables, `loot.exprs`; D2: 924) | 1,531 compile to 1,371 programs; the other 314 hold the reason (D2: 638, 573 and 286) (an NPC function: `CalculateDamage`, `GetActiveTarget`, `GetCreatureOwner`, ...) |

What a closure holds: the ranks' abilities (and the passives they grant), Sprint, Dodge and Rest and the Sprint's drain; per ability its own effects, hits, projectiles and zones; per hit the effects it applies, the projectiles it fires and the zones
it spawns; per effect its hits in every phase. Reactions, cooldown modifiers and teleports are stored as guid lists (`extra`) and not followed; the exception is the zones: `ab_ability.extra.LingeringEffectsIds` lists the zones the ability spawns with its cast (a zone with no hit of its own, Mesmerizing's, has no `ab_ability_hit` row, so this is the only link) and `ab_hit.extra.LingeringZonesIds` the zones a hit spawns (the Saga's), which the worldd runtime reads to open a dance's actor. The tables are written in guid order and the expressions numbered as they are met: a build is deterministic
(`TestRealDeterministic` covers the new tables too). `statprog.LoadExprs` reads `ab_expr` and `CompileExprs` compiles it with the stat graph after the rows are committed; `meta` has `ab.*` counts and `statprog.exprs*`.

**Named references.** An expression may name a record instead of numbering it (`$Skill:Bard_Passive_QuickWit_Jest$`, `$SkillTree:Bard$`): the compiler takes a reference as its type and guid, so a named one would compile as the null reference and the
expression could never be true. contentc writes the number form (`$#<type>:<guid>$`) before it stores and compiles an expression, outside comments, for skill trees, skills, effects and abilities (`exprSet.resolve`; a name that is no record, or two, stays as written). One expression
was affected: Jest's Pep hit (`Bard_QuickWit_Jest`), whose requirement the retail Bard met (`TestNamedReferencesAreWrittenAsNumbers`, and the real test that no live named reference is left).

**Format 2 and the refusal.** The stored bundle is format version 2 (the opcodes and the table of expression programs), which a build of this contentc writes and this checkout's engines read. A file built by contentc 4 or 5 has a version 1 bundle
that the new `Decode` and `parse_bundle` refuse (worldd's `PlayerWorld` checks the row's version against `kBundleVersion`); `content.DB.RequireVersion` and worldd's `kMinContentcVersion` are 6, so every reader refuses an older file with the way to rebuild it
(`cd services && go run ./cmd/contentc`). Rebuild `content.db` with this contentc after pulling it.

**Stage 2 (contentc still version 6).** Hits export `extra.HitFX` (OnHitFXId / OnActivateFXId set: the confirmation rule) and `MaxNumEffectsToRemove`; `GetAbilityRecordByName("X")` is rewritten to the ability's reference like a named one; `cmd/contentc/ability_names.tsv` is the name list of the captures' abilities that seeds the closure
(abilities no rank grants but a capture shows: the Summoner's, the weapon combos, consumables' uses). The expression compiler gains the host operations (`OpHost0/1/2`, `format.go`, `compile.go`, `engine.go`), `RandDoubleRange`, the zero-argument `GetAbilityProgressRatio` and the StatMod terms' sibling scope; the stat corpus has the new lines.

## The population and the vendors (plan E1, contentc versions 7 and 8)

**contentc version 7** writes the chain that says which NPC stands where, and the vendors (`internal/content/population.go` has the tables and `PopulationTables`, `cmd/contentc/population.go` the writer), plain data as the design DB holds it; worldd decides what a spawner draws and where (a seed, `server/worldd/spawns/population.h`):

| Table | Rows | What |
|---|---|---|
| `npc_asset`, `npc_asset_loot` | 4,576; 161 | a PopulationAsset: the NPC's blueprint (`asset_ref`) and `archetype_path`, the path of its class default object (`/Game/.../Wolf.Wolf` is `/Game/.../Wolf.Default__Wolf_C`), the name the retail server exports an NPC's archetype by; faction, aggro and leash radius, scale, dialogue root, interact component and definition, appearance, loot tables |
| `npc_asset_set`, `npc_asset_set_member` | 4,290; 5,209 | an AssetSet: weighted assets, in order |
| `npc_instance`, `npc_instance_asset_set`, `npc_instance_loot` | 16,902; 16,864; 569 | a PopulationInstance: the AssetSets it draws from, level range, respawn time, rule and variance, patrol route, ambient behaviour and wander and speed settings, vendor, interact component and response, dialogue, `blacklisted`; and (version 8) `num_waypoints`, `max_angle`, `follow_distance`, `formation`, `idle_anim`, `align_to_slope` |
| `npc_set`, `npc_set_member` | 4,728 | a PopulationSet: instances at local offsets (cm, yaw in degrees) and its PopulationArea (0: none) |
| `npc_world_spawn`, `npc_placement` | | a WorldSpawn: the sets it places, each at an origin and a yaw (15,179 placements; 74,778 absolute points by the offsets turned by the yaw) |
| `npc_area`, `npc_area_circle` | 608 | a PopulationArea: the circles (centre, extent, weight) its set's instances spawn inside (stage 2) |
| `npc_route` | 1,346 | a PathingRoute: the actor's transform and the spline's points (8,609 in all) and, from **version 8**, what a patrol walks: `waypoints` (a JSON array of [x, y, z]: 11,934 in 1,332 routes; 924 routes also carry the spline of the same points, 408 only the waypoints, 14 neither), `pauses` (seconds at each waypoint), `start_closest`, `relative_city_node`, `relative_encounter` (a route a city node or an encounter places) and `pathing_set`; 1,619 instances name a route, 142 of them within a kilometre of the login spot (stage 2 walks them: `server/worldd/npc/`) |
| `vendor_def`, `vendor_def_inventory`, `vendor_inventory`, `vendor_listing` | 95; 469; 278; 9,704 | a VendorDef (its guid is what the server sends the client as `ClientOpenVendor`'s `MerchSetId`: the client draws the window from its own copy of the same data), its inventories (the window's tabs), and each inventory's listings: an item and the offers that price it (an empty list is free) |

The 26 `PTR_ONLY_Vendor_*` defs are the public test realm's vendors: their listings are the GM and PTR items, free, and they are what worldd's GM vendors open (`server/worldd/vendor/gm_vendor.h`). `content.DB.RequireVersion` and worldd's `kMinContentcVersion` are **8** (stage 2 of E1 added the routes' waypoints and the instances' patrol settings: the v7 file has the spline points only, empty for 408 routes): every reader refuses an older file with the way to rebuild it (`cd services && go run ./cmd/contentc`). Rebuild `content.db` with this contentc after pulling it (the file is 303.1 MB).
Tests: `cmd/contentc/population_test.go` (`TestArchetypePath`, `TestSyntheticPopulation`, `TestSyntheticPopulationRefuses`, `TestRealPopulation`: the real file's counts above) and `gear_real_test.go` (version 8: the waypoints and the instances' patrol settings on the synthetic rows, 1,332 routes with waypoints and 924 with both on the real file); `content_test.go` lists the new tables.

## Combat (plan E1, stage 3, contentc version 9)

**contentc version 9** writes what the NPC fights read (`internal/content/combat.go` has the tables and the Go readers, `cmd/contentc/combat.go` the writer):

| Table | Rows | What |
|---|---|---|
| `combat_profile` | 21 | the `DamageProfile` of `DefaultCombat.ini` (`[/Script/GameSystemsPlugin.CombatConfig]`, `GameSettings.Stats`): the key the game's damage formulas read (`Damage`, `CriticalChance`, `BlockChance` ...) and the stat guid it names |
| `combat_element` | 11 | per element tag the stats of its damage, multiplier, mitigation and penetration |
| `relationship`, `alignment_relation` | 25; 303 | the relationship records (`CombatPermissions`: 1 hostile, 2 friendly, 3 neutral) and every alignment's relationship to the others (`CharacterAlignment.RelationshipsIds`) |
| `combat_config` | 9 | the numbers of `GameSettings`: the in-combat timer 6 s, the global damage and healing multipliers, the out-of-range distance, the hit distances |

The source is `DefaultCombat.ini` of the client's Config directory (`--config`; `mapc export-config` writes it). The stat program is **format version 3** (`internal/statprog/README.md`): the NPC profile classes and the native damage functions. `npc_motion.tsv` (`tools/mapc`) gains the `lists`, `dist`, `elite` and `rewards` columns. Tests: `cmd/contentc/combat_test.go`. **Rebuild `content.db` with this contentc after pulling it**: worldd refuses an older file (no combat tables, a version 2 stat program).

## Rewards (plan E1, stage 3, part 2, contentc version 10)

**contentc version 10** writes what a kill gives (`internal/content/loot.go` has the tables, `cmd/contentc/loot.go` the writer; read by worldd's `combat/rewards.h`):

| Table | Rows | What |
|---|---|---|
| `loot_table` | 8,197 | every `RewardTable` record as `(guid, name, data)`: `data` is JSON, the table's predicate (an expression id: a quest or biome gate that does not compile reads as "no"), its selection algorithm (`All`, `None`, `PureRandom`, `PerElementWeightedRandom`, `PerElementWeightedExpressionRandom`, `RollEachByPercent`), the number of picks, and its entries: a reward (`xp` by leveling type, `items` with their quantities and variations, `currency`) or a sub-table, each with its weight, percentage or weight expression |
| `xp_rule` | 1 | `adventuring_decay`: the expression of the Adventuring experience's decay by the level difference (`Experience_LevelDiff`) |

The expressions compile into the stat program through the shared `exprSet` (`ab_expr`): 1,531 of the 1,845 the abilities and rewards hold, every one a kill reward uses. The compiler learned `Int` (a floor), `GetNPCLevel()` with no argument, `DoesNPCContainTag` (a bool host function), `GetPlayerLootMaxLevel`, `GetPlayerLootAvgLuck`, `GetPlayerLevel` and the `$F:Name$` named formulas (`internal/statprog/README.md`). **Rebuild `content.db` with this contentc after pulling it**: worldd refuses a file older than the version it reads (`MinContentcVersion`: 10 here, 11 with the mounts milestone). Tests: `internal/content` (the tables), `cmd/contentc` (the version table).

## Mounts (the mounts milestone, stage 1, contentc version 11)

**contentc version 11** writes what a summoned mount is (`internal/content/mounts.go` has the tables and the Go readers, `cmd/contentc/mounts.go` the writer; `docs/superpowers/specs/2026-10-07-mounts-design.md` is the design):

| Table | Rows | What |
|---|---|---|
| `mount` | 101 | every `ItemRecord` named `Mount_*` that carries an `Item.Mount.Ground` (51), `.Flying` (46) or `.Aquatic` (4) tag: its Blueprint (`SummonNotifyClassPath`: `/Game/GameBlueprints/Mounts/Mount_Grounded_TerrorBird_0.Mount_Grounded_TerrorBird_0_C`; the package's name is `blueprint`: 75 distinct, several items share one), how the item is used (`activation`: `SummonMount` for the 57 ground, aquatic and two GM flying items, `CastAbility` with `Summon_Mount` for the 44 flyers), and the numbers its text names: the level, the speeds as percentages of the base (`ground_pct` 165 for a terror bird, `flying_pct` 215, `water_pct` 230; 0 where the text names none, as for 22 of the 51 ground items), the Maximum Health percentage (`health_pct`: 500 for 43 flyers, 1000 for the Drake of the Canopy and the two Thundering Bolt Beasts, 300 for two ground items, 50 for the Scorpion Broodling, else 100), a mule and its crate capacity |
| `mount_stat` | 250 | the `Mount_Base` stat list run at an owner of each level 1 to 50 (the entries read `GetCharacterLevel(GetOwner())`): `MaxHealth` (the `Mount_Base_HP` curve: 500 at level 1, 1179 at 10, 3572 at 20, 4875 at 25), `HealthRegenerationRating` and `MitigationRating` (the same curve over 3 HP per Constitution, times 1.5 and 4.0), `CharacterType` 1.1 and `MoveSpeedMult` 1. A mount's own Health is this times the item's `health_pct` / 100 (a Dawnbreaker of a level 25 owner: 24375) |
| `mount_ability` | 34 | the abilities with `bUsableWhileMounted` (33: `Summon_Mount`, the two dismounts, the pet commands, Blink, Charge, Blitz ...) or `bAutoDismount` (12: the rider dismounts first), and `MountAbility_Sprint` (the dash); `role` names `summon`, `dash`, `dismount_elevated` and `dismount_grounded` |
| `mount_effect` | 9 | `Road_T0..T4_Speed_Mount` (infinite, `MoveSpeedMult` +0.10, +0.15, +0.20, +0.25, +0.30), the dash `MountAbility_Sprint` (5 s, 0.35 of the stat: `relative`), `Test_ForceDismount` and `Rogue_Caltrops_Spooked` (`bForceDismount`) and `Mount_Speed_CrateCarrying_Debuff` |

`cmd/contentc/montage_ids.tsv` gains `Summon_Mount` index 0 (the montage `10717609094785283935` that the retail captures name): `ab_montage.net_guid` is written for 251 montages. The Blueprint of an item and the speeds text say how fast a mount is; the Blueprint's own `MaxRunSpeed` (a ground mount's), `MaxFlySpeed` and `MaxSwimSpeed` are not in the design data: `mapc mount-speeds` reads them (`tools/mapc/README.md`) into `dist/content/mount_speeds.tsv`.

**Where the data and the retail disagree** (kept, not resolved: stage 1's report lists them). The item text of the Drake of the Canopy and the Thundering Bolt Beast says 1000 % Maximum Health, the Blueprints' own stat lists (`Mount_DrakeOfTheCanopy`, `Mount_ThunderingBoltBeast`: `GetStatInitRunningTotal() * 5`) say x5, and retail's Drake has MaxHealth 24375, which is x5 of a level 25 owner's 4875: `health_pct` follows the text, as the design (the item tooltip is the truth) does.

`content.DB.RequireVersion` and worldd's `kMinContentcVersion` are **11**: every reader refuses an older file with the way to rebuild it (`cd services && go run ./cmd/contentc`). Rebuild `content.db` with this contentc after pulling it. Tests: `cmd/contentc/mounts_test.go` (the text of an item, a synthetic design database: the four tables, the equations a stat list reads, what is refused), `mounts_real_test.go` (the real file's counts above, the golden items of the captures, the stat curve's values, the roads and the dash), `internal/content/mounts_test.go` (the readers).

**The roads (stage 4; no schema change, contentc stays at version 11).** `contentc roads [--content content.db] [--raw roads_raw.tsv] [--out roads.tsv] [--node-level Wilderness] [--check]` (`cmd/contentc/roads.go`) resolves what the map's road splines are worth to a mount. `tools/mapc` (`mapc roads`) writes `dist/content/roads_raw.tsv`: each `BP_RoadActor_C` with its `RoadPresetRecord` and owner ZOI guids and its spline sampled every 200 cm. For every road this takes the preset's `RoadAppearancesIds[node level]` (`ENodeLevel`: Wilderness 0 to Metropolis 6; the level worldd's `--spawn-node-level` names, Wilderness by default), the appearance's `RoadBuffs` entry for `ECharacterClassification::Mount` (the effect `Road_Tn_Speed_Mount`, the `mount_effect` table's road rows) and its `RoadWidth`, and writes `dist/content/roads.tsv`: `road`, tier, half width (max(RoadWidth, 1000) / 2, modelled) and the points. A preset with no Mount buff at that level (a Vein or a Capillary below its levels, `Node_N3` at 0, the 6-level `LionsHold_Roads` at Metropolis) gives a mount nothing and its roads are left out, an inactive road too; a road whose preset is no record is an error. At Wilderness the E1 area's 49 road actors give 42 roads: 11 Riverlands Artery (T1, 6.6 km) and 31 Lions Hold (T2, 7.8 km). It reads the three record tables from `content.db` (`record`) and `mount_effect`; run it again after a new `roads_raw.tsv` or `content.db`. `contentc` itself and the schema are unchanged.

**Roads by node level (Nodes 1, stage 3b; no schema change).** `contentc roads --levels [--content content.db] [--raw roads_raw.tsv] [--out roads_levels.tsv] [--check]` resolves every road at ALL seven node levels and writes `dist/content/roads_levels.tsv`: `roadn`, the owner zone's guid (`roads_raw.tsv`'s third column), the seven tiers (`Road_Tn_Speed_Mount`, -1 where the road gives a mount nothing) and half widths (max(RoadWidth, 1000) / 2, 0 where none) as comma lists, and the points. Inactive roads and roads that give a mount nothing at any level are left out: 145 roads (91 of them are worth something at Wilderness, the rest only from Crossroads or Village up). worldd (`world/roads.h`) sets each road to the node level of its zone's node, and when a node's level changes the tier of its roads changes with it; `roads.tsv` stays the one-level file `--roads` reads when `roads_levels.tsv` is not there. `scripts\generators.ps1` runs `--levels --check`.

## GM travel tools (teleport and run speed)

"I need a faster way to get around": a GM moves a player to a city node or a point, and sets a character's run speed. **worldd serves an admin API for it, and `worldctl` is its
command line.** It is API-first like `citynode`: the 3D admin viewer to come calls the same methods.

**The API** is `WorldAdminService` (`proto/internal/aoc/worldadmin/v1/worldadmin.proto`, generated Go in `gen/aoc/worldadmin/v1`). worldd listens on `127.0.0.1:50056`
(`AOC_WORLD_ADMIN_ADDR`, or `worldd --world-admin <addr>`; `--no-world-admin` turns it off; a non-loopback address is logged as a warning). Calls carry the service token
(`authorization: Bearer <token>`, as every internal call does; without it, or with another, the call is refused with `Unauthenticated`, the refusal is counted and logged at
most once a second, and the token is never logged or echoed). A call arrives on a gRPC thread and is **applied on worldd's network thread** through a queue that the main loop
drains between two ticks of the world: no session state is touched from another thread. A call the network thread does not take within 5 s ends with `Unavailable` and is
never applied later.

- `ListPlayers`: every player in the world, in the order they joined: name, character guid, position (the last good position; while mounted, where the rider would be put
  beside the mount), yaw, mounted, dead, and the GM run speed multiplier (1: none).
- `ListPlaces`: the places `Teleport` takes by name: every city node that has a place on the Verra map, from `content.db`'s `city_node` table, and `login` (the default
  spawn). A node is left out when its recorded location is the origin (the test nodes, "Mt. Dun", "Open Ocean", the dungeons: the table has no place for them) or is on another
  map than `Verra_World_Master` (the design data's test levels: a player sent there would fall into the void). A name is matched as `nodectl` matches a node: the record name
  (`Verra_RVR_Joeva`), the same without `Verra_`, or the display name (`Joeva`, `New Aela`); case, spaces and punctuation do not count.
- `Teleport(character, place | point{x, y, z, has_z})`: the character's name is matched without case. The path is the one E1's respawn uses to move a player: the move checker is
  rebased on the new place (the credits start over, the TimeStamp state stays) and the client is sent a position correction (`ClientAdjustPosition`), so its next moves are
  measured from there and not corrected. **A mounted player is dismounted first** (the ride is over); the mount stays where it was and desummons by distance as it does today
  (`MountDesummonDistance`, 500 m). Without `z`, the height is the surface the server has under the point (a town's floor, the floor of a building, else the landscape) plus the capsule's half height (98 cm) when it has ground there
  (the floors of the walking map count only where their chunk is loaded), otherwise the call is refused (`InvalidArgument`: "give z"). A `z` that is given is kept unless it is under the ground there,
  then the ground is used. A named place stands 98 cm above the ground where the server has ground, otherwise 150 cm above
  its recorded z. The client is held at the place until its own moves show it stands there (the correction goes again while it falls under the place, 0.5 s apart for at most 20 s); a place in the air is
  not held. A dead player is not moved (`FailedPrecondition`), a point outside the world box is refused (`InvalidArgument`), an unknown character or place is `NotFound`.
  Every teleport is logged with its from and to (`[gm] cyb: teleported by ... from (...) to (...)`), and the new position is handed to the saver at once.
- `SetMoveSpeed(character, multiplier)`: 0.5 to 10 (`InvalidArgument` outside), 1 resets. It is a factor of the character's `MoveSpeedMult`: the pawn's replicated stat (the one the
  Sprint's effect raises: the client moves at 600 cm/s times it) and, while the player rides, the mount's own `MoveSpeedMult` (the stat the road's and the dash's effects raise),
  so the client really moves faster. The move checker's limits scale with it (a value below 1 never lowers them: a Dodge's dash is not slowed), with a second's grace after the
  speed goes down while the client learns of it. It lasts until the character logs out or it is set to 1; a Sprint's own +0.2 rides on top.

**`worldctl`** (`dist\services\worldctl.exe`, built by `scripts\services.ps1 build`; it finds `service.token` beside itself, or `--token-file` / `AOC_SERVICE_TOKEN_FILE`, and
worldd at `--addr` / `AOC_WORLD_ADMIN_ADDR`):

```powershell
dist\services\worldctl.exe players                       # name, guid, x y z, mounted, speed
dist\services\worldctl.exe places                        # the places tp takes by name
dist\services\worldctl.exe tp cyb joeva                  # a city node ("New Aela", Verra_RVR_Joeva ...), login, or garden (the GM garden's centre, with --gm-garden)
dist\services\worldctl.exe tp cyb -777664 616578         # a point; without z the ground's height, or a refusal asking for z
dist\services\worldctl.exe tp cyb -777664 616578 16000   # a point with z
dist\services\worldctl.exe speed cyb 5                   # run speed x5 until relog; "speed cyb 1" resets
dist\services\worldctl.exe place-station joeva Plot_17_Service CraftingStation_Weaponsmithing_T3   # an artisan building's station on a free plot of a Village or a Town
dist\services\worldctl.exe remove-station joeva Plot_17_Service                                    # ... and off again (placed stations are not saved)
dist\services\worldctl.exe craft finish cyb                # the character's processing jobs that are not over (the one running and the ones waiting) are over now, ready to collect; a station's name after the character limits it to that station
dist\services\worldctl.exe npc kill 16795192             # a creature by its actor id (the world stream and Inspect give it): a corpse with its loot, open to every player in the world, no experience
dist\services\worldctl.exe npc respawn 16795192          # a dead creature is made again at its spawn point now; a living one is replaced by a fresh one (the answer gives the new id)
dist\services\worldctl.exe npc reset 16795192            # back to its spawn point at a run, healed, its threat cleared, its leash centred there again
dist\services\worldctl.exe npc heal 16795192             # full health
dist\services\worldctl.exe npc despawn 16795192          # out of the world now; its spawn point makes it again on its usual timer
dist\services\worldctl.exe npc move 16795192 -777664 616578   # stood at a point (z: the ground; or give it as a fourth number); its leash is centred there, its spawn point stays
```

Exit status: 0 done, 1 worldd refused it or could not be reached, 2 the command line is wrong.

**The client's own GM RPCs** on the PlayerController, `ServerTeleportXYZ` (rpc 967: `X`, `Y`, `Z` whole cm, `OptionalRadius`), `ServerTeleport` (964: `DestinationLookupKey`,
`OptionalRadius`) and `ServerTeleportPlayer` (966: `CharacterNames`, `X`, `Y`, `Z`) are answered with the same teleport **only with the GM switch on**: `worldd --gm-commands`
or `AOC_GM_COMMANDS=1` (off by default; `launch_nodes1.bat` turns it on). `ServerTeleport` takes a place's name (the table above; unknown keys are logged and moved nowhere);
`ServerTeleportPlayer` names characters separated by commas, semicolons or spaces. **Whether the shipping client's console can send them at all is not known**: worldd logs
every one it receives, with its parameters, switch or no switch (`[gm] cyb: the client sent ServerTeleportXYZ (X=... Y=... Z=...): answering` or `refused: GM commands are off`),
so a test settles it. The admin API does not depend on the switch.

## The world stream (a read-only view of the world for admin tools)

worldd also serves a stream of the world for tools that watch it, `WorldStreamService` (`proto/internal/aoc/worldadmin/v1/worldadmin.proto`, generated Go in `gen/aoc/worldadmin/v1`). It is a gRPC server of its own on
`127.0.0.1:50057` (`AOC_WORLD_STREAM_ADDR`, or `worldd --world-stream <addr>`; `--no-world-stream` turns it off; a non-loopback address is logged as a warning), so streams that hold threads cannot starve the admin API.
Calls carry the service token exactly as the admin API's do (without it, or with another, the call is refused with `Unauthenticated`, counted and logged at most once a second). Nothing in it changes the world.

- `Subscribe(area, detail, density_cell_cm, layers)`: a stream of frames, five a second at most. The area is a box in cm (min inclusive, max exclusive, at most 100 km on a side), the layers choose players, NPCs, resource nodes,
  mounts and loot piles (0: all). With `detail` entities the first frame is a full snapshot of the area (each entity: id, kind, x y z in cm, facing in 8 bits, state bits for in combat, dead and mounted, health in percent, level;
  a player's name once), and each later frame is a delta against what the subscriber was last sent: the entities that are new or differ and the ids that left the area or the world. A frame goes out when something changed and at
  least every 2 s (an empty delta). Frames are numbered from 1, and a reader that sees another seq than the one it expects subscribes again. With `detail` density the frames are counts per cell (players, NPCs that are not dead,
  resource nodes) for cells of 200, 500 or 1,000 m, whole, when the counts changed. Every frame carries worldd's numbers (`StreamStats`).
- `Inspect(id)`: one entity as worldd knows it now. An NPC, node, mount or pile: name, Blueprint, level, health, AI state, target and threat table, home (the leash centre) and spawn point, aggro and leash radius, respawn time and rule, loot tables, and for a dead creature its corpse and its respawn timer. A player:
  name, character guid, level, mounted, dead and run speed. `NotFound` for an id that is not in the world.
- `Search(query, limit)`: players, NPCs, nodes, mounts and piles by a case-insensitive part of the name (2 characters at least, at most 50 results, players first, then by name; `truncated` says there were more).
- `GetStatus`: the counts (players, NPCs, resource nodes, mounts), the cost of a publish on worldd's network thread (smoothed, and the worst of the last minute or two), the loop's work, the publish count and the streams open.

A bad request is `InvalidArgument` with its reason (an empty or oversized area, a density cell that is not 20000, 50000 or 100000 cm, a grid of more than 65,536 cells, an unknown layer bit, a query that is too short). At most 8 streams
are open at once (`ResourceExhausted` for the next). A stream that stops reading holds one gRPC thread and nothing else: worldd never waits for it.

**`worldctl watch`** subscribes and prints one line a second: the frames that came and what they changed, the entities it holds by kind, the stream's bandwidth, and the publish cost `GetStatus` reports. It checks the frames'
sequence and subscribes again after a gap or when worldd goes away for a moment.

```powershell
dist\services\worldctl.exe watch                                       # the whole world, until Ctrl+C
dist\services\worldctl.exe watch --area -2000000,-2000000,2000000,2000000 --seconds 30   # a 40 km square (cm), for 30 seconds
dist\services\worldctl.exe watch --layers players,npcs                 # only those kinds
dist\services\worldctl.exe watch --density --cell 100000               # counts per 1 km cell
```

It finds the stream at `--addr` / `AOC_WORLD_STREAM_ADDR` and the token as the other `worldctl` commands do.

## City node data (Nodes 1, stage 1, contentc version 12)

**contentc version 12** writes what the design data holds about the city nodes, typed (`internal/content/nodes.go` has the tables and the Go readers, `cmd/contentc/nodes.go` the writer; `docs/superpowers/specs/2026-10-09-nodes-1-design.md` is the design). "Node" is the settlement (`CityNodeRecordBase`), not a resource node or a talent node: the tables say `city_node`, `node_*`. Stage 1 reads `city_node` and `city_zoi`; the rest is typed now so the version bumps once, for stages 2 and 3:

| Table | Rows | What |
|---|---|---|
| `city_node` | 81 | the nodes: **`rank`** (the node's index in the list sorted by guid, 0 to 80: the key of the client's two small GameState node maps, Winstead 5, Joeva 6, New Aela 7, Halcyon 8, Miraleth 9, Wildport 43, Kal Torhum 63; also the number a compiled expression holds a node as), the type (`node_type`, and `node_type_ord`, the ordinal of `ENodeType`), the place, the radius, the layout, `zoi_guid` (the zone whose `CityNodeId` is the node), the election, tax, dues and vendor definitions, the reputation range and `levelable` (the 26 nodes of the five regions that grow: a type, the world map, a zone with a node) |
| `city_node_level`, `city_node_population` | 51, 0 | the `NodeLevelDetails` each level of a node names (only level 3 has any), and the population sets a node names itself |
| `city_zoi`, `city_zoi_adjacent` | 78, 210 | the zones of influence: type, **`biome`** and `biome_ord` (`EBiomeType`: Riverlands 14, Tropics 18 ...), the node, the extents and the neighbours |
| `node_level_details`, `node_level_details_mod`, `node_modification`, `node_modification_ref` | 28, 80, 424, 808 | the Village and harbor level details and the modifications they list: slots, essence, deploy radius, and what each points at (effects, mayoral abilities, commissions, recipe sets) |
| `node_size`, `node_size_radius`, `child_node_rule`, `vassalship_def`, `vassalship_region_size` | 2, 4, 9, 2, 14 | the radius by level, `ChildNodeRules` flattened (a Town may have 2 Villages and 2 Encampments ...), the two vassalship definitions with `RequiredRegionSizeAtLevel` |
| `node_tax_details`, `node_tax_table`, `node_tax_table_tag`, `node_reputation_tier`, `citizenship_*`, `property_tax_def`, `election_def`, `node_constant` | 4, 3, 90, 5, 10, 1, 2, 2 | the tax bounds and the 78-tag global tax table, the five reputation ranks with their tax modifier, the citizenship, dues, property tax and election definitions, the ranked-choice limit and the reputation decay |
| `node_layout`, `node_layout_prop`, `node_layout_plot`, `node_layout_population`, `node_asset_set`, `node_asset_set_member`, `node_asset_def`, `node_asset_def_tag` | 70, 419, 2,069, 351, 424, 549, 634, 0 | the layouts with their props (an asset set at a place; the index is the replicated item's `OwnerArrayIndex`), the plots per level, and the asset sets and definitions with the level window and the valid cultures, node types, seasons and biomes as bit masks of the enums' ordinals (the 269,516 instance transforms are not kept) |
| `service_plot`, `service_plot_building`, `building`, `building_asset_sets`, `building_asset_state`, `building_pop_spawn`, `building_level_spawn`, `building_level_spawn_pop` | 192, 478, 71, 60, 410, 208, 333, 2,370 | the 192 service building plots, the 71 buildings (durations, costs, node experience), the asset sets and the populations of each building state |

Enums are stored as their text and, where the host answers with them, as the ordinal too (`internal/aocexpr/enums.go` has the ordinals, from the client's usmap). Tests: `cmd/contentc/nodes_test.go` (a synthetic design database) and `nodes_real_test.go` (the real one: the counts, the seven rank keys, the 26 nodes that grow, the Riverlands zones, the Village base modification, River_C's 78 props and plots per level ...).

**The node reads of an expression.** `GetNodeBiome`, `GetCurrentNode`, `GetNodeRecord`, `Node_GetNodeType`, `Node_GetLevel`, `Node_InLevelRangeInclusive`, `Node_IsPlayerCitizen`, `Node_IsPlayerCitizenOfNode` and `Node_IsPlayerMayor` (with `GetPlayer`, `GetPlayerGuid` and `EnumInt` around them) are host functions 170 to 177 (`internal/aocexpr/hostfn.go`, `internal/statprog/nodes.go`, worldd's `stats/stat_program.h`). A node is its **rank** in a program (a guid does not fit a float32; `-1` for none), an enum answer is the value's ordinal, and the compiler turns a node reference (`$#<CityNodeRecord type>:<guid>$` or `$CityNode:<record name>$`) and an enum literal compared with an answer into the same numbers. `Node_InLevelRangeInclusive` is the level the host gives compared with the two bounds, in the program. The 12 expressions of the loot tables that read `GetNodeBiome` compile now (the 43 biome-gated reward tables roll in worldd: `BaseLoot_Melee_RVR`, `_TUR`, `_NONE` ...). The citizen and mayor reads answer false until the citizenship milestone. The Go side's model of the host is `statprog.NodeWorld`; the shared corpus (`server/worldd/stats/testdata/corpus.txt`) has `nodehost` blocks it writes and worldd's `world::node_host_fn` must answer the same (`test_worldd_city_nodes`), and the tiny graph's expressions run all of it on both engines.

**The constants the design DB lacks.** `tools/capture/gen_node_constants.py` reads `DefaultAoCRecordConstants.ini` of the game's Config folder (`--ini`, or `AOC_CLIENT_CONFIG`; `mapc export-config` writes it) and writes `internal/citynode/constants_gen.go` and `server/worldd/world/node_constants.h`: `CityNodeExpToLevel`, `CityNodeReputationToLevel`, `MaxNodeLevel` (Town), `MinimumOperationalNodeLevel` (Village), the citizenship level, the vassalship switches, the building, mayor and siege timers and the records the ini selects. Files rather than a `content.db` table because citynode opens `content.db` only for the vassal rules and the zones' neighbours (`internal/citynode/vassalsdata.go`), worldd needs them as compile-time numbers and contentc stays a function of `CacheDB.dbc`. `--check` is part of `scripts\generators.ps1` (skipped when the ini is not there).

**The ZOI surface.** `tools/capture/gen_zoi_surface.py` decodes the ZOI chunk grid of the export (30,558 files) into `server/worldd/world/zoi_surface_table.h`: the owner of every 512 cm cell of the world at the surface height, run-length coded (4,635 chunk columns, 58 owners), so that `world::zoi_at(x, y)` gives the zone at a point for the whole world. See `server/worldd/README.md`.

**The transforms keep the sign of a zero (Nodes 1, stage 3a).** The town replicator sends the layouts' transforms bit for bit and retail's carry `-0.0` (29 of Joeva's 85 items). A `REAL` column of SQLite stores a whole-number float as an integer and reads it back as `+0.0`, so the ten transform columns (`qx` .. `sz`) of `node_layout_prop`, `node_layout_plot` and `node_asset_set_member` are declared with no type (`internal/content/nodes.go`, `TestNodeTransformColumnsKeepNegativeZero`). The version stays 12: every reader sees the same numbers. **Rebuild `content.db` with this contentc** for the signs to be kept (`cd services && go run ./cmd/contentc`, 30 s); a file built before has `+0.0` where retail has `-0.0`, which `test_worldd_node_layout` reports as a difference in the layout items.

## Gathering data (Gathering stage 2, part "Gathering data"; contentc version 13; migration 0010)

**contentc version 13** types what the design data says about harvesting and about the professions (`internal/content/gather.go` has the tables and the Go readers, `cmd/contentc/gather.go`
the writer). The raw records stay in `record`; these tables join them:

| Table | Rows | What |
|---|---|---|
| `gather_def` | 339 | every `GatherableActorDef` joined to its `GatheringFoliageData` (`empty_duration`, `dynamic_guid`), the actor def's `override_respawn`, its `PlayerInteractionDef` (`interact_radius`, `interact_tolerance`, `discovery_distance`, `channel_duration`, the flags) and its `GatheringInteractionData` (`profession_guid`, `tool_slot` = the `EEquipSlot` of `equip_slot` (Pickaxe 26, Axe 29, Sickle 33, FishingRod 35, Bow 38), `cert_guid`, `cert_tier`, `base_duration`, `duration_expr` and `durability_expr` as `ab_expr` ids, `reward_guid` = `loot_table.guid`). Mining 156, Lumberjacking 101, Herbalism 82 (Novice 146, Apprentice 82, Journeyman 110, GrandMaster 1), all three joins present for all 339 |
| `gather_dynamic` | 136 | the 34 `GatheringDynamicDef`s: the empty-duration multiplier by season (`ESeason` 0 Winter .. 3 Fall), day and night (the respawn default ignores them) |
| `gather_tool` | 87 | each tool item with its `GatheringToolData` (profession, certification, `cert_tier`), the slot it is worn in (the item's first `EquipSlot`: Pickaxe 19, Bow 16, Sickle 15, Axe 15, FishingRod 15, FishingLure 6, Trap 1) and the item's own `RequiredProfessionId` and `RequiredCertificationLevelId` (equal to the tool data's for 86; `MA_0005B_Thanacite_Pickaxe` names none) |
| `item_variation` | 47 | every `ItemVariation` with the `Quality` formula (`Artisan_Gathering_<Prof>_<Tool>_Rarity[_T1_Only]`) and the `Durability` formula as `ab_expr` ids (0: none). 44 of the 45 Quality formulas compile; the Hunting bow's `_Prototype` names a Term by `$Term:...$` (Gathering stage 3) |
| `profession` | 22 | the `CharacterProfessions`: category (Gathering 5, Crafting 8, Processing 9), `leveling_type_guid`, `skill_tree_guid` |
| `certification_level` | 5 | Novice (tier 0, levels 1-10), Apprentice (1, 10-20, at most 5 professions), Journeyman (2, 20-30, 4), Master (3, 30-40, 3), GrandMaster (4, 40-50, 2): `min_level`, `max_level`, `has_max_allowable`, `max_allowable` |
| `action_certification` | 98 | the `SetCertificationLevel` action responses: the profession and `Promote` (70) or `Demote` (28). **No item uses a Demote action** |

**Certification and recipe learning (contentc version 44; `internal/content/recipes.go`).** A `SetCertificationLevel` line of a conversation keeps the profession it names and its direction in
`dialogue_choice.actions` (`"p"`, a `CharacterProfessions` guid, and `"ca"`: 1 Promote, 2 Demote; a bare action of an older file has neither and worldd skips it). The data has 94 such lines, each the only
action of its line: 44 in the menus of the 8 artisan buildings' certifier NPCs (one Promote and one Demote for each of the 22 professions), 44 at the Artisan quest giver, 4 in the Mining and
Herbalism quests and 2 development lines. `item_learn (item_guid, ord, recipe_guid, profession_guid, certification_guid)` holds the recipes a `LearnRecipes` item teaches (its `LearnableRecipeIds`, in the
record's order) with the `RequiredProfessionId` and `RequiredCertificationLevelId` of its record (0: none). 2,858 items have the activation and 2,829 rows are written, one recipe for each item: 29 items name
no recipe (28 Journeyman items whose recipes the data does not have, and one whose list holds a single null id) and get none; of the 2,829, 2,397 ask for a profession and a certification level, 360 a
profession alone (Novice) and 72 nothing.

`reward_xp` gets a column `expr`: the `ab_expr` id of a `Profession` reward's expression (88 rows of 67 tables: the GM artisan scrolls' `xp - cur + 1`), all compiled. The 22 profession `LevelingTypeDef`s
and the three `StatCurve`s `Gathering_`, `Processing_` and `Crafting_LevelUpCurve` held only a placeholder (0 XP at level 0, 50,000 at level 50; no keys): the real curves are pak assets
(`ExternalCurve`; Unreal ignores a curve's own keys when it is set), which `mapc artisan-curves` (`tools/mapc/README.md`) reads into `dist/content/artisan_curves.tsv` (150 keys). contentc reads
that file (`--artisan-curves`, `AOC_ARTISAN_CURVES`, default `dist/content/artisan_curves.tsv`) into `stat_curve` and `leveling_curve`: level 1 to 50, XP total `400 x level^2` (5.19e-08 at level 1), the same
for all three. Without the file the build logs a WARNING, keeps the placeholder and records `meta artisan_curves.status = missing`. The Level 9, 15 and 25 scrolls' `xp - cur + 1` lands a level 1 character on
levels 9, 15 and 25 (32,400, 90,000 and 250,000 XP); a tier edge (10, 20, 30, 40, 50) is a key of the curve.

**The host functions 180-184** (`internal/aocexpr/hostfn.go`, `server/worldd/stats/stat_program.h`, the same numbers on both engines): `GetArtisanshipModifiedStat(actor, stat)` (180; name = the stat's guid, args[0] =
the role of the actor, the player is the caster; a rating, 0 for another actor), `GetRolledItemQuality()` (181), `GetItemRarity()` (182; `EItemRarity` 0 Common .. 6 Artifact), `GetSourceCertificationTier()` (183; 0 Novice ..
4 GrandMaster) and `GetGatheringInteractionBaseDuration()` (184, seconds). The host fills a plain context: `statprog.GatherContext` in Go, `stats::GatherContext` with `gather_host_fn` (`server/worldd/stats/gather_host.h`) in
C++, and the shared corpus holds `gatherhost` blocks both answer the same. 24 of the 300 expressions that did not compile in version 12 compile now (the quantity, speed and experience formulas); 79 more compile because
`GetPlayerProfessionLevel(GetPlayer(), "Mining")` (the scrolls' form) is accepted beside `GetPlayerProfessionLevel(GetActorGuid(GetInstigator()), ...)`; 198 of 1,875 do not (version 12: 300 of 1,845; the Hunting prototype's
Quality formula is the one new failure). An equation's input term with no value (`"Value": ""`: the tool's term of the rarity, speed and experience equations of Mining, Lumberjacking and Herbalism) is no input: the term's
default, 0. So the rarity, speed and experience sums have TWO terms, the quantity sum three. `RandIntRange(lo, hi)` is `lo` when `hi < lo` (UE's `RandRange`; `RandIntRange(1, 0)` of a quantity table with no entry is 1)
in the Go test host and in all three C++ hosts. `int(x)` is `Floor` for the non-negative numbers the data applies it to.

**The professions of a character.** Migration 0010 adds ONE table, `character_professions (character_id, profession_guid, certification_tier 0-4, level 1-50, xp)`, and backfills 22 Novice, level 1, XP 0 rows for every
character that exists (the user's rule: every character holds Novice certification in all 22 `CharacterProfessions`); `CreateCharacter` inserts the 22 in its transaction, a missing row reads as Novice level 1, and a
profession's XP lives only there (nothing of it is in `character_experience`). The 22 guids are `character.ProfessionGuids`, the migration's SQL and `content.db`'s `profession` (tests hold the three together).
`proto/internal/aoc/character/v1/character.proto`: `ProfessionState {profession_guid, certification_tier, level, xp}`, `Character.professions` (field 19, with `include_items` and in `SaveProgress`'s reply: always the 22 in guid
order) and `SaveProgressRequest.professions` (field 9; each row replaces that profession's row; `InvalidArgument`, with nothing changed, for a profession that is none of the 22, one twice, a tier outside 0-4, a level outside
1-50 or a negative XP). worldd's `svc::Character::professions` and `svc::Progress::professions` carry them.

## Resource storage (Gathering stage 3, part "Resource storage"; contentc version 14; migration 0011)

**contentc version 14** adds to the `item` table `inv_w`, `inv_h` (the record's `InventoryDimension` in cells, 1 x 1 where the record has none; the data has 10,192 items of 1 x 1, 202 of 2 x 2, 68 of 1 x 2, 52 of 1 x 3, 48 of 2 x 1,
4 of 2 x 3, one of 3 x 1 and one of 4 x 2, so none is larger than the Sanctus bag's 6 x 4) and `resource` (1 when the item's `GameplayTags` hold a child of `item.resource`, compared case-insensitively because the data mixes
`Item.Resource.Raw.Reagent` and `item.resource.cert.nodecert`: 1,824 items, 182 of the 184 items the gathering interactions reward), and two tables (`internal/content/resource.go`, `cmd/contentc/items.go`):

| Table | Rows | What |
|---|---|---|
| `resource_bag` | 70 | each item that carries a `ResourceBagDefId` (64 are worn in `ResourceBag_0..2`, slots 23 to 25; 6 are warehouse tab definitions): the `ResourceBagDef`, its `columns` x `rows` (`BagDimension` X and Y, which the data types as floats) and `custom` (`bCustomDimension`) |
| `resource_bag_cell` | 606 | the `BagMatrixOverride` of the 20 defs that have one (of the 23 the bags use), one row per cell: its column, its row and `value` -1 (usable) or -2 (blocked). The matrix applies only when `custom` is 1 (the Sanctus def, `Item_Bag_Resource_Sanctus_def`, stores a 4-column matrix its 6 x 4 grid ignores); a custom def's matrix must be its grid (X columns of Y cells, only -1 and -2): contentc checks it for the defs a bag uses (an unused def, `Bag_Resource_T1_Lumberjacking_Variety_def`, has 11 columns for a grid of 8) |

`maximum_items` of a container is `columns x rows`, blocked cells included. The grids: `Bag_Resource_Sanctus` 6 x 4, `Bag_Resource_T1_Mining_0` 5 x 5 (9 blocked), `Bag_Resource_T1_Lumberjacking_0` 7 x 3 (9), `Bag_Resource_T2_Mining_0` 8 x 5 (16)
and `Bag_Resource_T2_Lumberjacking_0` 6 x 5 (12) with exactly the OverrideMatrix the retail capture's client was sent, the 8 x 8 T3 bags (28 blocked), and `Bag_Resource_SandalsOfHolding` 8 x 30 = 240 (the most cells a bag has: a slot of the new table is below 256).
`content.Item` has `InvW`, `InvH`, `Resource`; `DB.ResourceBag(item)` and `DB.ResourceBags()` read the grids. `MinContentcVersion` and worldd's `kMinContentcVersion` are 14.

**Migration 0011** adds ONE table, `character_resource_items`, with the columns and the constraints of `character_items` (migration 0004 and 0007's columns), `container IN ('Resource0', 'Resource1', 'Resource2')` and `slot` 0 to 255, the same primary key
(`character_id, container, slot`), the instance guid unique per character in the table, and `ON DELETE CASCADE` on the character. `character_items` is not touched (its container CHECK stays Backpack / Equipment / Quest: every migration is add-only), nothing is
backfilled, and nothing else changes (a test holds the schema of every other table). The resource items of a character live only in the new table. The instance guid is unique per character across BOTH tables: `character.ValidateItems` checks it
over the whole set of a `SaveInventory`, because a table cannot hold a rule over two tables. `Inventory` returns the Backpack's items by slot, then the Equipment's, the Quest storage's and the three resource containers' (`character.Resource0..2`, `SlotCount` 256,
`MaxItems` 70 + 83 + 100 + 3 x 256); `SaveInventory` deletes the rows of both tables and inserts the set in the table of each item's container in ONE transaction; `GrantMissingKits` and the GM starter set's backfill count the resource table too.
`aoc.character.v1.ItemContainer` gets `ITEM_CONTAINER_RESOURCE0/1/2 = 4/5/6` (add-only; the numbers are the wire contract with worldd, a test pins them). The play database receives the migration when the services start.

## Foliage data (Gathering stage 3, part "Foliage gathering"; contentc version 15)

**contentc version 15** types what the design data says about the painted trees, plants and stones and about every gathering interaction (`internal/content/foliage.go` has the tables and the Go readers, `cmd/contentc/foliage.go` the writer; worldd's `foliage/` and `gather/gathering.*` read them). Four tables; the raw records stay in `record`:

| Table | Rows | What |
|---|---|---|
| `foliage_def` | 402 | each `GatheringFoliageData`: `empty_duration` (seconds an emptied instance stays Empty), `paint_state` (the state the map paints it in, which it returns to), the min/max/gatherable states, the `GatheringFoliageState` of each of its Infancy, Juvenile and Adult (0 = none) and the seasonal `dynamic_guid` (stored, not applied) |
| `foliage_state` | 743 | each `GatheringFoliageState`: `lifecycle_duration` (seconds before it grows into the next state; 0 = it stays), `interaction_guid` (the `GatheringInteractionData` that harvests it in this state; 0 for a sapling: 424 of the 743 have one), the distance and angle the interaction overrides (-1 = its own) and the `collision_radius` |
| `gather_interaction` | 236 | each `GatheringInteractionData`: the profession, certification and tier, the tool's equip slot (-1 when the data names none), `base_duration`, the compiled duration and wear formulas (`ab_expr` ids), the reward table, the state the harvest leaves the foliage in (Empty = 3) and the range of the `PlayerInteractionDef` named like it (radius, tolerance, combat) |
| `gather_interaction_def` | 194 | each `PlayerInteractionDef` that names a `GatheringInteractionData`, by its own guid: the 53 `Hunting_<X>` defs a huntable creature's asset names, and the ranges of the nodes' and the foliage's |

`EFoliageState` is Infancy 0, Juvenile 1, Adult 2, Empty 3 (the captured `IndexedStates` carry 3 for a harvested instance and 0 and 1 for a growing one). Stage 2's `gather_def` is untouched (the 339 placed nodes); the new `gather_interaction` holds every interaction, so the foliage and the Hunting corpses use the same rolls. The 5 formulas the interactions add join the expression set (`meta gather.exprs` is 35, `ab_expr` 1,880), so the stat program bundle in `stat_program` grew by 146 bytes and the shared stat corpus was rewritten (`go run ./internal/statprog/cmd/statprog corpus --out ..\server\worldd\stats\testdata\corpus.txt`; `TestCorpusUpToDate` and worldd's `test_worldd_content_db` on the real file hold it). Counts and the cross-references (every def's three state slots are rows of `foliage_state`, every state's interaction a row of `gather_interaction`, an interaction def's `gather_guid` a row or the 0 of "none") are pinned by `cmd/contentc/foliage_real_test.go`; `content.DB.FoliageDefs()`, `FoliageStates()`, `GatherInteractions()` and `GatherInteractionDefs()` read them. `MinContentcVersion` and worldd's `kMinContentcVersion` are **15**: every reader refuses an older file with the way to rebuild it (`cd services && go run ./cmd/contentc`), and nothing else needs a migration (no database table is added).


## Item display names (Gathering stage 3, "the pick-up popup"; contentc version 16)

**contentc version 16** adds one column to the item table: `item.display_name`, the record's `ItemName` source text as the player reads it ("Coconut Wood"), empty for the 78 of 10,568 records that have no name (`cmd/contentc/items.go`; `content.DB.Item` returns it as `DisplayName`). worldd puts it into the pick-up popup of a harvest ("Acquired <a ...> [Coconut Wood] </>x5", `server/worldd/items/acquired.h`); a content.db older than 16 still opens (the popup then shows the record name). `TestRealItemDisplayNames` checks the 17 items of the 24 retail harvest events against the names the retail text carries.

## Test

```powershell
scripts\services.ps1 up
scripts\services.ps1 test
```

Integration tests use `AOC_TEST_DATABASE_URL` and create a throwaway schema per test; without the
variable they are skipped. The tests of the creation rules and of the character service's content.db
(`internal/customization`, `cmd/character`) read the real `content.db` from `AOC_CONTENT_DB`, which `test`
sets to `dist\content\content.db` (or your `AOC_CONTENT_DB`) when that file exists; without it they skip,
and the rest of the rules are tested on a small database built by the test. `test` runs the Go tests with `-count=1`, so database-backed results
are never cached. It also runs `buf lint` and generates the code into a temporary directory,
failing if it differs from the checked-in `gen/` (line endings are ignored; the tree is not
touched). It needs `buf`, `protoc-gen-go` and `protoc-gen-go-grpc` in `go env GOPATH`\bin (see
Protos).

## Content (contentc and content.db)

`contentc` (plan C1) decodes the client's design database into `content.db`, a SQLite file of the
game numbers the services need (class attributes by level, stat definitions, the stamina rules of
Sprint and Dodge, the numbers worldd's ability runtime runs for Sprint, Dodge and Rest). It is a build tool, not a service: `services.ps1 build`/`run` do not touch it.
`internal/usmap` reads the mappings file, `internal/designdb` walks the `.dbc` (every table it
decodes must end exactly on the table's last byte), `internal/aocexpr` runs the formulas, and
`internal/content` defines the schema (one place: `schema.go`) and the typed queries over it.

The inputs stay outside the repo and are given as flags with environment defaults:

| Flag | Environment | What |
|---|---|---|
| `--dbc` | `AOC_DESIGN_DB` | the client's `CacheDB.dbc`, in the game's `Game\AOC\Plugins\DesignDataPlugin\Generated\Client` |
| `--usmap` | `AOC_USMAP` | the mappings file: `layouts/aoc.usmap` (`scripts\extract_game_data.ps1` copies it to `dist/content/aoc.usmap`) |
| `--config` | `AOC_CLIENT_CONFIG` | the game's `AOC\Config` directory (`mapc export-config` writes it to `dist/content/client_config`): `DefaultCombat.ini` is the source of the combat tables and of `StatRegenTime` |
| `--out` | | `dist/content/content.db` at the repo root (git-ignored) |
| `--artisan-curves` | `AOC_ARTISAN_CURVES` | optional (Gathering stage 2): `mapc artisan-curves`' output, the profession level-up curves of the paks; default `dist/content/artisan_curves.tsv`. Without it the placeholder curves stay and the build says so |
| `--record-encoding` | | `gzip+json` (default) or `json`, see below |

The client loads the first `.dbc` of that directory (read from its code, see the `internal/designdb`
documentation), so a `.dbc` there that sorts before `CacheDB.dbc` would be the one it uses; contentc
warns when it finds one, and `meta` records the names. Until 2026-10-01 there was one,
`0_AoCEvolve.dbc` (a third-party patch of `CacheDB.dbc` dated 2026-09-26): it differed in six tables,
none of them one of the typed tables, and `meta` keeps a note of that. The folder holds only
`CacheDB.dbc` now.

`scripts\extract_game_data.ps1` (`install.bat` runs it) runs contentc with the right inputs. By hand:

```powershell
$env:AOC_DESIGN_DB = '<game>\Game\AOC\Plugins\DesignDataPlugin\Generated\Client\CacheDB.dbc'
$env:AOC_USMAP = 'layouts\aoc.usmap'
$env:AOC_CLIENT_CONFIG = 'dist\content\client_config'      # written by `mapc export-config`
cd services; go run ./cmd/contentc
```

### The mappings file

`layouts/aoc.usmap` is the mappings file of the 2026-01-29 client, usmap version 4, uncompressed (72,456 names, 3,122 enums, 15,419 schemas): the names, types, properties, super classes and enumerators of the game's compiled-in classes, structs and enums, with no game content. contentc and mapc read it to decode the design database and the cooked assets. `internal/designdb/exe_gen.go` (committed) holds the facts a `.usmap` cannot carry but the decoder needs: the 398 record types by TypeId, the properties the database does not store (Transient), the four 16-byte-aligned record structs, and the natively serialized structs. Both files belong to this client build; the generator that made them is not part of this repository.

The output is written beside `--out` and renamed over it when the run has succeeded; a failed run
leaves the previous file alone. A run takes about 30 s (the table classification runs on all cores, the
rest on one thread). `record.data` holds every row as JSON (573 MB of it): gzipped row by row the
file is 270 MB, so gzip is the default; the typed tables, which are what services read, are not
compressed.

What is in `content.db` (the schema is `internal/content/schema.go`):
- `meta`: the inputs' paths, sha256 and sizes, the `.dbc`'s generation time and the result of its
  crc32 checks, the usmap's sha256, contentc's version, the decode counts (all 369 tables,
  205,882 rows, per table), what became of each mappings patch (the four properties the old usmap
  lacks; "already present" with the generated one; a patch that fits nothing stops the build), and
  the `0_AoCEvolve.dbc` note;
- `record_table`, `record`: every table of the `.dbc` and every row, by table, TypeId and Guid (a
  pair that is unique; a lookup by Guid alone or by the schema's name is served by `record_by_guid` and `record_by_schema`, which the build makes after the last row). A row is the table's record struct walked with the facts read from the
  client (`internal/designdb`: the leaf `FXxxRecord`'s own properties first, Transient properties
  not stored, 16-byte-aligned rows for four structs, 4 more bytes after a row with a parent,
  `InstancedStruct`, `Optional`), and every table's rows end exactly on its last byte. The TypeIds
  the client registers name every table's struct (268 tables are the only struct that walks them,
  101 are walked by others too and settled by the TypeId); the schema is the struct derived directly
  from `DesignDataRecordBase` (`AoCAbilityRecordBase`; 30 are not named `...RecordBase`, such as
  `DialogueNode`). A float that is NaN or infinite is stored as the string `"NaN"`, `"+Inf"` or
  `"-Inf"` (none is in this file);
- `stat_def` (formulas and replication audience), `stat_curve_def`, `stat_curve`, `stat_init`;
- `class` (the eight player classes, archetype ids 17747-17754 as in `internal/aocchar`) and
  `class_stat_base`: Strength, Dexterity, Constitution, Intelligence, Wisdom and Mentality at levels
  1-50, computed from the classes' `Player_Base_<Class>` formulas and the curves;
- `ability*`, `effect*`, `hit*`, `owner_stat_mod` for Sprint, Dodge and Rest and the effects they reach
  (and the Sprint's drain, `General_Sprint_StaminaDrain`, which no row references: plan A7 takes it as the
  drain, see below);
- `stamina_rule` and `stamina_regen_disable`: what plan A7 needs, with the source of each value;
- `equip_slot`, `item`, `item_equip_slot`, `starting_equipment` (plan B2, contentc version 3): the 83 enumerators of `EEquipSlot` by name; one row for each of the
  10,568 `ItemRecord`s (name, level, `bCanEquip`, whether it takes every slot it lists, default quality, max stack, its `ItemStatBlock` and appearance, and `max_durability`, the
  stat block's MaxDurability at the default quality: the rarity band of the `QualityCurve`, interpolated, rounded half up); `item_equip_slot`, the slots each may be worn in, in the record's order;
  and `starting_equipment`, the 96 rows of the eight classes' `StartingEquipmentRecord`s. `bCanEquip` is not the rule of what is worn: the starter armor of every class has it 0 and is worn,
  and 374 gear records have it 0 and a slot. contentc refuses a kit item no `ItemRecord` has and a slot the enum does not know;
- `stat_program`, `quality_curve`, `stat_block_stat`, `item_set`, `set_bonus`, `item_tag` and `item.quality_curve_guid` (plan B3, contentc version 4): see "Stats (plan B3)" above;
- `ability_runtime`, `effect_runtime`, `effect_stat_runtime` (plan A7): what worldd's ability runtime runs, as
  numbers, every formula already run by contentc (`internal/aocexpr`) so that worldd evaluates nothing. One
  `ability_runtime` row per ability worldd handles: whether it is held (`Smart`) or a `Toggle`, whether it needs
  the caster out of combat, the Stamina it needs to start (`min_stamina`, found by running the
  `ActivationRequirements` formula and bisecting the threshold), the cost (`cost_amount`, paid once or, with
  `charge_interval`, per charge, and only while moving when `cost_requires_moving`), the cooldown (run with no
  skill bought), whether the paid cost starts it, the effect it applies (`EffectsIds` key 1), its first montage
  path and the section a cancel jumps to. The numbers it holds: Sprint needs 1 Stamina and takes 1.25 every
  0.25 s while the character moves (5 a second), no cooldown; Dodge costs 50 once and has a 0.65 s cooldown;
  Rest is a free toggle that needs the caster out of combat. `effect_runtime` has the four effects they apply
  or end with (duration or infinite, the tick timer, whether the effect stops Stamina regenerating while
  standing and while moving, from `stamina_regen_disable`, and the regeneration pause its End hit applies: 1 s of
  `General_Stamina_DisableRegen` after a Sprint and after a Dodge's 0.5 s Evasion); `effect_stat_runtime` has the
  stat mods as `factor x (the owner's source stat) + addend`, found by running the mod's formula at three values of
  the stat and requiring the results on one line (Rest adds 0.01 x MaxHealth + 1 to HealthRegeneration, and the same
  with Mana: with the captured Bard's 90 that is 1.9, which on the base 0.6 is the 2.5 the original server sent).
  A formula outside what the runtime reads (another stat, a combat condition, a cost charged by movement for any
  ability but the Sprint, two regeneration pauses) stops the build with the row's name.

The formulas are evaluated by `internal/aocexpr`, which supports the subset the first slice uses and
reports anything else as an unsupported construct. Every number is a float64, while the engine's
expressions are typed (`100` is an integer, `2.0` and `Float(x)` floats), so `/` is evaluated only
when an operand is provably a float (a literal with a decimal point, `Float`, `SelectFloat`,
`EvalCurve`, or a variable only ever given such a value); `7 / 2` or `GetCharacterLevel(...) / 2` is
an error, never a guess. The class formulas and the stamina, Sprint and Dodge texts do not divide.
`Round` rounds halves toward positive infinity (`Round(-2.5)` is -2).

A build is deterministic: two runs on the same inputs give the same rows in every table, and the
same gzip bytes of `record.data` when both use one Go toolchain (the gzip output is fixed for a Go
version, not across versions).

Open items, recorded rather than hidden:
- The Bard's level-1 Intelligence is 39 by the formula and 60 in the capture; the other five
  attributes match the capture exactly (`TestKnownDifferenceBardIntelligence`).
- 80 of the 2400 attribute values sit exactly on a rounding half and, for 7 of them (335 x 1.3 at
  level 20), float32 arithmetic would round the other way; `class_stat_base.rounding_ambiguous`
  marks those 7. Which the engine does is not in the data.
- How often a held Sprint charges its cost is in no row it reaches. The one cadence in the data is the effect
  `General_Sprint_StaminaDrain` (infinite, a tick every 0.25 s, whose tick hit takes 1.25 Stamina while the owner moves
  and 2.5 in combat, the Sprint cost row's amounts), which no record references (all 205,882 were searched).
  `sprint.charge_interval` and `ability_runtime.charge_interval` are its TickTimer, 0.25 s, by decision with the user
  (spec section 7: 5 Stamina a second, a full bar in 20 s); contentc checks the drain's numbers against the cost row and
  stops the build when they disagree, so a client update that changes either is noticed. Whether the engine charges on
  that cadence is for a stopwatch in game.

contentc's version is 6 on the D2 groundwork (`Version`; D1 makes it 5): 4 was the stat program, 3 the items, 2 the ability runtime; 6 adds the `ab_*` tables and the format 2 stat program. The real build takes about 25 s and the file is 274 MB.

Tests: `go test ./internal/aocexpr ./internal/content ./cmd/contentc` run without the inputs (a
hand-built database covers the typed tables, and the golden data of `cmd/contentc` -- the six
attribute curves and 48 class formulas, read by an independent decoder -- checks the formulas against
plain arithmetic); with `AOC_DESIGN_DB` and `AOC_USMAP` set (either usmap) they also build the real
file (about 30 s, twice for the determinism test) and check the golden Bard values, all 2400 attribute
values, the stamina and Sprint/Dodge numbers, the record counts, and that a corrupt `.dbc` or a patch
that fits nothing stops the build; `go test ./internal/usmap ./internal/designdb` check the mappings
file's counts, the classification of all 369 tables and the rules above on the rows. Without them
those tests skip.

## Configuration

`AOC_DATABASE_URL`, `AOC_AUTH_HTTP_ADDR`, `AOC_AUTH_GRPC_ADDR`, `AOC_CHARACTER_GRPC_ADDR`,
`AOC_CITYNODE_GRPC_ADDR`, `AOC_CITYNODE_SEED` (the city node service; also `--seed`),
`AOC_TOKEN_TTL`, `AOC_SERVICE_TOKEN_FILE`, `AOC_CONTENT_DB` (the character service and citynode; also `--content-db`),
`AOC_MESH_GRPC_ADDR`, `AOC_MESH_STATIC_WORLD`,
`AOC_MESH_HEARTBEAT_TTL`, `AOC_GATEWAY_ICS_ADDR`, `AOC_GATEWAY_GRPC_ADDR`,
`AOC_GATEWAY_GRPC_PUBLIC`, `AOC_GATEWAY_TLS_CERT`, `AOC_GATEWAY_TLS_KEY`, `AOC_TICKET_TTL`
(`internal/config`).

Internal gRPC has no TLS, so the service token crosses the network in clear text, as the join
ticket does in the client's UDP handshake. The gateway therefore refuses to bind
`AOC_GATEWAY_GRPC_ADDR` to anything but a loopback address unless `AOC_GATEWAY_GRPC_PUBLIC=1`, and
logs a warning when it is set. The other services' internal ports bind loopback by default; keep
them there until the services talk over TLS.

## Protos

Internal APIs live in `proto/internal/aoc/...`. The generators, pinned to the versions the
checked-in code was generated with (other versions change the generated files):

```bash
go install github.com/bufbuild/buf/cmd/buf@v1.73.0
go install google.golang.org/protobuf/cmd/protoc-gen-go@v1.36.12
go install google.golang.org/grpc/cmd/protoc-gen-go-grpc@v1.6.2
```

They install into `go env GOPATH`\bin (`%USERPROFILE%\go\bin` by default). `services.ps1 test`
adds that directory to `PATH` for its own run; for the commands below, put it on `PATH` yourself.

After changing a proto:

```bash
cd services && buf lint ../proto/internal && buf generate
```

Generated code in `services/gen/` is checked in.

**The starter set's test mounts** (the mounts milestone, stage 3, changed in fix 2): after the gear scroll the set holds 8 mount items (`kit.StarterMountNames`: the two PTR Eagle Gryphons, the four aquatic mounts, the terror bird and the skinwalker), because the client's vendor window lists only 44 of the 101 mounts. The flyers are the two a client lets anyone summon: the 44 other flying items are mayor rewards whose activation requirement the client checks before it sends anything (`worldd/README.md`, "Stage 3 fix 2"). A name the content.db lacks is left out. `GrantMissingStarterMounts` is a TOP-UP, not a once-only grant: at every start each character with the set (`gm_starter_set_granted_at` set) is given the test mounts it holds nowhere (bag, worn, quest storage); a character holding them all is not written to, and one that threw a test mount away gets it back. Nothing is migrated: `gm_starter_mounts_granted_at` (migration 0008) stays, set the first time a top-up gives something; it is informational (the top-up looks at what the character holds, not at the column), and migration 0008 and its rollback are tested (`internal/db/migration0008_test.go`, which runs the README's block below as written). A top-up writes the whole bag through the character service while worldd may hold an older copy of a character that is in game: top-ups are for a character service started with nobody playing (the same holds for E1's set).
